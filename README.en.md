# Xiaomi Mi 6 Ubuntu 22.04 · R7 Kernel

[中文](README.md) | [English](README.en.md)

Linux 6.0 kernel, device tree, driver sources and build tools for the Xiaomi Mi 6 (`sagit` / Snapdragon 835). Desktop features require the matching Ubuntu userspace and firmware.

[Watch the device demo on Bilibili](https://www.bilibili.com/video/BV16DHV6wE5Z/)

## Implemented features

- Ubuntu 22.04 ARM64 boot and UFS storage.
- Built-in display, touch input and brightness control.
- Adreno 540 hardware rendering and a GNOME Wayland desktop.
- Wi-Fi scanning, connection and reconnection, with A-MSDU / PMF fixes.
- Bluetooth scanning, pairing and basic connectivity.
- Screen-off mode that keeps Wi-Fi and SSH running.
- USB RNDIS networking, SSH and file transfer.
- USB OTG and CDC ACM, CH340, CP210x and FTDI serial drivers.
- Automatic switching between external PD power and phone-supplied OTG power on compatible USB-C docks. See [dock power setup](usb-host/dock-pd/README.md).
- Rear IMX386 camera preview, autofocus and JPEG capture.
- The matching image exposes the rear preview through `cv2.VideoCapture(0)`. See [OpenCV setup](runtime/opencv/README.md).
- Accelerometer, gyroscope, live sensor display and automatic screen rotation.
- Speaker playback, microphone recording and playback of recordings.
- 4G mobile data on the R7 development system. IPA driver binding has been verified with the rebuilt kernel.
- Dock, on-screen keyboard, a three-column app grid and window sizing for the phone display.

## Build

Use a Linux x86-64 host with 8 GiB RAM and at least 10 GiB free disk space. Avoid spaces in paths. Run from the repository root.

```sh
sudo apt update
sudo apt install python3 build-essential gcc-aarch64-linux-gnu \
  binutils-aarch64-linux-gnu bc bison flex libssl-dev libelf-dev \
  cpio xz-utils zstd kmod perl

python3 tools/build-kernel.py --jobs 8
```

Outputs are written to `out/`, including `Image.gz`, the device tree, modules, runtime configuration and `BUILD_RESULT.json`. Edit `platform/final-device-tree.dts` for board-level device tree changes.

The full build was verified with Alpine GCC 15.2.0. To use an existing Alpine build environment, install bubblewrap and pass `--alpine-root /path/to/build-root`. The default command uses the GNU cross-compiler.

## Deployment and validation

Follow the deployment guide to install modules and generate the initramfs and boot image. Test with `fastboot boot` first. Deploy the kernel, device tree, modules and graphics guard from the same build.

- [Deployment guide](DEPLOY.md) — root filesystem, firmware, IPA setup and rollback.
- [Validation record](VALIDATION.md) — full build, Mi 6 boot checks and a clean flash of the R7 Dock PD release.
- [Source provenance](SOURCES.md) — upstream sources, driver versions and repository contents.

These detailed guides are currently in Chinese. The rebuilt kernel's cellular registration and 4G data transfer still require testing with a SIM card.

## License

The kernel is based on [msm8998-mainline Linux](https://gitlab.com/msm8998-mainline/linux). The kernel and third-party drivers retain their respective licenses. Original scripts and documentation use the [MIT License](LICENSE). Obtain firmware separately under its respective licenses.
