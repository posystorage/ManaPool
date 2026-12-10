# ManaPool 项目协作规则

适用于整个工程及子代理。先读 README 和 docs/architecture.md，涉及授权、凭据归属、兼容性取舍、擦除或发行范围的不确定问题先询问用户。结论区分源码检查、实际编译、离线回归与硬件验收。

## 源码和命名

- 产品名统一为 ManaPool。桌面程序、设备端显示名称以及发布物使用该名；工具链要求小写的包名、Cargo 目标和 CMake 工程名使用 manapool。
- 保持 desktop/、firmware/、shared/ 同级。各模块自己的测试和专属工具随模块维护，跨端工具集中于 tools/。
- C 代码采用 Allman 风格。函数、控制语句的花括号独占一行，单语句也加花括号。函数调用独立成句，有返回值时先保存至具名局部变量，随后显式判断或返回。禁止嵌套业务调用、直接返回调用或在条件中执行操作函数。

## 本地工作区

- 唯一本地工作区为项目根目录的 workspace/。所有可再生输出、下载、缓存、编译副本、本地工具、报告、截图及浏览器配置放在其内。唯一源码或必须留存的资料不能只存在这里。
- 运行前按需创建 workspace/tmp/，在当前进程及子进程设置 TEMP、TMP、TMPDIR；Python 禁写字节码或将 PYTHONPYCACHEPREFIX 放入 workspace/cache/python/。依赖和构建输出分别配置位置，不能只设置系统临时目录。
- npm 缓存、Cargo 下载缓存、CARGO_TARGET_DIR、CMake 构建树和 FetchContent、ESP-IDF 组件及构建树均放在 workspace/。需要在源码旁写 node_modules、dist、managed_components、sdkconfig 的工具在 workspace/build/ 下的可重建源码副本中运行，并保留三个模块的相对层级。全局工具可只读使用。不要修改用户级环境或缓存。
- 编译默认最多 2 个并行任务。ESP-IDF 设置 IDF_PY_BUILD_JOBS=2 和 CMAKE_BUILD_PARALLEL_LEVEL=2，Cargo 设置 CARGO_BUILD_JOBS=2，直接调用 Ninja 传 -j 2。
- Windows 开发构建统一输出 workspace/build/desktop-target/release/manapool.exe。待分发文件另放 workspace/release/，打包时按文件白名单取用。
- 需要并行分工时向子代理传递本规则、工作区路径与文件归属。保持报告自包含，不输出凭据值。

## Git 与发布

- Git 只收录审核过的可公开工程文件。禁止带入旧仓库、对话、交接包、凭据、账号数据、现场响应和原始测试日志。不得强制添加 workspace/。测试夹具使用合成数据。
- 未经用户指令不提交或推送。用户要求完整备份提交时，提交说明按模块描述实际变动、验证结果及未验证项。
- 固件与桌面分别管理版本。交付更新固件时，发布构建前将固件补丁位加一，用户指定版本时遵其指令；同轮重试沿用该版本。打包时核对源码版本、镜像描述符、OTA 包头和清单。
- 运行真实账号测试、导入凭据、擦除或烧录均须获得相应授权。常规 CI 使用合成资料和托管 runner。正式源码树不包含本地发布附件。
