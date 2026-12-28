// Read the legacy runner as text. These checks never run the batch file or its tools.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { read } from './workspace.mjs';

const script = read('tests/run_cpp_tests.bat');
const cases = script.split(/^echo \[\*\] .*?Test (?=\d+:)/gmi).slice(1);

test('the regression plan distinguishes build-only cases from runtime checks', () => {
  assert.deepEqual(cases.map(block => parseInt(block, 10)),
    Array.from({ length: 27 }, (_, index) => index + 1));
  assert.ok(script.includes('27 numbered cases'));
  assert.ok(script.includes('26 cases with runtime checks, 1 build-only case'));
  assert.ok(!/running Test 13:|27\/27|100%|^echo .*?\bpassed\b/im.test(script));
  assert.ok(/Test 13: build only\..*SKIPPED/i.test(cases[12]));
});

test('each planned execution has its own exit status, including both runs of cases 18 and 19', () => {
  for (const [index, block] of cases.entries()) {
    const id = index + 1;
    const expected = id === 13 ? 0 : [18, 19].includes(id) ? 2 : 1;
    // Case 18 includes a direct .exe invocation in addition to the regular runner.
    const events = block.split(/\r?\n/).filter(line =>
      /^(?:"%RUN_BIN%"|"?%TESTS_DIR%\S+\.exe"?)(?:\s|$)|^echo \[Test /i.test(line));
    assert.equal(events.length, 2 * expected, 'Case ' + id);
    for (let run = 1; run <= expected; run++) {
      const label = 'Test ' + id + (expected > 1 ? ' Run ' + run : '');
      assert.ok(!events[2 * run - 2].startsWith('echo '), label);
      assert.ok(events[2 * run - 1] === 'echo [' + label + ' Status: %ERRORLEVEL%]', label);
    }
  }
});
