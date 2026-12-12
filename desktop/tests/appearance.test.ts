import { strict as assert } from 'node:assert';
import test from 'node:test';
import { parseAppearance } from '../src/skins/appearance.ts';
import { icon } from '../src/skins/icons.ts';
import { skins } from '../src/skins/themes.ts';
import { providers } from '../src/model/providers.ts';

test('desktop appearance rejects malformed or unrecognized preferences', () => {
  for (const value of [null, '', '{', 'null', '[]', 'false', '{"skin":"unknown","art":"false","compact":1}']) {
    assert.deepEqual(parseAppearance(value), { skin: 'tide', art: true, compact: false });
  }
});

test('each theme restores its display preferences independently of account settings', () => {
  for (const { id } of skins) {
    const saved = { skin: id, art: false, compact: true };
    assert.deepEqual(parseAppearance(JSON.stringify({ ...saved, other: 1 })), saved);
  }
});

test('all account platforms have icons and a malformed key cannot inject markup', () => {
  for (const provider of providers) assert.notEqual(icon(provider), icon('logo'), provider);
  for (const key of ['<img>', 'constructor', '__proto__']) assert.equal(icon(key), icon('logo'));
});
