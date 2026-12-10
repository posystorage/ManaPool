import type { Account } from './accounts.ts';

export type ProfileEdit = Partial<Pick<Account, 'account_name' | 'remark' | 'enabled' | 'hide_name_on_device'>>;

export function profileFieldEqual(field: keyof ProfileEdit, left: string | boolean, right: string | boolean | undefined): boolean {
  if (field === 'account_name' || field === 'remark') return String(left).trim() === String(right ?? '').trim();
  return Boolean(left) === Boolean(right);
}
