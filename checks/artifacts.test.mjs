import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { copyFileSync, lstatSync, mkdirSync, mkdtempSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { test } from 'node:test';
import { root } from './workspace.mjs';

test('artifact report distinguishes edits, unstaged deletions and staged removals', t => {
  const parent = realpathSync(tmpdir());
  const cwd = mkdtempSync(join(parent, 'inventory test '));
  t.after(() => {
    assert.ok(lstatSync(cwd).isDirectory());
    assert.equal(realpathSync(cwd), cwd);
    assert.equal(dirname(cwd), parent);
    rmSync(cwd, {recursive: true, force: true});
  });
  // Never inherit a caller's GIT_DIR, worktree or index, even inside a Git hook.
  const env = Object.fromEntries(Object.entries(process.env).filter(([key]) => !/^GIT_/i.test(key)));
  const options = {cwd, env, encoding: 'utf8'};
  const git = (...args) => execFileSync('git', args, options).trim();
  git('init', '--quiet', '--object-format=sha1');
  for (const dir of ['docs', 'checks']) mkdirSync(join(cwd, dir));
  for (const file of ['artifacts.mjs', 'workspace.mjs']) {
    copyFileSync(join(root, 'checks', file), join(cwd, 'checks', file));
  }
  const name = 'text sample.bin';
  const file = join(cwd, name);
  writeFileSync(file, 'abc');
  git('add', '--force', '--', name);
  const id = git('rev-parse', ':' + name);
  writeFileSync(join(cwd, 'docs/artifact-inventory.tsv'),
    'path\tsize_bytes\tgit_blob_sha1\n' + name + '\t3\t' + id + '\n');

  function report(expectedStatus = 0) {
    const result = spawnSync(process.execPath, ['checks/artifacts.mjs'], options);
    assert.equal(result.status, expectedStatus, result.stderr);
    return JSON.parse(result.stdout);
  }
  const one = {paths: 1, bytes: 3};
  const none = {paths: 0, bytes: 0};
  assert.deepEqual(report(), {historical: one, indexed: one, presentInWorktree: one, changed: []});
  writeFileSync(file, 'xyz'); // A size comparison alone would miss this edit.
  assert.deepEqual(report(1).changed, [name]);
  rmSync(file);
  assert.deepEqual(report(), {historical: one, indexed: one, presentInWorktree: none, changed: []});
  git('add', '-u', '--', name);
  assert.deepEqual(report(), {historical: one, indexed: none, presentInWorktree: none, changed: []});
});
