import { appVersion } from "./app-version";
import { glmPlanServices } from "./account-service";
import { renderDeviceWorkspace } from "./device-workspace";

import { icon, terminal } from "./skins/icons";
import { skins } from "./skins/themes";

function navigation() {
  return `<nav class="studio-navigation" aria-label="工作区">
    <button data-page="dashboard"><svg viewBox="0 0 24 24" aria-hidden="true"><rect x="3" y="3" width="8" height="8" rx="2"/><rect x="14" y="3" width="7" height="5" rx="1"/><rect x="3" y="14" width="8" height="7" rx="1"/><rect x="14" y="11" width="7" height="10" rx="2"/></svg>总览</button>
    <button data-page="accounts"><svg viewBox="0 0 24 24" aria-hidden="true"><circle cx="10" cy="8" r="4"/><path d="M2 21v-2a8 8 0 0 1 16 0v2m-2-17a4 4 0 0 1 0 8m2 2a6 6 0 0 1 4 6"/></svg>账号管理</button>
    <button data-page="templates"><svg viewBox="0 0 24 24" aria-hidden="true"><rect x="3" y="4" width="18" height="16" rx="2"/><path d="M3 10h18m-11 0v10"/></svg>卡片模板</button>
    <button data-page="devices"><svg viewBox="0 0 24 24" aria-hidden="true"><rect x="4" y="2" width="16" height="20" rx="3"/><path d="M7 5h10v10H7zm4 14h2"/></svg>设备管理</button>
    <button data-page="settings"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="M3 6h6m5 0h7M3 12h11m5 0h2M3 18h3m5 0h10"/><circle cx="11.5" cy="6" r="2.5"/><circle cx="16.5" cy="12" r="2.5"/><circle cx="8.5" cy="18" r="2.5"/></svg>设置与诊断</button>
    <button id="board" type="button" data-connected="false" title="打开设备管理 · 设备连接与配网" aria-label="未连接设备">
      ${terminal}<span class="board-id">ManaPool S3</span>
      <span class="board-link"><i class="led"></i><span id="board-status">未连接设备</span></span>
    </button>
    <button type="button" class="sidebar-version" data-page="about" aria-label="关于 ManaPool，版本 ${appVersion}" title="关于 ManaPool">v${appVersion}</button>
  </nav>`;
}

