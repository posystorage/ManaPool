# ManaPool 设备查询、额度快照与凭据交接

同一账号可以只留在电脑、向设备发送额度快照，或允许设备直接向平台查询。是否能脱离电脑长期运行取决于实际凭据、续期归属和平台响应。设备握手只声明固件能力，不能证明某个账号已获上游授权。

## 选择同步方式

| 方式 | 设备收到的资料 | 电脑关机后 |
| --- | --- | --- |
| 仅桌面 | 本次不写入该账号 | 不会自动移除过去已下发的资料 |
| 仅额度快照 | 账号显示资料、卡片、查询时间和额度值 | 保留最后一次电脑同步的结果，不启动联网查询，点击卡片可看同步说明 |
| 限时独立查询 | 查询所需的访问令牌、路由和配置，不传刷新令牌 | 凭据有效时可以查询，失效后回电脑授权或更新副本 |
| 独立查询，复制静态密钥 | API Key 或其他静态查询凭据及必要配置 | 只要服务和密钥可用就能查询，电脑也保留副本 |
| 独立查询，移交续期权 | 包含刷新令牌的最小查询凭据及必要客户端信息 | 由设备独占续期，电脑可读取设备备份和可用访问令牌 |

快照仍可能透露账号显示名、套餐和使用量。使用共享屏幕前检查显示名和备注。OpenAI 组织 Admin Key 和 GitHub 根访问令牌可能具有查询额度以外的权限。只需显示数值时可选择快照，避免向设备复制这些凭据。

访问令牌过期、请求被拒绝访问、授权方式或续期绑定不匹配时，设备保留最后一次有效额度并暂停该账号的自动查询。屏幕提示「需授权」，点底部状态可看到「在电脑重新授权」。更换凭据或重新激活配置后恢复调度，也可主动重试。暂停状态只在本次开机期间保留，重启后会重新检查授权。查询和续期遇到限流时，设备至少等待 60 秒再自动重试。

## 21 个平台的查询条件

下表描述仓库中查询脚本实际使用的接口和字段。访问令牌为 `access_token`，刷新令牌为 `refresh_token`。仅在具有刷新令牌且已完成移交时，设备才能执行对应脚本的续期分支。无续期逻辑的平台在令牌失效后需要重新授权。交互登录、浏览器跳转和设备码登录均留在电脑。

| 平台 ID | 独立查询使用的凭据和目标 | 结果与限制 |
| --- | --- | --- |
| `deepseek` | API Key，默认 `api.deepseek.com`，可用匹配主机名单的 HTTPS 兼容地址 | 按币种区分总余额、赠送余额和充值余额 |
| `newapi` | API Key 和实例 `base_url` | 订阅、用量及可选的令牌额度，注意单位 |
| `sub2api` | API Key 和实例 `base_url` | 实例用量，路径回退仍受同一主机名单限制 |
| `kimi-code` | Coding Key，`api.kimi.com` | Coding 套餐窗口 |
| `kimi-api` | 开放平台 Key，`api.moonshot.cn` | 可用、代金券及现金余额 |
| `glm-coding-plan` | Coding Key，中国区 `open.bigmodel.cn` 或国际区 `api.z.ai` | 套餐窗口与重置时间 |
| `openai-usage` | 组织 Admin Key，固件固定使用 `api.openai.com` | UTC 本月费用和 Completions 用量，不提供账户余额 |
| `codex` | 访问令牌，保留账号路由 `account_id`，查询 `chatgpt.com` | 窗口和重置卡，续期使用 `auth.openai.com` 与原客户端信息 |
| `claude` | 访问令牌，`api.anthropic.com` | 订阅窗口和可用的额外额度，续期使用 `platform.claude.com` |
| `antigravity` | Google 访问令牌，保留项目和客户端信息 | Cloud Code 服务用量，续期使用 `oauth2.googleapis.com`，大型响应需要流式筛选 |
| `copilot` | GitHub 根访问令牌，`api.github.com` | 读取派生令牌信息及用户额度，不能用短效派生令牌替换根令牌 |
| `grok` | Grok CLI 访问令牌、`client_version`，`cli-chat-proxy.grok.com` | CLI credits，续期使用 `auth.x.ai` 和 `client_id` |
| `codebuddy` | 国际版访问令牌，`www.codebuddy.ai` | 支持续期，个人资源和企业用量分别查询 |
| `codebuddy-cn` | 国内版访问令牌，`www.codebuddy.cn` | 支持续期，不与国际版混用登录资料 |
| `workbuddy` | WorkBuddy 访问令牌，`copilot.tencent.com` | 支持续期，个人版读取汇总及付费、免费分组，企业版独立分流 |
| `kiro` | 访问令牌、`profile_arn`、认证方式及匹配的运行区域 | 区分 Social 和 IdC 续期，见下文 |
| `zcode` | 额度 JWT、`app_version`，`zcode.z.ai` | 个人余额。使用 `access_token` 时标明 `auth_method=zcode-jwt`，避免重复保存同一 JWT |
| `trae` | 国际 IDE 访问令牌和原路由区域 | 读取权益包，凭据失效后回原环境授权 |
| `trae-solo` | 国际 SOLO 访问令牌和原路由区域 | 保留 SOLO 产品绑定 |
| `trae-cn` | 国内 IDE 访问令牌和国内区域 | 查询用量和国内权益清单 |
| `trae-solo-cn` | 国内 SOLO 访问令牌和国内区域 | 保留地区、产品绑定，不能与其他三类会话互换 |

