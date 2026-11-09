/**
 * Maps a name taken from a URL to a file inside the shared folder, or refuses it.
 * The name comes from the network (PC2's browser), so it is never trusted:
 *   - segments are split on "/" only; "", "." and ".." are refused
 *   - backslash, NUL, ":" (drive letters, NTFS alternate streams) and control characters are refused
 *   - after the join, the real path (symlinks followed) must still be inside the real shared folder
 * Only node: built-ins, so the share code runs wherever Node 20 does.
 */
import { realpathSync } from 'node:fs';
import { resolve, sep } from 'node:path';

export class PathError extends Error {
  constructor(message, status = 400) { super(message); this.name = 'PathError'; this.status = status; }
}

/** Splits and checks a "/" separated name; returns its segments. */
export function splitName(name) {
  if (typeof name !== 'string' || name.length === 0 || name.length > 1024) throw new PathError('bad name');
  if (/[\x00-\x1f\\:]/.test(name)) throw new PathError('bad name');
  const parts = name.split('/');
  if (parts.some(p => p === '' || p === '.' || p === '..' || p.length > 255)) throw new PathError('bad name');
  return parts;
}

/** Absolute path of `name` below `root`; throws PathError when it is not strictly inside. */
export function resolveShared(root, name) {
  const parts = splitName(name);
  let base;
  try { base = realpathSync(root); } catch { throw new PathError('shared folder missing', 503); }
  const joined = resolve(base, ...parts);
  let real;
  try { real = realpathSync(joined); } catch { throw new PathError('not found', 404); }
  if (real !== base && !real.startsWith(base.endsWith(sep) ? base : base + sep)) throw new PathError('outside the shared folder', 403);
  if (real === base) throw new PathError('bad name');
  return real;
}
