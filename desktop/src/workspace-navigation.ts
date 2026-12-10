export const pageNames = {
  dashboard: "总览", accounts: "账号管理", account: "账号管理",
  templates: "卡片模板", devices: "设备管理", settings: "设置与诊断", logs: "运行记录", about: "关于",
} as const;

export type WorkspaceRoute = { page: keyof typeof pageNames; account?: string; tab?: string };

export function sameWorkspacePage(a: WorkspaceRoute, b: WorkspaceRoute) {
  return a.page === b.page && a.account === b.account;
}

export function workspaceHistory() {
  let current: WorkspaceRoute = { page: "dashboard" };
  const previous: WorkspaceRoute[] = [];
  return {
    get current() { return current; },
    get canGoBack() { return previous.length > 0; },
    visit(next: WorkspaceRoute) {
      if (!sameWorkspacePage(current, next)) previous.push(current);
      current = next;
    },
    back() {
      const next = previous.pop();
      if (next) current = next;
    },
    up(parent: WorkspaceRoute) {
      for (let index = previous.length - 1; index >= 0; index--) {
        if (sameWorkspacePage(previous[index], parent)) {
          previous.length = index;
          break;
        }
      }
      current = parent;
    },
    reconcile(available: (route: WorkspaceRoute) => boolean, fallback: WorkspaceRoute) {
      const valid = previous.filter(available);
      previous.length = 0;
      for (const route of valid) {
        const last = previous.at(-1);
        if (last && sameWorkspacePage(last, route)) previous[previous.length - 1] = route;
        else previous.push(route);
      }
      if (!available(current)) current = fallback;
      const last = previous.at(-1);
      if (last && sameWorkspacePage(last, current)) previous.pop();
    },
  };
}
