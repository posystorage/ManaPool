// Self-contained illustrations. No external files, canvas filters or network requests.
import type { Skin } from './themes';

const repeat = (n: number, render: (i: number) => string) => Array.from({ length: n }, (_, i) => render(i)).join('');
const n = (value: number) => value.toFixed(1);
const path = (d: string, color: string, a = 1, w = 1) =>
  `<path d="${d}" fill="none" stroke="${color}" stroke-width="${w}" opacity="${a}"/>`;
const dot = (x: number, y: number, r: number, fill: string, a = 1) =>
  `<circle cx="${n(x)}" cy="${n(y)}" r="${n(r)}" fill="${fill}" opacity="${n(a)}"/>`;
const specks = (color: string, count: number) => repeat(count, i =>
  dot((i * 313.3) % 800, (i * 31.7 + 13 * i * i) % 200, i % 9 === 0 ? 1.5 : .85, color, .18 + (i % 7) / 10));
const wavePath = (f: (x: number) => number, step = 5) =>
  'M' + Array.from({ length: 1 + 800 / step }, (_, i) => i * step + ',' + n(f(i * step))).join(' ');

function tide() {
  const y = (x: number, t: number) => 106 + 31 * Math.sin(x / 67 - 1 + 2.28 * t)
    + (18 + 30 * t) * Math.sin(x / 114 + .38 - 2.8 * t) + 53 * (t - .5);
  return specks('#61f6fc', 66) + repeat(43, i =>
    path(wavePath(x => y(x, i / 42)), i < 24 ? '#408afa' : '#62fff1', .23 + .16 * Math.cos(i / 7), .92)) +
    repeat(54, i => path('M' + repeat(22, j => `${i * 15},${n(y(i * 15, j / 21))} `), '#7cdafe', .17, .7)) +
    repeat(39, i => dot(i * 20, y(i * 20, .833), i % 4 ? 1 : 2, '#acffff', .86)) +
    path(wavePath(x => y(x, .83)), '#9afffc', .8, 1.5) +
    path(wavePath(x => y(x, .16)), '#73c3ff', .9, 1.3) +
    `<path class="trace" d="${wavePath(x => y(x, .83))}" stroke="#fff" stroke-width="2.5" fill="none" pathLength="100"/>`;
}

function glacier(id: string) {
  const peaks = [[0,162],[83,127],[119,137],[223,65],[277,108],[330,76],[349,85],[432,19],[484,77],[512,71],[551,97],[620,57],[748,147],[800,161]];
  const colors = ['#fcffff','#c1e7ff','#89bcff','#68a2ed','#3174cd','#94dcf9','#e6f9ff'];
  const facets = (x: number, y: number, w: number, height: number, seed: number) =>
    repeat(14, i => {
      const ox = (k: number) => x + (k / 7 - 1) * w, oy = (k: number) => y + height - 16 * Math.sin(k * 2.3 + seed);
      return `<path d="M${x} ${y} L${n(ox(i))} ${n(oy(i))} ${n(ox(i+1))} ${n(oy(i+1))} Z" fill="${colors[(i * 13 + seed) % 7]}" fill-opacity=".58" stroke="#fff" stroke-width=".7"/>`;
    });
  return `<defs><linearGradient id="${id}ice" x2="0" y2="1"><stop stop-color="#3283ed"/><stop offset="1" stop-color="#d9f0ff" stop-opacity=".15"/></linearGradient></defs>
    <path d="M${peaks.map(p => p.join(' ')).join('L')}L800 200H0Z" fill="url(#${id}ice)" opacity=".54"/>` +
    facets(223,65,138,134,3) + facets(620,57,149,142,2) + facets(432,19,192,173,4) +
    facets(352,88,124,109,5) + facets(541,105,120,114,3) +
    path('M37 129L161 94 223 65 304 112 432 19 528 92 620 57 759 146','#528fdd',.75) +
    [[223,65],[432,19],[620,57],[304,112]].map(([x,y]) =>
      path(`M${x} ${y}v-28`,'#3373ef',.55) + dot(x,y,4,'white') + dot(x,y,2.6,'#257aff')).join('');
}

