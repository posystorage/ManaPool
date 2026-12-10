export type RefreshSettings = { enabled: boolean; seconds: number; accounts: Record<string, { mode: 'follow' | 'custom' | 'off'; seconds: number }> };
export const defaultRefresh = (): RefreshSettings => ({ enabled: true, seconds: 300, accounts: {} });
export function refreshSettings(value: unknown): RefreshSettings {
  const v = value as Partial<RefreshSettings> | null;
  const seconds = (n: unknown) => typeof n === 'number' && Number.isInteger(n) && n >= 30 && n <= 1800 ? n : 300;
  const accounts: RefreshSettings['accounts'] = {};
  for (const [id, entry] of Object.entries(v?.accounts ?? {})) if (entry && ['follow', 'custom', 'off'].includes(entry.mode)) accounts[id] = { mode: entry.mode, seconds: seconds(entry.seconds) };
  return { enabled: v?.enabled !== false, seconds: seconds(v?.seconds), accounts };
}
export function refreshSeconds(settings: RefreshSettings, id: string): number | null {
  if (!settings.enabled) return null;
  const own = settings.accounts[id];
  if (own?.mode === 'off') return null;
  if (own?.mode === 'custom') return own.seconds;
  return settings.seconds;
}
// All desktop live requests share this gate. Background work never queues behind
// a manual request and repeated clicks cannot create a growing request backlog.
let querying = false;
export async function exclusiveQuery<T>(run: () => Promise<T>): Promise<T> {
  if (querying) throw Error('桌面正在查询，请等待当前查询完成');
  querying = true;
  try { return await run(); } finally { querying = false; }
}
export class RefreshScheduler {
  private states = new Map<string, { interval: number; due: number; failures: number }>();
  private running = false;
  private query: (id: string) => Promise<boolean>;
  private now: () => number;
  constructor(query: (id: string) => Promise<boolean>, now = () => Date.now()) { this.query = query; this.now = now; }
  configure(ids: string[], settings: RefreshSettings) {
    const wanted = new Set(ids);
    for (const id of this.states.keys()) if (!wanted.has(id) || refreshSeconds(settings, id) === null) this.states.delete(id);
    for (const id of ids) {
      const seconds = refreshSeconds(settings, id);
      if (seconds === null) continue;
      const interval = seconds * 1000;
      if (this.states.get(id)?.interval !== interval) this.states.set(id, { interval, due: this.now() + interval, failures: 0 });
    }
  }
  defer(id: string) {
    const state = this.states.get(id);
    if (state) { state.due = this.now() + state.interval; state.failures = 0; }
  }
  async tick(online = true) {
    if (this.running || querying || !online) return;
    const item = [...this.states].filter(([, s]) => s.due <= this.now()).sort((a, b) => a[1].due - b[1].due)[0];
    if (!item) return;
    const [id, state] = item;
    this.running = true;
    let success = false;
    try { success = await exclusiveQuery(() => this.query(id)); } catch { /* a failed request keeps its last successful value */ }
    finally {
      if (this.states.get(id) === state) {
        state.failures = success ? 0 : Math.min(state.failures + 1, 6);
        state.due = this.now() + Math.min(1800000, state.interval * 2 ** state.failures);
      }
      this.running = false;
    }
  }
}
