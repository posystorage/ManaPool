import type { Account } from "./accounts";
import { supportsDevice } from "./model";
import { defaultDeployment } from "./model/providers";
import { brandName } from "./overview";
import { emitAppEvent } from "./app-events";

export function mountHomeArrangement(root: HTMLElement, h: {
  accounts: () => Account[];
  message: (text: string, error?: boolean) => void;
}) {
  const el = <T extends HTMLElement = HTMLElement>(selector: string) => root.querySelector<T>(selector)!;
  let order: string[] = [];
  let deviceOrderKey = "";
  try {
    const stored = JSON.parse(localStorage.getItem("aqm.device-order") || "[]");
    if (Array.isArray(stored))
      order = stored.filter((id): id is string => typeof id === "string");
  } catch {
    /* Start with account order if local preferences were malformed. */
  }
  const home = {
    left: localStorage.getItem("aqm.home-left") || "",
    right: localStorage.getItem("aqm.home-right") || "",
  };
  for (const side of ["left", "right"] as const)
    el<HTMLSelectElement>("#home-" + side).onchange = (event) => {
      const select = event.currentTarget as HTMLSelectElement;
      const selected = select.value;
      if (selected && selected === home[side === "left" ? "right" : "left"]) {
        select.value = home[side];
        h.message("主页两个位置请选择不同账号", true);
        return;
      }
      home[side] = selected;
      localStorage.setItem("aqm.home-" + side, home[side]);
      select.querySelector("[data-unavailable-choice]")?.remove();
      emitAppEvent("aqm-config");
    };
  function update() {
    const all = h.accounts();
    order = [
      ...order.filter((id) => all.some((a) => a.id === id)),
      ...all.filter((a) => !order.includes(a.id)).map((a) => a.id),
    ];
    const deployed = order
      .map((id) => all.find((a) => a.id === id)!)
      .filter((a) => supportsDevice(a.provider) && (a.deploy_enabled ?? defaultDeployment(a.provider)));
    const deviceAccounts = deployed.map((a) => {
      const provider = brandName(a.provider);
      return {
        id: a.id,
        enabled: a.enabled !== false,
        name: [provider, a.account_name].filter(Boolean).join(" · "),
        label: [provider, a.remark || a.account_name].filter(Boolean).join(" · "),
      };
    });
    const nextOrderKey = JSON.stringify(deviceAccounts);
    const orderChanged = deviceOrderKey !== nextOrderKey;
    if (orderChanged) {
      deviceOrderKey = nextOrderKey;
      const orderList = el("#device-account-order");
      orderList.replaceChildren();
      if (!deviceAccounts.length) {
        const notice = document.createElement("p");
        notice.className = "device-arrangement-note";
        notice.textContent = "当前没有可安排的账号。请在账号管理中确认是否纳入本设备同步。";
        orderList.append(notice);
      }
      deviceAccounts.forEach((a, index) => {
        const row = document.createElement("div");
        row.className = "studio-order-row";
        const label = document.createElement("span");
        label.textContent = `${index + 1}. ${a.label}${a.enabled ? "" : " · 已停用"}`;
        label.title = a.name;
        row.append(label);
        for (const delta of [-1, 1]) {
          const button = document.createElement("button");
          button.type = "button";
          button.textContent = delta < 0 ? "上移" : "下移";
          button.setAttribute("aria-label", `${button.textContent} ${a.label}`);
          button.disabled = index + delta < 0 || index + delta >= deviceAccounts.length;
          button.onclick = () => {
            const nextIndex = index + delta;
            const i = order.indexOf(a.id),
              j = order.indexOf(deviceAccounts[nextIndex].id);
            [order[i], order[j]] = [order[j], order[i]];
            localStorage.setItem("aqm.device-order", JSON.stringify(order));
            update();
            emitAppEvent("aqm-config");
            const buttons = orderList.children[nextIndex]?.querySelectorAll<HTMLButtonElement>("button:not(:disabled)");
            const matching = Array.from(buttons ?? []).find(item => item.textContent === button.textContent);
            (matching ?? buttons?.[0])?.focus();
          };
          row.append(button);
        }
        orderList.append(row);
      });
    }
    const options = deviceAccounts.filter(account => account.enabled);
    for (const side of ["left", "right"] as const) {
      if (home[side] && !all.some((account) => account.id === home[side])) {
        home[side] = "";
        localStorage.setItem("aqm.home-" + side, "");
      }
      const select = el<HTMLSelectElement>("#home-" + side);
      const unavailable = home[side] && !options.some(account => account.id === home[side]) ? home[side] : "";
      const priorUnavailable = select.querySelector<HTMLOptionElement>("[data-unavailable-choice]");
      if (orderChanged || (priorUnavailable?.value ?? "") !== unavailable) {
        select.replaceChildren(
          new Option("自动选择", ""),
          ...options.map((a) => new Option(a.label, a.id)),
        );
        if (unavailable) {
          const option = new Option("", unavailable);
          option.dataset.unavailableChoice = "";
          option.disabled = true;
          select.add(option);
        }
      }
      const unavailableOption = select.querySelector<HTMLOptionElement>("[data-unavailable-choice]");
      const selectedAccount = all.find(account => account.id === unavailable);
      if (unavailableOption && selectedAccount)
        unavailableOption.text = `${selectedAccount.remark || selectedAccount.account_name || "原选账号"} · 暂不可用，设备将自动选择`;
      if (select.value !== home[side]) select.value = home[side];
    }
  }
  return {
    update,
    display: () => {
      const deployed = new Map(h.accounts()
        .filter(account => supportsDevice(account.provider) && (account.deploy_enabled ?? defaultDeployment(account.provider)))
        .map(account => [account.id, account]));
      const slot = (id: string) => {
        const account = deployed.get(id);
        return account && account.enabled !== false ? id : null;
      };
      return {
        order: order.filter(id => deployed.has(id)),
        home_left: slot(home.left),
        home_right: slot(home.right),
      };
    },
    mergeDisplay: (value: {
      order?: string[];
      home_left?: string | null;
      home_right?: string | null;
    }) => {
      if (value.order) order = value.order;
      home.left = value.home_left || "";
      home.right = value.home_right || "";
      localStorage.setItem("aqm.device-order", JSON.stringify(order));
      localStorage.setItem("aqm.home-left", home.left);
      localStorage.setItem("aqm.home-right", home.right);
      update();
    },
  };
}
