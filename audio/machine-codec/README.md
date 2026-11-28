# 小米 6 内置音频

适用于本工作区当前 `6.0.0-mi6-suspend1` 内核，build ID
`8c6e67a93f9696f187383f0c021f0f66193ab834`。不适用于任意同名内核。

- WCD9335：SLIMbus 内置麦克风，ADC3/ADC5 → DEC7/DEC8 → SLIM TX7/TX8。
- TFA9888：QUATERNARY MI2S，48 kHz、16 bit、双声道；GPIO100 上下拉识别 AAC/SSI，选择对应原厂调音容器。
- UCM2：向 PulseAudio 提供内置扬声器和麦克风，应用通过桌面默认音频设备使用。
- 当前模块作为 `updates/mi6-audio/` 增量安装；保留原模块、ROS 2、swap 和用户空间。

`msm8998.c` 增加麦克风 MCLK 依赖、MI2S 时钟/格式及非 SLIM 端口边界检查。
`wcd9335.c` 对无原生 3.5 mm 插孔的 sagit 停用 MBHC，并同步释放组件 IRQ。
NXP 驱动适配 Linux 6.0，使用原生 24 位 I²C DSP 消息；`ext_dsp=-1` 表示内部 DSP，不能按布尔值走外部 DSP 路径。工厂 MTP 写入入口已禁止，测试不重新校准扬声器。

本地构建：

```sh
python3 checks/ubuntu22/audio-20261107/build-external.py machine-codec --log logs/ubuntu22/audio-20261107/build-machine.log
python3 checks/ubuntu22/audio-20261107/build-external.py tfa --log logs/ubuntu22/audio-20261107/build-tfa.log
```

须使用匹配的内核源码、`.config`、`Module.symvers` 和工具链。开发包保存实际模块、源码副本、相对原始源码的补丁及哈希。调音 `.cnt` 是原厂二进制固件，不代表开源源码。

2026-11-07：用户已确认提示音可听见、麦克风回放能听见自己的说话声。尚未独立验收每个物理麦克风、通话、耳机及蓝牙音频；不将这些列为通过。音频测试仅在内存采集并回放，未保存录音。

不要在线卸载/重载声卡驱动；本轮曾暴露旧 WCD9335 MBHC IRQ 生命周期问题，后续均冷启动加载修正模块。该开发包不包含手机用户空间快照，也不是已清理的公开发布包。
