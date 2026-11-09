/**
 * The list of files in the shared folder: name ("/" separated), size, modification time and SHA-256.
 *
 *  - Regular files only: symlinks, dot files and "*.part" (half copied) files are not listed.
 *  - The SHA-256 is computed in the background, one file at a time, and cached by (name, size, mtime):
 *    a file that did not change is hashed once; a file that changes (or grows while being copied) is
 *    hashed again, and a hash of a file that changed while it was being read is thrown away.
 *  - While a hash is missing the entry says state "hashing" and sha256 null; the page and the
 *    dashboard poll and show it as soon as it is there.
 */
import { createReadStream } from 'node:fs';
import { readdir, stat } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { join } from 'node:path';

export function sha256File(path, onProgress) {
  return new Promise((resolve, reject) => {
    const h = createHash('sha256');
    let done = 0;
    const s = createReadStream(path, { highWaterMark: 1 << 20 });
    s.on('data', b => { h.update(b); done += b.length; onProgress?.(done); });
    s.on('error', reject);
    s.on('end', () => resolve(h.digest('hex')));
  });
}

export function createCatalog({ getRoot, hash = sha256File, maxFiles = 2000, maxDepth = 6 }) {
  const cache = new Map();           // name -> { size, mtimeMs, sha256, state, error }
  const queue = [];                  // names waiting for a hash
  let running = null;                // { name, done, total }
  let idle = Promise.resolve();
  let notify = null;

  async function walk(root, rel, depth, out) {
    let entries;
    try { entries = await readdir(join(root, ...rel), { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      if (out.length >= maxFiles) { out.truncated = true; return; }
      if (e.name.startsWith('.') || e.name.endsWith('.part')) continue;
      if (e.isDirectory()) { if (depth < maxDepth) await walk(root, [...rel, e.name], depth + 1, out); continue; }
      if (!e.isFile()) continue;
      try {
        const st = await stat(join(root, ...rel, e.name));
        out.push({ name: [...rel, e.name].join('/'), size: st.size, mtimeMs: Math.floor(st.mtimeMs) });
      } catch { /* vanished while scanning */ }
    }
  }

  async function pump() {
    while (queue.length) {
      const name = queue.shift();
      const c = cache.get(name);
      if (!c || c.state !== 'hashing') continue;
      const root = getRoot();
      running = { name, done: 0, total: c.size };
      try {
        const sha = await hash(join(root, ...name.split('/')), n => { running.done = n; });
        const st = await stat(join(root, ...name.split('/')));
        const now = cache.get(name);
        if (now === c && st.size === c.size && Math.floor(st.mtimeMs) === c.mtimeMs) { c.sha256 = sha; c.state = 'ready'; }
        else if (now === c) cache.delete(name);   // changed during the read: forget it, the next scan lists and hashes the new version
      } catch (e) {
        const now = cache.get(name);
        if (now) { now.state = 'error'; now.error = String(e.message ?? e); }
      }
      running = null;
      notify?.();
    }
  }

  function kick() {
    if (running) return;
    idle = pump();
  }

  /** Rescans the folder and returns the current list. */
  async function list() {
    const root = getRoot();
    const found = [];
    if (root) await walk(root, [], 0, found);
    found.sort((a, b) => a.name.localeCompare(b.name));
    const names = new Set(found.map(f => f.name));
    for (const n of [...cache.keys()]) if (!names.has(n)) cache.delete(n);
    for (const f of found) {
      const c = cache.get(f.name);
      if (!c || c.size !== f.size || c.mtimeMs !== f.mtimeMs) {
        cache.set(f.name, { size: f.size, mtimeMs: f.mtimeMs, sha256: null, state: 'hashing' });
        if (!queue.includes(f.name)) queue.push(f.name);
      }
    }
    kick();
    return {
      files: found.map(f => { const c = cache.get(f.name); return { name: f.name, size: f.size, mtimeMs: f.mtimeMs, sha256: c.sha256, state: c.state }; }),
      hashing: running ? { name: running.name, done: running.done, total: running.total } : null,
      truncated: !!found.truncated,
    };
  }

  return {
    list,
    /** The hash if it is known and still current, else null. */
    sha256Of(name, size, mtimeMs) { const c = cache.get(name); return c && c.state === 'ready' && c.size === size && c.mtimeMs === mtimeMs ? c.sha256 : null; },
    /** Resolves when every queued hash is done (tests, CLI). */
    async whenIdle() { do { await idle; } while (running || queue.length); },
    forget() { cache.clear(); queue.length = 0; },
    set onChange(fn) { notify = fn; },
  };
}
