# ManaPool 桌面皮肤预览

这是一个独立的离线预览入口。它复用桌面导航、账号列表及额度卡片渲染函数，使用六个合成账号。设置页只展示外观部分，设备图和黑白模板为示意。刷新仅模拟状态变化。页面不启动 Tauri、不读取凭据、不发起查询或下发，也不写入正式应用偏好。

## 在工作区构建

按项目构建规范使用已安装锁定依赖的桌面构建副本。将本目录连同同版本的 `desktop/src`、`desktop/package.json` 等源码同步到副本内，保持与 `shared/`、`firmware/` 的相对位置。加载 `tools/build/desktop-env.ps1` 并从副本的 `desktop/` 执行以下命令。

```powershell
$out = Join-Path $WorkspaceRoot 'reports/skins'
& $node ./node_modules/typescript/bin/tsc --noEmit --strict --skipLibCheck --target ES2022 --module ESNext --moduleResolution Bundler --allowImportingTsExtensions --resolveJsonModule ./preview/skins/demo.ts ./src/env.d.ts
& $node ./preview/skins/export.mjs $out
& $node ./preview/skins/render.mjs $out
```

单文件 `ManaPool-Skins.html` 可独立打开。数字键 1 到 6 对应潮汐、冰川、星环、晨曦、雷达和薄荷。可从右上角色块或「设置与诊断」切换。地址片段如 `#orbit/settings` 仅用于预览定位。渲染脚本用隔离的无头 Edge 生成六张总览、设置页、窄屏截图和 `comparison.html`、`comparison.png`。

## 与上位机共享的部分

额度卡片、侧栏和六套主题的样式、插图及选择器与上位机共用 `desktop/src` 中的实现。设备图和其他页面的示例操作只存在于预览中。正式上位机默认使用潮汐，设置页与标题栏共用本机的外观偏好。预览用网址片段保存当前展示位置。
