import test from "node:test";
import assert from "node:assert/strict";
import {
  builtins,
  copy,
  defaultLayout,
  preferredMetric,
  materializeTemplate,
  providers,
  recommendedLayout,
  validateLayout,
  type Layout,
  type MetricSummary,
  type Provider,
} from "../src/model.ts";

function values(layout: Layout) {
  return layout.widgets
    .filter((w) => ["value", "value_unit"].includes(w.binding))
    .map((w) => w.metric_tag);
}
const percent = (
  tag: string,
  extra: Partial<MetricSummary> = {},
): MetricSummary => ({
  tag,
  value: 60,
  unit: "%",
  remaining_percent: 60,
  reset_at: 1800000000,
  ...extra,
});
test("v3 defaults leave space for a real query instead of choosing a metric", () => {
  for (const wide of [false, true]) {
    const layout = defaultLayout(wide);
    validateLayout(layout);
    assert.equal(layout.schema, "aqm.card/v3");
    assert.equal(values(layout).length, 0);
    assert(layout.widgets.some((w) => w.binding === "display_name"));
    assert(
      layout.widgets.some(
        (w) => w.type === "badge" && w.binding === "plan_name",
      ),
    );
    assert(layout.widgets.some((w) => w.text === "等待查询"));
  }
});
test("each provider has independent bounded v3 templates, including an explicit Codex weekly card", () => {
  assert.equal(new Set(builtins.map((t) => t.id)).size, builtins.length);
  for (const provider of providers) {
    const templates = builtins.filter((t) => t.provider === provider);
    const expected = provider === "codex" || provider === "openai-usage" ? 6 : provider === "antigravity" ? 5 : 4;
    assert.equal(templates.length, expected);
    assert.equal(
      new Set(templates.map((t) => JSON.stringify(t.layout))).size,
      expected,
    );
    for (const template of templates) {
      validateLayout(template.layout);
      assert.equal(template.layout.schema, "aqm.card/v3");
      assert(template.layout.widgets.length <= 24);
    }
    const original = templates[0].layout,
      instance = copy(original);
    instance.widgets[0].text = "changed";
    assert.notEqual(instance.widgets[0].text, original.widgets[0].text);
  }
});
test("DeepSeek uses total balance, never quota bars or resets, and handles all currencies", () => {
  const metrics: MetricSummary[] = [
    { tag: "balance.CNY.granted_balance", value: 10 },
    { tag: "balance.USD.total_balance", value: 11 },
    { tag: "balance.CNY.total_balance", value: 0, unit: "CNY" },
  ];
  assert.equal(
    preferredMetric(metrics, "deepseek")?.tag,
    "balance.CNY.total_balance",
  );
  for (const wide of [false, true]) {
    const layout = recommendedLayout("deepseek", metrics, wide);
    validateLayout(layout);
    assert.deepEqual(values(layout), ["balance.CNY.total_balance"]);
    assert(
      !layout.widgets.some(
        (w) => w.type === "bar" || w.binding.startsWith("reset_"),
      ),
    );
  }
  assert.equal(
    preferredMetric(metrics.slice(0, 2), "deepseek")?.tag,
    "balance.USD.total_balance",
  );
  assert.equal(
    preferredMetric(
      [{ tag: "balance.CNY.granted_balance", value: 20 }],
      "deepseek",
    ),
    undefined,
  );
});
test("Codex follows explicit general windows rather than primary/secondary names", () => {
  const metrics = [
    percent("general.primary_window", { pool: "general", window: "week" }),
    percent("general.secondary_window", { pool: "general", window: "5H" }),
    percent("code_review.primary_window", {
      pool: "code_review",
      window: "5H",
    }),
    { tag: "reset_credits.available_count", value: 0, unit: "次" },
  ];
  for (const wide of [false, true]) {
    const layout = recommendedLayout("codex", metrics, wide);
    validateLayout(layout);
    assert.deepEqual(values(layout), [
      "general.secondary_window",
      "general.primary_window",
      "reset_credits.available_count",
    ]);
    assert.equal(layout.widgets.find((w) => w.id === "m0label")?.text, "5小时");
    assert.equal(layout.widgets.find((w) => w.id === "m1label")?.text, "本周");
    assert.equal(
      layout.widgets.filter((w) => w.binding === "reset_in").length,
      2,
    );
  }
  assert.equal(
    preferredMetric([percent("general.primary_window")], "codex"),
    undefined,
  );
  const onlyWeek = recommendedLayout("codex", [metrics[0]]);
  assert.deepEqual(values(onlyWeek), ["general.primary_window"]);
  assert(!onlyWeek.widgets.some((w) => w.text === "5小时"));
});
test("Claude session and weekly windows stay distinct from extra usage and model quotas", () => {
  const metrics = [
    percent("seven_day_sonnet"),
    percent("seven_day"),
    percent("five_hour"),
    { tag: "extra_usage.used_credits", value: 8, unit: "credits" },
  ];
  for (const wide of [false, true]) {
    const layout = recommendedLayout("claude", metrics, wide);
    validateLayout(layout);
    assert.deepEqual(values(layout), ["five_hour", "seven_day"]);
    assert.equal(layout.widgets.find((w) => w.id === "m0label")?.text, "会话");
    assert.equal(layout.widgets.find((w) => w.id === "m1label")?.text, "本周");
  }
});
test("Antigravity model selection is deterministic and ignores credits and unavailable models", () => {
  const metrics = [
    { tag: "credit.free", value: 1000, unit: "credits" },
    percent("model.unknown"),
    percent("model.claude-opus"),
    percent("model.claude-sonnet", { value: undefined, status: "unavailable" }),
    percent("model.gemini-pro"),
    percent("model.gemini-flash"),
  ];
  for (const wide of [false, true]) {
    const layout = recommendedLayout("antigravity", metrics, wide);
    validateLayout(layout);
    assert.deepEqual(values(layout), ["model.gemini-pro", "model.claude-opus"]);
    assert(
      layout.widgets
        .filter((w) => w.binding === "metric_label")
        .every((w) => w.metric_tag?.startsWith("model.")),
    );
    assert(
      !layout.widgets.some((w) => w.text === "5小时" || w.text === "本周"),
    );
  }
  assert.deepEqual(
    recommendedLayout("antigravity", metrics).widgets,
    recommendedLayout("antigravity", [...metrics].reverse()).widgets,
  );
  assert.equal(preferredMetric(metrics.slice(0, 2), "antigravity"), undefined);
});
test("Antigravity recognizes explicit bucket prefixes without inferring unknown model pools", () => {
  const models = [percent("model.claude-sonnet"), percent("model.gemini-pro")];
  const separate = [
    percent("quota.claude-5h", { pool: "claude-5h", window: "5H" }),
    percent("quota.claude-weekly", { pool: "claude-weekly", window: "week" }),
  ];
  assert.deepEqual(
    values(recommendedLayout("antigravity", [...separate, ...models])),
    ["quota.claude-5h", "quota.claude-weekly"],
  );
  assert.deepEqual(values(recommendedLayout("antigravity", separate)), [
    "quota.claude-5h",
    "quota.claude-weekly",
  ]);
  const proven = [
    percent("quota.a", { pool: "verified-cl aude", window: "5H" }),
    percent("quota.b", { pool: "verified-cl aude", window: "week" }),
  ];
  for (const wide of [false, true]) {
    const layout = recommendedLayout(
      "antigravity",
      [...models, ...proven],
      wide,
    );
    validateLayout(layout);
    assert.deepEqual(values(layout), ["quota.a", "quota.b"]);
  }
  assert.deepEqual(values(recommendedLayout("antigravity", [proven[1]])), [
    "quota.b",
  ]);
  const unknown = separate.map((m) => ({
    ...m,
    pool: m.pool!.replace("claude", "claude-model-unverified"),
  }));
  assert.deepEqual(
    values(recommendedLayout("antigravity", [...unknown, ...models])),
    ["model.gemini-pro", "model.claude-sonnet"],
  );
});
test("Antigravity four real Lua bucket windows and weekly-only variants all bind", () => {
  const summary = ["3p-5h", "3p-weekly", "gemini-5h", "gemini-weekly"].map(
    (pool) =>
      percent(`quota.${pool}`, {
        pool,
        window: pool.endsWith("5h") ? "5H" : "week",
      }),
  );
  for (const wide of [false, true])
    for (const metrics of [
      summary,
      summary.filter((m) => m.window === "week"),
    ]) {
      const layout = recommendedLayout("antigravity", metrics, wide);
      validateLayout(layout);
      assert.deepEqual(
        new Set(values(layout)),
        new Set(metrics.map((m) => m.tag)),
      );
      assert(layout.widgets.length <= 24);
      assert.equal(
        layout.widgets.filter((w) => w.type === "bar").length,
        metrics.length,
      );
      assert.equal(
        layout.widgets.filter((w) => w.binding === "reset_in").length,
        wide ? 0 : metrics.length,
      );
      assert.equal(
        layout.widgets.filter((w) => ["Claude", "Gemini"].includes(w.text))
          .length,
        2,
      );
      const gemini = layout.widgets.find((w) => w.text === "Gemini")!;
      const claude = layout.widgets.find((w) => w.text === "Claude")!;
      assert(gemini.x < claude.x);
    }
});
test("DeepSeek uses at most 24px and keeps balance with its currency on the same line", () => {
  for (const wide of [false, true]) {
    const layout = recommendedLayout(
      "deepseek",
      [{ tag: "balance.CNY.total_balance", value: 4.32, unit: "CNY" }],
      wide,
    );
    assert(layout.widgets.every((w) => w.font <= 24));
    assert(layout.widgets.some((w) => w.binding === "value_unit"));
    assert(!layout.widgets.some((w) => w.binding === "unit"));
  }
});
test("default quota percentages use 18px while concrete model names keep version and mode", () => {
  for (const provider of ["codex", "claude"] as const) {
    const metrics =
      provider === "codex"
        ? [
            percent("general.primary_window", {
              pool: "general",
              window: "5H",
            }),
            percent("general.secondary_window", {
              pool: "general",
              window: "week",
            }),
          ]
        : [percent("five_hour"), percent("seven_day")];
    for (const wide of [false, true])
      for (const w of recommendedLayout(provider, metrics, wide).widgets.filter(
        (w) => w.binding === "value_unit",
      )) {
        assert.equal(w.font, 18);
        assert.equal(w.height, 24);
      }
  }
  const models = [
    percent("model.claude-sonnet-4-6", {
      label: "Claude Sonnet 4.6 (Thinking)",
    }),
    percent("model.gemini-3-pro-high", { label: "Gemini 3 Pro (High)" }),
  ];
  for (const wide of [false, true]) {
    const layout = recommendedLayout("antigravity", models, wide);
    validateLayout(layout);
    assert.equal(
      layout.widgets.find((w) => w.id === "m0label")?.text,
      "Gemini 3 Pro High",
    );
    assert.equal(
      layout.widgets.find((w) => w.id === "m1label")?.text,
      "Sonnet 4.6 Thinking",
    );
    assert(
      layout.widgets
        .filter(
          (w) => w.id.endsWith("label") && w.metric_tag?.startsWith("model."),
        )
        .every((w) => w.width >= 116),
    );
    assert(
      layout.widgets
        .filter((w) => w.binding === "value_unit")
        .every((w) => w.font === 18),
    );
    assert.equal(
      layout.widgets.filter((w) => w.binding === "reset_in").length,
      wide ? 0 : 2,
    );
    const widgets = layout.widgets;
    for (let i = 0; i < widgets.length; i++)
      for (let j = i + 1; j < widgets.length; j++) {
        const a = widgets[i],
          b = widgets[j];
        assert(
          !(
            a.x < b.x + b.width &&
            b.x < a.x + a.width &&
            a.y < b.y + b.height &&
            b.y < a.y + a.height
          ),
          `${wide ? "wide" : "narrow"} model ${a.id}/${b.id}`,
        );
      }
  }
  assert.equal(
    recommendedLayout("antigravity", [
      percent("model.gemini-3-pro-low", { label: "Gemini 3 Pro (Low)" }),
    ]).widgets.find((w) => w.id === "m0label")?.text,
    "Gemini 3 Pro Low",
  );
});
test("metrics without usable values never become a primary card", () => {
  const tag: Partial<Record<Provider, string>> = {
    deepseek: "balance.CNY.total_balance",
    codex: "general.primary_window",
    claude: "five_hour",
    antigravity: "model.claude-sonnet",
    newapi: "balance.USD.total_balance",
    sub2api: "balance.USD.total_balance",
  };
  for (const provider of providers)
    for (const value of [
      undefined,
      null,
      "",
      " ",
      "--",
      "NaN",
      NaN,
      Infinity,
    ]) {
      const metrics = [
        percent(tag[provider] ?? 'credits', {
          value,
          pool: provider === "codex" ? "general" : "models",
          window: "5H",
        }),
      ];
      assert.equal(preferredMetric(metrics, provider), undefined);
      const layout = recommendedLayout(provider, metrics);
      assert.deepEqual(values(layout), []);
      validateLayout(layout);
    }
});
test("unknown periods and error values do not get guessed from metric names", () => {
  assert.equal(
    preferredMetric(
      [percent("general.primary_window", { window: "unknown" })],
      "codex",
    ),
    undefined,
  );
  assert.equal(
    preferredMetric(
      [percent("five_hour", { status: "unavailable" })],
      "claude",
    ),
    undefined,
  );
  assert.deepEqual(
    values(
      recommendedLayout("codex", [
        { tag: "reset_credits.available_count", value: 2 },
      ]),
    ),
    ["reset_credits.available_count"],
  );
});
test("v3 accepts badge and new bindings while retaining strict validation and legacy reads", () => {
  const layout = defaultLayout();
  validateLayout(layout);
  for (const schema of ["aqm.card/v1", "aqm.card/v2"] as const) {
    const legacy: Layout = {
      schema,
      width: 178,
      height: 138,
      widgets: [
        {
          id: "old",
          type: "value",
          x: 10,
          y: 20,
          width: 158,
          height: 24,
          font: 18,
          text: "",
          binding: "value",
          metric_tag: "quota.actual",
        },
      ],
    };
    validateLayout(legacy);
    for (const edit of [
      (l: Layout) => {
        l.widgets[0].type = "badge";
      },
      (l: Layout) => {
        l.widgets[0].font = 10;
      },
      (l: Layout) => {
        l.widgets[0].font = 12;
      },
      (l: Layout) => {
        l.widgets[0].binding = "display_name";
      },
      (l: Layout) => {
        l.widgets[0].binding = "value_unit";
      },
    ]) {
      const changed = copy(legacy);
      edit(changed);
      assert.throws(() => validateLayout(changed));
    }
  }
  for (const edit of [
    (l: Layout) => {
      l.widgets[0].font = 11 as never;
    },
    (l: Layout) => {
      l.widgets[0].binding = "secret.token";
    },
    (l: Layout) => {
      (l.widgets[0] as any).alignment = "right";
    },
    (l: Layout) => {
      l.widgets[0].metric_tag = "x\0y";
    },
  ]) {
    const changed = copy(layout);
    edit(changed);
    assert.throws(() => validateLayout(changed));
  }
});
test("builtin text boxes fit measured font line heights and never overlap", () => {
  const lineHeight = { 10: 12, 12: 18, 14: 20, 18: 24, 24: 30, 40: 49 };
  for (const template of builtins) {
    const widgets = template.layout.widgets;
    for (const w of widgets)
      if (w.type !== "line" && w.type !== "bar")
        assert(
          w.height >= lineHeight[w.font],
          `${template.id}/${w.id} clips ${w.font}px font`,
        );
    for (let i = 0; i < widgets.length; i++)
      for (let j = i + 1; j < widgets.length; j++) {
        const a = widgets[i],
          b = widgets[j];
        assert(
          !(
            a.x < b.x + b.width &&
            b.x < a.x + a.width &&
            a.y < b.y + b.height &&
            b.y < a.y + a.height
          ),
          `${template.id}: ${a.id} overlaps ${b.id}`,
        );
      }
  }
});
test("10px ASCII font rejects Chinese and unrestricted dynamic bindings", () => {
  for (const binding of [
    "value",
    "display_name",
    "metric_label",
    "value_unit",
    "unit",
    "reset_in",
    "status",
    "account_name",
    "remark",
  ]) {
    const layout = defaultLayout();
    layout.widgets[0].font = 10;
    layout.widgets[0].binding = binding;
    assert.throws(() => validateLayout(layout));
  }
  const layout = defaultLayout();
  layout.widgets[0].font = 10;
  layout.widgets[0].binding = "";
  layout.widgets[0].text = "中文";
  assert.throws(() => validateLayout(layout));
  layout.widgets[0].text = "ASCII";
  validateLayout(layout);
  for (const text of ["a\nb", "a\tb", "a\rb", "\x1f", "\x7f"]) {
    layout.widgets[0].text = text;
    assert.throws(() => validateLayout(layout));
  }
  layout.widgets[0].binding = "provider_name";
  layout.widgets[0].text = "忽略的默认文字";
  validateLayout(layout);
});
test("metric tags follow the same ASCII whitelist as the C layout parser", () => {
  const layout = defaultLayout();
  for (const tag of ["has space", "汉字", "@wrong", "x\ny", "x\\y"]) {
    layout.widgets[0].metric_tag = tag;
    assert.throws(() => validateLayout(layout));
  }
  for (const tag of ["", "quota.pool-1/week:5h", "balance.CNY.total_balance"]) {
    layout.widgets[0].metric_tag = tag;
    validateLayout(layout);
  }
});
test("builtin application binds current real data while custom templates preserve stable tags", () => {
  const metrics = ["3p-5h", "3p-weekly", "gemini-5h", "gemini-weekly"].map(
    (pool, i) =>
      percent(`quota.actual_${i}`, {
        pool,
        window: pool.endsWith("5h") ? "5H" : "week",
      }),
  );
  for (const template of builtins.filter((t) => t.provider === "antigravity")) {
    const layout = materializeTemplate(template, metrics, "antigravity");
    validateLayout(layout);
    const quotaValues = layout.widgets.filter((w) => w.binding === "value_unit" && w.id !== "argon_value");
    assert.deepEqual(
      new Set(quotaValues.map((w) => w.metric_tag)),
      new Set(metrics.map((m) => m.tag)),
    );
    const argon = layout.widgets.find((w) => w.id === "argon_value");
    if (argon) assert.equal(argon.hide_when_unavailable, true);
    assert(!layout.widgets.some((w) => w.metric_tag?.startsWith("quota.3p-")));
    assert.throws(() => materializeTemplate(template, metrics, "codex"));
    const forced = materializeTemplate(template, metrics, "codex", true);
    assert.deepEqual(forced, template.layout);
    assert.notEqual(forced.widgets[0], template.layout.widgets[0]);
    const offline = materializeTemplate(template, [], "antigravity");
    assert(offline.widgets.filter((w) => w.binding === "value_unit").every((w) => w.hide_when_unavailable));
  }
  const wideTemplates = builtins.filter((t) => t.provider === "antigravity" && t.layout.width === 382);
  assert.equal(wideTemplates.length, 2);
  for (const template of wideTemplates) {
    const fields = ["provider_name", "display_name", "plan_name"].map((binding) => template.layout.widgets.find((w) => w.binding === binding)!);
    const coordinate = template.id.endsWith("-wide-column") ? "y" : "x";
    assert(fields[0][coordinate] < fields[1][coordinate] && fields[1][coordinate] < fields[2][coordinate]);
  }
  const deepseek = builtins.find((t) => t.id === "builtin-deepseek-narrow")!;
  assert.deepEqual(
    values(
      materializeTemplate(deepseek, [
        { tag: "balance.USD.total_balance", value: 12.5, unit: "USD" },
      ]),
    ),
    ["balance.USD.total_balance"],
  );
  const custom = {
    id: "my-layout",
    name: "custom",
    provider: "antigravity" as const,
    layout: copy(builtins.find((t) => t.provider === "antigravity")!.layout),
  };
  const fixed = values(custom.layout);
  assert.deepEqual(
    values(materializeTemplate(custom, metrics, "antigravity")),
    fixed,
  );
  assert.notEqual(materializeTemplate(custom, metrics), custom.layout);
});
