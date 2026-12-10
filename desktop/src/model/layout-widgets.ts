import { sizes, type Layout, type Widget } from "../card-layout.ts";

export function widget(
  id: string,
  type: Widget["type"],
  x: number,
  y: number,
  width: number,
  height: number,
  font: Widget["font"],
  binding = "",
  text = "",
  metric_tag?: string,
): Widget {
  return {
    id,
    type,
    x,
    y,
    width,
    height,
    font,
    text,
    binding,
    ...(metric_tag ? { metric_tag } : {}),
  };
}
export function shell(wide: boolean): Layout {
  return {
    schema: "aqm.card/v3",
    width: wide ? 366 : 178,
    height: wide ? 66 : 138,
    widgets: [
      widget(
        "provider",
        "text",
        20,
        0,
        wide ? 80 : 77,
        18,
        12,
        "provider_name",
      ),
      widget(
        "plan",
        "badge",
        wide ? 103 : 100,
        1,
        wide ? 59 : 68,
        16,
        10,
        "plan_name",
      ),
      widget(
        "identity",
        "text",
        10,
        wide ? 22 : 18,
        wide ? 152 : 158,
        18,
        12,
        "display_name",
      ),
      widget(
        "divider",
        "line",
        wide ? 168 : 10,
        wide ? 7 : 38,
        wide ? 1 : 158,
        wide ? 52 : 1,
        10,
      ),
    ],
  };
}
/** A blank custom-layout starting point, without an implicit metric. */
export function defaultLayout(wide = false): Layout {
  const layout = shell(wide);
  layout.widgets.push(
    widget(
      "waiting",
      "text",
      wide ? 184 : 10,
      wide ? 26 : 77,
      wide ? 172 : 158,
      18,
      12,
      "",
      "等待查询",
    ),
  );
  return layout;
}

export function wideHeader(column: boolean): Layout {
  return {
    schema: "aqm.card/v3",
    width: sizes[1].width,
    height: sizes[1].height,
    widgets: column ? [
      widget("provider", "text", 25, 10, 110, 24, 18, "provider_name"),
      widget("identity", "text", 10, 38, 125, 18, 12, "display_name"),
      widget("plan", "text", 10, 62, 125, 18, 12, "plan_name"),
      widget("divider", "line", 143, 9, 1, 83, 10),
    ] : [
      widget("provider", "text", 25, 7, 115, 24, 18, "provider_name"),
      widget("identity", "text", 148, 9, 117, 20, 14, "display_name"),
      widget("plan", "text", 273, 9, 99, 20, 14, "plan_name"),
      widget("divider", "line", 10, 33, 362, 1, 10),
    ],
  };
}

export function tallCardHeader(divider = true): Layout {
  return {
    schema: "aqm.card/v3",
    width: sizes[0].width,
    height: sizes[0].height,
    widgets: [
      widget("provider", "text", 18, 9, 116, 24, 18, "provider_name"),
      widget("identity", "text", 10, 35, 165, 18, 12, "display_name"),
      widget("plan", "text", 135, 13, 40, 18, 12, "plan_name"),
      ...(divider ? [widget("divider", "line", 10, 57, 165, 1, 10)] : []),
    ],
  };
}
