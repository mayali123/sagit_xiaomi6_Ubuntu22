# R7 OpenCV rear camera

The Xiaomi Mi 6 release exposes the color preview from the rear IMX386 as
`/dev/video0`. With the desktop Camera app closed, run on the phone:

```sh
python3 -c 'import cv2; c=cv2.VideoCapture(0); ok,f=c.read(); print(f.shape if ok else "Camera read failed"); c.release()'
```

A successful capture prints `(1008, 754, 3)`. The desktop Camera app takes the
capture lock while it is open. On handoff the capture helper drains its pipe
and stops the physical stream. The preview service keeps its loopback output
open so existing OpenCV readers can resume when the app releases the camera.

## Build and deployment

Build [v4l2loopback](../../external/v4l2loopback) against the build tree and
`Module.symvers` of the running R7 kernel. Install it under
`/lib/modules/<release>/updates/mi6-opencv/`, then run `depmod -a <release>`.

On ARM64 Ubuntu, build the capture helper with
`gcc -O2 -Wall capture.c -o mi6-camera-capture -lm`. Install it and
`mi6-opencv-feed.py` under `/usr/local/lib/mi6-camera/`. The runtime depends
on `ffmpeg`, `v4l-utils`, and the original rear camera drivers and desktop
app. The sample command uses the Ubuntu `python3-opencv` package.

- Install `mi6-opencv-camera.conf` in `/etc/modprobe.d/` to reserve the
  loopback node before CAMSS registers the physical capture devices.
- Install `mi6-opencv-camera-tmpfiles.conf` in `/etc/tmpfiles.d/` to create
  the locks and `mi6-opencv-camera.service` in `/etc/systemd/system/`.
- Install `mi6-camera-launch` in `/usr/local/bin/` and set the desktop
  Camera entry to `Exec=/usr/local/bin/mi6-camera-launch`.
- Install `20-cold-start.conf` in
  `/etc/systemd/system/mi6-opencv-camera.service.d/`.
- Enable `mi6-opencv-camera.service` and reboot.

The preview starts at about 16 seconds of system uptime. This avoids the
initial frame timeout seen when the camera nodes appear early in boot.
A restart after that point starts the preview immediately.

If using an initramfs with CAMSS, include the loopback module and its modprobe
configuration there as well.
