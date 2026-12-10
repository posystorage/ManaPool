import type { Account } from './accounts.ts';

export function maskDeviceAccountName(name: string): string {
  const value = name.trim();
  const email = /^([^@\s]+)@([^@\s]+\.[^@\s.]+)$/u.exec(value);
  if (email) {
    const user = [...email[1]];
    const masked = user.length === 1
      ? '*'
      : `${user[0]}${'*'.repeat(Math.max(1, user.length - 2))}${user.at(-1)}`;
    const display = `${masked}@${email[2]}`;
    // Two-character usernames grow by one byte when the mask is inserted.
    return new TextEncoder().encode(display).length <= 192 ? display : `${user[0]}*@${email[2]}`;
  }

  if (!/^\+?[\d ().-]+$/.test(value)) return name;
  const compact = value.replace(/[ ().-]/g, '');
  const mobile = /^(?:\+86|0086)?(1[3-9]\d{9})$/.exec(compact);
  const international = /^\+\d{8,15}$/.test(compact);
  if (!mobile && !international) return name;

  const digits = compact.replace(/^\+/, '');
  const firstHidden = mobile ? digits.length - 8 : Math.floor((digits.length - 4) / 2);
  let index = 0;
  return value.replace(/\d/g, digit => {
    const hidden = index >= firstHidden && index < firstHidden + 4;
    index++;
    return hidden ? '*' : digit;
  });
}

export function deviceCardIdentity(account: Account) {
  const account_name = account.hide_name_on_device ? maskDeviceAccountName(account.account_name) : account.account_name;
  const remark = account.remark === account.account_name ? account_name : account.remark;
  return {
    account: { ...account, account_name, remark, provider_name: account.provider },
    name: account_name,
    account_name,
    remark,
    provider_name: account.provider,
  };
}
