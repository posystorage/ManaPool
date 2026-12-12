import { artwork } from './art.ts';

export const skins = [
  { id: 'tide', name: '潮汐', en: 'Tide', dark: true },
  { id: 'glacier', name: '冰川', en: 'Glacier', dark: false },
  { id: 'orbit', name: '星环', en: 'Orbit', dark: true },
  { id: 'dawn', name: '晨曦', en: 'Dawn', dark: false },
  { id: 'radar', name: '雷达', en: 'Radar', dark: true },
  { id: 'mint', name: '薄荷', en: 'Mint', dark: false },
] as const;
export type Skin = typeof skins[number]['id'];

export function resolveSkin(id: unknown) {
  return skins.find(s => s.id === id) ?? skins[0];
}

// No account, device, persistence or routing dependency. The host owns preferences.
export function applySkin(id: unknown) {
  const skin = resolveSkin(id);
  document.documentElement.dataset.skin = skin.id;
  return skin;
}

export function mountSkinChooser(root: HTMLElement, select: (id: Skin) => void) {
  root.classList.add('skin-chooser');
  root.setAttribute('role', 'group');
  root.setAttribute('aria-label', '界面皮肤');
  const choices = skins.map((skin, i) => {
    const button = document.createElement('button');
    button.type = 'button';
    button.dataset.skin = skin.id;
    button.innerHTML = `<span class="sample" aria-hidden="true">${artwork(skin.id,'mini')}
        <span class="sample-chip">${skin.dark ? '深色' : '浅色'}</span></span>
      <span class="sample-name">${skin.name} <small lang="en">${skin.en}</small>
      <span class="choice-check" aria-hidden="true"></span></span>`;
    button.setAttribute('aria-label', `${skin.name}，${skin.dark ? '深色' : '浅色'}${skin.en}`);
    button.addEventListener('click', () => select(skin.id));
    button.addEventListener('keydown', event => {
      const offset = ({ ArrowRight:1, ArrowLeft:-1 } as Record<string, number>)[event.key];
      if (!offset) return;
      event.preventDefault();
      const next = choices[(i + offset + choices.length) % choices.length];
      next.focus();
      next.click();
    });
    root.append(button);
    return button;
  });
  return (id: Skin) => choices.forEach(button => button.setAttribute('aria-pressed', String(button.dataset.skin === id)));
}
