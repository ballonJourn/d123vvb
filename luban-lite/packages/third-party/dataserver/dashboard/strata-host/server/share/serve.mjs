/**
 * Download of one shared file: GET and HEAD only, HTTP Range (resume), and a record of every transfer.
 *
 *  - 200 with the whole file, or 206 with one byte range ("bytes=a-b", "a-", "-n"); a range outside the
 *    file is 416 with "Content-Range: bytes * /size"; several ranges at once are answered with the whole file.
 *  - If-Range with an ETag or date that no longer matches gets the whole file, so a resume never glues
 *    together two versions of a file that changed in between.
 *  - ETag and Last-Modified come from size and mtime; X-Content-SHA256 is added when the catalog knows it.
 *  - Every transfer is kept (the last 50): peer, byte range, bytes sent, speed, state active/done/aborted.
 *  - Speed cap: one limit (Mbit/s) for all downloads together, 0 = none. Data goes out in 16 KB pieces that are
 *    scheduled one after the other (no bursts, nothing saved up while idle), so the packet rate through the board
 *    stays even. The limit can change while downloads run. "sent" counts what was handed to the socket.
 */
import { createReadStream } from 'node:fs';
import { stat } from 'node:fs/promises';
import { pipeline, Transform } from 'node:stream';
import { resolveShared, PathError } from './paths.mjs';

/** null: no (usable) Range header, serve everything. 'invalid': 416. else { start, end } inclusive. */
export function parseRange(header, size) {
  if (!header) return null;
  const m = /^bytes=(\d*)-(\d*)$/.exec(String(header).trim());
  if (!m) return String(header).trim().startsWith('bytes=') && !String(header).includes(',') ? 'invalid' : null;
  const [, a, b] = m;
  if (a === '' && b === '') return 'invalid';
  if (size === 0) return 'invalid';
  if (a === '') { const n = Number(b); if (n === 0) return 'invalid'; return { start: Math.max(size - n, 0), end: size - 1 }; }
  const start = Number(a), end = b === '' ? size - 1 : Math.min(Number(b), size - 1);
  if (start >= size || end < start) return 'invalid';
  return { start, end };
}

export function etagOf(st) { return `"${st.size.toString(16)}-${Math.floor(st.mtimeMs).toString(16)}"`; }

