import test from 'node:test';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { PAGE, SCRIPT } from '../page.mjs';

/* A tiny DOM: enough to run the page's script and look at what it built. */
function fakeDom() {
  const mk = tag => ({ tag, attrs: {}, children: [], _text: '', setAttribute(k, v) { this.attrs[k] = v; }, appendChild(c) { this.children.push(c); return c; },
    replaceChildren(...c) { this.children = c; }, set textContent(v) { this._text = String(v); this.children = []; }, get textContent() { return this._text; } });
  const ids = {}; for (const id of ['rows', 'empty', 'status']) ids[id] = mk('x');
  return { ids, document: { getElementById: id => ids[id], createElement: mk } };
}
const text = n => n._text + n.children.map(text).join('');
const flush = () => new Promise(r => setImmediate(r));

async function run(data) {
  const { ids, document } = fakeDom(); const timers = [];
  vm.runInNewContext(SCRIPT, { document, fetch: async () => ({ json: async () => data }), setTimeout: (f, ms) => timers.push(ms), encodeURIComponent, Date, String });
  await flush(); await flush();
  return { ids, timers };
}

test('no external resources, no innerHTML, no inline handlers', () => {
  assert.doesNotMatch(PAGE, /https?:\/\//); assert.doesNotMatch(PAGE, /innerHTML|outerHTML|insertAdjacentHTML|document\.write|eval\(/); assert.doesNotMatch(PAGE, /\son\w+=/);
});

test('one row per file: name, size, date, hash and an encoded download link', async () => {
  const { ids, timers } = await run({ files: [
    { name: 'clips/a b#1.mp4', size: 209715200, mtimeMs: 1700000000000, sha256: 'ab'.repeat(32), state: 'ready' },
    { name: 'new.mp4', size: 5, mtimeMs: 1700000000000, sha256: null, state: 'hashing' }], truncated: false });
  const rows = ids.rows.children; assert.equal(rows.length, 2);
  const cells = rows[0].children;
  assert.equal(cells[0]._text, 'clips/a b#1.mp4'); assert.equal(cells[1]._text, '200 MB'); assert.equal(cells[3]._text, 'ab'.repeat(32));
  const a = cells[4].children[0]; assert.equal(a.attrs.href, '/d/clips/a%20b%231.mp4'); assert.equal(a.attrs.download, 'a b#1.mp4');
  assert.equal(rows[1].children[3]._text, 'calculating...');
  assert.equal(ids.status._text, '2 files'); assert.equal(ids.empty._text, '');
  assert.deepEqual(timers, [1500]);            // polls faster while a hash is missing
});

test('a hostile file name is only ever text', async () => {
  const evil = '<img src=x onerror=alert(1)>.mp4';
  const { ids } = await run({ files: [{ name: evil, size: 1, mtimeMs: 0, sha256: 'x', state: 'ready' }] });
  assert.equal(ids.rows.children[0].children[0]._text, evil);
  assert.equal(ids.rows.children[0].children[4].children[0].attrs.href, '/d/' + encodeURIComponent(evil));
});

test('an empty folder says so; polling slows down when every hash is there', async () => {
  const { ids, timers } = await run({ files: [] });
  assert.equal(ids.empty._text, 'No files are shared right now.'); assert.equal(ids.status._text, '0 files'); assert.deepEqual(timers, [5000]);
});