CodeBuddy 系列和 WorkBuddy 要保留各自的 `provider`。企业分支依赖 `enterprise_id`、租户、用户和域等上下文。个人版按查询时间重新计算日期，分页截断时应显示结果不完整。

Kiro 先按账号缩小主机名单。标准区域使用 `management.<runtime_region>.kiro.dev`。只有脚本列有旧路由的区域才可在 404 或 405 后回退，特殊分区按脚本中的固定路由查询。Social 使用 `prod.us-east-1.auth.desktop.kiro.dev` 续期。IdC 使用 `oidc.<idc_region>.amazonaws.com`，需要原客户端 ID、客户端密钥和有效注册，按 JSON 字段 `grantType`、`refreshToken`、`clientId`、`clientSecret` 提交。注册失效时回电脑重新授权。运行区域与 IdC 区域分别验证。

固件从 [6 份扩展脚本和组织查询脚本](../firmware/cmake/openai_usage.cmake) 编译内置副本。扩展平台在运行时使用内置脚本构造请求，还会应用下发的精确主机名单。更新这 6 份脚本后需要同步更新固件。其余平台仍遵循原先的脚本部署方式。具体路由见 [桌面平台定义](../desktop/src/platforms.ts)、[认证字段处理](../desktop/src-tauri/src/provider_auth.rs)、[Lua 查询脚本](../desktop/providers/) 和 [固件查询服务](../firmware/components/management/query_service.c)。

## 写入顺序与恢复

1. 通过 USB HID 或已配对加密 LAN 读取 `hello`，核对 `device_id`、`protocol`、`runtime_abi`、`max_accounts`、`max_message` 和能力字段。协议版本 3 本身不代表支持新增模式。新增 11 个平台独立查询要求 `extended_providers`，快照要求 `quota_snapshots`。既有平台继续检查 `kimi_providers`、`glm_coding_plan`、`openai_org_usage`、`json_select` 等对应能力。旧固件未声明能力时不要自动改用其他凭据方式。
2. 分页读取 `account.list`，按账号 ID 核对平台与修订。再用 `record.get` 读取 `candidate`、`bundle`、`credentials` 的独立修订。凭据读取仅返回脱敏元数据，包括 `transfer_id`、`has_refresh_token`、`frozen`、`reclaimed`。新增账号的请求修订为 0，后续步骤使用设备返回的实际修订，复用槽位时尤其不能假定是 1。
3. `account.put` 写入账号，`record.put` 写入 `kind=candidate`。快照模式的布尔字段 `snapshot_only` 位于候选配置的 `value` 中。即使只同步快照也要提供合法的无请求脚本、占位主机、运行时 ABI 和间隔。快照跳过全部凭据写入。
4. 独立查询按确认的方式执行 `credential.copy_static` 或 `credential.transfer`。传入目标设备、账号 ID、原凭据修订、唯一 `transfer_id` 及最小凭据对象。相同交接 ID 表示重试同一笔操作，凭据改变必须换新 ID。若回复丢失，先重新读取同设备的凭据元数据，再核对交接 ID 和修订，避免重复续期或错误覆盖。
5. `candidate.activate` 使用 `deferred=true`，同时提交 `device_id`、`id`、`revision`（当前活动配置）、`candidate_revision`、`account_revision`、`auth_revision`。快照必须没有凭据记录，`auth_revision` 为 0。激活成功只表明配置已写入。独立查询需要再核对实际查询结果，快照需要另发 `snapshot.put`。
6. `cards.put` 按独立修订提交两套卡片。主页顺序另由 `display.put` 管理。各条指令分别提交，中途失败要重读各记录并核对成功范围。修改主页安排不需要复制凭据。

