// Resolver alias Mochi — satu implementasi kanonik, banyak specifier.
//
// Sumber spek: ../patch-batch-C.md (§1-§3, §5) dan ../patch-batch-D.md (P0-1).
//
// Aturan inti:
// - `@mochi:<nama>`, `@mochi/<nama>`, dan (hanya daftar node-compat)
//   `node:<nama>` resolve ke path absolut yang SAMA, supaya singleton
//   (Buffer, EventEmitter, registry AsyncLocalStorage, diagnostics
//   channels, process, stream) tidak pecah jadi dua instance.
// - Colon hanya hidup di specifier resolver, TIDAK PERNAH jadi nama
//   folder (ilegal di Windows, bermasalah di APFS/Finder).
// - Nama kanonik = nama pendek (`events`, `fs`, `os`, ...). Nama lama
//   berprefix `mochi` (`mochievents`, `mochios`, ...) adalah alias lama
//   yang tetap jalan dan menunjuk implementasi kanonik yang sama;
//   folder fisiknya tetap folder lama itu (mis. events ->
//   mochievents/src/index.js, contoh persis patch-batch-C §3).
// - Pengecualian fs (patch-batch-C §2, §5): kanonik `fs` adalah muka
//   node:fs di folder `fs/`. `mochifs` BUKAN alias fs — itu layer
//   primitif di bawahnya, kanoniknya `fs-primitives`. Jadi
//   @mochi:fs !== @mochi:mochifs, tapi @mochi:mochifs ===
//   @mochi:fs-primitives.
//
// Layout entry diasumsikan template patch-batch-C §3 / patch-batch-D
// P0-4: `<folder-fisik>/src/index.js`, kecuali metal (`index.js` di
// root folder, patch-batch-C §5) dan mmtool
// (`mochimetal/mochi_modules/mmtool/index.js`).

import path from 'node:path';
import { fileURLToPath } from 'node:url';

/** Alias lama (nama folder lama) -> nama kanonik. */
export const MOCHI_ALIASES = Object.freeze({
  // Batch C
  mochievents: 'events',
  mochibuffer: 'buffer',
  mochiasync_hooks: 'async_hooks',
  mochidiagnostics_channel: 'diagnostics_channel',
  mochifetch: 'fetch',
  mochiglobals: 'globals',
  mochihttp: 'http',
  mochihttps: 'https',
  mochijsnative_stub: 'jsnative-stub',
  mochimetal: 'metal',
  mochimodule: 'module',
  mochifs: 'fs-primitives', // layer primitif, bukan alias fs (lihat header)
  // Batch D
  mochios: 'os',
  mochipath: 'path',
  mochiprocess: 'process',
  mochinet: 'net',
  mochiperf_hooks: 'perf_hooks',
  mochistream: 'stream',
  mochitimers: 'timers',
  mochiurl: 'url',
  mochiutil: 'util',
  mochiworker_threads: 'worker_threads',
  'mochineon-arm': 'neon-arm',
  mochisand_shell: 'sand_shell',
  mochinode: 'node',
  mochiws: 'ws',
  wasmyberry: 'wasmy',
});

/**
 * Nama kanonik -> lokasi fisik relatif terhadap root modul.
 * `base` = folder fisik, `entry` = file entry relatif terhadap base.
 * Subpath specifier ditempel di bawah `base`.
 */
