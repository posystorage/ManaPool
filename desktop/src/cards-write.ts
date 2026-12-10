import { validateDeviceLayouts, type DeviceLayouts } from "./device-layouts.ts";
import { canonical } from "./sync-state.ts";

type Request = (path: string, body: Record<string, unknown>) => Promise<any>;

export async function saveDeviceCards(
  request: Request, path: string, id: string, value: DeviceLayouts,
  expected: number | undefined, current: () => boolean,
): Promise<number> {
  const checkCurrent = () => {
    if (!current()) throw Error("设备或账号已变化；请重新读取确认结果");
  };
  if (expected === undefined) {
    const existing = await request(path, { op: "cards.get", id });
    checkCurrent();
    if (!Number.isSafeInteger(existing.revision) || existing.revision < 0) throw Error("设备返回的布局版本无效");
    expected = existing.revision;
  }
  try {
    const saved = await request(path, { op: "cards.put", id, revision: expected, value });
    checkCurrent();
    if (!Number.isSafeInteger(saved?.revision) || saved.revision < 1) throw Error("INVALID_CARD_LAYOUT_ACK");
    return saved.revision;
  } catch (error) {
    const code = error instanceof Error ? error.message : String(error);
    if (!current() || !/^(?:HID_|LAN_(?:UNCERTAIN_RESULT|RESPONSE|OFFLINE)|DEVICE_TIMEOUT|RESPONSE_TOO_LARGE|INVALID_CARD_LAYOUT_ACK)/.test(code)) throw error;
    const verified = await request(path, { op: "cards.get", id }).catch(() => undefined);
    checkCurrent();
    if (verified?.value && Number.isSafeInteger(verified.revision) && verified.revision >= 1) {
      validateDeviceLayouts(verified.value);
      if (canonical(verified.value) === canonical(value)) return verified.revision;
    }
    throw error;
  }
}
