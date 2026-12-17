// Optional post-build step: repack dist/**/*.gz with Zopfli (about 4-5% smaller than zlib -9).
// The web partition is nearly full, so every block counts. Skipped silently if the `zopfli` CLI is not installed.
// Install: brew install zopfli  |  apt install zopfli
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { gunzipSync } from 'node:zlib';

try {
  execFileSync('zopfli', ['--help'], { stdio: 'ignore' });
} catch (e) {
  if (e.code === 'ENOENT') {
    console.log('zopfli not installed, keeping the zlib output.');
    process.exit(0);
  }
}

const walk = (dir) =>
  readdirSync(dir).flatMap((n) => {
    const p = join(dir, n);
    return statSync(p).isDirectory() ? walk(p) : p.endsWith('.gz') ? [p] : [];
  });

const tmp = mkdtempSync(join(tmpdir(), 'zopfli-'));
let before = 0;
let after = 0;
for (const file of walk('dist')) {
  const old = readFileSync(file);
  const raw = join(tmp, 'raw');
  writeFileSync(raw, gunzipSync(old));   // the zopfli CLI cannot read stdin
  const packed = execFileSync('zopfli', ['--i50', '-c', raw], { maxBuffer: 64 << 20 });
  before += old.length;
  if (packed.length < old.length) writeFileSync(file, packed);
  after += Math.min(packed.length, old.length);
}
rmSync(tmp, { recursive: true, force: true });
console.log(`zopfli: ${before} -> ${after} bytes`);
