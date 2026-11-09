import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, rmSync, symlinkSync, utimesSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash } from 'node:crypto';
import { createCatalog } from '../catalog.mjs';

const sha = b => createHash('sha256').update(b).digest('hex');
function folder() {
  const root = mkdtempSync(join(tmpdir(), 'share-cat-'));
  mkdirSync(join(root, 'clips')); mkdirSync(join(root, '.hidden'));
  writeFileSync(join(root, 'b.mp4'), 'bbb'); writeFileSync(join(root, 'a.mp4'), 'aaaa');
  writeFileSync(join(root, 'clips', 'c.mp4'), 'c'); writeFileSync(join(root, 'half.mp4.part'), 'p');
  writeFileSync(join(root, '.dot'), 'd'); writeFileSync(join(root, '.hidden', 'x'), 'x');
  return root;
}

test('lists regular files sorted, with sub folders; hides dot files, .part files and symlinks', async () => {
  const root = folder();
  if (process.platform !== 'win32') symlinkSync(join(root, 'a.mp4'), join(root, 'link.mp4'));
  const c = createCatalog({ getRoot: () => root });
  const { files } = await c.list();
  assert.deepEqual(files.map(f => f.name), ['a.mp4', 'b.mp4', 'clips/c.mp4']);
  assert.deepEqual(files.map(f => f.size), [4, 3, 1]);
  await c.whenIdle();
});

test('SHA-256 appears after hashing and is correct', async () => {
  const root = folder();
  const c = createCatalog({ getRoot: () => root });
  const first = await c.list();
  assert.ok(first.files.every(f => f.state === 'hashing' || f.state === 'ready'));
  await c.whenIdle();
  const { files } = await c.list();
  assert.equal(files.find(f => f.name === 'a.mp4').sha256, sha('aaaa'));
  assert.equal(files.find(f => f.name === 'clips/c.mp4').sha256, sha('c'));
  assert.ok(files.every(f => f.state === 'ready'));
});

test('an unchanged file is hashed once; a changed file is hashed again; a removed file is forgotten', async () => {
  const root = folder(); let calls = 0;
  const c = createCatalog({ getRoot: () => root, hash: async p => { calls++; return 'h' + calls; } });
  await c.list(); await c.whenIdle(); assert.equal(calls, 3);
  await c.list(); await c.whenIdle(); assert.equal(calls, 3);
  writeFileSync(join(root, 'a.mp4'), 'new content'); utimesSync(join(root, 'a.mp4'), new Date(), new Date(Date.now() + 5000));
  rmSync(join(root, 'b.mp4'));
  const { files } = await c.list(); await c.whenIdle();
  assert.equal(calls, 4);
  assert.deepEqual(files.map(f => f.name), ['a.mp4', 'clips/c.mp4']);
});

test('hashes one file at a time', async () => {
  const root = folder(); let now = 0, peak = 0;
  const c = createCatalog({ getRoot: () => root, hash: async () => { peak = Math.max(peak, ++now); await new Promise(r => setTimeout(r, 15)); now--; return 'x'; } });
  await c.list(); await c.whenIdle(); assert.equal(peak, 1);
});

test('a file that changes while it is hashed does not keep the stale hash', async () => {
  const root = folder(); let n = 0;
  const c = createCatalog({ getRoot: () => root, hash: async p => { if (++n === 1) { writeFileSync(join(root, 'a.mp4'), 'grown file'); utimesSync(join(root, 'a.mp4'), new Date(), new Date(Date.now() + 9000)); } return 'h' + n; } });
  await c.list(); await c.whenIdle();
  const { files } = await c.list(); await c.whenIdle();
  const a = (await c.list()).files.find(f => f.name === 'a.mp4');
  assert.equal(a.size, 10);
  assert.ok(a.state === 'ready' || a.state === 'hashing');
});

test('a missing folder lists nothing; maxFiles truncates', async () => {
  assert.deepEqual((await createCatalog({ getRoot: () => join(tmpdir(), 'does-not-exist-share') }).list()).files, []);
  const root = folder(); const t = await createCatalog({ getRoot: () => root, maxFiles: 2 }).list();
  assert.equal(t.files.length, 2); assert.equal(t.truncated, true);
});
