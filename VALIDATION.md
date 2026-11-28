# 构建验证

本包选用的 R7 来自已核对的 11 月 21 日实机版本。核心配置、符号表、Wi-Fi 模块的文件哈希与对应记录一致，此后尝试的 Linux 6.1 候选没有纳入。下面的重编译使用独立后缀，因此会产生新的 build ID。

- 用 Alpine GCC 15.2.0 在新的输出目录编译 `Image.gz`、最终 DTB、完整核心模块和七组外部驱动。staging 中有 284 个模块；可选 IPA 另有单独产物。
- 重新生成的 `Module.symvers` 与 R7 参考符号表哈希一致。`ath10k_core` 和 `ath10k_snoc` 的 190 / 127 项导入符号 CRC 分别全部匹配。`depmod` 优先选中 R7 覆盖目录中的两个模块。
- 图形守护使用新编译所得的内核、MSM build ID 校验。两个标识同时匹配时接受，替换任一标识都会回退。
- 启动打包器使用原 R7 的内核、DTB、initramfs 和相同 UUID 时复现原 Android boot v0 的字节。另使用新构建内核、DTB 包装测试输入，并核对 v0 标头与分区容量。

详细哈希见 `verification/BUILD_RESULT.json`。实际完整构建验证使用了 Alpine 工具链。README 同时给出标准 GNU 交叉编译入口。

## 实机验收（2026-11-28）

在已有 Ubuntu R7 的小米 6（`sagit`）上，通过独立模块目录安装这次编译的模块，生成匹配的 initramfs 后执行 `fastboot boot`。运行的内核为 `6.0.0-mi6-suspend1-r7local`，内核 notes 哈希和 MSM build ID 都和本包的构建记录一致。

- 根分区可读写，ext4 错误计数为零。正式 boot 和 recovery 的分区哈希保持一致。
- GDM 正常运行，DSI 内屏连接并启用，GPU render 节点存在，图形守护选中硬件路径。此项是系统侧核验。
- USB 网络和 SSH 正常。两只 R7 `ath10k` 覆盖模块实际加载，Wi-Fi 扫描及关联成功，绑定 `wlan0` 可 ping 通该网络网关。
- 第一次临时启动时，R7 的 IPA 服务发现内核 notes 哈希不同，拒绝加载原版模块。
- 第二次按 [部署说明](DEPLOY.md) 安装本次重编译的 IPA 以及按运行内核选择的校验配置。该模块的 158 个导入符号 CRC 和新内核全部匹配。实机 IPA 服务返回成功，平台设备绑定到 IPA，已加载模块的 build ID 与构建产物一致，系统出现 `rmnet_ipa0` 并识别到一个基带。USB SSH、图形守护和 Wi-Fi 到网关再次通过。
- 测试机未插 SIM 卡。蜂窝注册、拨号和 4G 数据传输仍待实测。

试验结束后已普通重启回原 R7，核对了正式 boot、recovery 和内核标识，并移除了本次的临时模块与测试配置。原 R7 的 IPA 服务启动成功，驱动正常绑定，根文件系统错误计数为零。此次验证范围是已有 R7 根文件系统上的临时启动和上述检查。从空白 Ubuntu Base 完整部署、人工触摸交互和其余外设需另行验收。