function attachment(name) {
  const base = name.split('/').pop();
  const ascii = base.replace(/[^\x20-\x7e]|["\\%]/g, '_');
  return `attachment; filename="${ascii}"; filename*=UTF-8''${encodeURIComponent(base).replace(/['()*]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase())}`;
}

const SLICE = 16 * 1024;
const toBytesPerSec = mbit => (Number.isFinite(mbit) && mbit > 0 ? mbit * 1e6 / 8 : 0);

export function createDownloads({ getRoot, catalog = null, keep = 50, now = Date.now, maxMbit = 0, clock = () => performance.now() }) {
  const records = [];
  let nextId = 1;
  let notify = null;
  let limit = Number.isFinite(maxMbit) && maxMbit > 0 ? maxMbit : 0;       // Mbit/s, 0 = unlimited
  let nextFree = 0;                                                         // when the line is free for the next piece (clock ms)

  /** Milliseconds to wait before `n` more bytes may leave; books the time they take. */
  function delayFor(n) {
    const rate = toBytesPerSec(limit);
    if (!rate) return 0;
    const t = clock(), start = Math.max(t, nextFree);
    nextFree = start + n / rate * 1000;
    return start - t;
  }
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  function speedOf(t) {
    const end = t.endedAt ?? now();
    if (t.state !== 'active') return t.sent / Math.max((end - t.startedAt) / 1000, 1e-3) * 8 / 1e6;
    const s = t.samples[0];
    const dt = (end - s[0]) / 1000;
    return dt > 0.2 ? (t.sent - s[1]) / dt * 8 / 1e6 : 0;
  }

  function count(t, n) {
    t.sent += n;
    const at = now(), last = t.samples[t.samples.length - 1];
    if (at - last[0] >= 250) { t.samples.push([at, t.sent]); while (t.samples.length > 1 && at - t.samples[0][0] > 3000) t.samples.shift(); }
  }

  /** Passes the file through at the cap; counts what it lets through. */
  function pace(t) {
    return new Transform({
      highWaterMark: SLICE,
      async transform(chunk, _enc, cb) {
        try {
          if (!limit) { this.push(chunk); count(t, chunk.length); return cb(); }
          for (let o = 0; o < chunk.length; o += SLICE) {
            const piece = chunk.subarray(o, Math.min(o + SLICE, chunk.length));
            const wait = delayFor(piece.length);
            if (wait > 1) await sleep(wait);
            this.push(piece); count(t, piece.length);
          }
          cb();
        } catch (e) { cb(e); }
      },
    });
  }

  function track(req, name, start, end) {
    const peer = (req.socket.remoteAddress ?? '').replace(/^::ffff:/, '');
    const t = { id: nextId++, name, peer, start, end, total: end - start + 1, sent: 0, startedAt: now(), endedAt: null, state: 'active', samples: [[now(), 0]] };
    records.push(t);
    while (records.length > keep) { const i = records.findIndex(r => r.state !== 'active'); if (i < 0) break; records.splice(i, 1); }
    notify?.();
    return t;
  }

  async function handle(req, res, name) {
    const method = req.method ?? 'GET';
    if (method !== 'GET' && method !== 'HEAD') { res.writeHead(405, { allow: 'GET, HEAD' }); res.end(); return; }
    let path, st;
    try {
      path = resolveShared(getRoot(), name);
      st = await stat(path);
      if (!st.isFile()) throw new PathError('not found', 404);
    } catch (e) {
      const status = e instanceof PathError ? e.status : 404;
      res.writeHead(status, { 'content-type': 'text/plain; charset=utf-8', 'cache-control': 'no-store' }); res.end(status === 404 ? 'not found' : 'refused'); return;
    }
    const etag = etagOf(st), lastModified = new Date(Math.floor(st.mtimeMs)).toUTCString();
    const headers = {
      'content-type': 'application/octet-stream', 'accept-ranges': 'bytes', etag, 'last-modified': lastModified,
      'content-disposition': attachment(name), 'cache-control': 'no-store', 'x-content-type-options': 'nosniff',
    };
    const sha = catalog?.sha256Of(name, st.size, Math.floor(st.mtimeMs));
    if (sha) headers['x-content-sha256'] = sha;

    let range = parseRange(req.headers.range, st.size);
    const ifRange = req.headers['if-range'];
    if (range && range !== 'invalid' && ifRange && ifRange !== etag && ifRange !== lastModified) range = null;
    if (range === 'invalid') { res.writeHead(416, { ...headers, 'content-range': `bytes */${st.size}`, 'content-length': 0 }); res.end(); return; }
    const start = range ? range.start : 0, end = range ? range.end : st.size - 1;
    const length = st.size === 0 ? 0 : end - start + 1;
    if (range) headers['content-range'] = `bytes ${start}-${end}/${st.size}`;
    headers['content-length'] = length;
    res.writeHead(range ? 206 : 200, headers);
    if (method === 'HEAD' || length === 0) { res.end(); return; }

    const t = track(req, name, start, end);
    const rs = createReadStream(path, { start, end, highWaterMark: 256 * 1024 });
    pipeline(rs, pace(t), res, () => {});
    res.on('close', () => {
      t.endedAt = now();
      t.state = t.sent >= t.total && res.writableFinished ? 'done' : 'aborted';
      notify?.();
    });
  }

  return {
    handle,
    transfers() {
      return records.slice().reverse().map(t => ({ id: t.id, name: t.name, peer: t.peer, start: t.start, end: t.end, total: t.total, sent: t.sent, state: t.state, startedAt: t.startedAt, endedAt: t.endedAt, mbit: Number(speedOf(t).toFixed(2)) }));
    },
    active() { return records.filter(t => t.state === 'active').length; },
    limitMbit() { return limit; },
    /** Mbit/s for all downloads together (0 = none); applies to downloads already running. */
    setLimit(mbit) { limit = Number.isFinite(mbit) && mbit > 0 ? mbit : 0; nextFree = 0; },
    set onChange(fn) { notify = fn; },
  };
}
