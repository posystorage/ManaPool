# ManaPool 上位机

TypeScript / Vite 前端通过 Tauri 调用 Rust 后端处理桌面账号、USB 和局域网设备。原生卡片预览与固件使用相同的 C 渲染核心和字库。

在仓库根目录运行以下命令。首次运行需要 Windows x64、Visual Studio 的 x64 MSVC C++ 工具链及 Windows SDK。

~~~powershell
.\tools\build\desktop.ps1 -Install -Test
~~~

脚本在 workspace 内安装 Node.js 和 Rust，生成前端和便携程序，并运行 Node 和 Rust 离线回归。可执行文件位于 workspace/build/desktop-target/release/manapool.exe。设置 AQM_OTA_TEST_PACKAGE 为绝对 OTA 包路径后，测试还会验证该包可由桌面端解析。

## 额度总览与界面皮肤

在「设置与诊断 → 界面皮肤」中切换潮汐、冰川、星环、晨曦、雷达和薄荷。顶部色块可以直接切换，点击当前皮肤名称可打开外观设置。默认使用潮汐，皮肤、总览插图和紧凑布局随修改保存在本机。外观设置只影响上位机，设备上的黑白模板、显示数据和同步设置保持不变。

DeepSeek 总可用余额下方列出赠送和充值余额。只有同币种两项金额与正数总额一致时，才用圆环展示两者占比。Antigravity 按 Gemini 和 Claude 分栏。点击卡片可查看完整指标和重置时间。

## OAuth 客户端配置

已有账号继续从相同的本地应用目录和系统凭据库读取已保存的登录状态。Codex、Claude 和 Antigravity 默认沿用原有的公开桌面客户端配置。新 OAuth 授权和重新登录可在启动 ManaPool 的进程环境中配置以下变量。请使用有权使用的 OAuth 客户端注册。配置值只应保存在受控的本地或发布系统中。

| Provider | 客户端 ID | 客户端 secret |
| --- | --- | --- |
| Codex | MANAPOOL_OAUTH_CODEX_CLIENT_ID | MANAPOOL_OAUTH_CODEX_CLIENT_SECRET |
| Claude | MANAPOOL_OAUTH_CLAUDE_CLIENT_ID | MANAPOOL_OAUTH_CLAUDE_CLIENT_SECRET |
| Antigravity | MANAPOOL_OAUTH_ANTIGRAVITY_CLIENT_ID | MANAPOOL_OAUTH_ANTIGRAVITY_CLIENT_SECRET |

如需替换为要求 secret 的客户端，请同时设置客户端 ID 和 secret。Antigravity 的默认公开桌面注册来自 [cockpit-tools](https://github.com/jlcodes99/cockpit-tools/blob/2c75cd700e5ac569b0ca989019f9a03c9d753c0b/src-tauri/src/modules/oauth.rs#L3-L4)。Codex 使用 localhost:1455/auth/callback，Antigravity 使用随机本地端口的 /oauth-callback，Claude 使用平台手动回调。由客户端注册方配置相应重定向方式和权限。高级授权页仍可为当前会话指定自己的客户端配置。
