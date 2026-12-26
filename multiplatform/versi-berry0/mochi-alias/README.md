# @mochi/alias — resolver alias Mochi

Satu implementasi kanonik, banyak specifier. Mengikuti
`../patch-batch-C.md` (§1–§3, §5) dan `../patch-batch-D.md` (P0-1).

```js
import { resolveMochiSpecifier, canonicalName, nativeFileName } from '@mochi/alias';

resolveMochiSpecifier('@mochi:events', { root });
// { canonical: 'events', subpath: '', cacheKey: 'mochi:events',
//   path: '<root>/mochievents/src/index.js' }
resolveMochiSpecifier('@mochi/events', { root }).path; // sama persis
resolveMochiSpecifier('node:events', { root }).path;   // sama persis
resolveMochiSpecifier('@mochi:mochievents', { root }).path; // alias lama, sama

canonicalName('mochios');        // 'os'
canonicalName('node:express');   // null — bukan node-compat
nativeFileName('mochinode_net', 'linux', 'arm64');  // 'mochinode_net-aarch64.so'
nativeFileName('kernel32.dll', 'darwin', 'arm64');  // 'kernel32-arm64.dylib'
```

## Aturan

- `@mochi:<nama>` dan `@mochi/<nama>` selalu alias satu sama lain.
  `node:<nama>` hanya untuk daftar node-compat: `async_hooks buffer
  diagnostics_channel events fs http https module net os path
  perf_hooks process stream timers url util worker_threads`.
  Di luar daftar (mis. `node:express`, `node:fetch`) hasilnya `null`.
- Semua alias satu modul resolve ke **path absolut yang sama** —
  identitas singleton dijaga di level path, bukan re-export.
- Colon hanya di specifier, tidak pernah jadi nama folder
  (ilegal Windows, bermasalah APFS/Finder). Nama lowercase saja.
- Nama kanonik = nama pendek (`events`, `os`, `buffer`, ...); nama
  lama berprefix `mochi` adalah alias yang tetap jalan, folder
  fisiknya folder lama (`events` → `mochievents/src/index.js`).
- `fs` ≠ `mochifs`: `fs` muka `node:fs`, `mochifs` layer primitif
  dengan kanonik `fs-primitives` (patch-batch-C §5).
- Subpath diteruskan apa adanya di bawah folder fisik:
  `@mochi/metal/src/ts.js` → `<root>/mochimetal/src/ts.js`.
  Subpath traversal/colon/backslash melempar `TypeError`
  (fail-closed), specifier bukan milik resolver mengembalikan `null`
  supaya loader bisa fall-through.
- Modul `@mochi:<nama-baru>` yang belum terdaftar diteruskan sebagai
  kanoniknya sendiri (folder fisik = nama itu, entry `src/index.js`),
  jadi tetap singleton sebelum didaftarkan ke tabel.
- `root` = folder berisi folder fisik `mochi<nama>`; default folder
  induk modul ini. Entry diasumsikan template `<folder>/src/index.js`,
  kecuali `metal` (`mochimetal/index.js`) dan `mmtool`
  (`mochimetal/mochi_modules/mmtool/index.js`).

## nativeFileName(name, platform, arch)

Format `<base>-<archToken><ext>`: `.dll` (win32), `.so`
(linux/android), `.dylib` (darwin/macos/ios — di iOS umumnya
static-link, nama ini untuk bundle dinamis). Token arch: `x64`/`amd64`
→ `x86_64`; `arm64`/`aarch64` → `aarch64` di Linux, `arm64` di
Apple/Windows. Ekstensi dan suffix arch yang ter-hardcode di `name`
(`kernel32.dll`, `libfoo.so.1`, `foo-x86_64.dll`) dibuang dulu lalu
dipasang yang benar. Platform/arch tidak dikenal melempar
`RangeError` — tidak menebak Windows. Default platform/arch dari
`process`, fallback POSIX `linux`/`arm64`.

## Test

```sh
node --test
```
