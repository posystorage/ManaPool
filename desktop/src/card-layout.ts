import { deviceCardGeometry } from "./device-card-defaults-data.ts";

export type Widget = {
  id: string;
  type: "text" | "value" | "bar" | "line" | "badge";
  x: number;
  y: number;
  width: number;
  height: number;
  font: 10 | 12 | 14 | 18 | 24 | 40;
  text: string;
  binding: string;
  metric_tag?: string;
  visible?: boolean;
  utc_offset_minutes?: number;
  visible_when_positive?: string;
  hide_when_unavailable?: boolean;
};
export type Layout = {
  schema: "aqm.card/v1" | "aqm.card/v2" | "aqm.card/v3";
  width: number;
  height: number;
  widgets: Widget[];
};

export const sizes = [
  { name: "左右分屏 · 单卡", ...deviceCardGeometry.side },
  { name: "上下分屏 · 单卡", ...deviceCardGeometry.stack },
];
const legacySizes = [{ width: 178, height: 138 }, { width: 366, height: 66 }];
export function isWideLayout(layout?: Layout): boolean {
  return layout?.width === sizes[1].width || layout?.width === legacySizes[1].width;
}
export function isLargeLayout(layout: Layout): boolean {
  return sizes.some((size) => size.width === layout.width && size.height === layout.height);
}
export function validateLayout(x: unknown): asserts x is Layout {
  const a = x as Layout;
  if (
    !a ||
    typeof a !== "object" ||
    Object.keys(a).some(
      (k) => !["schema", "width", "height", "widgets"].includes(k),
    )
  )
    throw new Error("布局含未知字段");
  if (
    !["aqm.card/v1", "aqm.card/v2", "aqm.card/v3"].includes(a.schema) ||
    !(legacySizes.some((s) => s.width === a.width && s.height === a.height) ||
      (a.schema === "aqm.card/v3" && isLargeLayout(a))) ||
    !Array.isArray(a.widgets) ||
    a.widgets.length > 24
  )
    throw new Error("卡片格式或尺寸不受支持");
  const ids = new Set<string>();
  const modern = a.schema === "aqm.card/v3";
  for (const w of a.widgets) {
    if (
      !w ||
      typeof w !== "object" ||
      Object.keys(w).some(
        (k) =>
          ![
            "id",
            "type",
            "x",
            "y",
            "width",
            "height",
            "font",
            "text",
            "binding",
            "metric_tag",
            "visible",
            "utc_offset_minutes",
            "visible_when_positive",
            "hide_when_unavailable",
          ].includes(k),
      )
    )
      throw new Error("控件含未知字段");
    if (
      typeof w.id !== "string" ||
      !/^[a-zA-Z0-9_-]{1,32}$/.test(w.id) ||
      ids.has(w.id)
    )
      throw new Error("控件 ID 无效或重复");
    ids.add(w.id);
    if (
      !["text", "value", "bar", "line", "badge"].includes(w.type) ||
      ![10, 12, 14, 18, 24, 40].includes(w.font) ||
      (!modern && (w.type === "badge" || w.font === 10 || w.font === 12))
    )
      throw new Error("控件或字体不受支持");
    if (
      ![w.x, w.y, w.width, w.height].every(Number.isInteger) ||
      w.x < 0 ||
      w.y < 0 ||
      w.width < 1 ||
      w.height < 1 ||
      w.x + w.width > a.width ||
      w.y + w.height > a.height
    )
      throw new Error("控件超出卡片边界");
    if (
      typeof w.text !== "string" ||
      w.text.includes("\0") ||
      new TextEncoder().encode(w.text).length > 96 ||
      ![
        "",
        "name",
        "value",
        "unit",
        "status",
        "updated",
        "remaining_percent",
        "account_name",
        "remark",
        "provider_name",
        "plan_name",
        "metric_label",
        "reset_at",
        "reset_in",
        "display_name",
        "value_unit",
        "date_time",
      ].includes(w.binding) ||
      (!modern &&
        ["display_name", "value_unit", "date_time"].includes(w.binding))
    )
      throw new Error("文本或字段绑定无效");
    if (w.visible !== undefined && typeof w.visible !== "boolean")
      throw new Error("可见性无效");
    if (w.hide_when_unavailable !== undefined &&
        (!modern || typeof w.hide_when_unavailable !== "boolean" || (w.hide_when_unavailable && !w.metric_tag)))
      throw new Error("按指标显示的控件需要绑定指标");
    if (
      w.utc_offset_minutes !== undefined &&
      (!modern ||
        !Number.isInteger(w.utc_offset_minutes) ||
        w.utc_offset_minutes < -840 ||
        w.utc_offset_minutes > 840)
    )
      throw new Error("日期时区偏移应为 -840 至 840 的整数分钟");
    if (
      w.visible_when_positive !== undefined &&
      (!modern ||
        typeof w.visible_when_positive !== "string" ||
        !/^[a-zA-Z0-9._/:-]{1,96}$/.test(w.visible_when_positive))
    )
      throw new Error("条件显示需填写有效的指标标识");
    if (
      modern &&
      w.font === 10 &&
      w.type !== "bar" &&
      w.type !== "line" &&
      (!["", "provider_name", "plan_name", "remaining_percent"].includes(
        w.binding,
      ) ||
        (w.binding === "" && /[^\x20-\x7e]/.test(w.text)))
    )
      throw new Error(
        "10 像素字体仅支持 ASCII 标签；中文或动态文本请使用 12 像素以上字体",
      );
    if (
      w.metric_tag !== undefined &&
      (typeof w.metric_tag !== "string" ||
        new TextEncoder().encode(w.metric_tag).length > 96 ||
        !/^[a-zA-Z0-9._/:-]*$/.test(w.metric_tag))
    )
      throw new Error("指标标识无效");
    if (
      (w.type === "bar" && w.binding !== "remaining_percent") ||
      (w.type === "line" && w.binding !== "")
    )
      throw new Error("进度条只能绑定剩余百分比；线条不能绑定数据");
  }
}
