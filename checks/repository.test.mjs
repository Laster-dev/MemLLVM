// Offline governance checks.
import assert from 'node:assert/strict';
import { readdirSync, statSync } from 'node:fs';
import { dirname, resolve, relative, isAbsolute } from 'node:path';
import { test } from 'node:test';
import { auditInventory, parseInventory } from './artifacts.mjs';
import { read, root } from './workspace.mjs';

test('inventory rejects ambiguous rows and invalid object IDs', () => {
  const header = 'path\tsize_bytes\tgit_blob_sha1\r\n';
  const row = 'docs/example one.bin\t0\t' + '1'.repeat(40);
  assert.equal(parseInventory(header + row + '\r\n').size, 1);
  for (const invalid of [row + '\n' + row, row.slice(0, -1), row + '\textra', row + '\t\r\n',
    row.replace('\t0\t', '\t-1\t'), row.replace('\t0\t', '\t9007199254740992\t'),
    row.replace('docs/', '../'), row.replace('docs/', 'docs\\'), row.replace('docs/', '/'),
    row.replace('docs/', 'C:/'), row.replace('docs/', 'docs./'), row + '\n' + row.toUpperCase()]) {
    assert.throws(() => parseInventory(header + invalid));
  }
});

test('indexed artifacts match the inventory and checked-out copies have not drifted', () => {
  const report = auditInventory();
  assert.deepEqual(report.changed, [], 'Review local changes to historical binaries.');
});

test('local links resolve in the public documentation', () => {
  for (const doc of ['readme.md', 'readme_zh.md', 'COMPATIBILITY.md', 'THIRD_PARTY_NOTICES.md',
    'docs/architecture.md']) {
    const source = read(doc).replace(/^```[^\n]*\n[\s\S]*?^```\s*$/gm, '');
    for (const [, target] of source.matchAll(/\]\(([^\s)]+)\)/g)) {
      if (/^(?:https?:|#|mailto:)/i.test(target)) continue;
      const path = resolve(root, dirname(doc), decodeURIComponent(target.split('#')[0]));
      const rel = relative(root, path);
      assert.ok(!isAbsolute(rel) && !rel.startsWith('..'), doc + ' links outside this repository');
      assert.ok(statSync(path).isFile() || statSync(path).isDirectory(), doc + ' has a broken link');
    }
  }
});

test('neither README advertises a fixed test pass rate', () => {
  for (const doc of ['readme.md', 'readme_zh.md']) {
    assert.ok(!/27(?:%2f|\/)27|100(?:%25|%)|\]\(LICENSE\)/i.test(read(doc)),
      doc + ' should describe the evidence without a static success claim or missing license link');
  }
});

test('the withdrawn example and its binary are absent from the working tree', () => {
  // Include ignored and untracked entries. The historical index may still list
  // deletions before staging, so the inventory check alone cannot enforce this.
  for (const dir of ['examples', 'release_artifacts']) {
    for (const name of readdirSync(resolve(root, dir))) {
      assert.ok(!/mimikatz/i.test(name), 'Withdrawn content found in ' + dir);
    }
  }
});

test('workflow and local release scripts omit the withdrawn credential tool', () => {
  for (const [dir, pattern] of [
    ['.github/workflows', /\.ya?ml$/i],
    ['examples', /^build_all\./i],
    ['.', /^(?:sync_release\.|CMakeLists\.txt$)/i],
  ]) {
    for (const file of readdirSync(resolve(root, dir)).filter(name => pattern.test(name))) {
      assert.ok(!/mimikatz/i.test(read(dir + '/' + file)), dir + '/' + file);
    }
  }
});

test('release excludes standalone loaders and includes the linked evidence', () => {
  const release = read('.github/workflows/release.yml');
  assert.ok(!/(?:sc|cs)loader|27(?:%2f|\/)27|100(?:%25|%)/i.test(release),
    'Unexpected loader or fixed test claim in release workflow');
  const documents = ['readme.md', 'readme_zh.md', 'COMPATIBILITY.md',
    'THIRD_PARTY_NOTICES.md', 'docs/artifact-inventory.tsv', 'docs/architecture.md'];
  const copies = release.split(/\r?\n/).filter(line => /^\s+Copy-Item .*"\$sdk\//.test(line));
  for (const doc of documents) {
    const target = doc.startsWith('docs/') ? '"$sdk/docs/"' : '"$sdk/"';
    assert.ok(copies.some(line => line.includes('"' + doc + '"') && line.includes(target)),
      'Missing SDK documentation: ' + doc);
  }
  assert.ok(!/binary is in sync|all .* tests passed/i.test(read('.github/workflows/ci.yml')),
    'CI claims more than the timestamp comparison or regression plan establishes');
});
