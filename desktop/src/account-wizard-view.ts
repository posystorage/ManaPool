import type { Account } from "./accounts";
import { providers, supportsDevice, type Provider } from "./model";
import { accessOnlyProvider, defaultDeployment } from "./model/providers";
import { platformNames, loginKind, authHint } from "./platforms";
import { createWizardDraft, canAdvanceWizard, wizardInputError, switchWizardMethod, type WizardDraft } from "./wizard";
import { authOwnershipError, inspectCredentials } from "./auth";
import { servicePolicy, resolveAccountService, glmPlanServices } from "./account-service";
import { wizardAuthorization, type WizardOAuthStart } from "./wizard-authorization";
import { importBatch, processBatch, renameBatchItem, batchLimit, type BatchItem } from "./batch-import";

export type AccountWizardHooks = {
  accounts: () => Account[];
  select: (id: string) => void;
  message: (text: string, error?: boolean) => void;
  wizardQuery: (
    draft: WizardDraft,
    commit: boolean,
  ) => Promise<{ account: Account; report: any }>;
  oauthStart: (draft: WizardDraft) => Promise<WizardOAuthStart>;
  oauthFinish: (session: string, callback?: string) => Promise<any>;
  oauthCancel: (session: string) => Promise<void>;
  cancelDraft: (draft: WizardDraft) => Promise<void>;
  pendingImports: () => Promise<{ key: string; account: Account; hosts?: string[]; base_url?: string }[]>;
  discardImport: (key: string) => Promise<void>;
};

