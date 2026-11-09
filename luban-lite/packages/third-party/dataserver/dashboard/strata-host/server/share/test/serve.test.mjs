import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { mkdtempSync, mkdirSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash, randomBytes } from 'node:crypto';
import { createDownloads, parseRange } from '../serve.mjs';
import { createCatalog } from '../catalog.mjs';

const root = mkdtempSync(join(tmpdir(), 'share-serve-'));
mkdirSync(join(root, 'sub'));
const big = randomBytes(8 * 1024 * 1024 + 123);
writeFileSync(join(root, 'big.mp4'), big); writeFileSync(join(root, 'sub', 'ä ü.mp4'), 'hello'); writeFileSync(join(root, 'empty.bin'), '');
const catalog = createCatalog({ getRoot: () => root });
const dl = createDownloads({ getRoot: () => root, catalog });
await catalog.list(); await catalog.whenIdle(); await catalog.list();
const srv = http.createServer((req, res) => dl.handle(req, res, decodeURIComponent(req.url.slice(1)).split('?')[0]));
await new Promise(r => srv.listen(0, '127.0.0.1', r));
const port = srv.address().port;
test.after(() => srv.close());

function get(path, { method = 'GET', headers = {}, abortAfter = 0 } = {}) {
  return new Promise((resolve, reject) => {
    const req = http.request({ host: '127.0.0.1', port, path: '/' + path, method, headers }, res => {
      const chunks = []; let n = 0;
      res.on('data', c => { chunks.push(c); n += c.length; if (abortAfter && n >= abortAfter) { req.destroy(); resolve({ status: res.statusCode, headers: res.headers, body: Buffer.concat(chunks), aborted: true }); } });
      res.on('end', () => resolve({ status: res.statusCode, headers: res.headers, body: Buffer.concat(chunks) }));
    });
    req.on('error', e => { if (!abortAfter) reject(e); }); req.end();
  });
}

test('parseRange: forms, clipping and invalid ranges', () => {
  assert.equal(parseRange(undefined, 100), null);
  assert.deepEqual(parseRange('bytes=0-9', 100), { start: 0, end: 9 });
  assert.deepEqual(parseRange('bytes=90-', 100), { start: 90, end: 99 });
  assert.deepEqual(parseRange('bytes=-10', 100), { start: 90, end: 99 });
  assert.deepEqual(parseRange('bytes=50-500', 100), { start: 50, end: 99 });
  for (const h of ['bytes=100-', 'bytes=10-5', 'bytes=-', 'bytes=-0', 'bytes=abc-']) assert.equal(parseRange(h, 100), 'invalid', h);
  assert.equal(parseRange('bytes=0-1,5-6', 100), null);
  assert.equal(parseRange('bytes=0-0', 0), 'invalid');
});

test('whole file: bytes, headers, SHA-256 of the catalog', async () => {
  const r = await get('big.mp4');
  assert.equal(r.status, 200); assert.ok(r.body.equals(big));
  assert.equal(r.headers['accept-ranges'], 'bytes'); assert.equal(Number(r.headers['content-length']), big.length);
  assert.equal(r.headers['x-content-sha256'], createHash('sha256').update(big).digest('hex'));
  assert.match(r.headers['content-disposition'], /^attachment; filename="big.mp4"/);
  assert.equal(r.headers['access-control-allow-origin'], undefined);
});

test('HEAD has the headers and no body; unicode name is encoded', async () => {
  const h = await get('big.mp4', { method: 'HEAD' });
  assert.equal(h.status, 200); assert.equal(h.body.length, 0); assert.equal(Number(h.headers['content-length']), big.length);
  const u = await get(encodeURIComponent('sub/ä ü.mp4').replace(/%2F/g, '/'));
  assert.equal(u.status, 200); assert.equal(u.body.toString(), 'hello');
  assert.match(u.headers['content-disposition'], /filename\*=UTF-8''%C3%A4%20%C3%BC\.mp4/);
});

test('ranges: 206 with the right bytes, suffix, open ended, 416', async () => {
  let r = await get('big.mp4', { headers: { range: 'bytes=100-199' } });
  assert.equal(r.status, 206); assert.equal(r.headers['content-range'], `bytes 100-199/${big.length}`); assert.ok(r.body.equals(big.subarray(100, 200)));
  r = await get('big.mp4', { headers: { range: 'bytes=-50' } }); assert.ok(r.body.equals(big.subarray(big.length - 50)));
  r = await get('big.mp4', { headers: { range: `bytes=${big.length - 3}-` } }); assert.ok(r.body.equals(big.subarray(big.length - 3)));
  r = await get('big.mp4', { headers: { range: `bytes=${big.length}-` } });
  assert.equal(r.status, 416); assert.equal(r.headers['content-range'], `bytes */${big.length}`);
  r = await get('big.mp4', { headers: { range: 'bytes=0-1,5-6' } }); assert.equal(r.status, 200); assert.equal(r.body.length, big.length);
});

test('If-Range with a stale validator gets the whole file, a current one the range', async () => {
  const etag = (await get('big.mp4', { method: 'HEAD' })).headers.etag;
  assert.equal((await get('big.mp4', { headers: { range: 'bytes=0-9', 'if-range': etag } })).status, 206);
  assert.equal((await get('big.mp4', { headers: { range: 'bytes=0-9', 'if-range': '"old"' } })).status, 200);
});

