import assert from 'node:assert/strict';
import { existsSync } from 'node:fs';
import { posix, resolve } from 'node:path';
import { test } from 'node:test';
import { git, read, root } from './workspace.mjs';

test('public presets share the Windows x64 target and select independent build types', () => {
  const { configurePresets } = JSON.parse(read('CMakePresets.json'));
  const base = configurePresets.find(p => p.name === 'windows-base');
  assert.ok(base?.hidden);
  assert.deepEqual(base.condition, {type: 'equals', lhs: '${hostSystemName}', rhs: 'Windows'});
  assert.equal(base.architecture.value, 'x64');
  const visible = configurePresets.filter(p => !p.hidden);
  assert.deepEqual(visible.map(p => p.name).sort(), ['x64-debug', 'x64-release']);
  for (const p of visible) {
    assert.equal(p.inherits, base.name);
    assert.equal(p.architecture, undefined);
    assert.equal(p.condition, undefined);
    assert.equal(p.cacheVariables.CMAKE_BUILD_TYPE, p.name === 'x64-debug' ? 'Debug' : 'Release');
  }
});

test('documented LLVM major agrees with explicit paths in project configuration', () => {
  const expected = read('readme.md').match(/\bLLVM (\d+)\b/)?.[1];
  assert.ok(expected, 'Missing LLVM reference in the English overview');
  for (const file of ['readme_zh.md', 'vs/MemLLVM.props', '.github/workflows/ci.yml',
    '.github/workflows/release.yml', 'ltl/build_ltl.bat', 'tests/run_cpp_tests.bat']) {
    const versions = [...read(file).matchAll(/\bLLVM[- ](\d+)\b/gi)].map(m => m[1]);
    assert.deepEqual([...new Set(versions)], [expected], file);
  }
});

// Only explicit include paths can be assessed without running the preprocessor.
function crossesBoundary(file, include) {
  const owner = file.split('/')[0].toLowerCase();
  const path = include.replaceAll('\\', '/').toLowerCase();
  if (/^(?:memllvm|ltl|tools|vs|examples|tests|csloader)\//.test(path)) {
    return posix.normalize(path).split('/')[0] !== owner;
  }
  if (!path.includes('..')) return false;
  return posix.join(posix.dirname(file), path).split('/')[0].toLowerCase() !== owner;
}

test('explicit source includes stay within each module', () => {
  assert.ok(crossesBoundary('ltl/src/a.cpp', '..\\..\\Tools\\example.h'));
  assert.ok(crossesBoundary('MemLLVM/a.h', 'tests/example.h'));
  assert.ok(!crossesBoundary('ltl/src/a.cpp', '../include/config.h'));
  for (const dir of ['MemLLVM', 'ltl', 'Tools', 'vs']) {
    const sources = git(['ls-files', '-z', '--cached', '--others', '--exclude-standard', '--', dir])
      .split('\0').filter(name => /\.(?:c|cc|cpp|h|hpp|ixx)$/i.test(name) && existsSync(resolve(root, name)));
    assert.ok(sources.length, 'No sources found in ' + dir);
    for (const name of sources) {
      for (const [, path] of read(name).matchAll(/^\s*#\s*include\s*["<]([^">\r\n]+)[">]/gm)) {
        assert.ok(!crossesBoundary(name, path), 'Review cross-module include in ' + name);
      }
    }
  }
});

test('generated test modules and local window settings stay out of source control', () => {
  const local = ['tests/std.pcm', 'tests/my_module.pcm', 'imgui.ini'];
  assert.deepEqual(git(['check-ignore', '--no-index', '-z', '--stdin'],
    local.join('\0') + '\0').split('\0').filter(Boolean), local);
  // Deleted files may still be in the index before the first cleanup commit.
  const tracked = git(['ls-files', '-z']).split('\0').filter(name =>
    (/\.pcm$/i.test(name) && name !== 'ltl/modules/std.pcm') || /^imgui\.ini$/i.test(name));
  assert.deepEqual(tracked.filter(name => existsSync(resolve(root, name))), []);
});

test('pull request CI keeps checks independent of the two legacy binary jobs', () => {
  const ci = read('.github/workflows/ci.yml');
  const jobs = new Map([...ci.matchAll(/^  ([\w-]+):\r?\n((?: {4}.*\r?\n|\r?\n)*)/gm)]
    .map(([, id, body]) => [id, body]));
  assert.match(jobs.get('repository-checks'), /node --test/);
  assert.doesNotMatch(jobs.get('repository-checks'), /^    (?:if|needs):|Expand-Archive|run_cpp_tests/gmi);
  for (const id of ['test-examples', 'test-regression']) {
    assert.match(jobs.get(id), /^    if: github\.event_name == 'push'\s*$/m, id);
  }
});
