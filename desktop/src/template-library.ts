import type { Account } from "./accounts";
import { providers, type Provider } from "./model";
import { brandName } from "./overview";
import { textElement } from "./dom";

export type TemplateInfo = { id: string; name: string; width: number; height: number; provider: Provider };

export function mountTemplateLibrary(root: HTMLElement, h: {
  accounts: () => Account[];
  templates: () => TemplateInfo[];
  applyTemplate: (id: string, account: string, force: boolean) => void;
  templatePreview?: (id: string, canvas: HTMLCanvasElement) => Promise<void>;
  visible: () => boolean;
  openLayout: (id: string) => void;
}) {
  const el = (selector: string) => root.querySelector<HTMLElement>(selector)!;
  let templateSignature = "";
  let templateProvider: Provider | "" = "";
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
    let selected = matching[0];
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
    const signature = JSON.stringify([templateProvider, library]);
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
    for (const p of ["", ...providers] as const) {
      const button = document.createElement("button");
      button.textContent = p ? brandName(p) : "全部";
      button.setAttribute("aria-pressed", String(templateProvider === p));
      button.dataset.templateProvider = p;
      button.onclick = () => {
        templateProvider = p;
        updateTemplates();
        filters.querySelector<HTMLButtonElement>('[aria-pressed="true"]')?.focus();
      };
      filters.append(button);
    }
    for (const info of library.filter((t) => !templateProvider || t.provider === templateProvider)) {
      const card = document.createElement("article");
      card.className = "template-card";
      card.dataset.template = info.id;
      card.append(textElement("h2", info.name), textElement("small", `${info.width > info.height ? "上下布局" : "左右布局"} · ${info.width} × ${info.height}`));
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