test('resume: first part, connection lost, the rest by Range, identical file', async () => {
  const part = await get('big.mp4', { abortAfter: 3 * 1024 * 1024 });
  assert.ok(part.aborted);
  const have = part.body.subarray(0, 3 * 1024 * 1024);
  const rest = await get('big.mp4', { headers: { range: `bytes=${have.length}-` } });
  assert.equal(rest.status, 206);
  assert.ok(Buffer.concat([have, rest.body]).equals(big));
});

test('transfers record peer, range, bytes, state and speed', async () => {
  await get('big.mp4'); await new Promise(r => setTimeout(r, 50));
  const t = dl.transfers();
  assert.ok(t.some(x => x.state === 'done' && x.name === 'big.mp4' && x.sent === big.length && x.peer === '127.0.0.1' && x.mbit > 0));
  assert.ok(t.some(x => x.state === 'aborted' && x.sent < x.total));
  assert.equal(dl.active(), 0);
});

test('POST/PUT/DELETE are 405; traversal, missing file and directories are refused; empty file works', async () => {
  for (const method of ['POST', 'PUT', 'DELETE', 'PATCH']) assert.equal((await get('big.mp4', { method })).status, 405, method);
  assert.equal((await get('..%2Fetc%2Fpasswd')).status, 400);
  assert.equal((await get('nope.mp4')).status, 404);
  assert.equal((await get('sub')).status, 404);
  const e = await get('empty.bin'); assert.equal(e.status, 200); assert.equal(e.body.length, 0);
});

/* ---- speed cap ---- */

test('the cap holds a download to the limit (8 Mbit/s: 3 MB in about 3 s)', async () => {
  const dl2 = createDownloads({ getRoot: () => root, catalog, maxMbit: 8 });
  const s2 = http.createServer((q, r) => dl2.handle(q, r, decodeURIComponent(q.url.slice(1)))); await new Promise(r => s2.listen(0, '127.0.0.1', r));
  const t0 = Date.now();
  const r = await new Promise((res, rej) => http.get({ host: '127.0.0.1', port: s2.address().port, path: '/big.mp4', headers: { range: 'bytes=0-2999999' } }, x => { const c = []; x.on('data', d => c.push(d)); x.on('end', () => res(Buffer.concat(c))); }).on('error', rej));
  const sec = (Date.now() - t0) / 1000, mbit = r.length * 8 / 1e6 / sec;
  s2.close();
  assert.equal(r.length, 3000000); assert.ok(r.equals(big.subarray(0, 3000000)));              // still the exact bytes
  assert.ok(mbit > 6.4 && mbit < 9.2, `measured ${mbit.toFixed(2)} Mbit/s`);
  assert.ok(dl2.transfers()[0].mbit > 6 && dl2.transfers()[0].mbit < 9.5, 'the transfer record shows the capped speed');
});

test('the cap is shared: two downloads at once together stay within it', async () => {
  const dl2 = createDownloads({ getRoot: () => root, catalog, maxMbit: 16 });
  const s2 = http.createServer((q, r) => dl2.handle(q, r, decodeURIComponent(q.url.slice(1)))); await new Promise(r => s2.listen(0, '127.0.0.1', r));
  const one = () => new Promise((res, rej) => http.get({ host: '127.0.0.1', port: s2.address().port, path: '/big.mp4', headers: { range: 'bytes=0-1999999' } }, x => { let n = 0; x.on('data', d => { n += d.length; }); x.on('end', () => res(n)); }).on('error', rej));
  const t0 = Date.now(); const got = await Promise.all([one(), one()]); const sec = (Date.now() - t0) / 1000;
  s2.close();
  const total = got.reduce((a, b) => a + b) * 8 / 1e6 / sec;
  assert.deepEqual(got, [2000000, 2000000]); assert.ok(total > 12.8 && total < 18.4, `together ${total.toFixed(2)} Mbit/s`);
});

test('the limit can change while a download runs (slow, then no limit: done fast)', async () => {
  const dl2 = createDownloads({ getRoot: () => root, catalog, maxMbit: 4 });
  const s2 = http.createServer((q, r) => dl2.handle(q, r, decodeURIComponent(q.url.slice(1)))); await new Promise(r => s2.listen(0, '127.0.0.1', r));
  const t0 = Date.now();
  const done = new Promise((res, rej) => http.get({ host: '127.0.0.1', port: s2.address().port, path: '/big.mp4' }, x => { let n = 0; x.on('data', d => { n += d.length; }); x.on('end', () => res(n)); }).on('error', rej));
  await new Promise(r => setTimeout(r, 600)); assert.equal(dl2.limitMbit(), 4);
  dl2.setLimit(0); assert.equal(dl2.limitMbit(), 0);
  assert.equal(await done, big.length); s2.close();
  assert.ok(Date.now() - t0 < 5000, 'at 4 Mbit/s the 8 MB file alone would take 16 s');
});

test('0, negative and junk mean no limit', () => {
  const d = createDownloads({ getRoot: () => root, maxMbit: 20 }); assert.equal(d.limitMbit(), 20);
  for (const v of [0, -5, NaN, Infinity, undefined]) { d.setLimit(v); assert.equal(d.limitMbit(), 0, String(v)); }
});
