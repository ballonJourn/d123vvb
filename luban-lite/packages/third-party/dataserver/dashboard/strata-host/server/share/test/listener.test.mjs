import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { mkdtempSync, writeFileSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createCatalog } from '../catalog.mjs';
import { createDownloads } from '../serve.mjs';
import { createListener } from '../listener.mjs';

const root = mkdtempSync(join(tmpdir(), 'share-listener-'));
writeFileSync(join(root, 'v.mp4'), 'video bytes'); writeFileSync(join(tmpdir(), 'outside-share.txt'), 'secret');
const catalog = createCatalog({ getRoot: () => root });
const downloads = createDownloads({ getRoot: () => root, catalog });
const l = createListener({ catalog, downloads, host: '127.0.0.1' });
const port = await l.start(0);
test.after(() => l.stop());

const req = (path, { method = 'GET', headers = {}, body } = {}) => new Promise((resolve, reject) => {
  const r = http.request({ host: '127.0.0.1', port, path, method, headers }, res => { const c = []; res.on('data', d => c.push(d)); res.on('end', () => resolve({ status: res.statusCode, headers: res.headers, body: Buffer.concat(c).toString() })); });
  r.on('error', reject); r.end(body);
});

test('/ is the page, with a strict content security policy and no CORS header', async () => {
  const r = await req('/'); assert.equal(r.status, 200); assert.match(r.body, /Shared files/);
  assert.match(r.headers['content-security-policy'], /default-src 'none'/); assert.equal(r.headers['access-control-allow-origin'], undefined); assert.equal(r.headers['x-content-type-options'], 'nosniff');
});

test('/files.json lists the files and never says where the folder is', async () => {
  const r = await req('/files.json'); const d = JSON.parse(r.body);
  assert.deepEqual(d.files.map(f => f.name), ['v.mp4']); assert.equal(d.files[0].size, 11);
  assert.ok(!r.body.includes(root) && !('root' in d));
  await catalog.whenIdle(); assert.equal(JSON.parse((await req('/files.json')).body).files[0].state, 'ready');
});

test('/d/<name> downloads, with Range', async () => {
  assert.equal((await req('/d/v.mp4')).body, 'video bytes');
  const r = await req('/d/v.mp4', { headers: { range: 'bytes=6-' } }); assert.equal(r.status, 206); assert.equal(r.body, 'bytes');
  assert.equal(r.headers['x-content-type-options'], 'nosniff');
});

test('there is no upload and no change: every other method is 405', async () => {
  for (const path of ['/', '/files.json', '/d/v.mp4', '/d/new.mp4', '/upload'])
    for (const method of ['POST', 'PUT', 'DELETE', 'PATCH', 'OPTIONS']) assert.equal((await req(path, { method, body: 'x' })).status, 405, method + ' ' + path);
  assert.equal((await req('/d/new.mp4', { method: 'PUT', body: 'x' })).status, 405);
  assert.equal(existsSync(join(root, 'new.mp4')), false);   // and nothing was created
});

test('nothing of the Strata host is reachable here', async () => {
  for (const p of ['/api/d133/board', '/api/serving', '/v1/models', '/index.html', '/d', '/d/', '/files.json/x', '/..', '/%2e%2e/']) assert.ok([400, 404].includes((await req(p)).status), p);
});

test('traversal through the URL is refused, encoded or not', async () => {
  for (const p of ['/d/..%2foutside-share.txt', '/d/..%2f..%2f..%2fetc%2fpasswd', '/d/%2e%2e/outside-share.txt', '/d/a/../../outside-share.txt', '/d/..\\outside-share.txt', '/d/%00', '/d/%zz'])
    { const r = await req(p); assert.ok([400, 404].includes(r.status), p + ' -> ' + r.status); assert.ok(!r.body.includes('secret'), p); }
});

test('an over-long URL is 414', async () => assert.equal((await req('/d/' + 'a'.repeat(5000))).status, 414));

test('stop closes the port', async () => {
  const other = createListener({ catalog, downloads, host: '127.0.0.1' }); const p = await other.start(0); await other.stop();
  await assert.rejects(new Promise((res, rej) => http.get({ host: '127.0.0.1', port: p, path: '/' }, res).on('error', rej)));
});
