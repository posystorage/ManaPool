# ManaPool 共享核心

桌面和固件使用同一份 Lua 运行时、JSON 解析与卡片渲染代码。主构建入口位于两个产品模块，共享 CMake 工程为桌面构建提供静态库。字体和卡片布局从同级 firmware/ 引用。

## 来源和许可

- vendor/lua/ 为 Lua 5.4.8，来自 lua-src 548.1.2。分发时附上 [Lua MIT 许可](vendor/LUA-SOURCE-LICENSE)。
- 桌面共享库使用 LVGL 9.4.0 和 cJSON 1.7.19。CMake 可使用固件已解析的组件；独立下载时校验源码归档 SHA-256。
- 字体子集及其许可位于 [firmware/components/ui/fonts](../firmware/components/ui/fonts/)。

卡片几何模型保存在 render/device-card-defaults.json。用 python shared/render/generate_device_card_defaults.py --check 检查 C 与 TypeScript 生成文件是否和模型一致。