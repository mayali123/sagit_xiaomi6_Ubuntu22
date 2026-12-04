# 小米 6 扩展坞供电候选

适用于 R7 和支持供电角色切换的 USB‑C 扩展坞。接入有外电的扩展坞时，手机优先受电。建立 PD 合约后，若扩展坞声明支持 USB 数据和数据角色切换，手机请求一次 `DR_SWAP`，切到 USB 主机并保留受电角色。

已连接时，`PR_SWAP` 可独立切换供电角色。若扩展坞掉电后断开连接，TCPM 会重新协商。扩展坞须能作为受电设备工作，手机才能提供 OTG 供电。掉电期间扩展坞可能重置，USB 设备可能重新枚举。

候选配置仅接受固定 5 V，受电上限 1 A，手机 OTG 输出上限 500 mA。PMIC 驱动会在启用 OTG 前确认 CC 角色及 VBUS 电压，并互锁 USB 充电输入与 OTG 输出。此配置接管 USB‑C 端口，停用 R7 的 QC2 路径。

关机或重启时，驱动先退出 PD 会话、关闭 OTG 输出，再将 Type‑C 端口交给引导程序。交接前会重新核对升压状态。

## 构建

```sh
python3 tools/build-kernel.py --dock-pd --suffix=-dockpd --out "$PWD/out-dock-pd"
```

按 [R7 部署说明](../../DEPLOY.md) 安装同批模块、生成配套 initramfs，并使用 `fastboot boot` 临时启动。候选 DTB 和模块须配套。普通构建可直接沿用 R7 的 USB 驱动。

若部署到已有 R7 桌面的系统，请使用本次构建的图形守护和 IPA 模块。两者都会核对运行内核和配套模块的标识。

## 实机核对

用 Wi‑Fi SSH 记录手机状态，接一个鼠标、键盘或空闲串口设备到扩展坞。保持扩展坞与手机连接，依次验证 PD IN 接电、拔电、再接电。

```sh
uname -r
for port in /sys/class/typec/port[0-9]; do
    cat "$port/power_role" "$port/data_role"
done
for dev in /sys/bus/usb/devices/*; do
    if [ -f "$dev/product" ]; then cat "$dev/product"; fi
done
for prop in online voltage_now current_now current_max; do
    printf '%s ' "$prop"
    cat "/sys/class/power_supply/pmi8998_charger/$prop"
done
```

有外电时预期选中 `[sink]` 和 `[host]`，充电器输入在线，USB 设备可操作。切断外电后，若扩展坞支持切换，预期选中 `[source]` 和 `[host]`，输入离线，USB 设备可操作或重新枚举后恢复。接回外电后再次检查受电、USB 枚举和设备操作。

2026-12-04 已用小米 6、`067b:2586` 扩展坞、键盘和 USB 接收器验证上述三种状态。接回 PD IN 后实测输入约 4.73 V、0.95 A。断开和接回外电时，下游 USB 设备均重新枚举。该测试使用加入关机交接前的驱动。含关机交接的版本通过了发布包实刷和普通重启，详见[实刷验收记录](../../VALIDATION.md#r7-dock-pd-发布包实刷2026-12-04)。

## 驱动来源

- PMI8998 CC 与 PD PHY 驱动基于 [Sam Day 的 SMB2 TCPM 驱动](https://github.com/samcday/qcom-pmic-typec-smb2/tree/4164801fa70216a8687cdfdc57026df740926a14)。该驱动的公开验证范围为静态检查。
- PMIC 寄存器、IRQ 和 PD PHY 供电按 [小米 sagit 原厂设备树](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/5853fcdbec23aa0ea3be20bc7739581e0285eff0/arch/arm/boot/dts/qcom/msm-pmi8998.dtsi) 核对。
- TCPM 异步错误恢复接口移植自 [Linux TCPM](https://github.com/torvalds/linux/blob/master/drivers/usb/typec/tcpm/tcpm.c)。
