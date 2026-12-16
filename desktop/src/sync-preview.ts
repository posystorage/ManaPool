// A preview pass may share read-only device records across directions.
// No cached record survives the pass or enters an actual sync operation.
export class PreviewReads {
  private readonly values = new Map<string, unknown>();
  private verified = false;

  async read<T>(operation: Record<string, unknown>, fetch: () => Promise<T>): Promise<T> {
    const key = JSON.stringify(operation);
    if (this.values.has(key)) return this.values.get(key) as T;
    this.verified = false;
    const value = await fetch();
    this.values.set(key, value);
    return value;
  }

  // Push and pull run sequentially for one connection generation. A new
  // wire read, including a failed one, requires another identity check.
  async verify(check: () => Promise<void>) {
    if (this.verified) return;
    await check();
    this.verified = true;
  }
}

type PreviewInput = { deployment: string; arrangement: string };
type PreviewSource = {
  key: () => PreviewInput | undefined;
  paused: () => boolean;
  clear: (error?: unknown, keepDeployment?: boolean) => void;
  check: (current: () => boolean) => Promise<void>;
};

// Device state belongs to the connection, not to the currently visible page.
// Only changes of input invalidate an existing result. Timed rechecks leave
// eligible controls alone until a replacement result (or a failure) arrives.
export class SyncPreview {
  private readonly source: PreviewSource;
  private input?: PreviewInput;
  private sequence = 0;
  private timer?: ReturnType<typeof setTimeout>;
  private readonly interval: number;

  constructor(source: PreviewSource, interval = 60_000) {
    this.source = source;
    this.interval = interval;
  }

  suspend() {
    ++this.sequence;
    clearTimeout(this.timer);
    this.input = undefined;
  }

  update(force = false) {
    let next: PreviewInput | undefined;
    try {
      next = this.source.key();
    } catch (error) {
      this.suspend();
      this.source.clear(error);
      return;
    }
    const sameAccounts = !force && next?.deployment === this.input?.deployment;
    if (sameAccounts && next?.arrangement === this.input?.arrangement) return;
    this.suspend();
    this.input = next;
    this.source.clear(undefined, sameAccounts);
    if (next !== undefined) this.schedule(250);
  }

  private schedule(delay: number) {
    const sequence = this.sequence;
    const current = () => this.sequence === sequence;
    this.timer = setTimeout(async () => {
      if (!current()) return;
      if (this.source.paused()) {
        this.schedule(500);
        return;
      }
      try {
        await this.source.check(current);
      } catch (error) {
        if (current()) this.source.clear(error);
      } finally {
        if (current()) this.schedule(this.interval);
      }
    }, delay);
  }
}
