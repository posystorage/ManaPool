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

0.16.2 将 Wi-Fi 最短活跃时间设为 20 ms。离电开机且尚未交互时，联网空闲阶段可提前进入 MIN_MODEM。自动查询 Antigravity 的三个额度接口支持在 POST 正文发完后尝试省电，符合条件的同轮请求可以复用 HTTPS 连接。查询超时、账号周期和 LAN 心跳不变。

1.6.3 在确认离电、已连接保存的网络且没有查询时使用 MAX_MODEM。本地触摸仍唤醒主控和显示，翻页保持 16 Hz，无需让 Wi-Fi 持续接收。发起查询前等待无线退出省电，符合条件的服务器等待阶段沿用 MIN_MODEM。配网、扫描、升级和供电切换单独处理。驱动拒绝 MAX_MODEM 或长监听期间意外断线时，本次开机退回保守策略。监听间隔按路由器信标周期计，可能漏收广播，需分别验证 LAN 发现、已配对直连和自动查询，详见[待机验证](tests/standby.md)。

离电静置时每 3 个信标监听一次。收到符合协议的 UDP 发现请求后，5 秒内空闲时改用 MIN_MODEM，再次收到发现请求会顺延。普通单播和 LAN 心跳不延长这个窗口。首次发现仍可能漏收，持续搜索设备会增加耗电。

1.6.4 在设备「设置 → 电源管理」中提供触摸深睡延时。默认永不（费电），也可选 30 秒、2 分钟或 10 分钟。设备在本地 NVS 保存选择，从最后一次按键或触摸计时。5 秒休眠图标、后台查询和 LAN 心跳均不改变这个期限。到时触摸从手势待机退出，发送 A5 03，停止触摸中断唤醒，显示和联网继续工作。按任意实体键时会同时执行原按键功能，GPIO41 复位屏幕与触摸，屏幕短暂闪烁后重绘，触摸稍后恢复。功耗和续航口径见[项目 README](../README.md#电池容量功耗与续航预估)。

构建时 `cmake/http_body_sent.cmake` 在构建目录生成 ESP-IDF HTTP 客户端副本，只在正文完整写入后通知查询模块。更新 ESP-IDF 时需复核 `esp_http_client_send_post_data` 成功路径和异步写入测试。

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
