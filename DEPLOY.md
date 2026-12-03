# 为小米 6 部署自行编译的 R7 内核

本说明仅用于已解锁的小米 6（`sagit`）。`boot.img` 是启动载荷，Ubuntu 的文件系统是另外一项。Android 的 `userdata` 通常仍装着原用户数据，加密的 Android 分区不能直接作为这个 Ubuntu 的根分区。

## 1. 准备 ARM64 Ubuntu 根文件系统

已有 sagit Ubuntu 时，保留现有系统，往当前系统或其离线副本添加新内核及模块即可。需要从零开始时，从 [Canonical Ubuntu Base 22.04.5](https://cdimage.ubuntu.com/ubuntu-base/releases/22.04/release/) 下载 `ubuntu-base-22.04.5-base-arm64.tar.gz`，按同目录的签名与哈希核对。以 root 和数字属主解包到一个新的 `rootfs/` 目录。x86-64 主机做 ARM64 chroot 时，用发行版的 QEMU user + binfmt 支持，先验证 `chroot` 中的 `/bin/true` 能执行。

在 ARM64 根目录里安装基本包，创建自己的登录用户和密码。示例目标是能启动、能登录的 Jammy 基础系统。需要 GNOME 再安装 `ubuntu-desktop-minimal`。

```sh
# 在目标 ARM64 Ubuntu 根目录的 chroot 中执行
apt-get update
apt-get install --no-install-recommends systemd-sysv udev sudo kmod \
  initramfs-tools busybox e2fsprogs linux-firmware network-manager
adduser mi6
usermod -aG sudo,video,audio mi6
```

在构建 chroot 时应抑制安装过程启动服务，结束时卸载临时挂载的 `/dev`、`/proc`、`/sys` 等目录。给新系统设置 `fstab`、主机名、DNS 与网络，确保目标分区 UUID 与下面使用的一致。[Ubuntu Base](https://wiki.ubuntu.com/Base)

板级设备需要固件。`provenance/firmware/APKBUILD` 固定了历史设备固件来源与提交，`firmware.files` 列出对应相对路径。按各来源许可准备到目标的 `/lib/firmware`，也可参考 [postmarketOS 小米 6 设备文档](https://wiki.postmarketos.org/wiki/Xiaomi_Mi_6_(xiaomi-sagit))。GPU、Wi-Fi、音频和基带取决于各自的固件及用户空间服务。

## 2. 安装本次编译的模块并生成 initramfs

在电脑源码目录执行，`ROOTFS` 应是新建的根目录或已明确挂载的目标 Ubuntu，整个操作应能回退。若手机已经在 Ubuntu 上运行，也可把 staging 模块目录复制到手机，再在手机自身环境生成 initramfs。请保留原版本的模块目录。

```sh
OUT="$PWD/out"
ROOTFS="$PWD/rootfs"                    # 按实际挂载位置修改
KREL=$(cat "$OUT/include/config/kernel.release")
test -d "$ROOTFS/etc" && test -d "$OUT/stage/lib/modules/$KREL" || exit 1
test ! -e "$ROOTFS/lib/modules/$KREL" || exit 1
sudo install -d "$ROOTFS/lib/modules" "$ROOTFS/boot"
sudo cp -a "$OUT/stage/lib/modules/$KREL" "$ROOTFS/lib/modules/"
```

构建配置实际位于 `$OUT/.config`，安装配置、板级 initramfs 设置与 `logsave` 钩子时使用下方命令。已有系统先备份同名文件，或使用离线副本试验。

```sh
sudo install -m 0644 "$OUT/.config" "$ROOTFS/boot/config-$KREL"
sudo install -D -m 0644 "$OUT/runtime-overlay/etc/initramfs-tools/conf.d/mi6" \
  "$ROOTFS/etc/initramfs-tools/conf.d/mi6"
sudo install -D -m 0755 "$OUT/runtime-overlay/etc/initramfs-tools/hooks/mi6-logsave" \
  "$ROOTFS/etc/initramfs-tools/hooks/mi6-logsave"
sudo touch "$ROOTFS/etc/initramfs-tools/modules"
for module in msm i2c_qup rmi_i2c; do
  if ! sudo grep -qx "$module" "$ROOTFS/etc/initramfs-tools/modules"; then
    printf '%s\n' "$module" | sudo tee -a "$ROOTFS/etc/initramfs-tools/modules" >/dev/null
  fi
done
sudo chroot "$ROOTFS" depmod "$KREL"
sudo chroot "$ROOTFS" mkinitramfs -o "/boot/initrd.img-$KREL" "$KREL"
```

确认 initramfs 含 `init`、本次内核的模块目录和 `logsave`。

`out/runtime-overlay/` 另有可选的 USB RNDIS 和图形守护，面向熟悉 systemd 的使用者。部署 USB 脚本与 service 后启用 `mi6-usb-gadget.service`，并给 USB 网络接口配置一组专用的两端 IP。图形守护应选用 `out/` 中刚生成的版本，连同对应 service 和 GDM drop-in 安装。守护的 build ID 来自实际编译产物，陌生内核或 MSM 模块会回退软件渲染。测试已有系统时可先保留原守护和原模块，确认新内核稳定后再备份并更新配置。

### 为已有蜂窝环境的 R7 配对 IPA

已有 R7 安装必须具备 `mi6-cellular-ipa.service`、原版 IPA 加载器、对应基带固件和 QRTR 用户空间。目标系统已通过 `/var/lib/mi6-cellular/ipa-enabled` 启用 IPA 时，可以在下次启动前按以下步骤安装与新内核配套的文件。已有同名配置时，先备份并核对。请为新内核使用独立的版本后缀。

```sh
python3 tools/make-ipa-overlay.py --build "$OUT" --out "$OUT/ipa-overlay"
sudo cp -a "$OUT/ipa-overlay/." "$ROOTFS/"
```

生成器从本次构建记录核对模块和内核，安装后由服务按运行内核版本选择模块，并重新核验内核 notes 和模块的 SHA-256。启动原 R7 时，服务回到原加载器。基础启动参数保留 `modprobe.blacklist=ipa`，由服务在基带启动前加载配套模块。在当前系统上准备文件时，等待下一次启动加载，避免在基带运行时重启 IPA 服务。若要回退配置，可以在原 R7 下移除该次安装的服务 drop-in、IPA 分派脚本和对应版本目录。

启动后可用 `systemctl show -p Result -p ExecMainStatus mi6-cellular-ipa.service` 查看加载结果，用 `readlink /sys/bus/platform/devices/1e40000.ipa/driver` 和 `ip link show rmnet_ipa0` 核对绑定和接口。蜂窝联网需要插入可用 SIM 卡并另行验证。由 Ubuntu Base 新建的系统还须自行准备蜂窝服务与固件。

## 3. 打包并先临时启动

已有 Ubuntu：从那个实际 ext4 根分区读取 UUID，例如在正在运行的电话上先用 `findmnt -no SOURCE /` 确认设备，然后用 `sudo blkid -s UUID -o value <设备>`。重新建立 rootfs 时，则应在下节自己制作 ext4 镜像后读取它的 UUID。不要沿用示例或他人的 UUID。

```sh
python3 tools/make-boot.py --build "$OUT" \
  --initramfs "$ROOTFS/boot/initrd.img-$KREL" \
  --root-uuid "$ROOT_UUID" --output boot-sagit.img

fastboot devices -l
SERIAL=替换为小米6的序列号
fastboot -s "$SERIAL" getvar product # 确认返回 sagit 再执行下一行
fastboot -s "$SERIAL" boot boot-sagit.img
```

临时启动要求手机已有匹配的 Ubuntu 根分区。如果显示有问题，给打包器追加 `--console` 生成另一个启动镜像，先排查文本模式。启动后核对 `uname -r`、`findmnt /`、`dmesg` 和 `modinfo -n ath10k_core` / `modinfo -n ath10k_snoc`。先验证显示、存储、触摸、USB 和所需设备，再备份当前 boot，以便恢复。确认兼容后，才考虑执行 `fastboot -s "$SERIAL" flash boot boot-sagit.img`。

需要验证 USB‑C 扩展坞边供电边使用外设时，请参考 [扩展坞 5 V PD 候选](usb-host/dock-pd/README.md)。

## 4. 空机的根文件系统安装

这一步只适用于明确要替换 Android 或旧系统的人员。**刷写 `userdata` 会覆盖当前系统和个人数据。**先从 Recovery 完成可信备份，确认设备为 `sagit`、分区容量足够、有可用的回退方法。

可在电脑上将准备好的 rootfs 写入新建的普通 ext4 镜像文件。以下命令要求所有临时 chroot 挂载已卸载，且 `ROOTFS` 是刚建立的目标根目录。8 GiB 是基础系统示例，安装更多软件时请调整容量。

```sh
IMAGE="$PWD/userdata.ext4.img"
test ! -e "$IMAGE" && test ! -L "$IMAGE" || exit 1
truncate -s 8G "$IMAGE"
sudo mke2fs -t ext4 -d "$ROOTFS" "$IMAGE"
sudo e2fsck -fn "$IMAGE"
ROOT_UUID=$(sudo blkid -s UUID -o value "$IMAGE")
img2simg "$IMAGE" userdata.simg
```

用这个 `ROOT_UUID` 制作上一节的 boot。先用 `simg2img` 还原 sparse 输出，再比较逻辑镜像的哈希，确认 `e2fsck -fn` 通过。`img2simg` 和 `simg2img` 来自 Android sparse 工具，按主机发行版安装。

需要安装时，可在核对机型、解锁和备份后执行 `fastboot -s "$SERIAL" -S 256M flash userdata userdata.simg`，然后先 `fastboot -s "$SERIAL" boot boot-sagit.img` 测试。该手动路线与旧公开版的自动清理、首启扩容、桌面适配流程独立，第三方自行搭建的 rootfs 应自行验收。
