import { invoke } from "@tauri-apps/api/core";
export type Device = { path: string; serial: string; name: string };
export type LanCandidate = { device_id: string; host: string };
let pendingLanDiscovery: Promise<LanCandidate[]> | undefined;
export function discoverLanDevices(): Promise<LanCandidate[]> {
  pendingLanDiscovery ??= invoke<LanCandidate[]>("lan_discover").finally(() => {
    pendingLanDiscovery = undefined;
  });
  return pendingLanDiscovery;
}
export const desktop = Boolean(
  (window as unknown as Record<string, unknown>).__TAURI_INTERNALS__,
);
export async function discover(): Promise<Device[]> {
  return desktop ? invoke("devices") : [];
}
export async function request(
  path: string,
  body: Record<string, unknown>,
  expectedDeviceId?: string,
  probe = false,
): Promise<any> {
  if (!path) throw new Error("请先连接 HID 或已配对的局域网设备");
  const lan = path.startsWith("lan://") ? path.slice(6).split("@") : null;
  if (expectedDeviceId && lan && lan[0] !== expectedDeviceId) throw new Error("DEVICE_ID_MISMATCH");
  const response = lan
    ? await invoke<any>("lan_request", {
        deviceId: lan[0],
        host: lan[1],
        request: body,
        ...(probe ? { probe: true } : {}),
      })
    : await invoke<any>("device_request", { path, request: body, expectedDeviceId });
  if (!response.ok) throw new Error(response.error ?? "设备拒绝请求");
  return response.result;
}

const transientReadErrors = new Set([
  'HID_ACK_TIMEOUT', 'HID_READ_FAILED', 'DEVICE_TIMEOUT', 'QUERY_BUSY',
  'LAN_BUSY', 'LAN_OFFLINE', 'LAN_RESPONSE', 'LAN_REQUEST_BODY_TIMEOUT',
  'LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY',
]);

export function transientDeviceReadError(error: unknown) {
  const code = error instanceof Error ? error.message : String(error);
  return transientReadErrors.has(code);
}
