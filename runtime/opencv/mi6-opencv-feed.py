#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Feed the rear IMX386 preview into a configured V4L2 loopback device."""
import fcntl
from pathlib import Path
import re
import struct
import subprocess
import time


LOCK_DIR = Path("/run/mi6-opencv-camera")
FRAME_FORMAT = (b"MI6F", 1, 754, 1008, 754 * 1008 * 3)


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

    if desktop_requested(desktop_lock):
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
            while not desktop_requested(desktop_lock):
                header = camera.stdout.read(28)
                if len(header) != 28:
                    raise SystemExit('The IMX386 capture program stopped.')
                magic, kind, width, height, size, _, _ = struct.unpack('<4s6I', header)
                if (magic, kind, width, height, size) != FRAME_FORMAT:
                    raise SystemExit('Unexpected IMX386 preview frame format.')
                pixels = camera.stdout.read(size)
                if len(pixels) != size:
                    raise SystemExit('Incomplete IMX386 preview frame.')
                output.write(pixels)
        finally:
            stop_capture(camera)


def main():
    virtual = Path('/sys/devices/virtual/video4linux/video0/name')
    if not virtual.is_file() or virtual.read_text().strip() != 'Mi6-OpenCV':
        raise SystemExit('Configure the Mi6-OpenCV loopback as /dev/video0 first.')

    # Reopening the loopback output while a consumer still holds the capture
    # side can fail with exclusive_caps. Only the physical camera is handed off.
    with subprocess.Popen(
        ['ffmpeg', '-loglevel', 'error', '-nostdin', '-filter_threads', '1',
         '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', '754x1008',
         '-framerate', '10', '-i', 'pipe:0', '-an', '-pix_fmt', 'yuyv422',
         '-f', 'v4l2', '/dev/video0'],
        stdin=subprocess.PIPE,
    ) as writer:
        try:
            serve(writer.stdin)
        finally:
            stop(writer)


def serve(output):
    with (LOCK_DIR / 'desktop.lock').open('rb') as desktop_lock, (
        LOCK_DIR / 'capture.lock'
    ).open('rb') as capture_lock:
        while True:
            if desktop_requested(desktop_lock):
                time.sleep(0.25)
                continue
            try:
                fcntl.flock(capture_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                time.sleep(0.25)
                continue
            try:
                if not desktop_requested(desktop_lock):
                    stream(desktop_lock, output)
            finally:
                fcntl.flock(capture_lock, fcntl.LOCK_UN)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        pass
