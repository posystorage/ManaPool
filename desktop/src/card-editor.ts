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
  persist: () => void;
  customized: () => void;
  resetRecommendation: () => void;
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
  if (w.type === "line") return "分隔线";
  const kind = (
    { text: "文字", value: "数值", bar: "进度", badge: "徽标" } as Record<
      string,
      string
    >
  )[w.type];
  return kind + " · " + (w.text || bindingLabels[w.binding] || w.binding);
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
    resetRecommendation,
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
  function schedulePreview(includeOtherLayout = true) {
    if (!editorVisible) return;
    const metadata = account();
    const data = {
      ...displayContext(),
      metrics: copy(metrics()),
      ...deviceCardIdentity(metadata),
    };
    editorPreview.schedule(layout, data);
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
    if (visible) schedulePreview();
    else {
      companionPreviewGeneration++;
      editorPreview.invalidate();
    }
  });

  function draw() {
    validateLayout(layout);
    const card = $("#card");
    design.dataset.wideZoom = String(layout.width * editorZoom > 500);
    card.style.width = layout.width * editorZoom + "px";
    card.style.height = layout.height * editorZoom + "px";
    card.replaceChildren();
    const canvas = document.createElement("canvas");
    canvas.id = "editor-pixels";
    canvas.width = layout.width;
    canvas.height = layout.height;
    canvas.setAttribute("aria-label", "共享 LVGL 卡片像素预览");
    card.append(canvas);
    $<HTMLSelectElement>("#size").value = isWideLayout(layout) ? "1" : "0";
    for (const w of layout.widgets) {
      if (w.visible === false) continue;
      const el = document.createElement("div");
      el.className =
        "widget hit-overlay " + (w.id === selected ? " selected" : "");
      el.dataset.id = w.id;
      el.setAttribute(
        "aria-label",
        w.id + " · " + (w.text || w.binding || w.type),
      );
      el.title = widgetTitle(w);
      Object.assign(el.style, {
        left: w.x * editorZoom + "px",
        top: w.y * editorZoom + "px",
        width: w.width * editorZoom + "px",
        height: w.height * editorZoom + "px",
      });
      const handle = document.createElement("span");
      handle.className = "resize-handle";
      handle.setAttribute("aria-label", "拖动调整控件大小");
      handle.onpointerdown = (e) => {
        e.preventDefault();
        e.stopPropagation();
        selected = w.id;
        el.classList.add("selected");
        handle.setPointerCapture(e.pointerId);
        const sx = e.clientX,
          sy = e.clientY,
          width = w.width,
          height = w.height;
        handle.onpointermove = (ev) => {
          w.width = Math.max(
            1,
            Math.min(
              layout.width - w.x,
              Math.round(width + (ev.clientX - sx) / editorZoom),
            ),
          );
          w.height = Math.max(
            1,
            Math.min(
              layout.height - w.y,
              Math.round(height + (ev.clientY - sy) / editorZoom),
            ),
          );
          el.style.width = w.width * editorZoom + "px";
          el.style.height = w.height * editorZoom + "px";
          schedulePreview(false);
        };
        handle.onpointerup = handle.onpointercancel = () => {
          handle.onpointermove = null;
          if (w.width !== width || w.height !== height) customized();
          draw();
        };
      };
      el.append(handle);
      el.onpointerdown = (e) => {
        e.preventDefault();
        selected = w.id;
        el.setPointerCapture(e.pointerId);
        const sx = e.clientX,
          sy = e.clientY,
          ox = w.x,
          oy = w.y;
        el.classList.add("selected");
        el.onpointermove = (ev) => {
          w.x = Math.max(
            0,
            Math.min(
              layout.width - w.width,
              Math.round(ox + (ev.clientX - sx) / editorZoom),
            ),
          );
          w.y = Math.max(
            0,
            Math.min(
              layout.height - w.height,
              Math.round(oy + (ev.clientY - sy) / editorZoom),
            ),
          );
          el.style.left = w.x * editorZoom + "px";
          el.style.top = w.y * editorZoom + "px";
          schedulePreview(false);
        };
        el.onpointerup = el.onpointercancel = () => {
          el.onpointermove = null;
          if (w.x !== ox || w.y !== oy) customized();
          draw();
        };
      };
      card.append(el);
    }
    const currentMetrics = metrics();
    const primary = currentMetrics.find(
      (m) =>
        m.tag ===
        layout.widgets.find((w) => ["value", "value_unit"].includes(w.binding))
          ?.metric_tag,
    );
    $("#dimensions").textContent =
      layout.width +
      " × " +
      layout.height +
      " px · 指标：" +
      (primary?.label ?? "尚未获取");
    const shownTags = new Set(
      layout.widgets
        .filter((w) => w.visible !== false)
        .map((w) => w.metric_tag),
    );
    const omitted = currentMetrics.filter((m) => !shownTags.has(m.tag)).length;
    $("#available-metrics").textContent = currentMetrics.length
      ? "已获取 " +
        currentMetrics.length +
        " 项指标" +
        (omitted
          ? " · 当前卡片未显示 " + omitted + " 项，可在控件属性选择"
          : " · 当前卡片已显示全部指标") +
        "：" +
        currentMetrics.map((m) => m.label).join("、")
      : "验证后显示实际可用的额度、窗口与重置次数";
    const layers = $("#layers");
    layers.replaceChildren();
    for (const w of layout.widgets) {
      const b = document.createElement("button");
      b.textContent = widgetTitle(w);
      b.className = w.id === selected ? "active" : "";
      b.onclick = () => {
        selected = w.id;
        draw();
      };
      layers.append(b);
    }
    drawProperties();
    persist();
    schedulePreview();
  }
  function drawProperties() {
    const panel = $("#properties");
    panel.replaceChildren();
    const w = layout.widgets.find((x) => x.id === selected);
    if (!w) {
      panel.textContent = "选择或拖动控件，编辑其属性。";
      return;
    }
    for (const key of ["x", "y", "width", "height", "text"] as const) {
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
      i.onchange = () => {
        const before = copy(w);
        if (key === "text") w[key] = i.value;
        else w[key] = Number(i.value);
        try {
          validateLayout(layout);
          customized();
          draw();
        } catch (e) {
          Object.assign(w, before);
          message(String(e), true);
          draw();
        }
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
          customized();
          draw();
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
      customized();
      draw();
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
        customized();
        draw();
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
          customized();
          draw();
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
        validateLayout(layout);
        customized();
        draw();
      } catch (error) {
        w.visible_when_positive = before;
        draw();
        message(String(error), true);
      }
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
      const minutes = w.utc_offset_minutes ?? 0,
        absolute = Math.abs(minutes);
      note.textContent = `UTC${minutes < 0 ? "-" : "+"}${String(Math.floor(absolute / 60)).padStart(2, "0")}:${String(absolute % 60).padStart(2, "0")} · 日期固定按此时区显示 MM/DD HH:mm；设备不会读取电脑时区。文字字段可留空或填写自定义前缀。`;
      offset.onchange = () => {
        const before = w.utc_offset_minutes;
        w.utc_offset_minutes = Number(offset.value);
        try {
          validateLayout(layout);
          customized();
          draw();
        } catch (error) {
          w.utc_offset_minutes = before;
          draw();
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
      customized();
      draw();
    };
    panel.append(del);
  }

  function replaceLayout(next: Layout, mode: LayoutMode = layoutMode) {
    layout = next;
    layoutMode = mode;
    selected = "";
  }

  $<HTMLSelectElement>("#editor-zoom").onchange = () => {
    editorZoom = Number($<HTMLSelectElement>("#editor-zoom").value);
    draw();
  };
  for (const [i, s] of sizes.entries())
    $<HTMLSelectElement>("#size").add(new Option(s.name, String(i)));
  $<HTMLSelectElement>("#size").onchange = () => {
    persist();
    const mode = $<HTMLSelectElement>("#size").value === "1" ? "stack" : "side";
    replaceLayout(draftLayouts()[mode], mode);
    draw();
  };
  $("#other-layout").onclick = () => {
    $<HTMLSelectElement>("#size").value = layoutMode === "side" ? "1" : "0";
    $<HTMLSelectElement>("#size").dispatchEvent(new Event("change"));
  };
  $("#recommended-layout").onclick = () => {
    resetRecommendation();
    replaceLayout(
      deviceDefaultLayout(account().provider, layoutMode === "stack"),
    );
    customized();
    draw();
    message("已应用推荐布局；可继续拖动、调整大小或隐藏控件");
  };

  for (const b of root.querySelectorAll<HTMLButtonElement>("[data-add]"))
    b.onclick = () => {
      if (layout.widgets.length >= 24) {
        message("最多24个控件", true);
        return;
      }
      const type = b.dataset.add as Widget["type"];
      const id = "w" + Date.now();
      layout.widgets.push({
        id,
        type,
        x: 8,
        y: 8,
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
      customized();
      draw();
    };

  return {
    get layout() {
      return layout;
    },
    get mode() {
      return layoutMode;
    },
    replaceLayout,
    draw,
    invalidatePreview: () => editorPreview.invalidate(),
    schedulePreview,
    hasCountdown: () =>
      layout.widgets.some(
        (w) => w.visible !== false && w.binding === "reset_in",
      ),
  };
}
