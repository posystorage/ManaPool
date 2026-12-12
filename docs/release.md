# ManaPool 签名发布

发布标签使用 `v主版本.次版本.补丁版本`（如 `v0.15.13`），也支持 `release-*`。固件版本以 firmware/CMakeLists.txt 为准，上位机版本由 npm、Cargo、Tauri 配置共同确定。一个标签对应同一提交构建出的两端产物。

## 首次配置

维护者为产品准备一对 ECDSA P-256 密钥。发行私钥应保存于维护者控制的密码库或密钥管理系统，并有可恢复备份。临时测试密钥仅适用于本地验收。

在 GitHub 仓库建立环境 `ota-release`，将允许部署的引用限制为已授权的发行标签（如 `v0.15.13` 或原有的 `release-*`），并限制建标签及修改工作流的权限。在该环境设置：

| 项目 | 内容 |
| --- | --- |
| Secret `MANAPOOL_OTA_SIGNING_KEY_PEM` | P-256 私钥的 PEM 全文，保留换行 |

发行工作流从 [仓库公钥](../firmware/keys/ota-release-p256.hex) 读取信任根。本地编译同一信任根时，在仓库根目录执行 `./tools/build/firmware.ps1 -OtaPublicKeyFile ./firmware/keys/ota-release-p256.hex`。公钥指纹按 SEC1 公钥原始字节计算 SHA-256。

如果已配置 GitHub CLI，可在受控终端通过 `gh secret set MANAPOOL_OTA_SIGNING_KEY_PEM --repo OWNER/REPO --env ota-release` 从标准输入提供私钥；不要把私钥写进命令参数、仓库、Issue 或构建日志。公钥可以公开。设备首次安装的镜像必须使用同一公钥。

## 发布和安装

1. 更新组件版本，完成离线回归和需要的实机验收。维护者为审核过的提交创建发布标签。
2. Actions 使用固定版本的 ESP-IDF 和发行公钥编译固件，在签名步骤使用环境私钥，并用同次签名包运行 Windows 上位机解析测试。
3. 下载草稿中的 `ManaPool.exe`、`ManaPool-initialization-windows-x64.zip`、`ManaPool-initialization.hex` 和 `app.bin`。按发布说明中的 SHA-256 校验，核对构建版本与适用板型。
4. Windows 首次烧录使用完整解压后的 `Flash-ManaPool.cmd`。手动烧录可选独立 HEX。两者都需要整片擦除，会清除设备配置。普通升级使用 `app.bin`。按[用户指南](../README.md#五初始化与上手指南)核对安装说明并完成验收，再公开草稿。
5. 旧设备若尚未安装信任该发行公钥的固件，需要另行安排一次建立信任的安装。操作前确认设备布局、备份及配置保留方案。稳定发行期间保留同一信任根；更换公钥需设计单独的迁移步骤。

设备验证的是应用 OTA 的发行者签名。GitHub 为签名步骤提供受保护的运行环境，发布附件的 SHA-256 用于下载校验。此流程不涉及 eFuse 操作。
## 一键烧录包的构建与验证

签名步骤结束并清理私钥后，`tools/build/firmware-ci.sh flash` 使用同次构建的初始化目录和公钥生成独立 HEX 与 Windows ZIP。五段原始镜像仅作构建输入。打包器检查芯片、分区、应用描述符、OTA 公钥、字库绑定和各段校验值，再将同一份 HEX 装入 ZIP。启动 CMD 在打包时生成。

在 ESP-IDF Python 环境中可使用[打包说明](ota-signing.md)生成 `first-initialization` 目录，再从仓库根目录执行以下命令。示例使用仓库发行公钥，临时密钥测试需另传 `--public-key` 指定匹配的公钥文件。

```powershell
python -B tools/release/windows_flash.py workspace/build/package/first-initialization --output-dir workspace/release
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tools/flash/tests/flash-windows.test.ps1
pwsh -NoProfile -File tools/flash/tests/check-release.ps1 -ReleaseDirectory workspace/release
```

打包器从 [Espressif 官方发行包](https://github.com/espressif/esptool/releases/tag/v5.7.0)提取原版 Windows x64 `esptool.exe`、说明和许可，并随包附带 esptool 及两版烧录 stub 的源码归档。下载缓存位于 `workspace/downloads/`，传 `--offline` 时仅使用已有缓存。工具、源码归档和可执行文件均固定 SHA-256。更新工具时应同步核对上游版本、摘要、许可、源码及命令输出格式。

Windows 回归检查 ZIP 文件白名单、独立 HEX 与包内 HEX 的一致性、中文路径启动、工具离线解析及损坏文件拒绝。串口选择、芯片探测、擦除确认和失败路径使用模拟数据。上述测试不访问串口，不能替代实机验收。
