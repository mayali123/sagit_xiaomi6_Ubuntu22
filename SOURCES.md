# 对应源码、上游和公开范围

| 目录 | 内容 |
| --- | --- |
| `kernel/` | 基于 `90169e6e9fee29fae14aeac0a905246be5ce6304` 的完整 #30 对应源码，保留 Linux 版权、`COPYING` 和 `LICENSES/` |
| `config/` | R7 原始内核配置和原符号表。构建使用新生成的 `Module.symvers`，旧文件用于对照 |
| `platform/final-device-tree.dts` | 最终 sagit 板级树，已含显示、电源、相机、USB、音频等历史接线定义 |
| `wifi-reconnect/` | 实际加载的 WCN3990 `ath10k_core` 和 `ath10k_snoc` 的共同源码，保留跨通知 A-MSDU/RX/PMF 修正及 R7 关联清理补丁 |
| `external/imx386`、`imu/driver`、`usb-host`、`audio/` | IMX386/AK7371 相机、SMGR IMU、PMI8998 extcon 和配套音频驱动 |
| `cellular/ipa-gsi31-wrr1/` | 实验性 MSM8998 IPA 对应源码，独立构建产物 |
| `runtime/` | 启动和硬件调试所需的少量适配模板 |

R7 的新无线改动作为成对的独立模块覆盖，核心仍是 #30。源码目录 `wifi-reconnect/source/` 已包含所列补丁，编译时无需再次打补丁。补丁 `0013`、`0014` 保留原作者与公开提交来源，记录所用版本，不将投递记录当作上游已合并证明。原始产物的对照见 `wifi-reconnect/BUILD.json` 和 `provenance/r7-source-correspondence.json`。

最初的板级配方和源码入口见 `provenance/kernel-APKBUILD`。历史差异文件 `provenance/kernel-base-to-release.patch` 供阅读，编译与修改以完整 `kernel/` 为准。其他文件按目录原许可和文件 SPDX 分发，根目录 MIT 许可适用于原创脚本与文档。内核树内的 `tools/testing/selftests/sgx/sign_key.pem` 是 Linux 上游公开测试用密钥，仅用于 SGX 自测。小米 6 构建和手机登录均不使用它。

公开归档从已审查的源码目录挑选文件，包含构建工具和示例配置。整机镜像、手机快照、应用数据、账号凭据、SSH 身份、Wi-Fi 配置、ROS 工作目录和建图数据均不在归档内。第三方固件只保留上游配方和文件路径表；固件二进制、Android 厂商库和预编译工具链需各自获取。