移交后，电脑仅使用有效访问令牌，续期由设备负责。取回时先发 `credential.reclaim` 冻结设备续期，在电脑安全保存最新凭据，再发 `credential.reclaim.commit`。取回后设备可能仍保留访问令牌。只要还有凭据记录，切换快照就会收到 `SNAPSHOT_CREDENTIAL_CONFLICT`。应先确认续期归属并明确移除设备副本，再重新建立快照。反向切换先写非快照候选，按新确认写入凭据并激活。切换期间快照账号不会发起查询。

## 快照协议与显示

以下为合成样例。账号和设备标识、两项修订均来自本次连接。时间为原始查询成功的 Unix 秒，不使用同步时间、回放时间或毫秒值。

```json
{
  "op": "snapshot.put",
  "device_id": "example-device",
  "id": "example_account",
  "account_revision": 3,
  "bundle_revision": 2,
  "value": {
    "queried_at": 1800000000,
    "data": {
      "metrics": [
        {"tag": "example.remaining", "label": "剩余", "value": 73, "unit": "%"}
      ]
    }
  }
}
```

- `data` 至少应有可显示的数值或有效的剩余比例，不能标为无效。固件只保留卡片显示字段，如数值、单位、指标、重置时间和 `subscription.plan`。桌面发送前就应剔除原始 HTTP 响应、调试证据和凭据。固件无法独立证明上游数据的真实性。
- 设备要求查询时间为 1700000000 至 253402300799 之间的整数秒。时间倒退或同秒不同数据返回 `SNAPSHOT_STALE`，相同时间和相同显示数据可安全重试。新数据损失已有主要额度时可能返回 `SNAPSHOT_INCOMPLETE`。设备无网络、时钟尚未同步时仍可接收和恢复。
- `query.result` 读取快照时返回 `source=desktop_snapshot`、`queried_at`、`data` 和账号 ID。没有快照时返回 `SNAPSHOT_MISSING`。手动 `refresh` 和 `candidate.test` 对快照账号返回 `SNAPSHOT_ONLY`。快照始终标作电脑提供的历史数据，当前没有独立的快照失效倒计时。
- 屏幕底部按左、右或上、下位置列出异常状态和 UTC 时间。缺时间时显示 `--:--`。点状态可查看日期及处理建议。主页保留最后一次有效值，缓存、网络不可用、需授权、结果不完整和快照使用不同图标。快照卡片点击后显示同步说明。

## 桌面预检边界

