// Read only Git metadata and file bytes. Do not unpack archives or run project tools.
import assert from 'node:assert/strict';
import { lstatSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { git, read, root } from './workspace.mjs';

const binary = /\.(?:bin|dll|exe|lib|pcm|zip)$/i;

export function parseInventory(text) {
  const [header, ...lines] = text.replace(/\r?\n$/, '').split(/\r?\n/);
  assert.equal(header, 'path\tsize_bytes\tgit_blob_sha1');
  const entries = new Map();
  const windowsNames = new Set();
  for (const [n, line] of lines.entries()) {
    const [name, size, id, ...rest] = line.split('\t');
    const context = 'Inventory row ' + (n + 2);
    assert.equal(rest.length, 0, context);
    assert.ok(binary.test(name) && !/[\\:*?"<>|\x00-\x1f]/.test(name), context);
    assert.ok(name.split('/').every(part => part && !/[. ]$/.test(part)), context);
    const key = name.toLowerCase();
    assert.ok(!windowsNames.has(key), context);
    windowsNames.add(key);
    assert.match(size, /^(?:0|[1-9]\d*)$/, context);
    assert.ok(Number.isSafeInteger(Number(size)), context);
    assert.match(id, /^[a-f0-9]{40}$/, context);
    entries.set(name, {size: Number(size), id});
  }
  return entries;
}

function summarize(entries) {
  return { paths: entries.length, bytes: entries.reduce((sum, item) => sum + item.size, 0) };
}

export function auditInventory() {
  const inventory = parseInventory(read('docs/artifact-inventory.tsv'));
  const indexed = [];
  const present = [];
  const files = git(['ls-files', '--stage', '-z']).split('\0').filter(p => binary.test(p));
  for (const file of files) {
    const tab = file.indexOf('\t');
    const [mode, id, stage] = file.slice(0, tab).split(' ');
    const name = file.slice(tab + 1);
    assert.equal(stage, '0', 'Unresolved index entry');
    assert.match(mode, /^100(?:644|755)$/, 'Expected a regular file');
    const item = inventory.get(name);
    assert.ok(item, 'Unlisted binary in the index: ' + name);
    assert.equal(id, item.id, 'Object changed since inventory review: ' + name);
    indexed.push(item);
    // An unstaged removal is still in the index. Never count it as a local copy.
    const stat = lstatSync(resolve(root, name), {throwIfNoEntry: false});
    if (!stat) continue;
    assert.ok(stat.isFile(), 'Expected a regular local file: ' + name);
    present.push({name, id, size: stat.size});
  }
  if (indexed.length) {
    const rows = git(['cat-file', '--batch-check=%(objecttype) %(objectsize)'],
      indexed.map(item => item.id + '\n').join('')).trimEnd().split(/\r?\n/);
    assert.deepEqual(rows, indexed.map(item => 'blob ' + item.size));
  }
  // Compare raw bytes without invoking Git clean filters or writing any objects.
  const ids = present.length ? git(['hash-object', '--no-filters', '--',
    ...present.map(item => item.name)]).trimEnd().split(/\r?\n/) : [];
  const changed = present.filter((item, i) => item.id !== ids[i]).map(item => item.name);
  return {
    historical: summarize([...inventory.values()]),
    indexed: summarize(indexed),
    presentInWorktree: summarize(present),
    changed,
  };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const report = auditInventory();
  console.log(JSON.stringify(report, null, 2));
  if (report.changed.length) process.exitCode = 1;
}
