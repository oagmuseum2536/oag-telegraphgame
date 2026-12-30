// Run with Node.js 22.2+ after changing WEB_VERSION in data/update.html.
import { readFileSync, writeFileSync } from 'node:fs';
import { crc32 } from 'node:zlib';

const read = path => readFileSync(new URL(path, import.meta.url), 'utf8').replace(/\r\n/g, '\n');
const manifest = JSON.parse(read('version.json'));
const source = read('../esp32_cyd_telegraph.ino');
const list = source.match(/WEB_FILES\[\]\s*=\s*\{([^}]+)\}/)[1];
const files = [...list.matchAll(/"([^"]+)"/g)].map(match => match[1]);
const version = read('../data/update.html').match(/const WEB_VERSION = '([^']+)'/)[1];
const checks = Object.fromEntries(files.map(name => [
  name, crc32(read('../data/' + name)).toString(16).padStart(8, '0')
]));

if (!checks['update.html']) throw new Error('Missing OTA page in WEB_FILES');
if (version === manifest.webVersion && JSON.stringify(checks) !== JSON.stringify(manifest.webCRC32)) {
  throw new Error('Increment WEB_VERSION in data/update.html before publishing changed files');
}
manifest.webVersion = version;
manifest.webCRC32 = checks;
writeFileSync(new URL('version.json', import.meta.url), JSON.stringify(manifest, null, 2) + '\n');