| 项目 | 固件限制和桌面应检查的内容 |
| --- | --- |
| 账号 | 以设备回报的 16 或 32 槽为准。ID 为 1–48 个 ASCII 字母、数字、下划线或连字符。平台 ID 为 1–31 字节，已注册账号不可改平台。账号名 1–192 字节，备注 0–192 字节，设备显示名若提供则 1–192 字节，均不得包含 ASCII 控制字符 0–31 |
| 凭据 | 顶层 JSON 对象至多 32 个字段，键名至多 64 字节。值只能是字符串、数字或布尔值，单个字符串至多 3072 字节。紧凑 JSON 按 UTF-8 计至多 4096 字节。禁用重复键、内嵌 NUL、保留元数据和原始导出对象。轮换后仍须满足大小限制 |
| 交接 | `transfer_id` 为 1–64 字节。静态复制必须有非空 `api_key` 或 `access_token`，且完全省略 `refresh_token`。续期移交要求非空刷新令牌，避免带入令设备脚本禁用续期的 `refresh_owner=device`。已有设备刷新令牌时禁止用静态副本覆盖 |
| 查询配置 | `runtime_abi` 为 1 或 2，当前使用 2。脚本 1–8192 字节，间隔 60–86400 秒。允许 1–8 个主机，单个至多 253 字节，限小写字母、数字、点和连字符，至少一个点 |
| HTTP | 仅 HTTPS，必须精确匹配主机，不允许显式端口、用户信息、反斜线或 URL 片段。URL 至多 2048 字节。脚本至多设置 16 个请求头，键名至多 64 字节，单值至多 4096 字节，不允许换行。每次运行至多 8 个请求，单次超时上限 10 秒，总时限 30 秒，重试、分页和续期共用预算。Lua 内存上限 256 KiB |
| 查询结果 | 共享运行时最多接受 32 个指标。`tag` 必须唯一，1–96 字节，仅可包含 ASCII 字母、数字及 `._-/:`。每项 `label` 至多 96 字节，`unit` 和字符串形式的 `value` 各至多 48 字节。指标的 `remaining_percent` 范围为 0–100，`period_seconds` 为正整数 |
| 消息和显示 | 单条管理消息上限 32000 字节。两套布局使用 `aqm.layouts/v1` 下的 `side` 和 `stack`，分别为 186×211 和 382×101，每套至多 24 个控件。动态绑定 `aqm:metric:1` 至 `aqm:metric:6` 按返回顺序读取，精确同名标签优先 |
| 存储 | 槽位足够仍可能返回 `STORAGE_FULL`。普通记录保留 64 KiB，缓存写入保留 16 KiB，另计簇对齐与临时写入开销。不能只按账号数估算容量 |

校验实现见 [管理协议](../firmware/components/management/management.c)、[记录存储](../firmware/components/management/management_record_store.c)、[凭据交接](../firmware/components/management/management_credential.c)、[额度投影和恢复](../firmware/components/management/management_cache.c)、[运行时](../shared/runtime/aqm_runtime.c) 和 [卡片解析](../firmware/components/card_layout/card_layout.c)。

## 离线回归与真机验收

在保留 `desktop/providers`、`firmware`、`shared` 相对目录的构建副本中，以 [ui_preview 的 CMake 工程](../firmware/tests/ui_preview/CMakeLists.txt) 构建四个目标。运行时使用各自空的工作目录，跨进程冷启动的准备和读取阶段共用对应目录。

- `management_tests` 和 `capture_tests` 验证协议、存储容量、凭据保护、卡片采集和账号切换。
- `offline_tests` 通过[合成夹具](../firmware/tests/management_host/snapshot_and_providers.inc) 走真实账号注册、候选、交接、激活、Lua、缓存和重启路径。覆盖 11 个新增平台，含 Grok、两个 CodeBuddy、WorkBuddy、Kiro Social 和 IdC 六条续期路径。另测快照的 USB 与已认证 LAN 入口、凭据冲突、旧时间、幂等重试、无时钟离线恢复及手动查询拒绝。
- Grok 用例在首次续期后模拟重启并备份，核对冻结凭据与备份一致。冻结期间再次重启，取回并重试提交后，验证设备已不能续期。用备份重新部署，确认新交接能再次轮换，旧交接 ID 不能读取新凭据。Copilot、ZCode 和四种 Trae 用例在令牌到期时验证没有发出 HTTP 请求、自动调度跳过该账号、原值仍在、更换凭据后可恢复查询。
- `ui_preview` 生成 400×300 单色帧并检查可见值、状态差异、点击提示和关机默认取消。[调度测试](../firmware/tests/run_query_scheduler_test.py) 检查首页优先级、手动任务和队列公平性。
- 主机测试的网络和 SDK 边界均为模拟。真机验收需单独记录固件版本、板型、容量、断电后缓存、断开电脑后的查询和至少一次实际续期、取回以及重连结果。真实账号、实际凭据、烧录和擦除分别按授权范围操作。报告不记录原始响应和秘密值。
