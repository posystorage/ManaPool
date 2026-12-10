import type { WizardDraft, WizardOAuthMode } from './wizard.ts';

export type WizardOAuthStart = {
  session: string;
  mode: WizardOAuthMode;
  loginUrl?: string;
  userCode?: string;
};

type Hooks = {
  oauthStart(draft: WizardDraft): Promise<WizardOAuthStart>;
  oauthFinish(session: string, callback?: string): Promise<any>;
  oauthCancel(session: string): Promise<void>;
};
/** Keep the browser session bound to its draft across delayed IPC and cancellation. */
export function wizardAuthorization(hooks: Hooks) {
  const generations = new WeakMap<WizardDraft, number>();
  const starting = new WeakSet<WizardDraft>();
  const cancelling = new WeakSet<WizardDraft>();
  const checking = new WeakMap<WizardDraft, Promise<boolean | undefined>>();
  const generation = (draft: WizardDraft) => generations.get(draft) ?? 0;
  const clear = (draft: WizardDraft) => {
    draft.session = undefined; draft.loginUrl = undefined; draft.userCode = undefined;
    draft.oauthMode = undefined; draft.oauthComplete = undefined;
    draft.oauthCallbackReceived = undefined; draft.callback = undefined;
    draft.tested = false;
  };
  async function cancel(draft: WizardDraft) {
    generations.set(draft, generation(draft) + 1);
    cancelling.add(draft);
    if (draft.session) await hooks.oauthCancel(draft.session);
    clear(draft);
    cancelling.delete(draft);
  }
  async function check(draft: WizardDraft, input?: string): Promise<boolean | undefined> {
    if (cancelling.has(draft)) return;
    const session = draft.session;
    if (!session) throw Error('请先开始浏览器授权');
    if (draft.oauthComplete) return true;
    const callback = draft.oauthMode === 'device' ? undefined : input;
    const version = generation(draft);
    const current = () => generation(draft) === version && draft.session === session;
    let result;
    try {
      result = await hooks.oauthFinish(session, callback);
    } catch (error) {
      if (!current()) return;
      if (/OAUTH_SESSION|PROVIDER_LOGIN_SESSION|OAUTH_EXPIRED/.test(String(error))) {
        await cancel(draft);
        throw Error('授权会话已结束，请重新开始授权');
      }
      throw error;
    }
    if (!current()) return;
    if (result.state === 'error') {
      await cancel(draft);
      const code = String(result.error);
      if (/EXPIRED|TIMEOUT/.test(code)) throw Error('授权已超时，请重新开始授权');
      if (/OAUTH_NETWORK|OAUTH_EXCHANGE_REJECTED|OAUTH_RESPONSE|OAUTH_ACCESS_TOKEN/.test(code)) {
        throw Error('已收到授权回调，但平台令牌交换未完成，请重新开始授权');
      }
      throw Error('授权失败或已取消，请重新开始授权');
    }
    if (callback || result.callback_received === true) {
      draft.oauthCallbackReceived = true;
      draft.callback = undefined;
    }
    if (result.state !== 'complete') return false;
    draft.oauthComplete = true;
    draft.callback = undefined;
    if (draft.account && typeof result.identity_hint === 'string' && result.identity_hint)
      draft.account.account_name = result.identity_hint;
    return true;
  }
  function requestStatus(draft: WizardDraft, callback?: string): Promise<boolean | undefined> {
    const active = checking.get(draft);
    if (active) {
      if (!callback) return active;
      const version = generation(draft);
      return active.catch(() => undefined).then(() => {
        if (generation(draft) === version && draft.session && !draft.oauthComplete)
          return requestStatus(draft, callback);
        return draft.oauthComplete;
      });
    }
    const pending = check(draft, callback).finally(() => checking.delete(draft));
    checking.set(draft, pending);
    return pending;
  }
  return {
    canPoll: (draft: WizardDraft) => !!draft.session && !draft.oauthComplete && !cancelling.has(draft) &&
      (draft.oauthMode !== 'manual' || !!draft.oauthCallbackReceived),
    async start(draft: WizardDraft) {
      if (starting.has(draft) || draft.session) return;
      const version = generation(draft);
      starting.add(draft);
      try {
        const start = await hooks.oauthStart(draft);
        draft.session = start.session;
        draft.oauthMode = start.mode;
        draft.loginUrl = start.loginUrl;
        draft.userCode = start.userCode;
        if (generation(draft) !== version) {
          await cancel(draft);
        }
      } finally { starting.delete(draft); }
    },
    cancel,
    check: requestStatus,
  };
}
