import { isTauri } from '@tauri-apps/api/core';
import { getCurrentWindow } from '@tauri-apps/api/window';
import './window-controls.css';

// Keep the caption buttons outside #app, which is inert during long running device operations.
export function mountWindowControls(reportError: (message: string) => void) {
  if (!isTauri()) return;
  const native = getCurrentWindow();
  const controls = document.createElement('div');
  controls.id = 'window-controls';
  controls.setAttribute('role', 'group');
  controls.setAttribute('aria-label', '窗口控制');
  document.body.append(controls);
  const maximize = '<rect x="1.5" y="1.5" width="9" height="9"/>';
  const restore = '<path d="M3.5 3.5V1.5H10.5V8.5H8.5"/><rect x="1.5" y="3.5" width="7" height="7"/>';

  function button(id: string, title: string, glyph: string, action: () => Promise<void>) {
    const node = document.createElement('button');
    node.type = 'button';
    node.id = 'window-' + id;
    node.innerHTML = `<svg viewBox="0 0 12 12" aria-hidden="true">${glyph}</svg>`;
    node.title = title;
    node.setAttribute('aria-label', title);
    node.onclick = () => void action().catch(() => reportError('无法' + node.title + '窗口，请重试。'));
    controls.append(node);
    return node;
  }

  button('minimize', '最小化', '<path d="M1 6.5H11"/>', () => native.minimize());
  const toggle = button('maximize', '最大化', maximize, async () => {
    await native.toggleMaximize();
    await syncMaximized();
  });
  button('close', '关闭', '<path d="M1 1L11 11M11 1L1 11"/>', () => native.close());

  // The system menu, Win+Up and double-clicking the draggable header also resize the window.
  let revision = 0;
  let maximized = false;
  async function syncMaximized() {
    const request = ++revision;
    const next = await native.isMaximized();
    if (request !== revision || next === maximized) return;
    maximized = next;
    toggle.title = maximized ? '还原' : '最大化';
    toggle.setAttribute('aria-label', toggle.title);
    toggle.querySelector('svg')!.innerHTML = maximized ? restore : maximize;
  }
  let pending = 0;
  function scheduleSync() {
    cancelAnimationFrame(pending);
    pending = requestAnimationFrame(() => {
      void syncMaximized().catch(() => reportError('无法读取窗口状态。'));
    });
  }
  window.addEventListener('resize', scheduleSync);
  scheduleSync();
}
