import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import net from 'node:net';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync, existsSync, statSync, utimesSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash, randomBytes } from 'node:crypto';
import { fileURLToPath } from 'node:url';
const run = (args) => promisify(execFile)(process.execPath, args, { encoding: 'utf8' }).then(r => ({ status: 0, ...r }), e => ({ status: e.code, stdout: e.stdout, stderr: e.stderr }));   // async: the share runs in this process
import { createShare } from '../share.mjs';
import { download, safeOut, HashMismatch } from '../get.mjs';

const work = mkdtempSync(join(tmpdir(), 'share-get-'));
const dir = join(work, 'share'); mkdirSync(dir); mkdirSync(join(dir, 'clips'));
const video = randomBytes(6 * 1024 * 1024 + 321);
writeFileSync(join(dir, 'demo.mp4'), video); writeFileSync(join(dir, 'clips', 'short.mp4'), 'short clip');
const share = createShare({ dir, host: '127.0.0.1', port: 0, maxMbit: 0 });   // no cap: these tests move whole files
const { port } = await share.start();
await share.state(); await share.catalog.whenIdle();
const base = `http://127.0.0.1:${port}`;
const sha = b => createHash('sha256').update(b).digest('hex');
const quiet = () => {};
test.after(() => share.stop());

test('a whole download is identical to the original, in a sub folder too', async () => {
  const out = join(work, 'o1');
  const r = await download({ base, name: 'demo.mp4', out, log: quiet }); assert.equal(r.verified, true);
  assert.ok(readFileSync(join(out, 'demo.mp4')).equals(video));
  await download({ base, name: 'clips/short.mp4', out, log: quiet });
  assert.equal(readFileSync(join(out, 'clips', 'short.mp4'), 'utf8'), 'short clip');
  assert.ok(!existsSync(join(out, 'demo.mp4.part')) && !existsSync(join(out, 'demo.mp4.part.json')));
  assert.equal(Math.floor(statSync(join(out, 'demo.mp4')).mtimeMs / 1000), Math.floor(statSync(join(dir, 'demo.mp4')).mtimeMs / 1000));
  const again = await download({ base, name: 'demo.mp4', out, log: quiet }); assert.equal(again.skipped, true);   // identical: not sent again
});

test('a second run continues where the first stopped (only the rest crosses the network)', async () => {
  const out = join(work, 'o2'); mkdirSync(out);
  const head = await new Promise(r => http.request(base + '/d/demo.mp4', { method: 'HEAD' }, r).end().on('response', r2 => { r2.resume(); r(r2); }));
  writeFileSync(join(out, 'demo.mp4.part'), video.subarray(0, 2_000_000));
  writeFileSync(join(out, 'demo.mp4.part.json'), JSON.stringify({ etag: head.headers.etag, size: video.length }));
  const before = share.downloads.transfers().length;
  await download({ base, name: 'demo.mp4', out, log: quiet });
  assert.ok(readFileSync(join(out, 'demo.mp4')).equals(video));
  const t = share.downloads.transfers().slice(0, share.downloads.transfers().length - before)[0];
  assert.equal(t.start, 2_000_000); assert.equal(t.total, video.length - 2_000_000);
});

test('a partial copy of another version is discarded, not glued on', async () => {
  const out = join(work, 'o3'); mkdirSync(out);
  writeFileSync(join(out, 'demo.mp4.part'), randomBytes(1_000_000)); writeFileSync(join(out, 'demo.mp4.part.json'), JSON.stringify({ etag: '"old"', size: 1 }));
  await download({ base, name: 'demo.mp4', out, log: quiet });
  assert.ok(readFileSync(join(out, 'demo.mp4')).equals(video));
});

test('a connection cut in the middle is resumed automatically', async () => {
  // a relay to the share that kills the first response after 1.5 MB
  let cut = false;
  const relay = http.createServer((req, res) => {
    const up = http.request({ host: '127.0.0.1', port, path: req.url, method: req.method, headers: req.headers }, ur => {
      res.writeHead(ur.statusCode, ur.headers);
      if (req.method === 'GET' && !cut) { cut = true; let n = 0; ur.on('data', d => { n += d.length; res.write(d); if (n > 1_500_000) { res.socket.destroy(); ur.destroy(); } }); }
      else ur.pipe(res);
    }); up.end();
  });
  await new Promise(r => relay.listen(0, '127.0.0.1', r)); test.after(() => relay.close());
  const out = join(work, 'o4'); const logs = [];
  await download({ base: `http://127.0.0.1:${relay.address().port}`, name: 'demo.mp4', out, retries: 3, retryDelayMs: 10, log: m => logs.push(m) });
  assert.ok(readFileSync(join(out, 'demo.mp4')).equals(video));
  assert.ok(logs.some(l => /retry 1\/3 from byte \d+/.test(l)), logs.join('\n'));
});

test('a damaged partial copy is caught by the SHA-256 check and never gets the real name', async () => {
  const out = join(work, 'o5'); mkdirSync(out);
  const head = await new Promise(r => http.request(base + '/d/demo.mp4', { method: 'HEAD' }, r).end().on('response', r2 => { r2.resume(); r(r2); }));
  const bad = Buffer.from(video.subarray(0, 1_000_000)); bad[500] ^= 0xff;                    // one flipped byte
  writeFileSync(join(out, 'demo.mp4.part'), bad); writeFileSync(join(out, 'demo.mp4.part.json'), JSON.stringify({ etag: head.headers.etag, size: video.length }));
  await assert.rejects(download({ base, name: 'demo.mp4', out, log: quiet }), HashMismatch);
  assert.ok(!existsSync(join(out, 'demo.mp4')) && !existsSync(join(out, 'demo.mp4.part')));
  await download({ base, name: 'demo.mp4', out, log: quiet });                                 // the next run starts clean and succeeds
  assert.equal(sha(readFileSync(join(out, 'demo.mp4'))), sha(video));
});

test('names from the list are checked before they touch the disk', () => {
  for (const n of ['../x', '/abs', 'a/../../x', 'C:/x', 'a\\b']) assert.throws(() => safeOut(join(work, 'o'), n), n);
  assert.ok(safeOut(join(work, 'o'), 'a/b.mp4').endsWith('b.mp4'));
});

test('the command line: --list and a download', async () => {
  const cli = fileURLToPath(new URL('../get.mjs', import.meta.url)), out = join(work, 'o6');
  let r = await run([cli, base, '--list']);
  assert.equal(r.status, 0, r.stderr); assert.match(r.stdout, new RegExp(`${video.length}\\s+${sha(video)}\\s+demo\\.mp4`));
  r = await run([cli, base, 'clips/short.mp4', '--out', out]);
  assert.equal(r.status, 0, r.stderr); assert.match(r.stdout, /SHA-256 verified/); assert.ok(existsSync(join(out, 'clips', 'short.mp4')));
  assert.equal((await run([cli, base, 'nope.mp4', '--out', out])).status, 1);
});
