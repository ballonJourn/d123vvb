import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, symlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { resolveShared, splitName, PathError } from '../paths.mjs';

const tmp = mkdtempSync(join(tmpdir(), 'share-paths-'));
const root = join(tmp, 'share'); mkdirSync(join(root, 'sub'), { recursive: true });
writeFileSync(join(root, 'a.mp4'), 'x'); writeFileSync(join(root, 'sub', 'b.mp4'), 'y'); writeFileSync(join(tmp, 'secret.txt'), 's');

test('accepts files in the folder and in sub folders', () => {
  assert.ok(resolveShared(root, 'a.mp4').endsWith('a.mp4'));
  assert.ok(resolveShared(root, 'sub/b.mp4').endsWith('b.mp4'));
});

test('refuses ".." , absolute paths, backslashes, drive letters, streams, NUL and empty segments', () => {
  for (const n of ['../secret.txt', 'sub/../../secret.txt', '/etc/passwd', 'C:/x', 'a.mp4:stream', 'sub\\b.mp4', 'a\0.mp4', 'sub//b.mp4', './a.mp4', '', 'a.mp4/', 'x'.repeat(300)])
    assert.throws(() => resolveShared(root, n), PathError, JSON.stringify(n));
});

test('percent-encoded dots are the caller\'s job: a literal "%2e%2e" is just a (missing) name', () => {
  assert.throws(() => resolveShared(root, '%2e%2e/secret.txt'), e => e.status === 404);
});

test('a missing file is 404; a sub folder resolves (the caller checks it is a regular file); the shared folder itself has no name', () => {
  assert.throws(() => resolveShared(root, 'nope.mp4'), e => e.status === 404);
  assert.ok(resolveShared(root, 'sub').endsWith('sub'));
});

test('a symlink that leaves the folder is refused', { skip: process.platform === 'win32' }, () => {
  symlinkSync(join(tmp, 'secret.txt'), join(root, 'link.txt'));
  assert.throws(() => resolveShared(root, 'link.txt'), e => e.status === 403);
});

test('splitName returns the segments', () => assert.deepEqual(splitName('a/b/c.mp4'), ['a', 'b', 'c.mp4']));
