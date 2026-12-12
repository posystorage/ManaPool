// Run from an isolated desktop build copy with its installed dependencies.
import { build } from 'esbuild';
import { mkdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
const out = resolve(process.argv[2]);
await mkdir(out,{recursive:true});
const bundle=await build({
  entryPoints:[fileURLToPath(new URL('demo.ts',import.meta.url))], bundle:true,
  format:'iife', platform:'browser', target:'es2022', outfile:resolve(out,'preview.js'),
  minify:true, write:false, legalComments:'inline',
});
const content = ext => bundle.outputFiles.find(f=>f.path.endsWith(ext)).text;
const html='<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'+
  '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'; script-src \'unsafe-inline\'; img-src data:; base-uri \'none\'; form-action \'none\'">'+
  '<title>ManaPool · 皮肤预览</title><style>'+content('.css')+'</style><body><div id="app"></div><script>'+
  content('.js').replace(/<\/script/gi,'<\\/script')+'</script></body></html>';
await writeFile(resolve(out,'ManaPool-Skins.html'),html);
console.log('Standalone preview:',Buffer.byteLength(html),'bytes');