function cardDesign() {
  return `
    <section data-account-view="design" hidden>
      <div class="toolbar">
        <select id="size" aria-label="卡片布局方向"></select>
        <div class="editor-actions">
          <button type="button" id="editor-undo" title="撤销 (Ctrl+Z)" aria-keyshortcuts="Control+z Meta+z" disabled><svg viewBox="0 0 16 16" aria-hidden="true"><path d="M6 2 2 6l4 4M2 6h7a4 4 0 0 1 0 8H6"/></svg>撤销</button>
          <button type="button" id="editor-redo" title="重做 (Ctrl+Y / Ctrl+Shift+Z)" aria-keyshortcuts="Control+y Control+Shift+z Meta+Shift+z" disabled><svg viewBox="0 0 16 16" aria-hidden="true"><path d="m10 2 4 4-4 4m4-4H7a4 4 0 0 0 0 8h3"/></svg>重做</button>
        </div>
        <span class="studio-editor-note" id="editor-save-status" role="status"></span>
        <button type="button" id="editor-save" title="保存到本机 (Ctrl+S)" aria-keyshortcuts="Control+s Meta+s">保存到本机</button>
        <button id="apply" class="primary">将两套布局写入设备</button>
        <span id="legacy-balance-help" role="status" hidden>组织查询不提供账户余额。请选择「应用推荐布局」改用本月费用和用量。</span>
      </div>
      <div class="toolbar">
        <button type="button" id="editor-read-device-quota">读取设备额度</button>
        <button id="recommended-layout">应用推荐布局</button>
        <select id="templates" aria-label="当前模板"></select>
        <button id="use-template">应用模板</button>
        <button id="save-template">另存为模板</button>
        <button id="export">导出布局</button>
        <button id="import">导入布局</button>
        <input id="file" type="file" accept=".json" hidden>
      </div>
      <div class="stage">
        <div class="active-card-editor">
          <div class="card-scroll"><div id="card" tabindex="0" role="group" aria-label="卡片编辑画布" aria-describedby="editor-key-help"></div></div>
          <div class="preview-label">
            <span id="dimensions"></span>
            <label class="editor-zoom">像素倍率<select id="editor-zoom"><option value="1">1×</option><option value="2">2×</option></select></label>
            <div id="editor-preview-status" role="status"></div>
            <label class="editor-hints"><input type="checkbox" id="editor-show-placeholders" checked>灰显空控件（仅编辑时）</label>
            <div id="editor-key-help">方向键微调 1 px · 按住 Shift 移动 10 px</div>
          </div>
        </div>
        <button id="other-layout" type="button"><span id="other-layout-label"></span><canvas id="other-layout-preview"></canvas></button>
      </div>
      <aside class="properties">
        <div class="eyebrow">控件</div>
        <div class="widget-tools">
          <button data-add="text">文字</button><button data-add="value">数值</button><button data-add="bar">进度</button><button data-add="badge">徽标</button><button data-add="line">线条</button>
        </div>
        <div id="layers" role="group" aria-label="控件图层"></div>
        <div id="properties"></div>
      </aside>
      <details class="studio-metric-help">
        <summary>可用指标与字段说明</summary>
        <div id="available-metrics"></div>
      </details>
      <section id="device-screen-preview">
        <h2>设备整屏预览 · 400 × 300</h2>
        <canvas id="device-screen" width="400" height="300" aria-label="当前方向的设备整屏示意"></canvas>
        <p>当前账号显示在第一个卡片位置；另一位置仅作示意。顶部和底部为简化界面。</p>
      </section>
    </section>`;
}

function accountSettings() {
  return `
    <section data-account-view="settings" hidden>
      <section class="account-settings studio-box" aria-labelledby="account-profile-heading">
        <h2 id="account-profile-heading">账号资料</h2>
        <label>账号名称（邮箱或平台身份）<input id="account-name" autocomplete="off"></label>
        <label>用户备注<input id="account-remark"></label>
        <div class="studio-account-privacy" id="account-privacy-field">
          <label class="check-label"><input id="account-hide-name-on-device" type="checkbox" aria-describedby="account-privacy-help">遮盖设备上的账号名</label>
          <small id="account-privacy-help">仅遮盖手机号和邮箱。保存并下发此账号后生效。</small>
        </div>
        <div class="studio-account-privacy">
          <label class="check-label"><input id="account-enabled" type="checkbox" aria-describedby="account-enabled-help">启用此账号</label>
          <small id="account-enabled-help"></small>
        </div>
        <div class="studio-account-save">
          <p id="account-profile-status" role="status"></p>
          <div class="toolbar">
            <button type="button" id="cancel-account-edit" disabled>取消编辑</button>
            <button type="button" id="save-account" class="primary" disabled>保存账号资料</button>
          </div>
        </div>
      </section>
      <section id="account-refresh-settings" class="studio-box studio-account-refresh">
        <h2>刷新设置</h2>
        <div id="profile-desktop-refresh"></div>
        <label id="device-interval-field">设备独立查询间隔（秒，60–86400）<input id="v-interval" type="number" value="300" min="60" max="86400"><small>设备串行查询，下发后生效。</small></label>
      </section>
      <section id="authentication">
        <h2>当前账号认证</h2>
        <div id="settings-auth-summary" class="studio-fields"></div>
        <button id="credential-reclaim" aria-describedby="credential-reclaim-help" hidden>取回续期凭据</button>
        <p id="credential-reclaim-help" hidden></p>
        <div id="api-key-auth">
          <label id="api-base-url-field" for="api-base-url" hidden><span id="api-base-url-label">HTTPS 服务地址</span><input id="api-base-url" type="url" autocomplete="off" aria-describedby="api-service-help"></label>
          <label id="api-region-field" for="api-region" hidden>服务地区<select id="api-region">${glmPlanServices.map(service => `<option value="${service.url}">${service.name}</option>`).join("")}</select></label>
          <p id="api-service-help"></p>
          <label id="api-key-label" for="api-key">API Key</label>
          <input id="api-key" type="password" autocomplete="off">
          <button id="import-api-key">验证并保存 API Key</button>
        </div>
        <div id="oauth-auth">
          <div id="oauth-state" role="status">尚未登录</div>
          <button id="oauth-login">浏览器登录当前账号</button>
          <button id="oauth-cancel" hidden>取消授权</button>
          <button id="oauth-restart" hidden>取消并重新登录</button>
          <button id="oauth-finish" hidden>提交手动回调</button>
          <label hidden>Claude 回调完整 URL（含 code/state）或 code#state<input id="v-callback" autocomplete="off"></label>
          <button id="antigravity-prepare" hidden>初始化／检查项目</button>
          <p id="antigravity-prepare-status" hidden></p>
        </div>
        <details>
          <summary>高级认证导入 / Lua 脚本</summary>
          <p>凭据保存到系统凭据库；模板和本地草稿只含显示配置。</p>
          <div class="auth-row">
            <label>认证资料 JSON<textarea id="credentials" spellcheck="false"></textarea><span id="auth-json-status" role="status">请输入认证 JSON 后校验并导入</span></label>
            <div>
              <button id="import-auth-json" class="primary" disabled>校验并导入系统凭据库</button>
              <button id="auth-test-now" disabled>立即查询额度</button>
            </div>
          </div>
          <label>Lua 查询脚本<textarea id="script" spellcheck="false"></textarea></label>
          <button id="update-builtin-script">恢复 / 更新内置查询脚本</button>
          <button id="restore-script-backup">恢复上次脚本备份</button>
        </details>
      </section>
      <div class="studio-danger-actions">
        <section><h3>设备副本</h3><p>保留本机账号，移除前请核对目标设备和续期归属。</p><button id="remove-device-account" class="danger">从设备移除此账号</button></section>
        <section><h3>本机账号</h3><p>删除本机账号前，请单独处理设备副本。</p><button id="delete-account" class="danger">删除本地账号</button></section>
      </div>
    </section>`;
}