function orbit(id: string) {
  return `<defs>
    <radialGradient id="${id}halo"><stop stop-color="#bc8afa" stop-opacity=".67"/><stop offset="1" stop-color="#8c50ff" stop-opacity="0"/></radialGradient>
    <radialGradient id="${id}sphere" cx=".34" cy=".32" r=".74"><stop stop-color="#37274f"/><stop offset=".6" stop-color="#18142f"/><stop offset=".78" stop-color="#302064"/><stop offset=".94" stop-color="#9f73ff"/><stop offset="1" stop-color="#ffccff"/></radialGradient>
    <linearGradient id="${id}ring"><stop stop-color="#7d76ff"/><stop offset=".56" stop-color="#fff0ff"/><stop offset=".8" stop-color="#c381ff"/><stop offset="1" stop-color="#675bff"/></linearGradient>
    </defs>` + specks('#e4ccff',148) + dot(404,94,155,`url(#${id}halo)`) +
    `<g transform="translate(405 100) rotate(-13)">` +
    repeat(13, i => `<ellipse rx="${134 + 17*i}" ry="${14 + 3.5*i}" stroke="#b390ff" fill="none" stroke-width=".9" opacity=".37"/>`) +
    dot(0, -5, 67, `url(#${id}sphere)`) + repeat(19,i => {
      const x = 134 + 6 * i;
      return path(`M-${x} 0 a${x} ${14 + 1.39*i} 0 0 0 ${x * 2} 0`,`url(#${id}ring)`, i%6===1 ? .98 : .37, i%6===1 ? 1.9 : 1);
    }) + dot(205,-26,5,'#fcdeff') + dot(-254,14,3,'#c9baff') + '</g>';
}

function dawn(id: string) {
  return `<defs><linearGradient id="${id}sun" x2="0" y2="1"><stop stop-color="#ff5830"/><stop offset="1" stop-color="#ffbd58"/></linearGradient>
    <clipPath id="${id}cut"><circle cx="412" cy="100" r="73"/></clipPath></defs>
    <g clip-path="url(#${id}cut)"> <path fill="url(#${id}sun)" d="M334 15H490V82H334Z${repeat(11,i=>`M334 ${83 + i*9}h158v${8 - .6*i}H334Z`)}"/></g>` +
    repeat(3,i => `<circle cx="412" cy="100" r="${87 + i * 21}" fill="none" stroke="#f18640" stroke-dasharray="${i === 1 ? '1 6' : 'none'}" opacity=".32"/>`) +
    repeat(22,i => path(wavePath(x => 130 + i * 3.6 + (28-i*.6)*Math.sin(x/63 + i*.048) +
      9*Math.sin(x/18 - i*.062) - 26*Math.cos((x-160)/93)), i<5?'#ff814a':'#c3764b',.68,1.15)) +
    path('M86 69h136m237-13h117m-69 18h190M284 39h-37m-62 40h125','#f67039',.6);
}

function radar(id: string) {
  return `<defs><pattern id="${id}grid" width="24" height="24" patternUnits="userSpaceOnUse"><path d="M24 0H0V24" fill="none" stroke="#a7de4e" opacity=".25"/></pattern></defs>
    <rect width="800" height="200" fill="url(#${id}grid)"/><g transform="translate(409 114)">` +
    repeat(6,i=>`<circle r="${22+i*26}" fill="none" stroke="#b3ec53" stroke-width="${i === 3?1.7:1}" stroke-opacity="${i===3?.8:.38}" />`) +
    repeat(120,i => `<path d="M0 -101v${i%10===0?-11:-4}" transform="rotate(${i*3})" stroke="#ceff76" opacity=".6"/>`) +
    path('M-344 0H344M0 -185V114','#c5fa60',.8) +
    '<g class="sweep">' +
    repeat(50,i=>`<path d="M0 0V-99l2.6 .1Z" fill="#bdff42" transform="rotate(${-9+i*1.38})" opacity="${i*.009}"/>`) +
    path('M0 0L135 -82','#c5fa60',.8) + '</g>' +
    [[0,0],[66,-40],[-42,-60],[193,-52],[-216,32],[-132,-26]].map(([x,y])=>
      dot(x,y,9,'#c0ff3a',.18)+dot(x,y,3.3,'#d6ff7c')).join('') + '</g>';
}

function mint() {
  return repeat(3, i => {
    const [sx, sy, rx, ry] = [[195, 181, 180, 130], [564, 167, 209, 161], [365, 0, 122, 83]][i];
    return repeat(23, j => {
      const m = 1-j/28;
      const points = repeat(101,k=>{
        const a = k * Math.PI / 50, f = 1 + .16*Math.sin(3*a+j*.04) + .08*Math.cos(5*a - i*.6);
        return `${n(sx+rx*m*f*Math.cos(a)+j*.6)},${n(sy+ry*m*f*Math.sin(a))} `;
      });
      return path('M'+points+'Z', ['#6cbb94','#168b7e','#4b9b94'][i], .56, j%5===0 ? 1.9 : .8);
    });
  }) + '<path class="route" d="M96 136 L179 91 264 118 372 68 460 96 564 77 697 101" stroke="#0b6c68" opacity=".73" stroke-width="1.5" pathLength="100" fill="none"/>' +
    [[179,91],[264,118],[372,68],[460,96],[564,77]].map(([x,y])=>dot(x,y,5,'#01776d')+dot(x,y,2.6,'#effffa')).join('');
}

export function artwork(skin: Skin, prefix: string) {
  const generate = {tide, glacier, orbit, dawn, radar, mint}[skin];
  return `<svg viewBox="0 0 800 200" preserveAspectRatio="xMidYMid meet" aria-hidden="true" focusable="false">${generate(prefix+skin)}</svg>`;
}
