// Generated from shared/render/device-card-defaults.json.
import type { Layout } from "./model.ts";

export const deviceCardGeometry = {
  "schema": "aqm.card/v3",
  "side": {
    "width": 186,
    "height": 211
  },
  "stack": {
    "width": 382,
    "height": 101
  },
  "page": {
    "width": 400,
    "height": 300
  },
  "border": 1,
  "home": {
    "left": 8,
    "top": 42,
    "sideGap": 8,
    "stackGap": 7
  }
} as const;

export const deviceCardLayouts = {
  deepseek: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "balance_label", "type": "text", "x": 10, "y": 92, "width": 166, "height": 20, "font": 14, "text": "可用余额", "binding": ""},
        {"id": "balance", "type": "value", "x": 10, "y": 115, "width": 166, "height": 32, "font": 24, "text": "", "binding": "value_unit", "metric_tag": "aqm:balance:total"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "balance_label", "type": "text", "x": 155, "y": 19, "width": 213, "height": 20, "font": 14, "text": "可用余额", "binding": ""},
        {"id": "balance", "type": "value", "x": 155, "y": 43, "width": 213, "height": 32, "font": 24, "text": "", "binding": "value_unit", "metric_tag": "aqm:balance:total"},
      ],
    },
  },
  codex: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 10, "y": 64, "width": 166, "height": 20, "font": 14, "text": "主要窗口", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 10, "y": 84, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "general.primary_window"},
        {"id": "q0_bar", "type": "bar", "x": 10, "y": 109, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "general.primary_window"},
        {"id": "q0_reset", "type": "text", "x": 10, "y": 116, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "general.primary_window"},
        {"id": "q1_label", "type": "text", "x": 10, "y": 136, "width": 166, "height": 20, "font": 14, "text": "次要窗口", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 10, "y": 156, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "general.secondary_window"},
        {"id": "q1_bar", "type": "bar", "x": 10, "y": 181, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "general.secondary_window"},
        {"id": "q1_reset", "type": "text", "x": 10, "y": 188, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "general.secondary_window"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 153, "y": 21, "width": 105, "height": 20, "font": 14, "text": "主要窗口", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 153, "y": 41, "width": 105, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "general.primary_window"},
        {"id": "q0_bar", "type": "bar", "x": 153, "y": 66, "width": 105, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "general.primary_window"},
        {"id": "q0_reset", "type": "text", "x": 153, "y": 75, "width": 105, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "general.primary_window"},
        {"id": "q1_label", "type": "text", "x": 266, "y": 21, "width": 106, "height": 20, "font": 14, "text": "次要窗口", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 266, "y": 41, "width": 106, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "general.secondary_window"},
        {"id": "q1_bar", "type": "bar", "x": 266, "y": 66, "width": 106, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "general.secondary_window"},
        {"id": "q1_reset", "type": "text", "x": 266, "y": 75, "width": 106, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "general.secondary_window"},
      ],
    },
  },
  claude: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 10, "y": 64, "width": 166, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 10, "y": 84, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "five_hour"},
        {"id": "q0_bar", "type": "bar", "x": 10, "y": 109, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "five_hour"},
        {"id": "q0_reset", "type": "text", "x": 10, "y": 116, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "five_hour"},
        {"id": "q1_label", "type": "text", "x": 10, "y": 136, "width": 166, "height": 20, "font": 14, "text": "每周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 10, "y": 156, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "seven_day"},
        {"id": "q1_bar", "type": "bar", "x": 10, "y": 181, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "seven_day"},
        {"id": "q1_reset", "type": "text", "x": 10, "y": 188, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "seven_day"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 153, "y": 21, "width": 105, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 153, "y": 41, "width": 105, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "five_hour"},
        {"id": "q0_bar", "type": "bar", "x": 153, "y": 66, "width": 105, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "five_hour"},
        {"id": "q0_reset", "type": "text", "x": 153, "y": 75, "width": 105, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "five_hour"},
        {"id": "q1_label", "type": "text", "x": 266, "y": 21, "width": 106, "height": 20, "font": 14, "text": "每周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 266, "y": 41, "width": 106, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "seven_day"},
        {"id": "q1_bar", "type": "bar", "x": 266, "y": 66, "width": 106, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "seven_day"},
        {"id": "q1_reset", "type": "text", "x": 266, "y": 75, "width": 106, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "seven_day"},
      ],
    },
  },
  antigravity: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 10, "y": 60, "width": 121, "height": 18, "font": 12, "text": "Gemini 5H", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 133, "y": 60, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "quota.gemini-5h"},
        {"id": "q0_bar", "type": "bar", "x": 111, "y": 84, "width": 65, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "quota.gemini-5h"},
        {"id": "q0_reset", "type": "text", "x": 10, "y": 78, "width": 97, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "quota.gemini-5h"},
        {"id": "q1_label", "type": "text", "x": 10, "y": 97, "width": 121, "height": 18, "font": 12, "text": "Gemini 周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 133, "y": 97, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "quota.gemini-weekly"},
        {"id": "q1_bar", "type": "bar", "x": 111, "y": 121, "width": 65, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "quota.gemini-weekly"},
        {"id": "q1_reset", "type": "text", "x": 10, "y": 115, "width": 97, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "quota.gemini-weekly"},
        {"id": "q2_label", "type": "text", "x": 10, "y": 134, "width": 121, "height": 18, "font": 12, "text": "Claude 5H", "binding": ""},
        {"id": "q2_value", "type": "value", "x": 133, "y": 134, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q2_bar", "type": "bar", "x": 111, "y": 158, "width": 65, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q2_reset", "type": "text", "x": 10, "y": 152, "width": 97, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q3_label", "type": "text", "x": 10, "y": 171, "width": 121, "height": 18, "font": 12, "text": "Claude 周", "binding": ""},
        {"id": "q3_value", "type": "value", "x": 133, "y": 171, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "aqm:antigravity:claude-week"},
        {"id": "q3_bar", "type": "bar", "x": 111, "y": 195, "width": 65, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:antigravity:claude-week"},
        {"id": "q3_reset", "type": "text", "x": 10, "y": 189, "width": 97, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:antigravity:claude-week"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 153, "y": 7, "width": 61, "height": 18, "font": 12, "text": "Gemini 5H", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 216, "y": 7, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "quota.gemini-5h"},
        {"id": "q0_bar", "type": "bar", "x": 228, "y": 31, "width": 31, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "quota.gemini-5h"},
        {"id": "q0_reset", "type": "text", "x": 153, "y": 25, "width": 71, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "quota.gemini-5h"},
        {"id": "q1_label", "type": "text", "x": 153, "y": 54, "width": 61, "height": 18, "font": 12, "text": "Gemini 周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 216, "y": 54, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "quota.gemini-weekly"},
        {"id": "q1_bar", "type": "bar", "x": 228, "y": 78, "width": 31, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "quota.gemini-weekly"},
        {"id": "q1_reset", "type": "text", "x": 153, "y": 72, "width": 71, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "quota.gemini-weekly"},
        {"id": "q2_label", "type": "text", "x": 265, "y": 7, "width": 61, "height": 18, "font": 12, "text": "Claude 5H", "binding": ""},
        {"id": "q2_value", "type": "value", "x": 328, "y": 7, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q2_bar", "type": "bar", "x": 340, "y": 31, "width": 31, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q2_reset", "type": "text", "x": 265, "y": 25, "width": 71, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:antigravity:claude-5h"},
        {"id": "q3_label", "type": "text", "x": 265, "y": 54, "width": 61, "height": 18, "font": 12, "text": "Claude 周", "binding": ""},
        {"id": "q3_value", "type": "value", "x": 328, "y": 54, "width": 43, "height": 18, "font": 12, "text": "", "binding": "value_unit", "metric_tag": "aqm:antigravity:claude-week"},
        {"id": "q3_bar", "type": "bar", "x": 340, "y": 78, "width": 31, "height": 5, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:antigravity:claude-week"},
        {"id": "q3_reset", "type": "text", "x": 265, "y": 72, "width": 71, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:antigravity:claude-week"},
      ],
    },
  },
  kimi_code: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 10, "y": 64, "width": 166, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 10, "y": 84, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "window.18000"},
        {"id": "q0_bar", "type": "bar", "x": 10, "y": 109, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "window.18000"},
        {"id": "q0_reset", "type": "text", "x": 10, "y": 116, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "window.18000"},
        {"id": "q1_label", "type": "text", "x": 10, "y": 136, "width": 166, "height": 20, "font": 14, "text": "订阅额度", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 10, "y": 156, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "usage"},
        {"id": "q1_bar", "type": "bar", "x": 10, "y": 181, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "usage"},
        {"id": "q1_reset", "type": "text", "x": 10, "y": 188, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "usage"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 153, "y": 21, "width": 105, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 153, "y": 41, "width": 105, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "window.18000"},
        {"id": "q0_bar", "type": "bar", "x": 153, "y": 66, "width": 105, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "window.18000"},
        {"id": "q0_reset", "type": "text", "x": 153, "y": 75, "width": 105, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "window.18000"},
        {"id": "q1_label", "type": "text", "x": 266, "y": 21, "width": 106, "height": 20, "font": 14, "text": "订阅额度", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 266, "y": 41, "width": 106, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "usage"},
        {"id": "q1_bar", "type": "bar", "x": 266, "y": 66, "width": 106, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "usage"},
        {"id": "q1_reset", "type": "text", "x": 266, "y": 75, "width": 106, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "usage"},
      ],
    },
  },
  glm_coding_plan: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 10, "y": 64, "width": 166, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 10, "y": 84, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "aqm:glm:5h"},
        {"id": "q0_bar", "type": "bar", "x": 10, "y": 109, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:glm:5h"},
        {"id": "q0_reset", "type": "text", "x": 10, "y": 116, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:glm:5h"},
        {"id": "q1_label", "type": "text", "x": 10, "y": 136, "width": 166, "height": 20, "font": 14, "text": "每周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 10, "y": 156, "width": 166, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "aqm:glm:week"},
        {"id": "q1_bar", "type": "bar", "x": 10, "y": 181, "width": 166, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:glm:week"},
        {"id": "q1_reset", "type": "text", "x": 10, "y": 188, "width": 166, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:glm:week"},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "q0_label", "type": "text", "x": 153, "y": 21, "width": 105, "height": 20, "font": 14, "text": "5 小时", "binding": ""},
        {"id": "q0_value", "type": "value", "x": 153, "y": 41, "width": 105, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "aqm:glm:5h"},
        {"id": "q0_bar", "type": "bar", "x": 153, "y": 66, "width": 105, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:glm:5h"},
        {"id": "q0_reset", "type": "text", "x": 153, "y": 75, "width": 105, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:glm:5h"},
        {"id": "q1_label", "type": "text", "x": 266, "y": 21, "width": 106, "height": 20, "font": 14, "text": "每周", "binding": ""},
        {"id": "q1_value", "type": "value", "x": 266, "y": 41, "width": 106, "height": 24, "font": 18, "text": "", "binding": "value_unit", "metric_tag": "aqm:glm:week"},
        {"id": "q1_bar", "type": "bar", "x": 266, "y": 66, "width": 106, "height": 6, "font": 10, "text": "", "binding": "remaining_percent", "metric_tag": "aqm:glm:week"},
        {"id": "q1_reset", "type": "text", "x": 266, "y": 75, "width": 106, "height": 18, "font": 12, "text": "", "binding": "reset_in", "metric_tag": "aqm:glm:week"},
      ],
    },
  },
  fallback: {
    side: {
      schema: "aqm.card/v3", width: 186, height: 211,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 9, "width": 155, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 35, "width": 104, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 117, "y": 36, "width": 59, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 10, "y": 57, "width": 166, "height": 1, "font": 10, "text": "", "binding": ""},
        {"id": "waiting", "type": "text", "x": 10, "y": 116, "width": 166, "height": 20, "font": 14, "text": "等待查询", "binding": ""},
      ],
    },
    stack: {
      schema: "aqm.card/v3", width: 382, height: 101,
      widgets: [
        {"id": "provider", "type": "text", "x": 18, "y": 15, "width": 119, "height": 24, "font": 18, "text": "", "binding": "provider_name"},
        {"id": "identity", "type": "text", "x": 10, "y": 44, "width": 127, "height": 18, "font": 12, "text": "", "binding": "display_name"},
        {"id": "plan", "type": "badge", "x": 10, "y": 68, "width": 92, "height": 16, "font": 10, "text": "", "binding": "plan_name"},
        {"id": "divider", "type": "line", "x": 141, "y": 12, "width": 1, "height": 77, "font": 10, "text": "", "binding": ""},
        {"id": "waiting", "type": "text", "x": 155, "y": 41, "width": 213, "height": 20, "font": 14, "text": "等待查询", "binding": ""},
      ],
    },
  },
} satisfies Record<string, Record<"side" | "stack", Layout>>;

export const deviceProviderLayouts = {
  "deepseek": "deepseek",
  "codex": "codex",
  "claude": "claude",
  "antigravity": "antigravity",
  "newapi": "deepseek",
  "sub2api": "deepseek",
  "kimi-code": "kimi_code",
  "kimi-api": "deepseek",
  "glm-coding-plan": "glm_coding_plan",
  "fallback": "fallback"
} as const;
