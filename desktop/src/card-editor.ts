import { EditorHistory } from "./editor-history";
import { bindEditorKeys, dragWidget, moveWidget, positionWidget } from "./editor-interactions";
import { resolveEditorMetric, widgetHint } from "./editor-visibility";
import type { Account, Metric } from "./accounts";
import { deviceCardIdentity } from "./account-privacy";
import {
  deviceCardGeometry,
  deviceDefaultLayout,
} from "./device-card-defaults";
import type { DeviceLayouts, LayoutMode } from "./device-layouts";
import { EditorPreview, framePixels, type PixelFrame } from "./editor-preview";
import {
  copy,
  isWideLayout,
  sizes,
  validateLayout,
  type Layout,
  type Widget,
} from "./model";

type CardEditorOptions = {
  initialLayout: Layout;
  native: boolean;
  account: () => Account;
  metrics: () => Metric[];
  displayContext: () => Record<string, unknown>;
  draftLayouts: () => DeviceLayouts;
  renderCard: (
    layout: Layout,
    data: Record<string, unknown>,
  ) => Promise<PixelFrame>;
  persist: (companion?: Layout) => void;
  customized: () => void;
  message: (text: string, error?: boolean) => void;
};

const bindingLabels: Record<string, string> = {
  "": "静态文字",
  display_name: "账号显示名",
  account_name: "账号身份",
  remark: "用户备注",
  provider_name: "供应商",
  plan_name: "订阅套餐",
  value_unit: "数值与单位",
  value: "额度数值",
  unit: "额度单位",
  metric_label: "指标名称",
  reset_at: "重置时间",
  reset_in: "重置倒计时",
  date_time: "日期与时间",
  status: "查询状态",
  updated: "最近更新",
  remaining_percent: "剩余比例",
};
const windowBindingLabels: Record<string, string> = {
  "aqm:codex:5h": "Codex · 5 小时额度",
  "aqm:codex:week": "Codex · 每周额度",
  "aqm:antigravity:gemini-5h": "Gemini · 5 小时额度",
  "aqm:antigravity:gemini-week": "Gemini · 每周额度",
  "aqm:antigravity:claude-5h": "Claude · 5 小时额度",
  "aqm:antigravity:claude-week": "Claude · 每周额度",
};
function widgetTitle(w: Widget) {
  if (w.type === "line") return w.height > w.width ? "竖分隔线" : "横分隔线";
  const kind = (
    { text: "文字", value: "数值", bar: "进度", badge: "徽标" } as Record<
      string,
      string
    >
  )[w.type];
  return kind + " · " + (w.text || bindingLabels[w.binding] || w.binding);
}

function layerTitle(w: Widget) {
  const tag = w.metric_tag ?? "";
  const family = /^quota\.(gemini|claude|3p)(?:-|_3a)(5h|weekly)$/.exec(tag);
  const window = family
    ? (family[1] === "gemini" ? "Gemini" : "Claude") + (family[2] === "5h" ? " 5时" : " 本周")
    : windowBindingLabels[tag]?.replace("Codex · ", "").replace(" · ", " ").replace(" 小时额度", "时").replace("每周额度", "本周");
  if (!window || w.type === "line") return widgetTitle(w);
  const kind = w.type === "bar" ? "进度" : w.binding === "reset_in" ? "倒计时" : w.binding ? "数值" : "标签";
  return window + " · " + kind;
}

function placeholderLabel(w: Widget, fallback: string) {
  if (w.height < 10 || w.width < 18 || w.type === "bar" || w.type === "line") return "";
  if (!w.binding && w.text) return w.text;
  const labels: Record<string, string> = {
    value: "数值", value_unit: "数值", reset_in: "倒计时", reset_at: "重置时间",
    date_time: "日期时间", remaining_percent: "比例", metric_label: "指标",
    plan_name: "套餐", unit: "单位", status: "状态",
  };
  return labels[w.binding] ?? fallback;
}

