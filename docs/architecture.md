# 工程架构与发布设计

## 模块边界

desktop/ 内保留 src/、src-tauri/、providers/、tests/；firmware/ 内保留 main/、components/、bootloader_components/、cmake/、tools/、tests/ 以及分区表和组件锁；shared/ 内保留 render/、runtime/、vendor/、tests/。各模块保留自己的依赖锁、离线测试和构建入口。

桌面 Rust build.rs 通过 CMake 编译 shared/，还会读取固件卡片布局与字库。迁移时只调整引用路径，保留同一份源码和字库。修改 shared/、布局、字体或资源绑定时，两端均执行构建和兼容测试。

## 名称与兼容性

界面和文档使用 ManaPool。工具标识使用 manapool，目标包括 Windows manapool.exe 和 ESP-IDF 的 manapool 工程。npm、Cargo、Tauri 配置、锁文件、CMake、打包工具和安装说明同步校验。发布附件使用 ManaPool、组件、目标平台及组件版本命名。

保留 Tauri 应用标识、Windows 凭据库服务名和账号数据格式，以便现有安装继续读取已有配置。源码和发布附件只包含程序与合成测试资料。设备维持 USB 识别字段、管理协议、板型和分区布局，单独升级 OTA 容器和验签协议。旧固件首次切换至新的发行信任根需另行安装。

## 账号与登录

旧安装的账号登记和系统凭据库保留原有命名，用户可以继续读取已有账号。干净安装从空账号列表开始。Antigravity 登录会打开 Google 授权页，在本机接收授权码，由 Rust 后端换取令牌。后端使用与 [cockpit-tools 固定源码](https://github.com/jlcodes99/cockpit-tools/blob/2c75cd700e5ac569b0ca989019f9a03c9d753c0b/src-tauri/src/modules/oauth.rs#L3-L7) 一致的公开桌面应用配置。个人访问令牌、刷新令牌和 API key 由各自安装的凭据库保管。离线回归使用本地模拟服务。

## 设备查询和同步

[平台条件和协议说明](device-providers.md)列出 21 个平台的主机限制与续期前提。桌面在预检时读取目标设备能力及脱敏凭据状态。扩展平台的域名从系统凭据库中的路由推导。每次推送都需要确认，后端把确认与当前凭据版本和目标设备绑定。配置、凭据和卡片分步提交，失败后使用修订号与本地记录核对，避免重复移交。设备移除偏好按设备 ID 和账号 ID 单独保存。

启用快照时，固件要求设备标识正确且目标没有凭据。桌面只发送有效实时结果的指标、套餐和查询时间。设备比较账号修订、配置修订和查询时间，保留断电前的快照。只有同一设备已确认下发并且本地配置未变化时，桌面才自动发送后续快照。读取缓存、脚本回放和编辑器预览不会触发反向更新。

## GitHub 发布流程

1. PR 和主分支运行源码扫描、Windows x64 桌面构建、ESP-IDF 6.1.0 ESP32-S3 构建及离线回归。桌面与固件使用锁文件，共享依赖固定来源及摘要。
2. Windows 作业接收同次固件构建生成的 OTA 包，用桌面解析器校验。主机回归按编译器和组件依赖分配给对应 runner。分别记录实际构建、跨端解析及硬件验收状态。
3. 受保护标签触发发布。核对同一提交的桌面与固件版本、镜像信息、兼容清单和 SHA-256，再汇总已验证产物生成草稿。仅发布作业获得发布写权限。
4. 发布附件为 Windows EXE、签名 OTA BIN 和首次初始化 Intel HEX。HEX 包含五个镜像及其绝对写入地址，整擦会清除配置。发布前按支持的设备型号记录真机升级与断电回滚验收。

工作流入口见 [CI](../.github/workflows/ci.yml) 和 [Release](../.github/workflows/release.yml)。维护者操作见[签名发布](release.md)及 [OTA 格式与验签](ota-signing.md)。
