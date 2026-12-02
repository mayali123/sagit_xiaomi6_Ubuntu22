#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Feed the rear IMX386 preview into a configured V4L2 loopback device."""
import fcntl
from pathlib import Path
import re
import struct
import subprocess
import sys
import time


LOCK_DIR = Path("/run/mi6-opencv-camera")
FRAME_FORMAT = (b"MI6F", 1, 754, 1008, 754 * 1008 * 3)
LOOPBACK = Path('/sys/devices/virtual/video4linux/video0')
IDLE_GRACE = 0.4


class CaptureStopped(RuntimeError):
    """The physical camera helper stopped before completing a frame."""


def media(*args):
    return subprocess.check_output(['media-ctl', *args], text=True, timeout=5)


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def stop_capture(process):
    # Keep draining stdout so the helper can reach its quit command and
    # perform STREAMOFF even when a frame is already being written.
    try:
        process.communicate(input=b'q', timeout=5)
    except subprocess.TimeoutExpired:
        stop(process)


def desktop_requested(desktop_lock):
    try:
        fcntl.flock(desktop_lock, fcntl.LOCK_SH | fcntl.LOCK_NB)
    except BlockingIOError:
        return True
    fcntl.flock(desktop_lock, fcntl.LOCK_UN)
    return False


def capture_requested():
    return int((LOOPBACK / 'capture_readers').read_text()) > 0


def stream(desktop_lock, output):
    sensors = re.findall(r'^- entity \d+: (imx386 \d+-001a) \(', media('-p'), re.M)
    if len(sensors) != 1:
        raise SystemExit('Expected one IMX386 sensor in the media graph.')
    sensor = sensors[0]
    chain = ['msm_csiphy0', 'msm_csid0', 'msm_ispif0', 'msm_vfe0_rdi0']
    for source, sink in zip(chain, chain[1:]):
        media('-l', f'"{source}":1 -> "{sink}":0 [1]')
    for entity in [sensor, *chain]:
        media('-V', f'"{entity}":0 [fmt:SRGGB10_1X10/2016x1508 field:none]')

    if desktop_requested(desktop_lock) or not capture_requested():
        return
    sensor_node = media('-e', sensor).strip()
    physical_node = media('-e', 'msm_vfe0_video0').strip()
    if not re.fullmatch(r'/dev/video[1-9]\d*', physical_node):
        raise SystemExit('The physical IMX386 capture node must have a separate number.')

    with subprocess.Popen(
        ['/usr/local/lib/mi6-camera/mi6-camera-capture', '2016', '1508', sensor_node],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    ) as camera:
        try:
            idle_since = None
            while not desktop_requested(desktop_lock):
                header = camera.stdout.read(28)
                if len(header) != 28:
                    raise CaptureStopped('The IMX386 capture program stopped.')
                magic, kind, width, height, size, _, _ = struct.unpack('<4s6I', header)
                if (magic, kind, width, height, size) != FRAME_FORMAT:
                    raise SystemExit('Unexpected IMX386 preview frame format.')
                pixels = camera.stdout.read(size)
                if len(pixels) != size:
                    raise CaptureStopped('Incomplete IMX386 preview frame.')
                if capture_requested():
                    idle_since = None
                    output.write(pixels)
                elif idle_since is None:
                    idle_since = time.monotonic()
                elif time.monotonic() - idle_since >= IDLE_GRACE:
                    break
        finally:
            stop_capture(camera)


def main():
    if (LOOPBACK / 'name').read_text().strip() != 'Mi6-OpenCV':
        raise SystemExit('Configure the Mi6-OpenCV loopback as /dev/video0 first.')
    if not (LOOPBACK / 'capture_readers').is_file():
        raise SystemExit('Install the Mi 6 loopback module with capture reader tracking.')

    # Keep the virtual format and writer available even with no sensor stream.
    # The first buffer delivered to a reader comes from the physical camera.
    with subprocess.Popen(
        ['/usr/local/lib/mi6-camera/mi6-opencv-output'],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    ) as writer:
        try:
            if writer.stdout.readline() != b'ready\n':
                raise SystemExit('Could not prepare the OpenCV loopback output.')
            with subprocess.Popen(
                ['ffmpeg', '-loglevel', 'error', '-nostdin', '-filter_threads', '1',
                 '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', '754x1008',
                 '-framerate', '10', '-i', 'pipe:0', '-an', '-pix_fmt', 'yuyv422',
                 '-f', 'rawvideo', '-flush_packets', '1', 'pipe:1'],
                stdin=subprocess.PIPE, stdout=writer.stdin,
            ) as converter:
                writer.stdin.close()
                try:
                    serve(converter, writer)
                finally:
                    stop(converter)
        finally:
            stop(writer)


def serve(converter, writer):
    with (LOCK_DIR / 'desktop.lock').open('rb') as desktop_lock, (
        LOCK_DIR / 'capture.lock'
    ).open('rb') as capture_lock:
        failures = 0
        while True:
            if converter.poll() is not None or writer.poll() is not None:
                raise SystemExit('OpenCV loopback output stopped.')
            if not capture_requested() or desktop_requested(desktop_lock):
                failures = 0
                time.sleep(0.25)
                continue
            if failures >= 2:
                time.sleep(0.25)
                continue
            try:
                fcntl.flock(capture_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                time.sleep(0.25)
                continue
            try:
                if not desktop_requested(desktop_lock):
                    stream(desktop_lock, converter.stdin)
                    failures = 0
            except CaptureStopped as error:
                failures += 1
                print(f'{error} Physical capture attempt {failures}/2.', file=sys.stderr)
            finally:
                fcntl.flock(capture_lock, fcntl.LOCK_UN)
            if failures:
                # Let CAMSS finish releasing the failed stream before retrying
                # without closing the loopback file held by existing readers.
                time.sleep(0.35)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        pass