function accountsPage() {
  return `
    <section data-page-view="accounts" hidden>
      <div class="studio-pagehead studio-between">
        <div><h1>账号管理</h1><small id="account-count"></small></div>
        <div class="studio-page-actions">
          <button id="add-account" class="primary">添加账号</button>
          <button id="push-accounts" type="button" disabled>下发已选账号</button>
          <button id="restore-imports">恢复未保存认证</button>
        </div>
      </div>
      <label class="account-library-search" hidden>搜索账号
        <input id="account-search" type="search" placeholder="名称、备注、平台或套餐" autocomplete="off">
      </label>
      <div id="accounts" aria-label="桌面账号"></div>
      <p id="account-search-empty" class="studio-field" role="status" hidden>没有匹配的账号。</p>
      <p class="onboarding">添加第一个账号后，可以查看额度、管理认证资料和编辑设备卡片。</p>
    </section>
    <section data-page-view="account" hidden>
      <div class="workspace-head studio-identity">
        <div class="studio-identity-copy">
          <div class="studio-identity-title"><h1 id="title">账号</h1><span id="account-plan-badge" class="studio-pill"></span></div>
          <small id="account-identity"></small>
        </div>
        <div class="toolbar overview-query-actions">
          <button id="overview-refresh" class="primary">在电脑查询</button>
          <button id="overview-device-refresh" aria-describedby="overview-device-target" disabled>在设备查询</button>
        </div>
      </div>
      <div class="studio-deploy">
        <label class="check-label"><input id="account-deploy-enabled" type="checkbox">纳入设备同步</label>
        <label for="deployment-mode">同步方式</label>
        <select id="deployment-mode" aria-describedby="deployment-note"></select>
        <button type="button" id="push-current-account" aria-describedby="deployment-note" disabled>下发此账号</button>
      </div>
      <p id="deployment-note" role="status"></p>
      <nav class="studio-tabs">
        <button data-account-tab="overview">额度概览</button>
        <button data-account-tab="settings">资料与认证</button>
        <button data-account-tab="design">卡片布局</button>
      </nav>
      <section data-account-view="overview">
        <p id="overview-device-target"></p>
        <p id="overview-device-status" role="status"></p>
        <div id="overview-metrics"></div><p id="overview-note"></p><p id="overview-status" role="status"></p>
        <button id="overview-auth" type="button" hidden>检查或更新认证</button>
      </section>
      ${cardDesign()}
      ${accountSettings()}
    </section>`;
}

