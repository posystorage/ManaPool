import { copy, validateLayout, type Layout } from "./model.ts";
import { deviceCardGeometry, deviceDefaultLayout } from "./device-card-defaults.ts";

export type LayoutMode = "side" | "stack";
export type DeviceLayouts = { schema: "aqm.layouts/v1"; side: Layout; stack: Layout };

export function validateDeviceLayouts(value: unknown): asserts value is DeviceLayouts {
  if (!value || typeof value !== "object" || Array.isArray(value)) throw Error("双布局格式错误");
  const pair = value as DeviceLayouts;
  if (Object.keys(pair).sort().join(",") !== "schema,side,stack" || pair.schema !== "aqm.layouts/v1") throw Error("双布局格式错误");
  validateLayout(pair.side);
  validateLayout(pair.stack);
  if (pair.side.schema !== deviceCardGeometry.schema || pair.side.width !== deviceCardGeometry.side.width || pair.side.height !== deviceCardGeometry.side.height ||
      pair.stack.schema !== deviceCardGeometry.schema || pair.stack.width !== deviceCardGeometry.stack.width || pair.stack.height !== deviceCardGeometry.stack.height) throw Error("双布局尺寸错误");
}

export function resolveDraftLayouts(provider: string, draft: { cardLayouts?: Partial<Record<LayoutMode, Layout>> }): DeviceLayouts {
  const pair: DeviceLayouts = {
    schema: "aqm.layouts/v1",
    side: copy(draft.cardLayouts?.side ?? deviceDefaultLayout(provider, false)),
    stack: copy(draft.cardLayouts?.stack ?? deviceDefaultLayout(provider, true)),
  };
  validateDeviceLayouts(pair);
  return pair;
}
