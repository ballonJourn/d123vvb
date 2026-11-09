import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createShare, lanUrls, ShareError } from '../share.mjs';

const get = (port, path) => new Promise((res, rej) => http.get({ host: '127.0.0.1', port, path }, r => { const c = []; r.on('data', d => c.push(d)); r.on('end', () => res({ status: r.statusCode, body: Buffer.concat(c).toString() })); }).on('error', rej));
const fresh = () => { const base = mkdtempSync(join(tmpdir(), 'share-fac-')); return { base, dir: join(base, 'sharefolds'), stateFile: join(base, 'state', 'share.json') }; };

test('lanUrls: IPv4 only, no loopback, private LAN first', () => {
  const ifaces = { lo: [{ family: 'IPv4', address: '127.0.0.1', internal: true }], eth: [{ family: 'IPv4', address: '203.0.113.5', internal: false }, { family: 'IPv6', address: 'fe80::1', internal: false }],
    e1: [{ family: 'IPv4', address: '192.168.1.10', internal: false }], vpn: [{ family: 'IPv4', address: '10.8.0.2', internal: false }] };
  assert.deepEqual(lanUrls(8820, ifaces).map(u => u.url), ['http://192.168.1.10:8820/', 'http://10.8.0.2:8820/', 'http://203.0.113.5:8820/']);
});

test('setDir validates: absolute, existing, a folder; and is remembered across restarts', async () => {
  const { base, dir, stateFile } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ stateFile });
  for (const bad of ['', '   ', 'relative/path', join(base, 'missing'), stateFile, null, 42]) assert.throws(() => s.setDir(bad), ShareError, String(bad));
  writeFileSync(join(dir, 'x.mp4'), '1'); assert.equal(s.setDir(dir).dir, dir);
  assert.equal(JSON.parse(readFileSync(stateFile, 'utf8')).dir, dir);
  assert.equal(createShare({ stateFile }).config().dir, dir);        // a new instance remembers it
  assert.equal(createShare({ stateFile, dir: base }).config().dir, base);   // an explicit dir (env) wins
});

test('nothing listens until start(); start needs a folder; stop closes the port', async () => {
  const { dir, stateFile } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ stateFile, host: '127.0.0.1', port: 0 });
  assert.equal(s.config().listening, false);
  await assert.rejects(s.start(), /Choose an existing folder/);
  s.setDir(dir); assert.equal(s.config().listening, false);
  const c = await s.start(); assert.equal(c.listening, true); assert.ok(c.port > 0);
  assert.equal((await get(c.port, '/')).status, 200);
  await s.stop(); await assert.rejects(get(c.port, '/'));
});

test('state: files, urls when listening, transfers; the Strata and the PC2 view are the same list', async () => {
  const { dir, stateFile } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  writeFileSync(join(dir, 'a.mp4'), 'aaaa'); writeFileSync(join(dir, 'b.mp4'), 'bb');
  const ifaces = () => ({ e: [{ family: 'IPv4', address: '192.168.1.10', internal: false }] });
  const s = createShare({ stateFile, dir, host: '127.0.0.1', port: 0, interfaces: ifaces });
  assert.deepEqual((await s.state()).urls, []);
  const { port } = await s.start();
  const st = await s.state(); assert.deepEqual(st.files.map(f => f.name), ['a.mp4', 'b.mp4']); assert.equal(st.urls[0].url, `http://192.168.1.10:${port}/`);
  assert.deepEqual(JSON.parse((await get(port, '/files.json')).body).files.map(f => f.name), st.files.map(f => f.name));
  assert.equal((await get(port, '/d/a.mp4')).body, 'aaaa'); await new Promise(r => setTimeout(r, 30));
  assert.equal((await s.state()).transfers[0].state, 'done');
  await s.stop();
});

test('the folder vanishing is reported, not thrown', async () => {
  const { dir } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ dir }); rmSync(dir, { recursive: true });
  const st = await s.state(); assert.equal(st.dirOk, false); assert.deepEqual(st.files, []);
});

test('start() uses the free port that findPort chose', async () => {
  const { dir } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ dir, host: '127.0.0.1', port: 1, findPort: async () => 0 });
  const c = await s.start(); assert.ok(c.port > 1); await s.stop();
});

/* ---- speed cap setting ---- */
import { parseLimit, DEFAULT_LIMIT_MBIT } from '../share.mjs';

test('the cap defaults to 20 Mbit/s and reaches the downloads', async () => {
  assert.equal(DEFAULT_LIMIT_MBIT, 20);
  const { dir } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ dir });
  assert.equal(s.config().limitMbit, 20); assert.equal(s.downloads.limitMbit(), 20); assert.equal((await s.state()).limitMbit, 20);
});

test('setLimit: numbers and numeric strings, 0 = no limit, junk is refused and changes nothing', async () => {
  const { dir } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ dir });
  assert.equal(s.setLimit(5).limitMbit, 5); assert.equal(s.downloads.limitMbit(), 5);
  assert.equal(s.setLimit('12.5').limitMbit, 12.5);
  assert.equal(s.setLimit(0).limitMbit, 0); assert.equal(s.downloads.limitMbit(), 0);
  for (const bad of [-1, 'abc', '', '  ', NaN, Infinity, null, undefined, 10001, {}, []]) assert.throws(() => s.setLimit(bad), ShareError, String(bad));
  assert.equal(s.config().limitMbit, 0);
  assert.equal(parseLimit(' 7 '), 7);
});

test('the cap is remembered across restarts; the option wins for one run and is not saved', async () => {
  const { dir, stateFile } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  createShare({ dir, stateFile }).setLimit(8);
  assert.equal(createShare({ stateFile }).config().limitMbit, 8);
  const once = createShare({ stateFile, maxMbit: 3 }); assert.equal(once.config().limitMbit, 3);
  assert.equal(createShare({ stateFile }).config().limitMbit, 8);                   // not saved by the option alone
  assert.equal(createShare({ stateFile, maxMbit: 0 }).config().limitMbit, 0);       // 0 = no limit is a valid choice
  const warn = console.warn; console.warn = () => {}; try { assert.equal(createShare({ stateFile, maxMbit: 'junk' }).config().limitMbit, 8); } finally { console.warn = warn; }
  writeFileSync(stateFile, JSON.stringify({ dir, limitMbit: 'garbage' })); assert.equal(createShare({ stateFile }).config().limitMbit, 20);   // damaged file: the default
});

test('the folder setting and the cap live in one file without overwriting each other', async () => {
  const { dir, stateFile } = fresh(); const { mkdirSync } = await import('node:fs'); mkdirSync(dir);
  const s = createShare({ stateFile }); s.setLimit(9); s.setDir(dir);
  const saved = JSON.parse(readFileSync(stateFile, 'utf8')); assert.deepEqual(saved, { dir, limitMbit: 9 });
});
