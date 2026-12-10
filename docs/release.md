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
3. 下载草稿中的 ManaPool.exe、ManaPool-initialization.hex 和 app.bin，按发布说明中的 SHA-256 校验，核对构建版本与适用板型。确认后公开草稿。
4. 初次初始化使用 `ManaPool-initialization.hex` 中的绝对 Flash 地址和五段镜像，操作会整擦并清除设备配置。普通升级使用 `app.bin`。原始应用镜像与带签名的 OTA 容器有不同用途。
5. 旧设备若尚未安装信任该发行公钥的固件，需要另行安排一次建立信任的安装。操作前确认设备布局、备份及配置保留方案。稳定发行期间保留同一信任根；更换公钥需设计单独的迁移步骤。

设备验证的是应用 OTA 的发行者签名。GitHub 为签名步骤提供受保护的运行环境，发布附件的 SHA-256 用于下载校验。此流程不涉及 eFuse 操作。