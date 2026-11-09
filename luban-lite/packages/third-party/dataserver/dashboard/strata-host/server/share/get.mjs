#!/usr/bin/env node
/**
 * Command line download from the share, for PC2 (or any PC that can reach PC1): the list, resumable downloads,
 * and the SHA-256 check that proves the copy is identical. Node 20+, no npm install; needs only paths.mjs next to it.
 *
 *   node get.mjs http://192.168.1.10:8820 --list
 *   node get.mjs http://192.168.1.10:8820 demo.mp4 [more.mp4 ...] [--out ./downloads] [--retries 8]
 *   node get.mjs http://192.168.1.10:8820 --all --out ./downloads
 *
 * The file is written as "<name>.part" with "<name>.part.json" (the ETag it belongs to). A lost connection or a
 * second run continues at the byte where it stopped; if the file on PC1 changed in between, the partial copy is
 * discarded and the download starts again. Only after the SHA-256 of the bytes on disk equals the one PC1
 * computed is the file renamed to its real name. A file that is already complete and matches is skipped.
 */
import http from 'node:http';
import { createReadStream, createWriteStream, existsSync, mkdirSync, readFileSync, renameSync, rmSync, statSync, truncateSync, utimesSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { dirname, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { splitName } from './paths.mjs';

export class HashMismatch extends Error {}

const enc = name => name.split('/').map(encodeURIComponent).join('/');
const sleep = ms => new Promise(r => setTimeout(r, ms));
const mbit = (bytes, ms) => (bytes * 8 / 1e6 / Math.max(ms / 1000, 1e-3)).toFixed(1);

function request(base, path, { method = 'GET', headers = {} } = {}) {
  return new Promise((resolve, reject) => {
    const u = new URL(path, base);
    const req = http.request({ host: u.hostname, port: u.port || 80, path: u.pathname + u.search, method, headers, agent: false }, resolve);
    req.setTimeout(20000, () => req.destroy(new Error('timeout')));
    req.on('error', reject); req.end();
  });
}
async function json(base, path) {
  const res = await request(base, path);
  if (res.statusCode !== 200) { res.resume(); throw new Error(`${path}: HTTP ${res.statusCode}`); }
  const c = []; for await (const d of res) c.push(d);
  return JSON.parse(Buffer.concat(c).toString());
}
export const listFiles = base => json(base, '/files.json');

function sha256Of(path) {
  return new Promise((res, rej) => { const h = createHash('sha256'); createReadStream(path).on('data', d => h.update(d)).on('error', rej).on('end', () => res(h.digest('hex'))); });
}
/** Where `name` lands below `out`; the name comes from the network, so it is checked like on the server. */
export function safeOut(out, name) { return join(resolve(out), ...splitName(name)); }

/** The SHA-256 PC1 computed, waiting a little while it is still being calculated. */
async function expectedSha(base, name, fromHeader, waitMs = 60000) {
  if (fromHeader) return fromHeader;
  const t0 = Date.now();
  for (;;) {
    const f = (await listFiles(base)).files.find(x => x.name === name);
    if (f?.sha256) return f.sha256;
    if (!f || f.state === 'error' || Date.now() - t0 > waitMs) return null;
    await sleep(1000);
  }
}

export async function download({ base, name, out, retries = 5, log = console.log, retryDelayMs = 1000 }) {
  const dest = safeOut(out, name), part = dest + '.part', metaFile = part + '.json';
  mkdirSync(dirname(dest), { recursive: true });
  const head = await request(base, '/d/' + enc(name), { method: 'HEAD' }); head.resume();
  if (head.statusCode !== 200) throw new Error(`${name}: HTTP ${head.statusCode}`);
  const size = Number(head.headers['content-length']), etag = head.headers.etag, mtime = Date.parse(head.headers['last-modified']) / 1000;
  let sha = head.headers['x-content-sha256'] ?? null;

  if (existsSync(dest) && statSync(dest).size === size) {                    // already complete and identical?
    sha = await expectedSha(base, name, sha);
    if (sha && await sha256Of(dest) === sha) { log(`have   ${name} (identical, SHA-256 ${sha.slice(0, 16)}...)`); return { name, skipped: true }; }
  }
  let have = 0;
  if (existsSync(part)) {
    let meta = null; try { meta = JSON.parse(readFileSync(metaFile, 'utf8')); } catch { /* none */ }
    if (meta?.etag === etag && statSync(part).size <= size) have = statSync(part).size;
    else { rmSync(part, { force: true }); }                                  // another version: start again
  }
  writeFileSync(metaFile, JSON.stringify({ etag, size }));
  if (have) log(`resume ${name} at ${have} of ${size} bytes`);

  const t0 = Date.now(), startHave = have;
  let attempt = 0, lastLog = 0, finalSha = sha;
  while (have < size) {
    try {
      const res = await request(base, '/d/' + enc(name), { headers: { range: `bytes=${have}-`, 'if-range': etag } });
      if (res.statusCode === 200 && have > 0) { truncateSync(part, 0); have = 0; }          // the server sent the whole file: it changed
      else if (res.statusCode === 206) { const m = /^bytes (\d+)-/.exec(res.headers['content-range'] ?? ''); if (!m || Number(m[1]) !== have) throw new Error('unexpected range'); }
      else if (res.statusCode !== 200) { res.resume(); throw new Error(`HTTP ${res.statusCode}`); }
      finalSha = res.headers['x-content-sha256'] ?? finalSha;
      const ws = createWriteStream(part, { flags: have ? 'a' : 'w' });
      let failure = null;
      try {
        await new Promise((ok, bad) => {
          res.on('data', d => { have += d.length; if (Date.now() - lastLog > 1000) { lastLog = Date.now(); log(`  ${name}  ${(have / size * 100).toFixed(0)} %  ${mbit(have - startHave, Date.now() - t0)} Mbit/s`); } });
          res.on('error', bad); ws.on('error', bad); res.on('aborted', () => bad(new Error('connection lost')));
          res.on('close', ok); res.pipe(ws);
        });
      } catch (e) { failure = e; }
      // Whatever happened, everything received must be on disk before the size is read or another request starts:
      // a write still queued from this attempt would otherwise land in the middle of the next one.
      await new Promise(r => { if (ws.closed) return r(); ws.once('close', r); ws.end(); });
      have = statSync(part).size;
      if (failure) throw failure;
      if (have < size) throw new Error('connection closed early');
    } catch (e) {
      try { have = statSync(part).size; } catch { have = 0; }
      if (++attempt > retries) throw new Error(`${name}: gave up after ${retries} retries (${e.message}); run again to continue at byte ${have}`);
      log(`  ${name}: ${e.message}, retry ${attempt}/${retries} from byte ${have}`);
      await sleep(retryDelayMs);
    }
  }
  const got = await sha256Of(part);
  finalSha = await expectedSha(base, name, finalSha);
  if (finalSha && got !== finalSha) { rmSync(part, { force: true }); rmSync(metaFile, { force: true }); throw new HashMismatch(`${name}: SHA-256 differs (got ${got}, PC1 has ${finalSha}); the partial copy was deleted`); }
  renameSync(part, dest); rmSync(metaFile, { force: true });
  if (Number.isFinite(mtime)) utimesSync(dest, mtime, mtime);
  log(`saved  ${name}  ${size} bytes  ${mbit(size - startHave, Date.now() - t0)} Mbit/s  SHA-256 ${finalSha ? 'verified' : 'NOT verified (PC1 had none)'} ${got}`);
  return { name, sha256: got, verified: !!finalSha };
}

async function main(argv) {
  const args = argv.filter(a => !a.startsWith('--')), flag = n => { const i = argv.indexOf('--' + n); return i < 0 ? null : (argv[i + 1] ?? true); };
  const valued = new Set([flag('out'), flag('retries')].filter(v => typeof v === 'string'));
  const [base, ...names] = args.filter(a => !valued.has(a));
  if (!base || !/^http:\/\//.test(base)) { console.error('usage: get.mjs http://HOST:PORT (--list | --all | NAME ...) [--out DIR] [--retries N]'); return 1; }
  const { files } = await listFiles(base);
  if (flag('list')) { for (const f of files) console.log(`${String(f.size).padStart(12)}  ${f.sha256 ?? '(calculating)'}  ${f.name}`); return 0; }
  const todo = flag('all') ? files.map(f => f.name) : names;
  if (!todo.length) { console.error('nothing to download: give names or --all'); return 1; }
  let code = 0;
  for (const name of todo) {
    try { await download({ base, name, out: flag('out') || './downloads', retries: Number(flag('retries') ?? 5) }); }
    catch (e) { console.error('error:', e.message); code = e instanceof HashMismatch ? 2 : 1; }
  }
  return code;
}
if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) main(process.argv.slice(2)).then(c => process.exit(c), e => { console.error('error:', e.message); process.exit(1); });