const PHYSICAL = Object.freeze({
  // Batch C
  dynalib: { base: 'dynalib', entry: 'src/index.js' },
  events: { base: 'mochievents', entry: 'src/index.js' },
  express: { base: 'express', entry: 'src/index.js' },
  fs: { base: 'fs', entry: 'src/index.js' },
  'fs-primitives': { base: 'mochifs', entry: 'src/index.js' },
  async_hooks: { base: 'mochiasync_hooks', entry: 'src/index.js' },
  buffer: { base: 'mochibuffer', entry: 'src/index.js' },
  diagnostics_channel: { base: 'mochidiagnostics_channel', entry: 'src/index.js' },
  fetch: { base: 'mochifetch', entry: 'src/index.js' },
  globals: { base: 'mochiglobals', entry: 'src/index.js' },
  http: { base: 'mochihttp', entry: 'src/index.js' },
  https: { base: 'mochihttps', entry: 'src/index.js' },
  'jsnative-stub': { base: 'mochijsnative_stub', entry: 'src/index.js' },
  metal: { base: 'mochimetal', entry: 'index.js' },
  mmtool: { base: 'mochimetal/mochi_modules/mmtool', entry: 'index.js' },
  module: { base: 'mochimodule', entry: 'src/index.js' },
  // Batch D
  os: { base: 'mochios', entry: 'src/index.js' },
  path: { base: 'mochipath', entry: 'src/index.js' },
  process: { base: 'mochiprocess', entry: 'src/index.js' },
  net: { base: 'mochinet', entry: 'src/index.js' },
  perf_hooks: { base: 'mochiperf_hooks', entry: 'src/index.js' },
  stream: { base: 'mochistream', entry: 'src/index.js' },
  timers: { base: 'mochitimers', entry: 'src/index.js' },
  url: { base: 'mochiurl', entry: 'src/index.js' },
  util: { base: 'mochiutil', entry: 'src/index.js' },
  worker_threads: { base: 'mochiworker_threads', entry: 'src/index.js' },
  'neon-arm': { base: 'mochineon-arm', entry: 'src/index.js' },
  sand_shell: { base: 'mochisand_shell', entry: 'src/index.js' },
  node: { base: 'mochinode', entry: 'src/index.js' },
  ws: { base: 'mochiws', entry: 'src/index.js' },
  wasmy: { base: 'wasmyberry', entry: 'src/index.js' },
});

/**
 * Daftar node-compat: hanya nama ini yang boleh diakses lewat
 * `node:<nama>`. Batch C §1: events fs http https module async_hooks
 * diagnostics_channel buffer. Batch D: shim berbentuk builtin Node
 * os path process net perf_hooks stream timers url util
 * worker_threads. Di luar daftar (express, fetch, globals, dynalib,
 * metal, ...) `node:<nama>` BUKAN alias dan resolve ke null.
 */
export const NODE_COMPAT = Object.freeze([
  'async_hooks',
  'buffer',
  'diagnostics_channel',
  'events',
  'fs',
  'http',
  'https',
  'module',
  'net',
  'os',
  'path',
  'perf_hooks',
  'process',
  'stream',
  'timers',
  'url',
  'util',
  'worker_threads',
]);
const NODE_COMPAT_SET = new Set(NODE_COMPAT);

/** Semua nama kanonik yang dikenal tabel. */
export const CANONICAL_NAMES = Object.freeze(Object.keys(PHYSICAL).sort());

// Nama modul: lowercase saja. Uppercase ditolak supaya tidak ada dua
// nama yang bertabrakan di filesystem case-insensitive (APFS) tapi
// beda di ext4 (patch-batch-C §7).
const NAME_RE = /^[a-z0-9][a-z0-9_-]*$/;
const SPECIFIER_RE = /^(@mochi[:/]|node:)([a-z0-9][a-z0-9_-]*)(\/.*)?$/;

// Root default: folder induk dari folder modul ini (multiplatform/),
// tempat folder fisik mochi<nama> diasumsikan bersebelahan.
const DEFAULT_ROOT = fileURLToPath(new URL('../../', import.meta.url));

function isSafeSubpath(subpath) {
  if (subpath === '') return true;
  if (!subpath.startsWith('/') || subpath.includes('\\') || subpath.includes('\0')) {
    return false;
  }
  // Tolak traversal dan segmen kosong/colon: colon tidak boleh sampai
  // jadi segmen path, `..` tidak boleh keluar dari folder fisik.
  return subpath
    .slice(1)
    .split('/')
    .every((seg) => seg !== '' && seg !== '.' && seg !== '..' && !seg.includes(':'));
}

/**
 * Parse specifier jadi { kind, name, subpath } atau null.
 * kind: 'mochi' untuk @mochi:/@mochi/, 'node' untuk node:.
 * `unsafe: true` bila bentuknya specifier kita tapi subpath-nya
 * berbahaya (traversal/colon/backslash) — pemanggil memutuskan
 * throw (resolve) atau null (canonicalName).
 */
function parseSpecifier(specifier) {
  if (typeof specifier !== 'string' || specifier === '' || /\s/.test(specifier)) {
    return null;
  }
  const m = SPECIFIER_RE.exec(specifier);
  if (!m) {
    // Mengklaim namespace kita tapi bentuknya rusak (uppercase,
    // backslash, nama kosong, ...): tandai unsafe supaya resolve
    // fail-closed, bukan diam-diam fall-through.
    if (specifier.startsWith('@mochi:') || specifier.startsWith('@mochi/')) {
      return { kind: 'mochi', name: '', subpath: '', unsafe: true };
    }
    const nodeName = /^node:([a-z0-9][a-z0-9_-]*)/.exec(specifier)?.[1];
    if (nodeName && NODE_COMPAT_SET.has(nodeName)) {
      return { kind: 'node', name: nodeName, subpath: '', unsafe: true };
    }
    return null;
  }
  const kind = m[1] === 'node:' ? 'node' : 'mochi';
  const name = m[2];
  const subpath = m[3] || '';
  if (kind === 'node' && !NODE_COMPAT_SET.has(name)) return null;
  return { kind, name, subpath, unsafe: !isSafeSubpath(subpath) };
}

