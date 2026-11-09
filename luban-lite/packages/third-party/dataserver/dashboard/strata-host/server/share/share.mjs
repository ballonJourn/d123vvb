/**
 * The share as the Strata host uses it: which folder is shared (remembered between runs), start/stop of the
 * read-only listener, the addresses PC2 can open, the file list and the transfers.
 *
 *  - setDir() takes an absolute path of an existing folder (e.g. D:\sharefolds) and saves it to stateFile.
 *  - Nothing is exposed until start(): a remembered folder does not open a port by itself (autostart: true does).
 *  - The speed cap (Mbit/s for all downloads together, 0 = none, default 20) is remembered the same way; maxMbit
 *    (D133_SHARE_MAX_MBIT) wins over the remembered value for this run.
 *  - urls(): one entry per IPv4 address of this PC (not loopback), private LAN addresses first, so the dashboard
 *    can say "open http://192.168.1.10:8820/ on PC2".
 */
import { readFileSync, writeFileSync, statSync, mkdirSync } from 'node:fs';
import { networkInterfaces } from 'node:os';
import { dirname, isAbsolute } from 'node:path';
import { createCatalog } from './catalog.mjs';
import { createDownloads } from './serve.mjs';
import { createListener } from './listener.mjs';

export class ShareError extends Error { constructor(message, status = 400) { super(message); this.status = status; } }

const rank = a => /^192\.168\./.test(a) ? 0 : /^10\./.test(a) ? 1 : /^172\.(1[6-9]|2\d|3[01])\./.test(a) ? 2 : 3;

/** [{ iface, address, url }] for every non-loopback IPv4 address. */
export function lanUrls(port, ifaces = networkInterfaces()) {
  const out = [];
  for (const [iface, list] of Object.entries(ifaces)) for (const a of list ?? []) if ((a.family === 'IPv4' || a.family === 4) && !a.internal) out.push({ iface, address: a.address, url: `http://${a.address}:${port}/` });
  return out.sort((a, b) => rank(a.address) - rank(b.address) || a.iface.localeCompare(b.iface));
}

function checkDir(dir) {
  if (typeof dir !== 'string' || !dir.trim()) throw new ShareError('Give the full path of a folder.');
  if (!isAbsolute(dir)) throw new ShareError('The path must be absolute, for example D:\\sharefolds.');
  let st; try { st = statSync(dir); } catch { throw new ShareError('That folder does not exist.'); }
  if (!st.isDirectory()) throw new ShareError('That path is not a folder.');
  return dir;
}

export const DEFAULT_LIMIT_MBIT = 20;

/** Mbit/s as a number >= 0 (0 = no limit); throws ShareError for anything else. */
export function parseLimit(v) {
  const n = typeof v === 'string' && v.trim() !== '' ? Number(v) : v;
  if (typeof n !== 'number' || !Number.isFinite(n) || n < 0 || n > 10000) throw new ShareError('Give a speed in Mbit/s (0 = no limit).');
  return n;
}

export function createShare({ dir = null, stateFile = null, port = 8820, findPort = async p => p, host = '0.0.0.0', autostart = false, interfaces = networkInterfaces, maxMbit } = {}) {
  let root = null, limit = DEFAULT_LIMIT_MBIT;
  if (stateFile) {
    try {
      const saved = JSON.parse(readFileSync(stateFile, 'utf8'));
      root = saved.dir ?? null;
      try { if (saved.limitMbit !== undefined) limit = parseLimit(saved.limitMbit); } catch { /* keep the default */ }
    } catch { /* first run */ }
  }
  if (dir) root = dir;
  if (maxMbit !== undefined && maxMbit !== null) { try { limit = parseLimit(maxMbit); } catch { console.warn(`D133_SHARE_MAX_MBIT=${maxMbit} is not a speed in Mbit/s; using ${limit}`); } }
  const catalog = createCatalog({ getRoot: () => root });
  const downloads = createDownloads({ getRoot: () => root, catalog, maxMbit: limit });
  function save() {
    if (!stateFile) return;
    try { mkdirSync(dirname(stateFile), { recursive: true }); writeFileSync(stateFile, JSON.stringify({ dir: root, limitMbit: limit }, null, 2)); }
    catch (e) { throw new ShareError('Could not remember the setting: ' + e.message, 500); }
  }
  const listener = createListener({ catalog, downloads, host });
  let wantedPort = port, startError = null;

  const dirOk = () => { if (!root) return false; try { return statSync(root).isDirectory(); } catch { return false; } };

  const api = {
    config() { return { dir: root, dirOk: dirOk(), listening: listener.listening, port: listener.port, limitMbit: limit }; },
    setDir(next) {
      const d = checkDir(next);
      root = d; catalog.forget();
      save();
      return api.config();
    },
    /** Speed cap for all downloads together, in Mbit/s (0 = no limit); applies to downloads already running. */
    setLimit(v) { limit = parseLimit(v); downloads.setLimit(limit); save(); return api.config(); },
    async start() {
      if (!dirOk()) throw new ShareError('Choose an existing folder first.');
      try { startError = null; const p = await listener.start(await findPort(wantedPort)); wantedPort = p; } catch (e) { startError = String(e.message ?? e); throw new ShareError('Could not open the port: ' + startError, 500); }
      return api.config();
    },
    async stop() { await listener.stop(); return api.config(); },
    async state() {
      const list = dirOk() ? await catalog.list() : { files: [], hashing: null, truncated: false };
      return {
        ...api.config(), startError, urls: listener.listening ? lanUrls(listener.port, interfaces()) : [],
        files: list.files, hashing: list.hashing, truncated: list.truncated,
        transfers: downloads.transfers(), active: downloads.active(),
      };
    },
    catalog, downloads, listener,
  };
  if (autostart && dirOk()) api.start().catch(() => {});
  return api;
}
