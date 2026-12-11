import type { Account } from "./accounts";
import { isWideLayout, materializeTemplate, providers, type Layout, type MetricSummary, type Provider } from "./model";
import { brandName, periodSeconds } from "./overview";
import { textElement } from "./dom";
import { aliases } from "../../shared/render/device-card-defaults.json" with { type: "json" };

export type TemplateInfo = { id: string; name: string; width: number; height: number; provider: Provider; layout: Layout };

type Alias = { preferred: string[]; period?: number; prefix?: string; suffix?: string };

function bindsMetric(info: TemplateInfo, metrics: MetricSummary[]) {
  const layout = materializeTemplate(info, metrics, info.provider);
  return layout.widgets.some(widget => {
    const tag = widget.metric_tag;
    if (!tag || !widget.binding || widget.visible === false) return false;
    if (widget.visible_when_positive && !metrics.some(m => m.tag === widget.visible_when_positive && Number(m.value) > 0)) return false;
    const alias: Alias | undefined = Object.hasOwn(aliases, tag) ? aliases[tag as keyof typeof aliases] : undefined;
    return metrics.some(metric => {
      if (metric.value == null || metric.status === "unavailable" || metric.status === "error") return false;
      if (tag === metric.tag) return true;
      if (!alias || (alias.period && periodSeconds(metric) !== alias.period)) return false;
      return alias.preferred.includes(metric.tag) || (!!alias.prefix && metric.tag.startsWith(alias.prefix) && metric.tag.endsWith(alias.suffix ?? ""));
    });
  });
}

