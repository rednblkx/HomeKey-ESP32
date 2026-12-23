// Post-build step: repack dist/**/*.gz with Zopfli (about 4% smaller than zlib -9, same content).
// The web partition is nearly full, so every 4 KB block counts: without this step the image does not fit.
import { readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { gunzipSync } from 'node:zlib';
import zopfli from '@gfx/zopfli';

const walk = (dir) =>
  readdirSync(dir).flatMap((n) => {
    const p = join(dir, n);
    return statSync(p).isDirectory() ? walk(p) : p.endsWith('.gz') ? [p] : [];
  });

let before = 0;
let after = 0;
for (const file of walk('dist')) {
  const old = readFileSync(file);
  const raw = gunzipSync(old);
  const packed = Buffer.from(await zopfli.gzipAsync(raw, { numiterations: 50 }));
  if (!gunzipSync(packed).equals(raw)) throw new Error(`zopfli: ${file} is damaged`);
  before += old.length;
  if (packed.length < old.length) writeFileSync(file, packed);
  after += Math.min(packed.length, old.length);
}
console.log(`zopfli: ${before} -> ${after} bytes`);