/**
 * Nama kanonik dari nama bare, alias lama, atau specifier penuh.
 *
 * - canonicalName('events') === 'events'
 * - canonicalName('mochievents') === 'events'      (alias lama)
 * - canonicalName('@mochi:mochievents') === 'events'
 * - canonicalName('@mochi/metal/src/ts.js') === 'metal' (subpath diabaikan)
 * - canonicalName('node:events') === 'events'
 * - canonicalName('node:express') === null  (bukan node-compat)
 * - canonicalName('fs') === 'fs', canonicalName('mochifs') === 'fs-primitives'
 *
 * Nama bare yang tidak dikenal -> null (bare tidak mengklaim namespace
 * mochi). Sebaliknya `@mochi:<nama-baru>` yang belum ada di tabel
 * diteruskan apa adanya sebagai kanoniknya sendiri, supaya modul baru
 * tetap singleton lintas `@mochi:`/`@mochi/` sebelum didaftarkan
 * (regex generik patch-batch-D P0-1). Input tidak valid -> null,
 * fungsi ini tidak pernah throw.
 */
export function canonicalName(input) {
  if (typeof input !== 'string' || input === '' || /\s/.test(input)) return null;

  const parsed = parseSpecifier(input);
  if (parsed) {
    if (parsed.unsafe) return null;
    return MOCHI_ALIASES[parsed.name] ?? parsed.name;
  }
  // Specifier berprefix tapi tidak lolos parse (mis. node:express,
  // @mochi:Events) bukan nama bare.
  if (input.includes(':') || input.includes('/')) return null;
  if (!NAME_RE.test(input)) return null;
  if (Object.hasOwn(MOCHI_ALIASES, input)) return MOCHI_ALIASES[input];
  if (Object.hasOwn(PHYSICAL, input)) return input;
  return null;
}

/**
 * Resolve specifier alias ke satu path absolut kanonik.
 *
 * resolveMochiSpecifier('@mochi:events', { root })
 * resolveMochiSpecifier('@mochi/events', { root })
 * resolveMochiSpecifier('node:events', { root })
 *   -> ketiganya { canonical: 'events', subpath: '',
 *        cacheKey: 'mochi:events',
 *        path: '<root>/mochievents/src/index.js' }  // path SAMA persis
 *
 * @param {string} specifier
 * @param {{ root?: string }} [options] root = folder yang berisi folder
 *   fisik mochi<nama>; default folder induk modul ini. Root relatif
 *   di-resolve terhadap cwd.
 * @returns {{ specifier: string, canonical: string, subpath: string,
 *   cacheKey: string, path: string } | null}
 *   null bila specifier bukan milik resolver ini (relatif, bare package
 *   lain, node:<di luar daftar node-compat>) — loader boleh fall-through.
 * @throws {TypeError} bila specifier mengklaim namespace @mochi/node:
 *   tapi subpath-nya traversal/colon/backslash. Fail-closed: jangan
 *   fall-through untuk specifier yang mengaku punya kita.
 */
export function resolveMochiSpecifier(specifier, options = {}) {
  const parsed = parseSpecifier(specifier);
  if (!parsed) return null;
  if (parsed.unsafe) {
    throw new TypeError(
      `resolveMochiSpecifier: subpath tidak aman di ${JSON.stringify(specifier)}`,
    );
  }

  const canonical = MOCHI_ALIASES[parsed.name] ?? parsed.name;
  // Modul @mochi: baru yang belum terdaftar: folder fisik = nama
  // kanoniknya sendiri, entry template src/index.js.
  const physical = PHYSICAL[canonical] ?? { base: canonical, entry: 'src/index.js' };

  const root = path.resolve(options.root ?? DEFAULT_ROOT);
  const rel = parsed.subpath
    ? path.join(physical.base, ...parsed.subpath.slice(1).split('/'))
    : path.join(physical.base, ...physical.entry.split('/'));
  const absPath = path.join(root, rel);

  return {
    specifier,
    canonical,
    subpath: parsed.subpath,
    // Cache key per patch-batch-D P0-1; identitas singleton yang
    // otoritatif tetap `path` absolut di atas.
    cacheKey: `mochi:${canonical}${parsed.subpath}`,
    path: absPath,
  };
}

