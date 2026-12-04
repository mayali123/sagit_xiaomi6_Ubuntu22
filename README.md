# 小米 6 Ubuntu 22.04 · R7 内核

[中文](README.md) | [English](README.en.md)

适用于小米 6（`sagit` / Snapdragon 835），基于 Linux 6.0，包含内核、设备树、驱动源码及构建工具。桌面功能需要配套 Ubuntu 用户空间和固件。

[观看实机演示视频（Bilibili）](https://www.bilibili.com/video/BV16DHV6wE5Z/)

## 已实现功能

- Ubuntu 22.04 ARM64 启动与 UFS 存储。
- 内屏显示、触摸和亮度调节。
- Adreno 540 GPU 硬件渲染与 GNOME Wayland 桌面。
- Wi-Fi 扫描、连接、重连及 A-MSDU / PMF 修复。
- 蓝牙扫描、配对和基础连接。
- 联网熄屏，保持 Wi-Fi 和 SSH 运行。
- USB RNDIS 网络、SSH 和文件传输。
- USB OTG 及 CDC ACM、CH340、CP210x、FTDI 串口驱动。
- 兼容的 USB-C 扩展坞可在 PD 外电和手机 OTG 供电之间自动切换。见[扩展坞供电说明](usb-host/dock-pd/README.md)。
- 后置 IMX386 预览、自动对焦和 JPEG 拍照。
- 配套镜像支持用 `cv2.VideoCapture(0)` 读取后摄。见 [OpenCV 部署说明](runtime/opencv/README.md)。
- 加速度计、陀螺仪、实时数据显示和自动旋转。
- 扬声器播放、麦克风录音与回放。
- 4G 数据上网，重编版已验证 IPA 绑定。
- Dock、屏幕键盘、三列应用列表和手机窗口适配。

## 编译

建议使用 Linux x86-64、8 GiB 内存和至少 10 GiB 空闲空间，路径避免空格。在仓库根目录执行：

```sh
sudo apt update
sudo apt install python3 build-essential gcc-aarch64-linux-gnu \
  binutils-aarch64-linux-gnu bc bison flex libssl-dev libelf-dev \
  cpio xz-utils zstd kmod perl

python3 tools/build-kernel.py --jobs 8
```

产物位于 `out/`，包括 `Image.gz`、设备树、模块、运行时配置及 `BUILD_RESULT.json`。修改板级设备树请编辑 `platform/final-device-tree.dts`。

完整编译实测使用 Alpine GCC 15.2.0，可通过 `--alpine-root /构建根目录` 使用已有工具链环境，需安装 bubblewrap。默认命令使用 GNU 交叉编译器。

## 部署与验证

按部署说明安装模块、生成 initramfs 和启动镜像，先通过 `fastboot boot` 临时启动。内核、设备树、模块和图形守护使用同次构建的产物。

- [部署说明](DEPLOY.md) — 根文件系统、固件、IPA 配套和回退步骤。
- [验证记录](VALIDATION.md) — 完整编译、实机启动和 R7 Dock PD 发布包实刷记录。
- [源码来源](SOURCES.md) — 上游、驱动对应关系及公开内容。

## 许可

内核基于 [msm8998-mainline Linux](https://gitlab.com/msm8998-mainline/linux)。内核及第三方驱动遵循各自许可，原创脚本和文档采用 [MIT](LICENSE)。固件按各自许可另行获取。