function logsPage() {
  return `
    <section data-page-view="logs" hidden>
      <div class="studio-pagehead"><h1>运行记录</h1><small>查询与设备同步结果 · 可导出脱敏诊断</small></div>
      <section id="sync-history"><h2>设备同步记录</h2><p>尚未执行批量同步</p></section>
      <div class="studio-box diagnostics-account-scope">
        <p id="diagnostics-empty" hidden>添加账号后可查看对应的查询日志并进行调试。</p>
        <div id="diagnostics-account-actions" class="toolbar">
          <label>查询和调试目标<select id="diagnostics-account"></select></label>
          <button id="diagnostics-open-account" type="button">打开账号详情</button>
        </div>
      </div>
      <section id="query-log">
        <div class="toolbar">
          <button id="v-show-log">查看查询日志／错误详情</button>
          <button id="v-export-log" disabled>导出脱敏诊断 JSON</button>
        </div>
        <p id="v-log-summary">查询后可查看分步日志；不包含账号名称、认证、脚本或响应正文。</p>
        <pre id="v-log" hidden style="max-height:360px;overflow:auto;white-space:pre-wrap"></pre>
      </section>
      <details class="studio-debug">
        <summary>高级验证、查询脚本参数与设备诊断</summary>
        <div class="studio-diagnostics-grid">
          <div>
            <label>允许的 HTTPS 域名（逗号分隔）<input id="v-hosts"></label>
            <details>
              <summary>回放响应与固定输入</summary>
              <label>按请求顺序排列的响应 JSON<textarea id="v-fixtures"></textarea></label>
              <label>回放认证（仅假数据，不使用凭据库）<textarea id="v-fake"></textarea></label>
              <label>固定 Unix 时间<input id="v-now" type="number" value="1790985600"></label>
            </details>
            <div class="toolbar">
              <button id="v-import-auth">认证输入存入系统凭据库</button>
              <button id="v-replay">离线回放</button>
              <button id="v-live">桌面真实查询</button>
              <button id="v-preview">预览示例排版</button>
            </div>
            <details>
              <summary>OAuth 登录与账号路由参数</summary>
              <p>使用独立授权会话。高级配置可修改公开客户端与 scope；平台可能拒绝第三方授权。</p>
              <label>OAuth 配置 JSON<textarea id="v-profile"></textarea></label>
              <button id="v-login">浏览器登录</button>
              <button id="v-finish">检查授权回调</button>
              <button id="v-cancel">取消登录</button>
              <label>账号路由参数 JSON（account_id / project_id）<textarea id="v-options">{}</textarea></label>
              <button id="v-options-save">保存账号参数</button>
              <button id="v-auth-status">查看认证状态</button>
            </details>
            <label class="capture-opt"><input id="v-capture" type="checkbox">本次采集脱敏响应，用于桌面重放（最多8KB，白名单字段）</label>
            <div class="toolbar">
              <button id="v-transfer">移交认证给设备</button>
              <button id="v-stage">暂存候选包</button>
              <button id="v-device">设备试跑＋显示取证</button>
              <button id="v-device-read">回读设备结果</button>
              <button id="v-device-replay">重放设备响应</button>
              <button id="v-activate">下发此账号配置</button>
            </div>
          </div>
          <div>
            <div id="v-source">尚未验证</div>
            <label hidden>像素预览倍率<select id="v-zoom"><option value="1">1× 原尺寸</option><option value="2">2× 整数放大</option></select></label>
            <div class="pixel-scroll" hidden><canvas id="v-canvas" width="178" height="138"></canvas></div>
            <div id="v-validity"></div>
            <pre id="v-report">未发起请求</pre>
            <details>
              <summary>设备实际卡片帧</summary>
              <div class="pixel-scroll" hidden><canvas id="v-device-canvas" width="178" height="138"></canvas></div>
              <pre id="v-evidence"></pre>
            </details>
          </div>
        </div>
        <button id="read-layout">读取设备布局</button>
      </details>
    </section>`;
}

