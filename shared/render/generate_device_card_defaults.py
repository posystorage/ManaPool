"""Generate desktop templates and shared card geometry and bindings.

Widget rows list ID, type, x, y, width, height, font, binding, text, and an
optional metric index. Text of the form $label0 uses the provider's label at
that index. The metric index addresses the provider's metric tags.
"""

import argparse
import json
from pathlib import Path


RENDER = Path(__file__).resolve().parent
ROOT = RENDER.parent.parent


def quoted(value):
    return json.dumps(value, ensure_ascii=False)


def build_layout(source, provider, shape):
    geometry = source["geometry"]
    layout = {"schema": geometry["schema"], **geometry[shape], "widgets": []}
    entries = source["header"][shape] + source["bodies"][provider["body"]][shape]
    for widget_id, kind, x, y, width, height, font, binding, text, *metric in entries:
        if text.startswith("$label"):
            text = provider["labels"][int(text.removeprefix("$label"))]
        widget = dict(id=widget_id, type=kind, x=x, y=y, width=width, height=height,
                      font=font, text=text, binding=binding)
        if metric:
            widget["metric_tag"] = provider["metrics"][metric[0]]
            if provider["body"] == "quotaList" or (provider["body"] == "deepseekBalance" and metric[0] > 0):
                widget["hide_when_unavailable"] = True
        if x < 0 or y < 0 or width < 1 or height < 1 or x + width > layout["width"] or y + height > layout["height"]:
            raise ValueError(f"{shape}: widget {widget_id} exceeds the layout")
        layout["widgets"].append(widget)
    if len(layout["widgets"]) > 24 or len({w["id"] for w in layout["widgets"]}) != len(layout["widgets"]):
        raise ValueError(f"{shape}: widget count or IDs are invalid")
    return layout


def generate_c_geometry(geometry):
    values = {
        "AQM_CARD_NARROW_WIDTH": geometry["side"]["width"],
        "AQM_CARD_NARROW_HEIGHT": geometry["side"]["height"],
        "AQM_CARD_WIDE_WIDTH": geometry["stack"]["width"],
        "AQM_CARD_WIDE_HEIGHT": geometry["stack"]["height"],
        "AQM_CARD_PAGE_WIDTH": geometry["page"]["width"],
        "AQM_CARD_PAGE_HEIGHT": geometry["page"]["height"],
        "AQM_CARD_BORDER": geometry["border"],
        "AQM_CARD_HOME_LEFT": geometry["home"]["left"],
        "AQM_CARD_HOME_TOP": geometry["home"]["top"],
        "AQM_CARD_HOME_SIDE_GAP": geometry["home"]["sideGap"],
        "AQM_CARD_HOME_STACK_GAP": geometry["home"]["stackGap"],
        "AQM_CARD_DEVICE_SCHEMA": quoted(geometry["schema"]),
        "AQM_CARD_DEVICE_SCHEMA_VERSION": int(geometry["schema"].rsplit("/v", 1)[1]),
    }
    return "#pragma once\n/* Generated from device-card-defaults.json. */\n" + "".join(
        f"#define {name} {value}\n" for name, value in values.items()
    )


def generate_c_aliases(aliases):
    output = ["/* Generated from device-card-defaults.json. */"]
    for index, alias in enumerate(aliases.values()):
        preferred = ", ".join(map(quoted, alias["preferred"]))
        output.append(f"static const char *const alias_choices_{index}[] = {{{preferred}, NULL}};")
    output.extend(["", "static const card_default_alias_t device_aliases[] = {"])
    for index, (tag, alias) in enumerate(aliases.items()):
        prefix = quoted(alias["prefix"]) if "prefix" in alias else "NULL"
        suffix = quoted(alias["suffix"]) if "suffix" in alias else "NULL"
        output.append(f"    {{{quoted(tag)}, alias_choices_{index}, {prefix}, {suffix}, {alias.get('period', 0)}}},")
    return "\n".join([*output, "};", ""])


def generate_ts(geometry, layouts, provider_layouts):
    output = [
        "// Generated from shared/render/device-card-defaults.json.",
        'import type { Layout } from "./model.ts";',
        "",
        f"export const deviceCardGeometry = {json.dumps(geometry, indent=2)} as const;",
        "",
        "export const deviceCardLayouts = {",
    ]
    for name, pair in layouts.items():
        output.append(f"  {name}: {{")
        for shape, layout in pair.items():
            output.extend([
                f"    {shape}: {{",
                f"      schema: {quoted(layout['schema'])}, width: {layout['width']}, height: {layout['height']},",
                "      widgets: [",
                *(f"        {quoted(w)}," for w in layout["widgets"]),
                "      ],",
                "    },",
            ])
        output.append("  },")
    output.extend([
        '} satisfies Record<string, Record<"side" | "stack", Layout>>;',
        "",
        f"export const deviceProviderLayouts = {json.dumps(provider_layouts, indent=2)} as const;",
        "",
    ])
    return "\n".join(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify that generated files are current")
    args = parser.parse_args()
    source = json.loads((RENDER / "device-card-defaults.json").read_text(encoding="utf-8"))
    layouts = {}
    provider_layouts = {}
    for provider, specification in source["providers"].items():
        pair = {shape: build_layout(source, specification, shape) for shape in ("side", "stack")}
        name = next((name for name, existing in layouts.items() if pair == existing), provider.replace("-", "_"))
        layouts[name] = pair
        provider_layouts[provider] = name
    results = {
        RENDER / "device-card-geometry.h": generate_c_geometry(source["geometry"]),
        RENDER / "device-card-aliases.inc": generate_c_aliases(source["aliases"]),
        ROOT / "desktop/src/device-card-defaults-data.ts": generate_ts(
            source["geometry"], layouts, provider_layouts
        ),
    }
    for target, contents in results.items():
        if args.check:
            if not target.is_file() or target.read_text(encoding="utf-8") != contents:
                raise SystemExit(f"Generated file is out of date: {target.relative_to(ROOT)}")
        else:
            target.write_text(contents, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
