import type { Account, Draft } from "./accounts";
import type { CredentialStatus } from "./credential-ownership";
import { supportsDevice } from "./model";
import { defaultDeployment, deliveryFor } from "./model/providers";
import { brandName, planTag } from "./overview";
import { credentialLabel } from "./credential-label";
import { icon } from "./skins/icons";
import "./account-list.css";

export function accountDisplayName(account: Account) {
  return account.remark || account.account_name || "未命名账号";
}

export function renderAccountList(root: HTMLElement, accounts: Account[], options: {
  selected: string;
  drafts: Record<string, Draft>;
  query: string;
  auth?: (id: string) => CredentialStatus | undefined;
}) {
  const terms = options.query.trim().toLocaleLowerCase().split(/\s+/).filter(Boolean);
  const matching = accounts.map(account => ({
    account,
    brand: brandName(account.provider),
    plan: planTag(account.provider, options.drafts[account.id]?.subscription?.plan ?? ""),
  })).filter(({ account, brand, plan }) => {
    const searchable = [account.account_name, account.remark, brand, plan].join(" ").toLocaleLowerCase();
    return terms.every(term => searchable.includes(term));
  });
  const focused = root.contains(document.activeElement) ? (document.activeElement as HTMLElement).dataset.account : undefined;
  const buttons = matching.map(({ account, brand, plan }) => {
    const button = document.createElement("button");
    button.type = "button";
    button.dataset.account = account.id;
    button.classList.toggle("active", account.id === options.selected);
    const name = document.createElement("span");
    name.textContent = accountDisplayName(account);
    name.title = name.textContent;
    const identity = document.createElement("small");
    identity.textContent = [brand, plan, account.remark && account.account_name].filter(Boolean).join(" · ");
    identity.title = identity.textContent;
    const badges = document.createElement("span");
    badges.className = "account-list-badges";
    const canDeploy = supportsDevice(account.provider);
    const deployment = document.createElement("span");
    const selected = canDeploy && (account.deploy_enabled ?? defaultDeployment(account.provider));
    deployment.textContent = !canDeploy ? "仅桌面" : selected ? "已选下发" : "未选下发";
    badges.append(deployment);
    if (selected) {
      const mode = document.createElement("span");
      mode.textContent = { snapshot: "额度快照", access: "访问令牌查询", direct: "独立查询" }[
        deliveryFor(account.provider, options.drafts[account.id]?.delivery)
      ];
      badges.append(mode);
    }
    const label = credentialLabel(account, options.auth?.(account.id));
    if (label) {
      const renewal = document.createElement("span");
      renewal.textContent = label;
      badges.append(renewal);
    }
    button.insertAdjacentHTML("afterbegin", icon(account.provider));
    button.append(name, identity, badges);
    return button;
  });
  root.replaceChildren(...buttons);
  if (focused) root.querySelector<HTMLElement>(`[data-account="${CSS.escape(focused)}"]`)?.focus({ preventScroll: true });
  return matching.length;
}
