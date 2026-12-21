// Writes APRS-X2.app.txt, the single file that "Open files" of the site's Make page takes.
//   node tools/pack.mjs PATH_TO_OPEN_UV5R_MINI
import { cpSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const root = resolve(import.meta.dirname, '..');
const firmware = resolve(process.argv[2] || join(root, '../Open-UV5R-Mini'));
const apps = mkdtempSync(join(tmpdir(), 'aprs-x2-'));
try {
  cpSync(join(root, 'src'), join(apps, 'aprsx2'), { recursive: true });
  process.env.UV5R_APPS = apps;            // read when userbuild.mjs loads
  const { appCode } = await import(pathToFileURL(join(firmware, 'tests/userbuild.mjs')));
  writeFileSync(join(root, 'APRS-X2.app.txt'), appCode('aprsx2'));
} finally {
  rmSync(apps, { recursive: true });
}