export function renderDesktopView(root: HTMLElement) {
  root.classList.add("studio-shell");
  root.innerHTML = `
    <header data-tauri-drag-region="deep">
      <div class="brand">${icon("logo")}<b>ManaPool</b></div>
      <nav class="studio-breadcrumb" aria-label="当前位置">
        <button id="nav-back" type="button" aria-label="返回上一页" title="返回上一页" disabled><svg viewBox="0 0 24 24" aria-hidden="true"><path d="M19 12H5m0 0 6-6m-6 6 6 6"/></svg></button>
        <span>工作区</span><span class="slash" aria-hidden="true">/</span>
        <ol id="nav-location"><li><span aria-current="page">总览</span></li></ol>
      </nav>
      <div class="quick">
        <button id="appearance" type="button" title="进入外观设置" aria-label="界面皮肤设置">${icon("color")}<span></span></button>
        <div class="swatches" role="group" aria-label="快速切换皮肤">
          ${skins.map(s => `<button type="button" data-choice="${s.id}" data-skin="${s.id}" title="${s.name} · ${s.en}" aria-label="切换到${s.name}"></button>`).join("")}
        </div>
      </div>
    </header>
    <main>
      <aside>${navigation()}</aside>
      <section class="workspace">
        <section data-page-view="dashboard">
          <div class="studio-pagehead studio-between">
            <div class="art" aria-hidden="true"></div>
            <div class="view-title"><h1>额度总览</h1><p id="dashboard-meta"></p></div>
            <div class="studio-page-actions">
              <button id="dashboard-refresh">${icon("refresh")}<span>刷新全部额度</span></button>
              <button id="dashboard-add" class="primary" hidden>${icon("add")}<span>添加账号</span></button>
            </div>
          </div>
          <section id="dashboard-onboarding" aria-labelledby="dashboard-empty-title" hidden>
            <h2 id="dashboard-empty-title">还没有账号</h2>
            <p>添加账号后，可以在这里查看各账号的剩余额度和最近刷新时间。</p>
          </section>
          <div id="dashboard-cards"></div>
        </section>
        ${accountsPage()}
        ${renderDeviceWorkspace()}
        <section data-page-view="templates" hidden>
          <div class="studio-pagehead"><h1>卡片模板</h1><small>按供应商浏览 · 使用示例数据预览</small></div>
          <div class="template-filters">
            <label>搜索平台或模板<input id="template-search" type="search" placeholder="平台、模板名称" autocomplete="off"></label>
            <label>布局方向<select id="template-direction"><option value="">全部方向</option><option value="side">左右布局</option><option value="stack">上下布局</option></select></label>
            <label class="check-label"><input type="checkbox" id="template-bindable">可绑定当前指标</label>
          </div>
          <div id="template-providers" class="toolbar" aria-label="筛选模板供应商"></div>
          <p id="template-result" role="status"></p>
          <div id="studio-templates"></div>
        </section>
        ${logsPage()}
        <section data-page-view="settings" hidden></section>
        <section data-page-view="about" hidden>
          <div class="studio-pagehead"><h1>关于</h1></div>
          <section class="studio-box about-project">
            <h2>灵池 ManaPool</h2>
            <dl>
              <dt>作者</dt><dd>posystorage</dd>
              <dt>开源项目</dt><dd><a id="project-link" href="https://github.com/posystorage/ManaPool" target="_blank" rel="noopener noreferrer">github.com/posystorage/ManaPool</a></dd>
              <dt>许可证</dt><dd>Apache License 2.0</dd>
            </dl>
          </section>
        </section>
        <div id="message" role="status"></div>
      </section>
    </main>`;
}
