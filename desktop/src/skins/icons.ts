const icons: Record<string, string> = {
  logo: '<rect x="1" y="1" width="22" height="22" rx="6" stroke="none" fill="currentColor"/><path d="M4 13h4l2.6-6 4.2 10 2.1-5h3" stroke="var(--on-primary)" stroke-width="2"/>',
  refresh: '<path d="M20 10a8 8 0 0 0-14-3L3 10m0-6v6h6M4 14a8 8 0 0 0 14 3l3-3m0 6v-6h-6"/>',
  add: '<path d="M12 5v14M5 12h14"/>',
  lan: '<path d="M2 8a15 15 0 0 1 20 0M5 12a10 10 0 0 1 14 0m-11 4a6 6 0 0 1 8 0"/><circle cx="12" cy="19" r="1" fill="currentColor"/>',
  clock: '<circle cx="12" cy="12" r="8.6"/><path d="M12 7v5l3 2"/>',
  settings: '<path d="M3 6h6m5 0h7M3 12h11m5 0h2M3 18h3m5 0h10"/><circle cx="11.5" cy="6" r="2.5"/><circle cx="16.5" cy="12" r="2.5"/><circle cx="8.5" cy="18" r="2.5"/>',
  screen: '<rect x="2" y="4" width="20" height="13" rx="2.5"/><path d="M7 21h10m-5-4v4"/>',
  chip: '<rect x="5" y="3" width="14" height="18" rx="3"/><path d="M8 7h8v7H8zm3 11h2"/>',
  next: '<path d="m9 6 6 6-6 6"/>',
  arrow: '<path d="M6 18 18 6H7m11 0v11"/>',
  check: '<path d="M4 12l5 5L20 6"/>',
  close: '<path d="m6 6 12 12M6 18 18 6"/>',
  color: '<circle cx="12" cy="12" r="9"/><path d="M12 3a9 9 0 0 0 0 18Z" fill="currentColor" stroke="none"/>',
  newapi: '<path d="M3 19V5l11 14V5m4 2h4M18 12h4m-4 5h4" stroke-width="2.2"/>',
  sub2api: '<path d="m12 2 10 6-10 6L2 8Zm-10 10 10 6 10-6M2 16l10 6 10-6"/>',
  kiro: '<path d="M4 19V9a8 8 0 0 1 16 0v10l-4-2-4 3-4-3Z"/><path stroke-width="2.5" d="M9 9v3m6-3v3"/>',
  grok: '<path d="M4 16A9 9 0 0 1 16 4m4 4A9 9 0 0 1 8 20M2 22 22 2l-8 12z"/>',
  codebuddy: '<rect x="2" y="4" width="20" height="16" rx="5"/><path d="m9 9-3 3 3 3m6-6 3 3-3 3"/>',
  workbuddy: '<rect x="2" y="7" width="20" height="14" rx="3"/><path d="M8 7V3h8v4m-14 6h20M12 12v3"/>',
  zcode: '<path d="M4 5h16L4 19h16M1 12h4m14 0h4" stroke-width="2.6"/>',
  trae: '<path d="M12 2 2 8v9l10 5 10-5V8Zm0 20V12L2 8m10 4 10-4M7 5l10 5v4" stroke-width="1.9"/>',
  'kimi-code': '<path d="M5 4v16M18 5l-10 9m3-3 8 9" stroke-width="3"/><circle cx="19" cy="5" r="2" fill="currentColor"/>',
  'glm-coding-plan': '<path d="M4 4h13l-4 5H4zm3 11h13v5H3ZM2 12h20" stroke-width="1.8"/>',
  deepseek: '<path fill="currentColor" stroke="none" d="M1.3 10c1.5 1.4 3.5 2 5.9 1.4C10.5 10.6 11.2 8 14 8c2.8 0 3.5 1.2 4.3 2.2.7-2.6 2-4.1 4.8-4.6.1 2-.8 3.9-2.5 5.3.5 1.3.2 2.5-.1 3.7L18 13c-1.6 5-5.1 6.2-8 6-4.6-.3-8.3-3.2-8.7-9Z"/><path d="M6 13q4 5 10 1" stroke="var(--panel)" stroke-width="1.2"/><circle cx="13.3" cy="11.5" r=".9" fill="var(--panel)" stroke="none"/>',
  antigravity:'<path d="M2 18C9 17 8 5 12 5s3 12 10 13" stroke-width="3.1"/><path d="M7 18c2-1 3-4 5-4s3 3 5 4" opacity=".6"/>',
  codex:'<path d="m7 6-5 6 5 6M17 6l5 6-5 6M14 4l-4 16" stroke-width="2.35"/>',
  claude:Array.from({length:14},(_,i)=>`<path d="M12 2.2V12" transform="rotate(${i*360/14} 12 12)" stroke-width="2.15"/>`).join(''),
  'openai-usage':Array.from({length:6},(_,i)=> `<path d="M12 8V4a5 5 0 0 1 7.9 5.8l-4.4 2.4" transform="rotate(${i*60} 12 12)"/>`).join(''),
  copilot:'<path d="M3 10C3 5 7 3 12 3s9 2 9 7v6c-2 3-5 5-9 5s-7-2-9-5zM3 9q7 7 9-3 2 10 9 3M9 14v2m6-2v2M1 13v3m22-3v3"/>',
};
const variants = new Map([
  ['codebuddy-cn', 'codebuddy'], ['kimi-api', 'kimi-code'], ['trae-cn', 'trae'],
  ['trae-solo', 'trae'], ['trae-solo-cn', 'trae'],
]);
export function icon(id: string) {
  const key = variants.get(id) ?? id;
  const glyph = Object.hasOwn(icons, key) ? icons[key] : icons.logo;
  return `<svg class="symbol" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${glyph}</svg>`;
}

// Schematic of the two-column reflective display used by the desktop sidebar.
export const terminal = `<svg viewBox="0 0 172 108" fill="none" stroke="currentColor" aria-hidden="true">
  <g opacity=".29" stroke-width=".7"><path d="m3 85 103 21 62-18-97-21ZM25 75l95 25m-75-30 90 25m-122-3 65-19m-42 25 66-20m-44 24 64-20"/><path stroke-dasharray="2 4" d="M18 87V41m134 48V18M8 31l146-19"/></g>
  <g transform="translate(34 7) skewY(9)" stroke-linejoin="round">
    <rect x="6" y="-4" width="99" height="75" rx="7" fill="var(--panel)" opacity=".85"/>
    <rect width="100" height="75" rx="7" fill="var(--raised)" stroke-width="1.6"/>
    <rect x="7" y="7" width="86" height="59" rx="3" fill="var(--chrome)" stroke-opacity=".6"/>
    <path d="M50 7v59M14 36h29m-29 16h29m14-16h29m-29 16h29" opacity=".36" stroke-width="2"/>
    <path stroke-width="2.8" d="M14 16h16m-16 20h21m-21 16h12m31-36h21M57 36h14M57 52h25"/>
    <path opacity=".7" d="M14 21h22m21 0h22M14 31h10m-10 16h7m36-16h7m-7 16h12"/>
    <circle cx="50" cy="70.5" r="1.2" fill="currentColor"/>
  </g></svg>`;
