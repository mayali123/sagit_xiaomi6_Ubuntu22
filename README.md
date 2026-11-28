# 小米 6 Ubuntu R7 内核源码

这是小米 6（代号 `sagit`，Snapdragon 835 / MSM8998）Ubuntu 22.04 R7 的独立内核源码包。内含 Linux 6.0 #30 的完整源码树、`.config`、最终设备树以及 R7 实际使用的独立驱动源码。可以自行修改、编译内核和模块，再用自己生成的 initramfs 打包启动镜像。无需取得作者的整机发布包或私有备份。

本包适合内核开发者。系统可以从 Canonical 的 Ubuntu Base ARM64 建立，也可以使用自己已有的 sagit Ubuntu。原 R7 桌面和全部应用环境需要另外配置。专有固件需要从其上游按原许可取得。Linux 6.0 是这个历史移植的基础版本，社区构建不代表当前 Ubuntu 通用内核的安全维护状态。

从归档取得源码时，在下载目录先运行 `sha256sum -c mi6-r7-kernel-source-20261128-tested-ipa.tar.zst.sha256`，再用 `tar --zstd -xf mi6-r7-kernel-source-20261128-tested-ipa.tar.zst` 解包。进入 `mi6-r7-kernel-source/` 后可运行 `sha256sum --quiet -c SHA256SUMS` 核对全部源码文件。

本包编译出的 `6.0.0-mi6-suspend1-r7local` 已在小米 6 上临时启动，验证了根分区、内屏输出、图形守护、USB SSH 和 Wi-Fi 到网关。按部署说明安装配套 IPA 后，驱动绑定成功，系统识别到基带和 `rmnet_ipa0`。测试机未插 SIM 卡，4G 上网仍待实测。详见 [实机验收](VALIDATION.md#实机验收2026-11-28)。

## 编译

推荐使用 Linux x86-64 主机、至少 8 GiB 内存和 10 GiB 空闲磁盘。源码和构建路径不要含空格。Ubuntu / Debian 主机安装依赖：

```sh
sudo apt update
sudo apt install python3 build-essential gcc-aarch64-linux-gnu \
  binutils-aarch64-linux-gnu bc bison flex libssl-dev libelf-dev \
  cpio xz-utils zstd kmod perl

python3 tools/build-kernel.py --jobs 8
```

脚本默认使用 `aarch64-linux-gnu-`。指定其他已安装的 GNU 工具链可用 `--cross-compile PREFIX`。原 R7 使用的是 Alpine GCC 15.2.0。如果已有包含 arm64 交叉编译器、原生构建工具和依赖的 x86-64 Alpine/postmarketOS 构建根，可以用 `--alpine-root /绝对路径` 加 bubblewrap 运行，默认交叉前缀为 `aarch64-alpine-linux-musl-`。工具链版本变更可能改变配置、符号 CRC 和 build ID。[Linux Kbuild 外部模块文档](https://docs.kernel.org/kbuild/modules.html)

输出默认在 `out/`。可用 `--out /另一目录` 构建另一组参数，或用同样的参数加 `--resume` 继续已有构建。

| 文件 | 用途 |
| --- | --- |
| `out/Image.gz`、`out/msm8998-xiaomi-sagit.dtb` | 内核和最终板级设备树 |
| `out/stage/lib/modules/6.0.0-mi6-suspend1-r7local/` | 同一次构建的模块及 depmod 索引 |
| `out/BUILD_RESULT.json`、`out/Module.symvers` | 实际配置、符号版本、build ID 和产物哈希 |
| `out/runtime-overlay/` | USB 网络与 initramfs 示例，以及绑定到此次内核和 MSM 模块的图形守护 |
| `out/external/ipa/ipa.ko` | 可选蜂窝数据模块，可为已启用 IPA 的 R7 生成配套校验配置 |

默认后缀 `-r7local` 让新模块树和原 R7 分开，换一组配置时用 `--suffix -r7test2` 等新后缀。内核、设备树、initramfs 和所有模块应一起部署。两个 `ath10k` 模块必须成对使用。板级改动集中在 `platform/final-device-tree.dts`，本次构建以它为准；单独改 `kernel/arch/arm64/boot/dts/` 中的原始板文件不会自动反映到最终 DTB。

## 制作启动镜像

[部署与从 Ubuntu Base 开始的说明](DEPLOY.md)包含模块安装、生成 initramfs、核对根分区 UUID、临时启动与回退步骤。已经准备好对应的 gzip initramfs 时，可直接打包：

```sh
python3 tools/make-boot.py --build out \
  --initramfs ./initrd.img --root-uuid "$ROOT_UUID" --output ./boot-sagit.img
```

`ROOT_UUID` 必须来自目标 Ubuntu 的 ext4 文件系统。打包器生成 sagit 所用的 Android boot v0，组合 `Image.gz + DTB` 和 gzip initramfs，支持 `--console` 文本启动。编译入口和打包器仅生成本地文件。

## 源码和许可

`kernel/` 基于 [msm8998-mainline Linux](https://gitlab.com/msm8998-mainline/linux)，基础提交 `90169e6e9fee29fae14aeac0a905246be5ce6304`。`wifi-reconnect/` 包含 R7 对应完整无线源码、补丁和原始来源记录。其它板级模块保留在 `external/`、`imu/`、`usb-host/`、`audio/` 和 `cellular/`。

Linux 及驱动按各文件的 SPDX、版权行、`kernel/COPYING` 和随附许可分发，项目脚本和文档的 MIT 许可见 [LICENSE](LICENSE)。[SOURCES.md](SOURCES.md)列出来源、原机对应关系及公开范围，[VALIDATION.md](VALIDATION.md)记录本包验证范围。