export function mountAccountWizard(
  root: HTMLElement,
  h: AccountWizardHooks & { openAccountOverview: () => void; update: () => void },
) {
  const el = <T extends HTMLElement = HTMLElement>(selector: string) =>
    root.querySelector<T>(selector)!;
  el("#add-account").onclick = () => openWizard();
  const dialog = document.createElement("dialog");
  dialog.className = "account-wizard";
  dialog.setAttribute('aria-label', '添加账号');
  document.body.append(dialog);
  let draft = createWizardDraft("deepseek"),
    pending = false, cancellableStart = false;
  const authorization = wizardAuthorization(h);
  let authorizationTimer: ReturnType<typeof setTimeout> | undefined;
  function scheduleAuthorizationPoll() {
    clearTimeout(authorizationTimer);
    if (!dialog.open || pending || draft.step !== 2 || draft.method !== 'oauth' || !authorization.canPoll(draft)) return;
    const current = draft;
    authorizationTimer = setTimeout(() => void pollAuthorization(current), 1000);
  }
  async function pollAuthorization(current: WizardDraft) {
    const visible = () => current === draft && dialog.open && !pending && current.step === 2 && current.method === 'oauth';
    try {
      if (!visible()) return;
      const received = current.oauthCallbackReceived;
      const complete = await authorization.check(current);
      if (visible() && (complete || current.oauthCallbackReceived !== received)) {
        remember();
        renderWizard();
      }
    } catch (error) {
      // Retry a transient status read without taking focus or hiding cancellation.
      if (visible() && !authorization.canPoll(current)) {
        remember();
        renderWizard();
        showWizardError(error);
      }
    } finally {
      if (current === draft) scheduleAuthorizationPoll();
    }
  }
  const cancelAuthorization = (value: WizardDraft) => authorization.cancel(value).catch(() => {
    h.message('取消授权失败，请重试取消；后台会话仍可能等待至超时', true);
  });
  const releaseDraft = (value: WizardDraft) => h.cancelDraft(value).catch(() => {
    h.message('认证草稿会话未能关闭，已保存的恢复资料仍保留；请稍后重试', true);
  });
  function closeWizard() {
    if (pending) {
      if (!cancellableStart) return;
      void releaseDraft(draft);
      void cancelAuthorization(draft);
      dialog.close();
      return;
    }
    void operation(async () => {
      await authorization.cancel(draft);
      await h.cancelDraft(draft);
      dialog.close();
      draft = createWizardDraft(draft.provider);
    });
  }
  function openBatch(recovered?: BatchItem[]) {
    if (!recovered) remember();
    let items: BatchItem[];
    try {
      items = recovered ?? importBatch(draft.input, draft.provider);
      for (const item of recovered ? [] : items) {
        if (draft.baseUrl.trim()) item.draft.baseUrl = draft.baseUrl;
        item.draft.source = draft.source;
      }
    } catch (error) { h.message(error instanceof Error ? error.message : '批量资料无法识别', true); return; }
    const batchDialog = document.createElement('dialog');
    batchDialog.className = 'account-wizard';
    batchDialog.innerHTML = `<h2>${recovered ? '恢复未保存认证' : '批量导入 · ' + draft.provider}</h2><p>最多${batchLimit}项。逐项真实验证后确认保存；失败项保留，同名/重复项不会覆盖。认证草稿受系统凭据库保护，关闭后可从“恢复未保存认证”继续，不会丢弃已轮换的刷新令牌。</p><div id="batch-items"></div><p id="batch-status" role="status"></p><div class="toolbar"><button id="batch-verify">验证勾选项</button><button id="batch-save">确认保存验证成功项</button><button id="batch-close">关闭</button></div>`;
    document.body.append(batchDialog);
    let running = false;
    const rows = batchDialog.querySelector<HTMLElement>('#batch-items')!;
    const render = () => {
      rows.replaceChildren();
      items.forEach((item, index) => {
        const row = document.createElement('label'); row.className = 'batch-import-row';
        const check = document.createElement('input'); check.type = 'checkbox'; check.checked = item.selected;
        check.disabled = running || item.status === 'saved' || item.duplicateReason === 'credentials';
        check.onchange = () => { item.selected = check.checked; render(); };
        const text = document.createElement('span'); text.textContent = `第${index + 1}项 · ${item.draft.name || item.draft.account?.account_name || '身份待识别'} · ${item.message}`;
        text.classList.toggle('error', item.status === 'failed' || item.status === 'duplicate');
        const name = document.createElement('input'); name.placeholder = '账号名称（可编辑）'; name.value = item.draft.name;
        name.disabled = running || item.status === 'saved';
        name.onchange = () => { renameBatchItem(item, name.value); render(); };
        row.append(check, text, name); rows.append(row);
        if (item.draft.resumeKey) {
          const discard = document.createElement('button'); discard.textContent = '删除此未保存认证'; discard.disabled = running || item.status === 'saved';
          discard.onclick = async () => { if (!confirm('删除此认证草稿及其中令牌？删除后需要重新授权，不影响已保存账号。')) return;
            try { await h.discardImport(item.draft.resumeKey!); items = items.filter(i => i !== item); render(); } catch { h.message('删除草稿失败，请稍后重试', true); } };
          row.append(discard);
        }
      });
      for (const id of ['batch-verify','batch-close']) batchDialog.querySelector<HTMLButtonElement>('#' + id)!.disabled = running;
      batchDialog.querySelector<HTMLButtonElement>('#batch-save')!.disabled = running || !items.some(i => i.selected && i.status === 'verified' && i.draft.tested);
      batchDialog.querySelector('#batch-status')!.textContent = `${items.filter(i => i.status === 'saved').length}已保存 / ${items.filter(i => i.status === 'verified').length}已验证 / ${items.filter(i => i.status === 'failed' || i.status === 'duplicate').length}失败或重复，共${items.length}项`;
    };
    const execute = async (commit: boolean) => {
      if (running) return;
      running = true; render();
      try {
        await processBatch(items, commit, h.wizardQuery, d => {
          const name = d.name || d.account?.account_name;
          return !!name && h.accounts().some(a => a.provider === d.provider && a.account_name === name && a.id !== d.account?.id);
        }, render);
      } finally { running = false; render(); h.update(); }
    };
    batchDialog.querySelector<HTMLButtonElement>('#batch-verify')!.onclick = () => void execute(false);
    batchDialog.querySelector<HTMLButtonElement>('#batch-save')!.onclick = () => void execute(true);
    batchDialog.querySelector<HTMLButtonElement>('#batch-close')!.onclick = () => {
      for (const item of items) if (item.status !== 'saved') void releaseDraft(item.draft);
      batchDialog.close(); batchDialog.remove();
    };
    batchDialog.addEventListener('cancel', event => { event.preventDefault(); if (!running) batchDialog.querySelector<HTMLButtonElement>('#batch-close')!.click(); });
    batchDialog.showModal(); render();
  }
  const restoreImports = el("#restore-imports");
  restoreImports.onclick = async () => {
    try {
      const saved = await h.pendingImports();
      if (!saved.length) { h.message('没有待恢复的认证草稿'); return; }
      openBatch(saved.map(value => { const d = createWizardDraft(value.account.provider); d.account = value.account; d.name = value.account.account_name; d.remark = value.account.remark; d.method = 'paste'; d.resumeKey = value.key; d.resumeHosts = value.hosts; d.baseUrl = value.base_url || '';
        return { draft: d, selected: true, status: 'ready', message: '已从系统凭据库恢复，等待验证' }; }));
    } catch { h.message('系统凭据库暂不可读，稍后重试', true); }
  };
  function openWizard() {
    if (!dialog.open && !pending) {
      if (draft.session) draft.step = 2; // A failed cancellation remains reachable for retry.
      else draft = createWizardDraft("deepseek");
      dialog.showModal();
      renderWizard();
    }
  }
  function remember() {
    const input = dialog.querySelector<HTMLTextAreaElement>("#wizard-input"),
      name = dialog.querySelector<HTMLInputElement>("#wizard-name"),
      base = dialog.querySelector<HTMLInputElement>("#wizard-base"),
      remark = dialog.querySelector<HTMLInputElement>("#wizard-remark");
    if (input) draft.input = input.value;
    if (name) draft.name = name.value;
    if (base) draft.baseUrl = base.value;
    if (remark) draft.remark = remark.value;
    const callback = dialog.querySelector<HTMLInputElement>('#wizard-callback');
    if (callback && !draft.oauthComplete && !draft.oauthCallbackReceived) draft.callback = callback.value;
  }
  function showWizardError(error: unknown) {
    const status = dialog.querySelector<HTMLElement>("#wizard-status")!;
    const code = String(error);
    status.textContent = code.includes('BROWSER_OPEN')
      ? '无法打开系统浏览器，本次授权已停止；请重新尝试授权'
      : code.includes('OAUTH_CALLBACK_PORT_BUSY')
        ? '授权回调端口已被占用。请关闭其他正在授权的程序后重试。'
        : /CALLBACK_(URL_REQUIRED|REDIRECT|FIELDS)|OAUTH_(STATE|CODE)|CLAUDE_CODE_AND_STATE_REQUIRED/.test(code)
          ? '回调地址或授权码与本次授权不匹配。请粘贴此次浏览器授权完成后的内容。'
          : code.includes('OAUTH_CLIENT_UNCONFIGURED')
            ? '此平台的 OAuth 客户端尚未配置。请配置客户端后重新启动 ManaPool，或导入已有的认证资料。'
            : authOwnershipError(error) ?? (error instanceof Error ? error.message : code);
    status.classList.add("error");
  }
  async function operation(fn: () => Promise<void>, allowCloseDuringStart = false) {
    if (pending) return;
    remember();
    pending = true;
    cancellableStart = allowCloseDuringStart;
    renderWizard();
    try {
      await fn();
    } catch (error) {
      if (!dialog.open) {
        h.message('授权启动或取消未完成，请重新打开向导检查；后台会话可能等待至超时', true);
        return;
      }
      renderWizard();
      showWizardError(error);
    } finally {
      pending = false;
      cancellableStart = false;
      if (dialog.open) renderWizard(false);
    }
  }
  function renderWizard(clearStatus = true) {
    if (draft.step === 3) draft.step = 2;
    const focused = document.activeElement;
    const restore = focused instanceof HTMLElement && dialog.contains(focused) && focused.id ? focused.id : dialog.dataset.focus;
    if (pending && restore) dialog.dataset.focus = restore;
    const stepChanged = dialog.dataset.step !== String(draft.step);
    dialog.dataset.step = String(draft.step);
    const expandedFallback = dialog.querySelector<HTMLDetailsElement>('#wizard-callback-fallback')?.open ?? false;
    const previousError = !clearStatus && dialog.querySelector('#wizard-status')?.classList.contains('error');
    const previousStatus = !clearStatus
      ? dialog.querySelector("#wizard-status")?.textContent
      : "";
    dialog.innerHTML =
      '<div class="studio-between wizard-heading"><div><button id="wizard-back">上一步</button><h2>添加账号</h2></div><button id="wizard-close">取消</button></div><ol class="wizard-steps">' +
      ["选择平台", "认证资料", "确认保存"]
        .map(
          (name, i) =>
            `<li aria-current="${(draft.step === 4 ? 3 : draft.step) === i + 1 ? "step" : "false"}">${i + 1}. ${name}</li>`,
        )
        .join("") +
      '</ol><div id="wizard-body"></div><p id="wizard-status" role="status"></p><div class="wizard-actions"><button id="wizard-next" class="primary"></button></div>';
    const body = dialog.querySelector<HTMLElement>("#wizard-body")!;
    const status = dialog.querySelector<HTMLElement>("#wizard-status")!;
    status.textContent = previousStatus || "";
    status.classList.toggle('error', !!previousError);
    const refreshInputState = () => {
      remember();
      if (draft.step !== 2) return;
      draft.tested = false;
      const next = dialog.querySelector<HTMLButtonElement>('#wizard-next');
      if (next) next.disabled = pending || !canAdvanceWizard(draft);
      status.classList.remove('error');
      status.textContent = wizardInputError(draft) ?? (draft.method === 'oauth' ? '浏览器授权完成，可以验证真实额度' : '认证资料已通过格式检查，可以验证真实额度');
      const submit = dialog.querySelector<HTMLButtonElement>('#wizard-callback-submit');
      if (submit) submit.disabled = pending || !draft.callback?.trim();
      const summary = body.querySelector<HTMLElement>('#wizard-service-effective');
      if (summary) {
        try {
          const credentials = draft.method === 'paste' ? inspectCredentials(draft.input, draft.provider, draft.bareKind).credentials ?? {} : {};
          const service = resolveAccountService(draft.provider, draft.baseUrl, credentials);
          if (service.baseUrl) summary.textContent = `实际服务地址：${service.baseUrl}${draft.baseUrl.trim() ? '（手动指定）' : typeof credentials.base_url === 'string' && credentials.base_url ? '（来自导入资料）' : '（官方默认）'}`;
        } catch { summary.textContent = '请提供有效服务地址；尚未发送请求'; }
      }
    };
    const input = (label: string, id: string, value: string, type = "text") => {
      const wrapper = document.createElement("label");
      wrapper.textContent = label;
      const control = document.createElement("input");
      control.id = id;
      control.type = type;
      control.value = value;
      control.autocomplete = "off";
      control.disabled = pending;
      control.oninput = refreshInputState;
      wrapper.append(control);
      body.append(wrapper);
      return control;
    };
    if (draft.step === 1) {
      const label = document.createElement("label");
      label.textContent = "平台 / 数据源";
      const select = document.createElement("select");
      select.id = "wizard-provider";
      for (const provider of providers) select.add(new Option(platformNames[provider], provider));
      select.value = draft.provider;
      select.disabled = pending;
      label.append(select);
      body.append(label);
      select.onchange = () => {
        const provider = select.value as Provider;
        void operation(async () => {
          await authorization.cancel(draft);
          await h.cancelDraft(draft);
          draft = createWizardDraft(provider);
        });
      };
      const explanation = document.createElement("p");
      const methods = { key: '填写 API Key 或导入认证资料', import: '导入已有认证资料', oauth: '浏览器授权或导入认证资料', provider: '平台登录或导入认证资料' };
      explanation.className = 'wizard-hint';
      const capability = accessOnlyProvider(draft.provider) ? '可在访问令牌有效期内由设备查询，或只同步额度快照。'
        : '保存后可在账号详情选择设备独立查询或仅同步额度快照。';
      explanation.textContent = `${methods[loginKind(draft.provider)]}。${supportsDevice(draft.provider) ? capability : '此平台仅支持桌面查询。'}`;
      body.append(explanation);
    } else if (draft.step === 2) {
      const methods =
        loginKind(draft.provider) === "key"
          ? ["key", "paste"]
          : loginKind(draft.provider) === 'import' ? ["paste"] : ["oauth", "paste"];
      const methodRow = document.createElement("div");
      methodRow.className = "toolbar wizard-auth-methods";
      methodRow.setAttribute('role', 'tablist');
      methodRow.setAttribute('aria-label', '认证方式');
      body.append(methodRow);
      for (const method of methods) {
        const button = document.createElement("button");
        button.textContent = (
          {
            key: "API key",
            paste: "导入认证资料",
            oauth: "浏览器授权",
          } as Record<string, string>
        )[method];
        button.setAttribute('role', 'tab');
        button.id = 'wizard-method-' + method;
        button.tabIndex = draft.method === method ? 0 : -1;
        button.setAttribute('aria-selected', String(draft.method === method));
        button.disabled = pending;
        button.onkeydown = event => {
          if (!['ArrowLeft','ArrowRight','Home','End'].includes(event.key)) return;
          event.preventDefault();
          const tabs = [...methodRow.querySelectorAll<HTMLButtonElement>('[role=tab]')];
          const index = tabs.indexOf(button);
          const target = tabs[event.key === 'Home' ? 0 : event.key === 'End' ? tabs.length - 1 : (index + (event.key === 'ArrowRight' ? 1 : -1) + tabs.length) % tabs.length];
          target?.focus(); target?.click();
        };
        button.onclick = () => {
          remember();
          if (draft.method === method) return;
          void operation(async () => {
            if (draft.method === 'oauth') await authorization.cancel(draft);
            switchWizardMethod(draft, method as WizardDraft['method']);
          });
        };
        methodRow.append(button);
      }
      const methodHint = document.createElement('p');
      methodHint.className = 'wizard-hint';
      methodHint.textContent = draft.method === 'oauth' ? '点击“开始授权并打开浏览器”发起登录。' : authHint(draft.provider);
      body.append(methodHint);
      input('账号名称（可选，自定义）', 'wizard-name', draft.name);
      const policy = servicePolicy(draft.provider);
      const service = document.createElement('section'); service.className = 'wizard-service';
      const managed = policy.kind === 'managed';
      service.classList.toggle('managed', managed);
      if (!managed) {
        const serviceTitle = document.createElement('strong'); serviceTitle.textContent = '服务配置'; service.append(serviceTitle);
      }
      const effective = document.createElement('p'); effective.id = 'wizard-service-effective';
      effective.textContent = managed ? `服务地址由 ${platformNames[draft.provider]} 管理，无需填写。` : policy.description;
      service.append(effective); body.append(service);
      if (policy.kind === 'optional') {
        const label = document.createElement('label'); label.textContent = '服务来源';
        const choice = document.createElement('select'); choice.id = 'wizard-service-mode'; choice.disabled = pending;
        choice.append(new Option('自动：导入资料地址 / 官方默认', 'auto'), new Option('手动指定服务地址', 'custom'));
        choice.value = draft.customService ? 'custom' : 'auto'; label.append(choice); service.append(label);
        choice.onchange = () => { remember(); draft.customService = choice.value === 'custom'; if (!draft.customService) draft.baseUrl = ''; draft.tested = false; renderWizard(); };
      }
      if (policy.kind === 'official-choice') {
        const label = document.createElement("label");
        label.textContent = "套餐地区";
        const region = document.createElement("select");
        region.id = "wizard-base";
        region.disabled = pending;
        region.append(new Option("按导入资料，默认中国区", ""));
        for (const service of glmPlanServices) region.add(new Option(service.name, service.url));
        region.value = draft.baseUrl;
        region.onchange = () => {
          remember();
          draft.tested = false;
          refreshInputState();
        };
        label.append(region);
        service.append(label);
      }
      if (policy.kind === 'required' || (policy.kind === 'optional' && draft.customService)) {
        const base = input(policy.kind === 'required' ? '服务地址（必填，可从导入资料读取）' : '自定义服务地址', 'wizard-base', draft.baseUrl);
        base.placeholder = policy.defaultUrl ?? 'https://你的服务站点';
        base.type = 'url';
        const hint = document.createElement('small');
        hint.textContent = '仅支持默认 HTTPS 端口 443，请勿在地址中填写密钥。';
        base.parentElement!.append(hint);
        service.append(base.parentElement!);
      }
      if (draft.method === "oauth") {
        const text = document.createElement("p");
        text.textContent =
          authHint(draft.provider) + ' 授权失败保留向导草稿。关闭浏览器不会取消授权，请点击“取消本次授权”或关闭向导。';
        body.append(text);
        if (draft.loginUrl && /^https:\/\//.test(draft.loginUrl)) {
          const link = document.createElement('a');
          link.href = draft.loginUrl; link.target = '_blank'; link.rel = 'noopener noreferrer';
          link.textContent = '重新打开授权页面' + (draft.userCode ? ' · 设备码：' + draft.userCode : '');
          body.append(link);
        }
        if (!draft.session) {
          const start = document.createElement('button');
          start.id = 'wizard-oauth-start';
          start.className = 'primary';
          start.disabled = pending;
          start.textContent = '开始授权并打开浏览器';
          start.onclick = () => void operation(() => authorization.start(draft), true);
          body.append(start);
        } else {
          if (!draft.oauthComplete && !draft.oauthCallbackReceived && draft.oauthMode !== 'device') {
            const manual = draft.oauthMode === 'manual';
            const callback = input(
              manual ? '粘贴完整回调地址或 code#state' : '粘贴本次授权完成后的完整回调网址',
              'wizard-callback',
              draft.callback ?? '',
            );
            const submit = document.createElement('button');
            submit.id = 'wizard-callback-submit';
            submit.textContent = '提交授权回调';
            submit.disabled = pending || !callback.value.trim();
            submit.onclick = () => void operation(async () => { await authorization.check(draft, callback.value.trim()); });
            if (manual) body.append(submit);
            else {
              const fallback = document.createElement('details');
              const summary = document.createElement('summary');
              fallback.id = 'wizard-callback-fallback';
              fallback.open = expandedFallback;
              summary.textContent = '自动接收失败？手动提交回调';
              fallback.append(summary, callback.parentElement!, submit);
              body.append(fallback);
            }
          }
          const cancel = document.createElement('button');
          cancel.id = 'wizard-oauth-cancel'; cancel.textContent = '取消本次授权'; cancel.disabled = pending;
          cancel.onclick = () => void operation(() => authorization.cancel(draft));
          body.append(cancel);
        }
      } else {
        if (draft.method === "key")
          input(
            "API key / 受支持的账户凭据",
            "wizard-input",
            draft.input,
            "password",
          );
        else {
          const label = document.createElement("label");
          label.textContent = "JSON、JSONL、字段文本或单个 token";
          const textarea = document.createElement("textarea");
          textarea.id = "wizard-input";
          textarea.value = draft.input;
          textarea.disabled = pending;
          label.append(textarea);
          body.append(label);
          const kind = document.createElement("select");
          kind.append(
            new Option("裸 token 作为 access_token", "access_token"),
            new Option("裸 token 作为 refresh_token", "refresh_token"),
          );
          kind.value = draft.bareKind;
          kind.disabled = pending;
          kind.setAttribute('aria-label', '单个令牌类型');
          kind.onchange = () => {
            draft.bareKind = kind.value as WizardDraft["bareKind"];
            draft.tested = false;
            refreshInputState();
          };
          if (loginKind(draft.provider) !== "key") body.append(kind);
          const file = document.createElement("input");
          file.type = "file";
          file.setAttribute('aria-label', '从文件导入认证资料');
          file.accept = ".json,.jsonl,.txt";
          file.disabled = pending;
          let fileGeneration = 0;
          file.onchange = async () => {
            const generation = ++fileGeneration;
            if (file.files?.[0]) {
              const selectedFile = file.files[0];
              try {
                if (selectedFile.size > 2 * 1024 * 1024) throw Error('认证文件超过2MiB，请拆分后导入');
                const value = await selectedFile.text();
                if (!textarea.isConnected || pending || generation !== fileGeneration) return;
                textarea.value = value;
                textarea.dispatchEvent(new Event('input'));
              } catch { if (file.isConnected && generation === fileGeneration) { status.textContent = '无法读取认证文件，或文件超过2MiB；请检查后重试'; status.classList.add('error'); } }
            }
          };
          body.append(file);
          const batchButton = document.createElement('button');
          batchButton.id = 'wizard-batch'; batchButton.textContent = '批量选择、验证与保存';
          batchButton.disabled = pending;
          batchButton.onclick = () => openBatch(); body.append(batchButton);
          textarea.oninput = () => {
            fileGeneration++;
            draft.input = textarea.value;
            draft.tested = false;
            const inspection = inspectCredentials(
              textarea.value,
              draft.provider,
              draft.bareKind,
            );
            status.textContent = inspection.message;
            refreshInputState();
            body.querySelector("#wizard-candidates")?.remove();
            if (inspection.candidates) {
              const candidates = document.createElement("select");
              candidates.id = "wizard-candidates";
              candidates.append(
                new Option("检测到多个账号，请选择一项", ""),
                ...inspection.candidates.map(
                  (value, index) =>
                    new Option(
                      `第 ${index + 1} 项 · ${value.account_id || value.project_id || "身份待真实查询"}`,
                      String(index),
                    ),
                ),
              );
              candidates.onchange = () => {
                if (candidates.value !== "") {
                  textarea.value = JSON.stringify(
                    inspection.candidates![Number(candidates.value)],
                    null,
                    2,
                  );
                  draft.input = textarea.value;
                  textarea.dispatchEvent(new Event("input"));
                }
              };
              body.append(candidates);
            }
          };
        }
        if (["newapi", "sub2api"].includes(String(draft.provider))) {
          const sourceSelect = document.createElement("select");
          sourceSelect.append(
            new Option("通用中转余额", ""),
            new Option("Codex 中转数据源", "codex"),
            new Option("Claude 中转数据源", "claude"),
          );
          sourceSelect.value = draft.source;
          sourceSelect.disabled = pending;
          sourceSelect.setAttribute('aria-label', '中转数据源类型');
          sourceSelect.onchange = () => {
            draft.source = sourceSelect.value;
            draft.tested = false;
          };
          body.append(sourceSelect);
        }
      }
    } else {
      const summary = document.createElement("p");
      summary.textContent = `${draft.provider} · ${draft.account?.account_name || draft.name || "已验证账号"} · 实际额度已验证`;
      body.append(summary);
      input("备注（可选）", "wizard-remark", draft.remark);
      const note = document.createElement("p");
      const selected = draft.account?.deploy_enabled ?? defaultDeployment(draft.provider);
      note.textContent = selected ? "本次只保存到桌面。此账号已纳入设备同步，后续批量下发前可在账号详情取消。"
        : "本次只保存到桌面，默认不下发。需要时可在账号详情选择同步方式并纳入设备同步。";
      body.append(note);
    }
    const next = dialog.querySelector<HTMLButtonElement>("#wizard-next")!;
    next.textContent = draft.step === 4 ? "确认保存" : draft.step === 2 ? "验证并继续" : "下一步";
    next.disabled = pending || !canAdvanceWizard(draft);
    next.onclick = () => {
      remember();
      if (pending || !canAdvanceWizard(draft)) { status.textContent = wizardInputError(draft) ?? '请先完成真实查询验证'; return; }
      if (draft.step === 1) {
        draft.step = 2;
        renderWizard();
      } else if (draft.step === 2) {
        void operation(async () => {
          draft.tested = false;
          const result = await h.wizardQuery(draft, false);
          if (!result.report?.ok || !result.report?.data?.metrics?.length)
            throw Error("真实查询未返回有效额度指标，请检查认证与数据源");
          draft.account = result.account;
          draft.tested = true;
          draft.step = 4;
        });
      } else {
        void operation(async () => {
          const result = await h.wizardQuery(draft, true);
          if (!result.report?.ok || !result.report?.data?.metrics?.length)
            throw Error("保存前查询失败，请返回认证资料重试");
          dialog.close();
          draft = createWizardDraft(draft.provider);
          h.select(result.account.id);
          h.openAccountOverview();
          h.message("账号已验证并保存到桌面");
          h.update();
        });
      }
    };
    const back = dialog.querySelector<HTMLButtonElement>("#wizard-back")!;
    back.disabled = pending || draft.step === 1;
    back.onclick = () => {
      remember();
      draft.step = draft.step === 4 ? 2 : 1;
      draft.tested = false;
      renderWizard();
    };
    dialog.querySelector<HTMLButtonElement>("#wizard-close")!.onclick = () => {
      closeWizard();
    };
    dialog.querySelector<HTMLButtonElement>('#wizard-close')!.disabled = pending && !cancellableStart;
    if (draft.step === 2 && (!previousStatus || (draft.method === 'oauth' && !previousError))) refreshInputState();
    if (!pending && dialog.open) {
      const prior = restore && !stepChanged ? dialog.querySelector<HTMLElement>('#' + CSS.escape(restore) + ':enabled') : null;
      delete dialog.dataset.focus;
      (prior ?? body.querySelector<HTMLElement>('input:enabled, select:enabled, [aria-selected="true"]'))?.focus();
    }
    scheduleAuthorizationPoll();
  }
  dialog.addEventListener('close', () => clearTimeout(authorizationTimer));
  dialog.addEventListener("cancel", (event) => {
    event.preventDefault();
    closeWizard();
  });
  return { open: openWizard };
}