export function mountCardEditor(root: HTMLElement, options: CardEditorOptions) {
  const {
    account,
    metrics,
    displayContext,
    draftLayouts,
    renderCard,
    native,
    persist,
    customized,
    message,
  } = options;
  const $ = <T extends HTMLElement = HTMLElement>(selector: string) =>
    root.querySelector<T>(selector)!;
  let layout = options.initialLayout;
  let layoutMode: LayoutMode = "side";
  let selected = "";
  let editorZoom = 1;
  let editorVisible = false;
  const design = $("[data-account-view='design']");
  const history = new EditorHistory();
  const card = $("#card");
  const undo = $<HTMLButtonElement>("#editor-undo");
  const redo = $<HTMLButtonElement>("#editor-redo");
  const saveButton = $<HTMLButtonElement>("#editor-save");
  const saveStatus = $("#editor-save-status");
  const placeholders = $<HTMLInputElement>("#editor-show-placeholders");
  let cancelGesture: (() => void) | undefined;
  let gestureMoved = false;
  let changedSinceEntry = false;
  let pendingInput = false;
  let saveFailed = false;
  let lastWrite = "";
  const savedTimes = new Map<string, string>();
  const now = () => new Date().toLocaleTimeString("zh-CN", { hour12: false });
  const documentKey = (mode: LayoutMode) => account().id + "/" + mode;

  function updateControls() {
    const savedAt = savedTimes.get(documentKey(layoutMode));
    undo.disabled = !history.canUndo || !!cancelGesture;
    redo.disabled = !history.canRedo || !!cancelGesture;
    saveButton.disabled = !!cancelGesture;
    saveButton.textContent = saveFailed ? "重试保存" : "保存到本机";
    saveStatus.dataset.state = saveFailed ? "failed" : pendingInput || gestureMoved ? "editing" : "saved";
    saveStatus.textContent = saveFailed ? "本机保存失败 · 修改仍在内存中"
      : pendingInput ? "正在编辑 · 离开输入框后自动保存"
      : gestureMoved ? "正在调整 · 松开后自动保存"
      : lastWrite ? "两套布局已写入设备 " + lastWrite
      : savedAt ? "已保存到本机 " + savedAt + " · 需另行写入设备"
      : "自动保存到本机 · 需另行写入设备";
  }

  function save(explicit = false, companion?: Layout) {
    try {
      persist(companion);
      saveFailed = false;
      const stamp = now();
      savedTimes.set(documentKey(layoutMode), stamp);
      if (companion) savedTimes.set(documentKey(layoutMode === "side" ? "stack" : "side"), stamp);
      if (explicit) message("布局已保存到本机。写入设备后，设备端才会更新。");
    } catch {
      saveFailed = true;
      message("本机保存失败，修改仅保留在当前窗口。请重试保存或导出布局后再退出。", true);
    }
    updateControls();
    return !saveFailed;
  }

  window.addEventListener("beforeunload", (event) => {
    if (saveFailed || pendingInput || gestureMoved) {
      event.preventDefault();
      event.returnValue = true;
    }
  });

  function storeEdit(companion?: Layout) {
    lastWrite = "";
    if (editorVisible) changedSinceEntry = true;
    const saved = save(false, companion);
    customized();
    return saved;
  }

  function commit(merge = false) {
    validateLayout(layout);
    pendingInput = false;
    if (history.commit(layout, selected, merge)) storeEdit();
    else updateControls();
  }

  function edit() {
    commit();
    draw();
  }

  function step(direction: "undo" | "redo") {
    const snapshot = history.step(direction);
    if (!snapshot) return;
    layout = snapshot.layout;
    selected = snapshot.selected;
    storeEdit();
    draw(true);
    card.focus({ preventScroll: true });
  }

  function choose(id: string) {
    // Pointer capture prevents the browser's normal blur. Commit a pending
    // property before replacing its input with the new selection's fields.
    const field = document.activeElement;
    if (field instanceof HTMLInputElement && $("#properties").contains(field)) field.blur();
    selected = id;
    history.select(id);
    for (const el of card.querySelectorAll<HTMLElement>(".hit-overlay"))
      el.classList.toggle("selected", el.dataset.id === id);
    updateSelection();
    $(".properties").scrollTop = 0;
    card.focus({ preventScroll: true });
  }

  function revealSelection() {
    const viewport = $(".card-scroll");
    const selectedBox = card.querySelector(".selected")?.getBoundingClientRect();
    if (selectedBox) {
      const view = viewport.getBoundingClientRect();
      if (selectedBox.left < view.left) viewport.scrollLeft += selectedBox.left - view.left - 2;
      else if (selectedBox.right > view.right) viewport.scrollLeft += selectedBox.right - view.right + 2;
    }
  }

  function updateSelection() {
    revealSelection();
    const layers = $("#layers");
    for (const button of layers.querySelectorAll("button")) {
      const active = button.dataset.layer === selected;
      button.classList.toggle("active", active);
      button.setAttribute("aria-pressed", String(active));
      if (active) {
        const rect = button.getBoundingClientRect();
        const view = layers.getBoundingClientRect();
        if (rect.top < view.top) layers.scrollTop += rect.top - view.top;
        else if (rect.bottom > view.bottom) layers.scrollTop += rect.bottom - view.bottom;
      }
    }
    drawProperties();
  }

  undo.onclick = () => step("undo");
  redo.onclick = () => step("redo");
  saveButton.onclick = () => save(true);
  card.onpointerdown = (event) => {
    if (event.target === card && event.button === 0 && !cancelGesture) choose("");
  };
  bindEditorKeys(design, {
    active: () => editorVisible && !root.inert && !!account().id,
    dragging: () => !!cancelGesture,
    cancel: () => cancelGesture?.(),
    undo: () => step("undo"),
    redo: () => step("redo"),
    save: () => save(true),
    nudge: (dx, dy, merge) => {
      const w = layout.widgets.find(item => item.id === selected && item.visible !== false);
      if (!w) return false;
      if (moveWidget(layout, w, w.x + dx, w.y + dy)) {
        commit(merge);
        positionWidget(card.querySelector<HTMLElement>('[data-id="' + w.id + '"]')!, w, editorZoom);
        revealSelection();
        drawProperties();
        schedulePreview(false, true);
      }
      return true;
    },
  });
  $("#properties").addEventListener("input", () => {
    pendingInput = true;
    updateControls();
  });
  $("#properties").addEventListener("focusout", () => {
    pendingInput = false;
    updateControls();
  });
  $("#properties").addEventListener("keydown", (e) => {
    if (e.isComposing || !(e.target instanceof HTMLInputElement)) return;
    if (e.key === "Enter") {
      e.preventDefault();
      e.target.blur();
      card.focus({ preventScroll: true });
    } else if (e.key === "Escape") {
      e.preventDefault();
      pendingInput = false;
      drawProperties();
      updateControls();
      card.focus({ preventScroll: true });
    }
  });

  function previewData() {
    return { ...displayContext(), metrics: copy(metrics()), ...deviceCardIdentity(account()) };
  }

  function showHints(data: Record<string, unknown>) {
    for (const w of layout.widgets) {
      const el = card.querySelector<HTMLElement>('[data-id="' + w.id + '"]');
      const button = $("#layers").querySelector<HTMLButtonElement>('[data-layer="' + w.id + '"]');
      const hint = widgetHint(w, data);
      const title = widgetTitle(w);
      const detail = windowBindingLabels[w.metric_tag ?? ""] ?? w.metric_tag;
      const status = w.visible === false ? "已隐藏" : hint ? "空控件" : "";
      const tooltip = [title, detail, hint?.reason || status].filter(Boolean).join(" · ");
      if (button) {
        button.title = tooltip;
        button.dataset.status = status;
        button.setAttribute("aria-label", tooltip);
      }
      if (!el) continue;
      el.title = tooltip;
      if (hint && placeholders.checked) {
        el.dataset.hint = placeholderLabel(w, hint.label);
      } else delete el.dataset.hint;
    }
  }
  placeholders.onchange = () => showHints(previewData());


  function renderPreview(layout: Layout, data: Record<string, unknown>) {
    return renderCard(layout, {
      ...data,
      card_status_icon: true,
      card_status_icon_left: true,
    });
  }

  const editorPreview = new EditorPreview(
    native,
    renderPreview,
    () => {
      const canvas = root.querySelector<HTMLCanvasElement>("#editor-pixels");
      if (canvas)
        canvas.getContext("2d")?.clearRect(0, 0, canvas.width, canvas.height);
      $("#card").classList.remove("preview-ready");
      drawDeviceScreen();
    },
    (status) => {
      $("#editor-preview-status").textContent = status;
    },
    (pixels, width, height) => {
      const canvas = $<HTMLCanvasElement>("#editor-pixels");
      canvas
        .getContext("2d")!
        .putImageData(
          new ImageData(new Uint8ClampedArray(pixels), width, height),
          0,
          0,
        );
      $("#card").classList.add("preview-ready");
      drawDeviceScreen();
    },
  );
  let companionPreviewGeneration = 0;
  function drawDeviceScreen() {
    const canvas = root.querySelector<HTMLCanvasElement>("#device-screen");
    const ctx = canvas?.getContext("2d");
    if (!ctx) return;
    const geometry = deviceCardGeometry;
    const card = layoutMode === "side" ? geometry.side : geometry.stack;
    const { left, top, sideGap, stackGap } = geometry.home;
    const border = geometry.border;
    const width = card.width + border * 2,
      height = card.height + border * 2;
    ctx.fillStyle = "white";
    ctx.fillRect(0, 0, geometry.page.width, geometry.page.height);
    ctx.fillStyle = "black";
    ctx.font = "12px sans-serif";
    ctx.fillText("设备首页", left, 24);
    ctx.fillRect(left, 31, geometry.page.width - left * 2, 1);
    for (let slot = 0; slot < 2; slot++) {
      const x = left + (layoutMode === "side" ? slot * (width + sideGap) : 0);
      const y = top + (layoutMode === "stack" ? slot * (height + stackGap) : 0);
      ctx.strokeStyle = "black";
      ctx.strokeRect(x + 0.5, y + 0.5, width - 1, height - 1);
      if (slot === 0) {
        const rendered =
          root.querySelector<HTMLCanvasElement>("#editor-pixels");
        if (rendered && $("#card").classList.contains("preview-ready"))
          ctx.drawImage(rendered, x + border, y + border);
      } else {
        ctx.fillStyle = "#777";
        ctx.font = "12px sans-serif";
        ctx.fillText("另一张卡片位置", x + 12, y + 24);
      }
    }
    ctx.fillStyle = "black";
    ctx.font = "11px sans-serif";
    ctx.fillText(
      "首页                         设置",
      left,
      geometry.page.height - 16,
    );
  }
  function schedulePreview(includeOtherLayout = true, retainFrame = false) {
    if (!editorVisible) return;
    const metadata = account();
    const data = previewData();
    showHints(data);
    editorPreview.schedule(layout, data, retainFrame);
    if (!includeOtherLayout) return;
    const other: LayoutMode = layoutMode === "side" ? "stack" : "side";
    const companion = draftLayouts()[other];
    $("#other-layout-label").textContent =
      other === "side" ? "左右分屏 · 点击编辑" : "上下分屏 · 点击编辑";
    const canvas = $<HTMLCanvasElement>("#other-layout-preview");
    canvas.width = companion.width;
    canvas.height = companion.height;
    const expectedMode = layoutMode;
    const previewGeneration = ++companionPreviewGeneration;
    if (!native) return;
    void renderPreview(companion, data)
      .then((frame) => {
        if (
          account().id !== metadata.id ||
          layoutMode !== expectedMode ||
          previewGeneration !== companionPreviewGeneration
        )
          return;
        const pixels = framePixels(frame, companion.width, companion.height);
        canvas
          .getContext("2d")
          ?.putImageData(
            new ImageData(
              new Uint8ClampedArray(pixels),
              frame.width,
              frame.height,
            ),
            0,
            0,
          );
      })
      .catch(() => {});
  }

  document.addEventListener("aqm-route-changed", event => {
    const visible = event.detail.page === "account" && event.detail.tab === "design";
    if (visible === editorVisible) return;
    editorVisible = visible;
    if (visible) {
      changedSinceEntry = false;
      updateSelection();
      schedulePreview();
    } else {
      cancelGesture?.();
      companionPreviewGeneration++;
      editorPreview.invalidate();
      if (saveFailed || changedSinceEntry) {
        const failed = saveFailed;
        queueMicrotask(() => message(failed
          ? "卡片布局尚未保存，请返回卡片布局重试或导出。退出应用将丢失未保存的修改。"
          : "卡片布局已保存到本机。设备布局需另行写入。", failed));
      }
    }
  });

  function sizeCanvas() {
    design.dataset.wideZoom = String(layout.width * editorZoom > 500);
    design.dataset.tallZoom = String(layout.height * editorZoom > 400);
    card.style.width = layout.width * editorZoom + "px";
    card.style.height = layout.height * editorZoom + "px";
    card.style.setProperty("--editor-zoom", String(editorZoom));
  }

  function draw(retainFrame = false) {
    validateLayout(layout);
    pendingInput = false;
    sizeCanvas();
    let canvas = root.querySelector<HTMLCanvasElement>("#editor-pixels");
    if (!canvas || canvas.width !== layout.width || canvas.height !== layout.height) {
      canvas = document.createElement("canvas");
      canvas.id = "editor-pixels";
      canvas.width = layout.width;
      canvas.height = layout.height;
      canvas.setAttribute("aria-label", "共享 LVGL 卡片像素预览");
      card.classList.remove("preview-ready");
      retainFrame = false;
    }
    card.replaceChildren(canvas);
    $<HTMLSelectElement>("#size").value = isWideLayout(layout) ? "1" : "0";
    for (const w of layout.widgets) {
      if (w.visible === false) continue;
      const el = document.createElement("div");
      el.className = "widget hit-overlay" + (w.id === selected ? " selected" : "");
      el.dataset.id = w.id;
      el.setAttribute("aria-label", w.id + " · " + (w.text || w.binding || w.type));
      positionWidget(el, w, editorZoom);
      const handle = document.createElement("span");
      handle.className = "resize-handle";
      handle.setAttribute("aria-label", "拖动调整控件大小");
      el.append(handle);
      el.onpointerdown = (e) => {
        if (e.button !== 0 || cancelGesture || !e.isPrimary) return;
        e.preventDefault();
        choose(w.id);
        cancelGesture = dragWidget(e, el, layout, w, editorZoom, () => {
          gestureMoved = true;
          updateControls();
          schedulePreview(false, true);
        }, (changed) => {
          cancelGesture = undefined;
          const moved = gestureMoved;
          gestureMoved = false;
          if (changed) commit();
          else updateControls();
          if (moved) {
            drawProperties();
            schedulePreview(false, true);
          }
        });
        updateControls();
      };
      card.append(el);
    }
    const layers = $("#layers");
    const scroll = layers.scrollTop;
    layers.replaceChildren();
    for (const w of layout.widgets) {
      const b = document.createElement("button");
      b.textContent = layerTitle(w);
      b.dataset.layer = w.id;
      b.onclick = () => choose(w.id);
      layers.append(b);
    }
    layers.scrollTop = scroll;
    updateSelection();
    updateControls();
    refreshData(retainFrame, false);
  }

  function refreshData(retainFrame = false, refreshFields = true) {
    const currentMetrics = metrics();
    const primary = layout.widgets
      .filter(w => w.visible !== false && ["value", "value_unit"].includes(w.binding))
      .map(w => resolveEditorMetric(w.metric_tag, currentMetrics))
      .find(Boolean);
    $("#dimensions").textContent = layout.width + " × " + layout.height + " px · " + (primary?.label ?? "尚未获取");
    const shownTags = new Set(layout.widgets
      .filter(w => w.visible !== false && (w.metric_tag || ["value", "value_unit", "unit", "metric_label", "remaining_percent", "reset_at", "reset_in", "date_time"].includes(w.binding)))
      .map(w => resolveEditorMetric(w.metric_tag, currentMetrics)?.tag));
    const omitted = currentMetrics.filter((m) => !shownTags.has(m.tag)).length;
    $("#available-metrics").textContent = currentMetrics.length
      ? "已获取 " + currentMetrics.length + " 项指标" +
        (omitted ? " · 当前卡片未绑定 " + omitted + " 项，可在控件属性选择" : " · 当前卡片已绑定全部指标") +
        "：" + currentMetrics.map((m) => m.label).join("、")
      : "验证后显示实际可用的额度、窗口与重置次数";
    if (refreshFields && !pendingInput && !$("#properties").contains(document.activeElement)) drawProperties();
    schedulePreview(!retainFrame, retainFrame);
  }

  function drawProperties() {
    const panel = $("#properties");
    panel.replaceChildren();
    const w = layout.widgets.find((x) => x.id === selected);
    if (!w) {
      const help = document.createElement("p");
      help.textContent = "从画布或图层列表选择控件，编辑其属性。";
      panel.append(help);
      return;
    }
    const shape = w.type === "line" || w.type === "bar";
    for (const key of ["x", "y", "width", "height", "text"] as const) {
      if (shape && key === "text") continue;
      const l = document.createElement("label");
      l.textContent = {
        x: "横向位置",
        y: "纵向位置",
        width: "宽度",
        height: "高度",
        text: "文字内容",
      }[key];
      const i = document.createElement("input");
      i.value = String(w[key]);
      i.type = key === "text" ? "text" : "number";
      if (key !== "text") {
        i.min = key === "width" || key === "height" ? "1" : "0";
        i.step = "1";
      }
      i.onchange = () => {
        const before = copy(w);
        if (key === "text") w[key] = i.value;
        else w[key] = i.valueAsNumber;
        try {
          commit();
        } catch (e) {
          Object.assign(w, before);
          i.value = String(w[key]);
          pendingInput = false;
          updateControls();
          message(String(e), true);
          return;
        }
        // Number steppers fire change while the field still has focus.
        // Keep that input alive so repeated keys and Tab stay in the form.
        const el = card.querySelector<HTMLElement>('[data-id="' + w.id + '"]');
        if (el) positionWidget(el, w, editorZoom);
        $("[data-layer='" + w.id + "']").textContent = layerTitle(w);
        schedulePreview(false, true);
      };
      l.append(i);
      panel.append(l);
    }
    for (const [key, options] of [
      ["font", ["10", "12", "14", "18", "24", "40"]],
      [
        "binding",
        [
          "",
          "display_name",
          "account_name",
          "remark",
          "provider_name",
          "plan_name",
          "value_unit",
          "value",
          "unit",
          "metric_label",
          "reset_at",
          "reset_in",
          "date_time",
          "status",
          "updated",
          "remaining_percent",
        ],
      ],
    ] as const) {
      if (shape) continue;
      const l = document.createElement("label");
      l.textContent = key === "font" ? "字号" : "内容绑定";
      const s = document.createElement("select");
      s.setAttribute("aria-label", key === "font" ? "字号" : "内容绑定");
      for (const v of options) {
        if (
          key === "font" &&
          v === "10" &&
          (w.type !== "badge" ||
            !["", "provider_name", "plan_name", "remaining_percent"].includes(
              w.binding,
            ) ||
            (w.binding === "" && /[^\x20-\x7e]/.test(w.text)))
        )
          continue;
        if (
          key === "binding" &&
          ((w.type === "bar" && v !== "remaining_percent") ||
            (w.type === "line" && v !== ""))
        )
          continue;
        s.add(
          new Option(key === "font" ? v + " px" : bindingLabels[v] || v, v),
        );
      }
      s.value = String(w[key]);
      s.onchange = () => {
        const before = copy(w);
        if (key === "font") w.font = Number(s.value) as Widget["font"];
        else w.binding = s.value;
        try {
          validateLayout(layout);
          edit();
        } catch (error) {
          Object.assign(w, before);
          draw();
          message(String(error), true);
        }
      };
      l.append(s);
      panel.append(l);
    }
    const visibility = document.createElement("label");
    visibility.textContent = "显示控件";
    const visible = document.createElement("input");
    visible.type = "checkbox";
    visible.checked = w.visible !== false;
    visible.onchange = () => {
      w.visible = visible.checked;
      edit();
    };
    visibility.append(visible);
    panel.append(visibility);
    if (
      w.metric_tag ||
      [
        "value",
        "value_unit",
        "unit",
        "remaining_percent",
        "metric_label",
        "reset_at",
        "reset_in",
        "date_time",
        "status",
      ].includes(w.binding)
    ) {
      const label = document.createElement("label");
      label.textContent = "已获取的指标";
      const select = document.createElement("select");
      select.setAttribute("aria-label", "已获取的指标");
      select.add(new Option("尚未选择已获取指标", ""));
      const currentMetrics = metrics();
      for (const metric of currentMetrics)
        select.add(new Option(metric.label + " · " + metric.tag, metric.tag));
      if (w.metric_tag && !currentMetrics.some((m) => m.tag === w.metric_tag)) {
        select.add(
          new Option(
            windowBindingLabels[w.metric_tag] ?? "当前未获取 · " + w.metric_tag,
            w.metric_tag,
          ),
        );
      }
      select.value = w.metric_tag ?? "";
      select.onchange = () => {
        w.metric_tag = select.value || undefined;
        if (!w.metric_tag) delete w.hide_when_unavailable;
        edit();
      };
      label.append(select);
      panel.append(label);
      if (w.metric_tag) {
        const available = document.createElement("label");
        available.textContent = "没有该指标时隐藏";
        const hide = document.createElement("input");
        hide.type = "checkbox";
        hide.checked = w.hide_when_unavailable === true;
        hide.onchange = () => {
          if (hide.checked) w.hide_when_unavailable = true;
          else delete w.hide_when_unavailable;
          edit();
        };
        available.append(hide);
        panel.append(available);
      }
    }
    const del = document.createElement("button");
    const condition = document.createElement("label");
    condition.textContent = "正值时显示（指标标识，空白为始终显示）";
    const guard = document.createElement("input");
    guard.setAttribute("aria-label", "正值时显示");
    guard.value = w.visible_when_positive ?? "";
    guard.placeholder = "reset_credits.available_count";
    guard.onchange = () => {
      const before = w.visible_when_positive;
      w.visible_when_positive = guard.value.trim() || undefined;
      try {
        commit();
        schedulePreview(false, true);
      } catch (error) {
        w.visible_when_positive = before;
        pendingInput = false;
        updateControls();
        message(String(error), true);
      }
      guard.value = w.visible_when_positive ?? "";
    };
    condition.append(guard);
    panel.append(condition);
    if (w.binding === "date_time") {
      const label = document.createElement("label"),
        offset = document.createElement("input"),
        note = document.createElement("p");
      label.textContent = "日期时区偏移（UTC 分钟）";
      offset.type = "number";
      offset.min = "-840";
      offset.max = "840";
      offset.step = "1";
      offset.setAttribute("aria-label", "日期时区偏移");
      offset.value = String(w.utc_offset_minutes ?? 0);
      const updateOffset = () => {
        const minutes = w.utc_offset_minutes ?? 0, absolute = Math.abs(minutes);
        note.textContent = `UTC${minutes < 0 ? "-" : "+"}${String(Math.floor(absolute / 60)).padStart(2, "0")}:${String(absolute % 60).padStart(2, "0")} · 日期固定按此时区显示 MM/DD HH:mm。设备不会读取电脑时区。文字字段可留空或填写自定义前缀。`;
      };
      updateOffset();
      offset.onchange = () => {
        const before = w.utc_offset_minutes;
        w.utc_offset_minutes = offset.valueAsNumber;
        try {
          commit();
          updateOffset();
          schedulePreview(false, true);
        } catch (error) {
          w.utc_offset_minutes = before;
          offset.value = String(before ?? 0);
          pendingInput = false;
          updateControls();
          message(String(error), true);
        }
      };
      label.append(offset);
      panel.append(label, note);
    }
    del.textContent = "删除控件";
    del.className = "danger";
    del.onclick = () => {
      layout.widgets = layout.widgets.filter((x) => x.id !== selected);
      selected = "";
      edit();
    };
    panel.append(del);
  }

  function replaceLayout(next: Layout, mode: LayoutMode = layoutMode) {
    cancelGesture?.();
    layoutMode = mode;
    layout = next;
    selected = history.open(account().id, mode, layout);
    $("#layers").scrollTop = 0;
    $(".properties").scrollTop = 0;
    lastWrite = "";
  }

  // Imports and templates are edits to their target direction. A device read
  // replaces both directions, so each receives its own reversible change.
  function applyLayout(next: Layout, mode: LayoutMode, companion?: Layout) {
    const current = draftLayouts();
    if (companion) {
      const other = mode === "side" ? "stack" : "side";
      history.open(account().id, other, current[other]);
      history.commit(companion, "");
    }
    replaceLayout(current[mode], mode);
    layout = copy(next);
    selected = "";
    const changed = history.commit(layout, selected);
    history.select(selected);
    // An explicit template application also selects the active direction for
    // export and the legacy bundle, even if the card already looks identical.
    const saved = changed || companion ? storeEdit(companion) : save();
    draw();
    return saved;
  }

  $<HTMLSelectElement>("#editor-zoom").onchange = () => {
    editorZoom = Number($<HTMLSelectElement>("#editor-zoom").value);
    sizeCanvas();
    for (const w of layout.widgets) {
      const el = card.querySelector<HTMLElement>('[data-id="' + w.id + '"]');
      if (el) positionWidget(el, w, editorZoom);
    }
    updateSelection();
    card.focus({ preventScroll: true });
  };
  for (const [i, s] of sizes.entries())
    $<HTMLSelectElement>("#size").add(new Option(s.name, String(i)));
  $<HTMLSelectElement>("#size").onchange = () => {
    const mode = $<HTMLSelectElement>("#size").value === "1" ? "stack" : "side";
    replaceLayout(draftLayouts()[mode], mode);
    draw();
    card.focus({ preventScroll: true });
  };
  $("#other-layout").onclick = () => {
    $<HTMLSelectElement>("#size").value = layoutMode === "side" ? "1" : "0";
    $<HTMLSelectElement>("#size").dispatchEvent(new Event("change"));
  };
  $("#recommended-layout").onclick = () => {
    const saved = applyLayout(deviceDefaultLayout(account().provider, layoutMode === "stack"), layoutMode);
    if (saved) message("已应用推荐布局，可继续编辑。");
  };

  for (const b of root.querySelectorAll<HTMLButtonElement>("[data-add]"))
    b.onclick = () => {
      if (layout.widgets.length >= 24) {
        message("最多24个控件", true);
        return;
      }
      const type = b.dataset.add as Widget["type"];
      const id = "w" + crypto.randomUUID().slice(0, 12);
      let y = 8;
      while (y + 32 <= layout.height && layout.widgets.some(w => w.x === 8 && w.y === y)) y += 8;
      layout.widgets.push({
        id,
        type,
        x: 8,
        y,
        width: Math.min(120, layout.width - 16),
        height: type === "line" ? 1 : type === "bar" ? 6 : 24,
        font: type === "badge" ? 10 : 14,
        text: type === "text" ? "文字" : "",
        binding:
          type === "value"
            ? "value_unit"
            : type === "bar"
              ? "remaining_percent"
              : type === "badge"
                ? "plan_name"
                : "",
      });
      selected = id;
      edit();
      card.focus({ preventScroll: true });
    };

  return {
    get layout() {
      return layout;
    },
    get mode() {
      return layoutMode;
    },
    replaceLayout,
    applyLayout,
    refreshData,
    forget(id: string) {
      history.forget(id);
      savedTimes.delete(id + "/side");
      savedTimes.delete(id + "/stack");
    },
    deviceWritten() {
      saveFailed = false;
      lastWrite = now();
      changedSinceEntry = false;
      updateControls();
    },
    draw,
    invalidatePreview: () => editorPreview.invalidate(),
    schedulePreview,
    hasCountdown: () =>
      layout.widgets.some(
        (w) => w.visible !== false && w.binding === "reset_in",
      ),
  };
}
