import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const root = fileURLToPath(new URL('../', import.meta.url));
export const read = name => readFileSync(resolve(root, name), 'utf8');
export const git = (args, input) => execFileSync('git', args, {
  cwd: root, input, encoding: 'utf8', maxBuffer: 8 * 1024 * 1024,
});
