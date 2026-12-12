# ManaPool 固件

主工程面向带 8 MiB PSRAM 的 ESP32-S3，支持 16 MiB 和 32 MiB Flash。两种容量使用同一分区表、启动加载器、应用和资源镜像。双应用槽各 4 MiB，资源分区 7 MiB。配置卷从 0xF20000 到物理 Flash 末尾，扣除 FAT 和磨损均衡开销后用于保存设备配置。

## 开发构建

在仓库根目录执行以下命令。脚本使用 ESP-IDF 6.1.0 和 ESP32-S3 工具链，在 workspace 中准备源码副本、组件缓存和编译输出。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build\firmware.ps1
```

可传入 `-IdfPath` 和 `-IdfToolsPath` 选择本机工具链。应用镜像为 `workspace/build/firmware-build/manapool.bin`。使用 `-Verify` 时，源码副本和编译输出均位于 `workspace/build/verify/`。

使用 `-OtaPublicKeyFile` 可将发行公钥编入固件。公钥文件应包含 130 个十六进制字符，表示 SEC1 未压缩 P-256 公钥。

合成主机测试使用 Visual Studio C++ 和 Python。主机测试只验证软件行为，电气参数、设备时序和断电后的回滚需要在硬件上验证。

## 在线待机与低电关机

0.16.0 移除了主页左下角的账号状态小字和对应的点击区域。卡片保留状态图标，点击普通卡片可重新查询，点击快照卡片可查看同步说明。

滑动、翻页和转圈保持 16 Hz。约 5 秒无交互且画面静止时，主页显示休眠图标，LCD 在最后一帧送达后自动尝试 1 Hz。图标表示固件请求的模式，实际扫描频率需要测量。普通刷新偶发 TE 超时后仍能尝试低频模式。触控默认尝试 CST836U 手势待机。

离电时连续确认电压不高于 3.20 V 后，设备提示约 3 秒，再按长按关机流程进入深睡。低电关机后按键唤醒，离电恢复阈值为 3.30 V。百分比采用非线性参考曲线估算，关机判定直接使用电压。详见[在线待机与低电关机验收](tests/standby.md)。

## 板级接线

| 功能 | ESP32-S3 接线 |
| --- | --- |
| 按键 | LEFT GPIO0 低电平，RIGHT GPIO46 高电平，POWER GPIO4 低电平 |
| ST7305 LCD | SCK11、MOSI12、DC5、CS40、TE6、复位41 |
| I2C0 与 CST836U 触控 | SDA38、SCL39、触控中断17 |
| 4 位 SDMMC | CLK13、CMD21、D0=14、D1=9、D2=10、D3=15 |
| 音频 | PDM CLK47/DATA48，I2S BCLK42/WS7/DATA8，功放 EN45 |
| 电源检测 | EN/HOLD3、电池 ADC1_CH1 GPIO2、充电18、VBUS ADC1_CH0 GPIO1 |
| USB / UART0 | USB GPIO19/20，UART TX43/RX44 |

LCD 为 400×300 单色面板。从固件 0.15.13 起，关机时 CST836U 进入深度休眠。板上需要装配 0 Ω 的 R21，将 GPIO41 同时接到 LCD 和触控复位脚，以便在开机或关机失败恢复时唤醒触控。未装 R21 的板请先核对硬件，再升级。SD 卡状态由最近一次探测或弹出结果决定。采样后的 VBUS 电压通过软件控制 USB PHY 的 BVALID。

复位期间按住 RIGHT 可进入面板诊断。保持 RIGHT 释放并按住 LEFT 可进入 ROM 下载模式。首次初始化前需要核对板型和 Flash 容量。Windows 用户可直接下载[一键烧录包](../README.md#五初始化与上手指南)，整片擦除会清除设备配置。

中文显示字库基于 OFL 授权，详见[字库许可](components/ui/fonts/OFL.txt)与[重新生成说明](components/ui/fonts/README.md)。