export function mountTemplateLibrary(root: HTMLElement, h: {
  accounts: () => Account[];
  current: () => Account;
  metrics: () => MetricSummary[];
  templates: () => TemplateInfo[];
  applyTemplate: (id: string, account: string, force: boolean) => void;
  templatePreview?: (id: string, canvas: HTMLCanvasElement) => Promise<void>;
  visible: () => boolean;
  openLayout: (id: string) => void;
}) {
  const el = (selector: string) => root.querySelector<HTMLElement>(selector)!;
  let templateSignature = "";
  let templateProvider: Provider | "" | "current" = "current";
  const search = root.querySelector<HTMLInputElement>("#template-search")!;
  const direction = root.querySelector<HTMLSelectElement>("#template-direction")!;
  const bindable = root.querySelector<HTMLInputElement>("#template-bindable")!;
  search.oninput = () => {
    if (search.value.trim()) { templateProvider = ""; bindable.checked = false; }
    updateTemplates();
  };
  direction.onchange = updateTemplates;
  bindable.onchange = () => { if (bindable.checked) templateProvider = "current"; updateTemplates(); };
  let templateObserver: IntersectionObserver | undefined;
  function chooseTemplateAccount(info: TemplateInfo) {
    const chooser = document.createElement("dialog");
    chooser.className = "template-account-dialog";
    const title = textElement("h2", "应用到账号");
    chooser.setAttribute("aria-label", title.textContent!);
    const accounts = h.accounts();
    const matching = accounts.filter((a) => a.provider === info.provider);
    const target = document.createElement("fieldset");
    target.append(textElement("legend", "选择账号"));
    if (!accounts.length) target.append(textElement("p", "添加账号后即可应用模板。"));
    const warning = textElement("p", "供应商不同。无法匹配的额度字段将显示为「--」。");
    warning.className = "template-compatibility";
    warning.hidden = true;
    const result = textElement("p", "");
    result.setAttribute("role", "status");
    result.hidden = true;
    const apply = document.createElement("button");
    apply.className = "primary";
    let selected = matching.find(a => a.id === h.current().id) ?? matching[0];
    const updateChoice = () => {
      const force = !!selected && selected.provider !== info.provider;
      warning.hidden = !force;
      apply.disabled = !selected;
      apply.textContent = force ? "仍然应用" : "应用到账号";
      result.hidden = true;
    };
    for (const entry of [...matching, ...accounts.filter((a) => a.provider !== info.provider)]) {
      const label = document.createElement("label");
      const radio = document.createElement("input");
      radio.type = "radio";
      radio.name = "template-account";
      radio.checked = entry.id === selected?.id;
      radio.onchange = () => { selected = entry; updateChoice(); };
      label.append(radio, textElement("span", `${brandName(entry.provider)} · ${entry.remark || entry.account_name || "未命名账号"}`),
        textElement("small", entry.provider === info.provider ? "兼容" : "供应商不同"));
      target.append(label);
    }
    apply.onclick = () => {
      if (!selected) return;
      try {
        h.applyTemplate(info.id, selected.id, selected.provider !== info.provider);
        chooser.close();
        h.openLayout(selected.id);
      } catch (error) {
        result.textContent = error instanceof Error ? error.message : "应用模板失败";
        result.hidden = false;
      }
    };
    updateChoice();
    const cancel = document.createElement("button");
    cancel.textContent = "取消";
    cancel.onclick = () => chooser.close();
    const actions = document.createElement("div");
    actions.className = "toolbar";
    actions.append(cancel, apply);
    chooser.append(title, textElement("p", info.name), target, warning, result, actions);
    chooser.addEventListener("close", () => chooser.remove(), { once: true });
    document.body.append(chooser);
    chooser.showModal();
  }
  function updateTemplates() {
    if (!h.visible()) return;
    const library = h.templates();
    const current = h.accounts().find(a => a.id === h.current().id);
    const metrics = current ? h.metrics() : [];
    const query = search.value.trim().toLocaleLowerCase();
    if (!current && templateProvider === "current") templateProvider = "";
    bindable.disabled = !metrics.length;
    if (bindable.disabled) bindable.checked = false;
    const signature = JSON.stringify([templateProvider, query, direction.value, bindable.checked, current?.id, metrics, library]);
    if (signature === templateSignature) return;
    templateSignature = signature;
    const filters = el("#template-providers"), listing = el("#studio-templates");
    filters.replaceChildren();
    listing.replaceChildren();
    templateObserver?.disconnect();
    const renderPreview = (frame: HTMLElement) => {
      const canvas = frame.querySelector("canvas")!;
      const status = frame.querySelector("small")!;
      if (!h.templatePreview) return;
      void h.templatePreview(frame.dataset.template!, canvas).then(() => {
        canvas.hidden = false;
        status.hidden = true;
      }).catch(() => { status.textContent = "原生预览暂时不可用"; });
    };
    templateObserver = typeof IntersectionObserver === "undefined" ? undefined : new IntersectionObserver((entries, observer) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        observer.unobserve(entry.target);
        renderPreview(entry.target as HTMLElement);
      }
    }, { rootMargin: "160px" });
    for (const p of ["current", "", ...providers] as const) {
      if (p === "current" && !current) continue;
      const button = document.createElement("button");
      button.textContent = p === "current" ? "适用当前账号" : p ? brandName(p) : "全部";
      button.setAttribute("aria-pressed", String(templateProvider === p));
      button.dataset.templateProvider = p;
      button.onclick = () => {
        templateProvider = p;
        if (p !== "current") bindable.checked = false;
        search.value = "";
        updateTemplates();
        filters.querySelector<HTMLButtonElement>('[aria-pressed="true"]')?.focus();
      };
      filters.append(button);
    }
    const provider = templateProvider === "current" ? current?.provider : templateProvider;
    const matching = library.filter(t => (!provider || t.provider === provider)
      && (!query || [t.name, t.provider, brandName(t.provider)].join(" ").toLocaleLowerCase().includes(query))
      && (!direction.value || isWideLayout(t.layout) === (direction.value === "stack"))
      && (!bindable.checked || bindsMetric(t, metrics)));
    const context = templateProvider === "current" && current ? `${brandName(current.provider)} · ${current.remark || current.account_name} · ` : "";
    el("#template-result").textContent = `${context}${matching.length} 个模板${!matching.length ? "，请更改筛选条件" : ""}${current && !metrics.length ? " · 查询额度后可按指标筛选" : ""}`;
    for (const info of matching) {
      const card = document.createElement("article");
      card.className = "template-card";
      card.dataset.template = info.id;
      card.append(textElement("h2", info.name), textElement("small", `${isWideLayout(info.layout) ? "上下布局" : "左右布局"} · ${info.width} × ${info.height} · 示例数据`));
      if (info.provider === "openai-usage" && info.layout.widgets.some(w => w.metric_tag === "balance.available")) {
        card.append(textElement("p", "组织查询不提供账户余额，该字段将显示未获取。建议改用本月费用与用量模板。"));
      }
      const frame = document.createElement("div");
      frame.className = "template-preview";
      frame.dataset.template = info.id;
      const canvas = document.createElement("canvas");
      canvas.width = info.width;
      canvas.height = info.height;
      canvas.hidden = true;
      canvas.setAttribute("aria-label", `${info.name} · 示例数据预览`);
      frame.append(canvas, textElement("small", h.templatePreview ? "正在生成预览…" : "请在桌面应用查看预览"));
      const button = document.createElement("button");
      button.textContent = "应用到账号";
      button.onclick = () => chooseTemplateAccount(info);
      card.append(frame, button);
      listing.append(card);
      if (templateObserver) templateObserver.observe(frame);
      else renderPreview(frame);
    }
  }
  return updateTemplates;
}