// --- Nama file native -------------------------------------------------

const PLATFORM_EXT = Object.freeze({
  win32: '.dll',
  windows: '.dll',
  linux: '.so',
  android: '.so',
  darwin: '.dylib',
  macos: '.dylib',
  osx: '.dylib',
  ios: '.dylib', // catatan: di iOS umumnya static-link, nama ini untuk bundle dinamis
});

// Token arch per keluarga platform: Linux memakai aarch64, Apple dan
// Windows memakai arm64 untuk silicon yang sama; x64/amd64 dinormalkan
// ke x86_64 di mana-mana.
function archToken(arch, ext) {
  switch (arch) {
    case 'x64':
    case 'amd64':
    case 'x86_64':
      return 'x86_64';
    case 'arm64':
    case 'aarch64':
      return ext === '.so' ? 'aarch64' : 'arm64';
    case 'ia32':
    case 'x86':
      return 'x86';
    case 'arm':
      return 'arm';
    default:
      return null;
  }
}

// Ekstensi yang mungkin ter-hardcode pemanggil, termasuk .so berversi.
const HARDCODED_EXT_RE = /(?:\.so(?:\.\d+)+|\.(?:dll|so|dylib|exe|node))$/i;
// Suffix arch yang mungkin sudah menempel, dibuang sebelum dipasang ulang.
const HARDCODED_ARCH_RE = /-(?:x86_64|aarch64|arm64|amd64|x64|ia32|x86|arm)$/i;

/**
 * Nama file native untuk platform/arch tujuan, format
 * `<base>-<archToken><ext>`:
 *
 * - nativeFileName('mochinode_net', 'win32', 'x64')    -> 'mochinode_net-x86_64.dll'
 * - nativeFileName('mochinode_net', 'linux', 'x64')    -> 'mochinode_net-x86_64.so'
 * - nativeFileName('mochinode_net', 'linux', 'arm64')  -> 'mochinode_net-aarch64.so'
 * - nativeFileName('mochinode_net', 'darwin', 'arm64') -> 'mochinode_net-arm64.dylib'
 * - nativeFileName('kernel32.dll', 'linux', 'x64')     -> 'kernel32-x86_64.so'
 *   (ekstensi/suffix arch hardcode dibuang dulu, lalu dipasang yang benar)
 *
 * platform/arch default dari process bila ada; bila tidak ada,
 * default POSIX linux/arm64 — bukan win32/x64 (patch-batch-D P0-3).
 * Platform/arch tidak dikenal -> RangeError (jangan menebak Windows).
 * Nama berisi pemisah path/colon -> TypeError; fungsi ini menerima
 * nama file, bukan path.
 */
export function nativeFileName(name, platform, arch) {
  if (typeof name !== 'string' || name === '' || /[/\\:\0]/.test(name)) {
    throw new TypeError(
      `nativeFileName: nama tidak valid ${JSON.stringify(name)} (nama file saja, tanpa path/colon)`,
    );
  }
  const plat = String(
    platform ?? globalThis.process?.platform ?? 'linux',
  ).toLowerCase();
  const ext = PLATFORM_EXT[plat];
  if (!ext) {
    throw new RangeError(
      `nativeFileName: platform tidak dikenal ${JSON.stringify(plat)} ` +
        `(didukung: ${Object.keys(PLATFORM_EXT).join(', ')})`,
    );
  }
  const archRaw = String(arch ?? globalThis.process?.arch ?? 'arm64').toLowerCase();
  const token = archToken(archRaw, ext);
  if (!token) {
    throw new RangeError(
      `nativeFileName: arch tidak dikenal ${JSON.stringify(archRaw)} ` +
        '(didukung: x64, amd64, x86_64, arm64, aarch64, ia32, x86, arm)',
    );
  }

  const base = name.replace(HARDCODED_EXT_RE, '').replace(HARDCODED_ARCH_RE, '');
  if (!/^[A-Za-z0-9][A-Za-z0-9._-]*$/.test(base) || base.endsWith('.') || base.endsWith('-')) {
    throw new TypeError(`nativeFileName: base nama tidak valid dari ${JSON.stringify(name)}`);
  }
  return `${base}-${token}${ext}`;
}
