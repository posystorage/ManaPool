# ManaPool

ManaPool 由 Windows 上位机、ESP32-S3 固件和两端共用的渲染与运行时代码组成。上位机和固件独立版本化，在同一仓库验证兼容性。

源码分别位于 desktop/、firmware/ 和 shared/。本地依赖、临时构建副本和验证输出均保存在 workspace/。

| 目录 | 用途 |
| --- | --- |
| `desktop/` | ManaPool 上位机，TypeScript / Vite 前端、Tauri 2 / Rust 后端、Provider Lua 和桌面测试 |
| `firmware/` | ManaPool 固件，ESP-IDF 主工程、板级组件、自定义 bootloader、资源生成、固件测试和打包器 |
| `shared/` | Lua 运行时、C 渲染核心、共享依赖与测试 |
| `tools/` | 可公开的跨端构建和离线发布工具 |
| `docs/` | 面向使用者和贡献者的架构、构建、刷机及兼容性说明 |
| `.github/workflows/` | GitHub Actions 构建、验证与发布入口 |
| `workspace/` | 本地临时目录，按需重建，Git 忽略整棵目录 |

构建与使用见[固件说明](firmware/README.md)和[工程架构](docs/architecture.md)。发行配置见[GitHub 签名发布](docs/release.md)，包格式见[OTA 签名说明](docs/ota-signing.md)。

桌面上位机在 Windows x64 上通过 `./tools/build/desktop.ps1 -Install -Test` 构建。需要 Visual Studio C++ 工具和 Windows SDK，运行便携程序需要 WebView2。
