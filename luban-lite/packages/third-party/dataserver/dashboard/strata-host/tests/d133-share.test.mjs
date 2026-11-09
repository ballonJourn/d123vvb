import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import net from 'node:net';
import { spawn } from 'node:child_process';
import { mkdtempSync, mkdirSync, writeFileSync, realpathSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('..', import.meta.url));
const freePort = () => new Promise(r => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });
const call = (port, path, { method = 'GET', body, headers = {} } = {}) => new Promise((resolve, reject) => {
  const r = http.request({ host: '127.0.0.1', port, path, method, headers: { ...(body ? { 'content-type': 'application/json' } : {}), ...headers } }, res => { const c = []; res.on('data', d => c.push(d)); res.on('end', () => { const t = Buffer.concat(c).toString(); resolve({ status: res.statusCode, text: t, json: () => JSON.parse(t) }); }); });
  r.on('error', reject); r.end(body ? JSON.stringify(body) : undefined);
});

test('the share through the real host: set the folder, start, PC2 side lists and downloads, stop', async t => {
  const home = realpathSync(mkdtempSync(join(tmpdir(), 'strata-share-'))); t.after(() => rmSync(home, { recursive: true, force: true }));
  const folder = join(home, 'sharefolds'); mkdirSync(folder); writeFileSync(join(folder, 'demo.mp4'), 'a video');
  const port = await freePort();
  const child = spawn(process.execPath, ['server/index.mjs'], { cwd, env: { ...process.env, STRATA_HOME: home, STRATA_PORT: String(port), STRATA_MODELS_DIR: join(home, 'm'), D133_SHARE_PORT: String(await freePort()) } });
  t.after(() => child.kill());
  let log = ''; child.stdout.on('data', d => { log += d; }); child.stderr.on('data', d => { log += d; });
  // The banner is printed before the host listens, so wait for the port itself.
  let up = false;
  for (let i = 0; i < 300 && !up; i++) { up = await call(port, '/api/d133/share').then(() => true, () => false); if (!up) await new Promise(r => setTimeout(r, 100)); }
  assert.ok(up, 'the host did not start listening:\n' + log);

  let s = (await call(port, '/api/d133/share')).json();
  assert.equal(s.dir, null); assert.equal(s.listening, false); assert.deepEqual(s.files, []);
  assert.equal((await call(port, '/api/d133/share/start', { method: 'POST' })).status, 400);                  // no folder yet
  assert.equal((await call(port, '/api/d133/share/dir', { method: 'POST', body: { dir: 'relative' } })).status, 400);
  s = (await call(port, '/api/d133/share/dir', { method: 'POST', body: { dir: folder } })).json();
  assert.equal(s.dir, folder); assert.deepEqual(s.files.map(f => f.name), ['demo.mp4']); assert.equal(s.listening, false);

  assert.equal(s.limitMbit, 20);                                                                                // the default cap
  assert.equal((await call(port, '/api/d133/share/limit', { method: 'POST', body: { mbit: 'fast' } })).status, 400);
  assert.equal((await call(port, '/api/d133/share/limit', { method: 'POST', body: { mbit: 0 }, headers: { origin: 'http://192.168.169.2:8820' } })).status, 403);
  s = (await call(port, '/api/d133/share/limit', { method: 'POST', body: { mbit: 0 } })).json(); assert.equal(s.limitMbit, 0);      // no cap: the test file is tiny anyway
  s = (await call(port, '/api/d133/share/start', { method: 'POST' })).json();
  assert.equal(s.listening, true); assert.ok(s.port > 0);
  const pc2 = s.port;
  assert.equal((await call(pc2, '/d/demo.mp4')).text, 'a video');
  assert.equal((await call(pc2, '/api/d133/share')).status, 404);                                               // the controls are not on PC2's port
  assert.equal((await call(pc2, '/api/d133/share/dir', { method: 'POST', body: { dir: '/' } })).status, 405);
  assert.equal((await call(port, '/api/d133/share/dir', { method: 'POST', body: { dir: folder }, headers: { origin: 'http://192.168.169.2:8820' } })).status, 403);   // the host's own guard

  await new Promise(r => setTimeout(r, 50));
  s = (await call(port, '/api/d133/share')).json();
  assert.equal(s.transfers[0].name, 'demo.mp4'); assert.equal(s.transfers[0].state, 'done');
  s = (await call(port, '/api/d133/share/stop', { method: 'POST' })).json(); assert.equal(s.listening, false);
  await assert.rejects(call(pc2, '/'));
});
