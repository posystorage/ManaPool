import { emitAppEvent } from '../app-events.ts';
import { artwork } from './art.ts';
import { applySkin, mountSkinChooser, resolveSkin, skins, type Skin } from './themes.ts';

const storageKey = 'aqm.desktop-appearance';
type Appearance = { skin: Skin; art: boolean; compact: boolean };

export function parseAppearance(raw: string | null): Appearance {
  let value;
  try { value = raw && JSON.parse(raw); } catch { /* Ignore malformed preferences. */ }
  return { skin: resolveSkin(value?.skin).id, art: value?.art !== false, compact: value?.compact === true };
}

export function loadAppearance() {
  try { return parseAppearance(localStorage.getItem(storageKey)); }
  catch { return parseAppearance(null); }
}

// Keep the active document and editor mounted. Appearance never enters an account or device draft.
export function mountAppearance(root: HTMLElement, initial: Appearance) {
  const get = <T extends HTMLElement = HTMLElement>(selector: string) => root.querySelector<T>(selector)!;
  const settings = get<HTMLDetailsElement>('#appearance-settings');
  const status = get('#appearance-status');
  const art = get<HTMLInputElement>('#art-toggle');
  const compact = get<HTMLInputElement>('#compact-toggle');
  const illustration = get('[data-page-view="dashboard"] .art');
  const shortcuts = Array.from(root.querySelectorAll<HTMLButtonElement>('header [data-choice]'));
  const mark = mountSkinChooser(get('#skin-picker'), skin => change({ skin }));
  let current = initial;

  function render() {
    const skin = applySkin(current.skin);
    root.classList.toggle('no-art', !current.art);
    root.classList.toggle('compact', current.compact);
    if (illustration.dataset.art !== (current.art ? skin.id : '')) {
      illustration.dataset.art = current.art ? skin.id : '';
      illustration.innerHTML = current.art ? artwork(skin.id, 'hero') : '';
    }
    art.checked = current.art;
    compact.checked = current.compact;
    mark(skin.id);
    get('#appearance span').textContent = skin.name;
    get('#selected-skin').textContent = `${skin.name} · ${skin.dark ? '深色' : '浅色'}`;
    for (const button of shortcuts) {
      button.setAttribute('aria-pressed', String(button.dataset.choice === skin.id));
    }
  }

  function change(patch: Partial<Appearance>) {
    current = { ...current, ...patch };
    render();
    try {
      localStorage.setItem(storageKey, JSON.stringify(current));
      status.classList.remove('error');
      status.textContent = '外观已保存到本机，不改变设备上的卡片模板。';
    } catch {
      status.classList.add('error');
      status.textContent = '无法保存外观，本次更改仅在当前窗口生效。';
    }
  }

  for (const button of shortcuts) {
    const skin = skins.find(s => s.id === button.dataset.choice);
    if (skin) button.onclick = () => change({ skin: skin.id });
  }
  get('#appearance').onclick = () => {
    emitAppEvent('aqm-navigate', { page: 'settings' });
    settings.open = true;
    settings.scrollIntoView({ block: 'nearest' });
    get<HTMLButtonElement>('#skin-picker [aria-pressed="true"]').focus({ preventScroll: true });
  };
  art.onchange = () => change({ art: art.checked });
  compact.onchange = () => change({ compact: compact.checked });
  render();
}
