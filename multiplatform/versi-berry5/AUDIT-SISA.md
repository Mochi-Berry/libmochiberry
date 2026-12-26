# versi-berry5 — Audit sisa dedup uploads (persiapan, TANPA push)

Tanggal audit: 2026-12-27 05:57 WIB (task) / VPS `takashi`
(`vps-eu1.sumopod.my.id:20730`, user `ubuntu`, SSH via proxy CONNECT
`https_proxy`, key `~/.ssh/id_ed25519`).

Metode: **read-only teks + sha256** di VPS. Tidak ada build/test/run/git/
apply/edit di dalam `~/uploads`, tidak ada hapus permanen, tidak ada push.
Bukti mentah: `audit-berry5-raw.txt`, `audit-berry5b-raw.txt` di folder ini.

## Scope

- Folder lama = 53 folder daftar `../audit-uploads-20261226.txt` +
  `../PROGRES-SEMUA-FOLDER.md`.
- **Hadir sekarang: 50/53.** Hilang dari nama lama (diganti versi `*2`,
  TIDAK diaudit sesuai perintah): `mochijsnative`, `mochilara`, `mochimetal`.
- Tidak disentuh: semua `*2`/`MochiLara2`/`mochiide2`, `kori` (baru, di luar
  daftar lama), dan diff Archana `~/libmochiberry`.
- Total 50 folder lama: **5.609 file, 204,2 MiB** (214.165.649 byte),
  sha256 unik **3.097**, salinan duplikat di luar salinan pertama **2.512**
  dalam **869 grup hash** — ini terutama salinan tertanam sevm/shm dan
  template shim, bukan file ` (1)`.

## 1. File ` (1)` — identik/beda (sha256 vs file basis)

| Folder | total ` (1)` | identik | beda | orphan |
|---|---:|---:|---:|---:|
| `libwasmyberry` | 4 | 3 | 1 | 0 |
| `mochiasync_hooks` | 17 | 17 | 0 | 0 |
| **Total** | **21** | **20** | **1** | **0** |

- Banding audit 2026-12-26: total ` (1)` saat itu 281
  (atomics 159, libwasmyberry 60, mochiasync_hooks 32, express 14, fs 14,
  include 2). Sekarang sisa **21** — 260 sudah tidak ada (dedup tahap
  sebelumnya); express/fs/include/atomics sudah bersih dari ` (1)`.
- 20 identik = **950.994 byte (0,91 MiB)** yang bisa dihemat. **Semua** di
  dalam `.git/`: 3 pack `libwasmyberry/.git/objects/pack/* (1).{idx,pack,rev}`
  (910.599+4.936+604 B) dan 17 di `mochiasync_hooks/.git/`
  (14 `hooks/* (1).sample` + 3 pack). Referensi nama file identik itu di
  teks source: **0**.
- 1 beda, JANGAN dibuang: `libwasmyberry/.zig-cache/z/61965a35… (1)`
  (1 byte vs basis 147 byte).
- **Karantina: TIDAK dilakukan.** Alasan jujur: (a) semua sisa identik ada
  di internal `.git` — memindah pack/hooks dari dalam `.git` risikonya
  tidak sepadan dengan 0,91 MiB dan bukan dedup source; (b) konten uploads
  kena execution-risk check sistem yang melarang memindah file-nya tanpa
  persetujuan eksplisit plain dari Sensei untuk memproses konten itu.
  Daftar 20 file + sha256-16 ada di `audit-berry5b-raw.txt` (`DUP1_LIST`),
  siap dieksekusi sebagai karantina reversibel begitu Sensei bilang gas
  secara eksplisit, dengan manifest asal→tujuan + hash sebelum/sesudah.

## 2. Duplikat antar-folder (source saja)

Basis: relatif path sama, **exclude** `.git/`, `build*/`, `results*/`,
`.zig-cache/`, `.tmpbuild/`, `.patchtest/`, dan file ` (1)`.

| Pasangan | A | B | path sama | identik | beda | hanya A | hanya B |
|---|---:|---:|---:|---:|---:|---:|---:|
| `events` vs `mochievents` | 15 | 21 | 14 | 2 | 12 | 1 | 7 |
| `fs` vs `mochifs` | 15 | 34 | 14 | 1 | 13 | 1 | 20 |
| `sevm` vs `shm` | 387 | 528 | 316 | 293 | 23 | 71 | 212 |
| `mochiberry_atomics` vs `mochiberry_tostring` | 332 | 460 | 331 | 330 | 1 | 1 | 129 |
| `cmochicode` vs `cmochicode-aot` (bonus) | 132 | 337 | 85 | 68 | 17 | 47 | 252 |

Kesimpulan per pasangan:

- **events/mochievents & fs/mochifs: bukan duplikat identik.** `events`/`fs`
  shim JS saja (15 file); `mochievents`/`mochifs` superset (mochifs +native
  C/CMake/Makefile/.dll). Tapi `node_modules/src/index.js` **beda** di kedua
  pasangan, jadi pensiun `events`/`fs` hanya aman setelah diff `index.js`
  + manifest diputuskan, bukan asal karantina folder.
- **sevm/shm: duplikat tertanam terbesar.** 293 file identik byte-for-byte
  di path yang sama; 23 beda (antara lain `libdynalib/dynalib.c`,
  `native/mochijsnative.c`, `native/mochinode_dynalib.c`,
  `native/mochinode_sqlite.c`, `node_modules/net/index.js`,
  `node_modules/mochijsnative/index.js`, `package.json`, `AGENTS.md`,
  `README.md`, 3 script AOT). `shm` lebih besar (212 file hanya-di-shm,
  termasuk `node_modules/hono/**` + `examples/shm-app/**`); 71 hanya-di-sevm
  (examples sevm, `mochi.json`, alias libcrypto). Dedup yang benar = satu
  sumber bersama untuk 293 identik + keputusan eksplisit untuk 23 beda,
  bukan menghapus salah satu folder.
- **atomics/tostring: makin bersih.** Source sekarang 330 identik, beda
  hanya **`mbjs.c`** (dulu juga `mbjs-jit.c`/`mbjs-repl.c`/
  `results_full4.err`), hanya-di-atomics 1 file (`tmp/wa-tests.txt`),
  hanya-di-tostring 129. Pensiun atomics tinggal menunggu keputusan
  `mbjs.c` (rekomendasi lama: pertahankan tostring, RegExp.escape ES2025)
  + nasib `tmp/wa-tests.txt`.

## 3. Default salah POSIX tersisa

Pola ketat (source, exclude generated/` (1)`; `=== 'win32'` tidak dihitung):

| Pola | baris | file | lokasi |
|---|---:|---:|---|
| default platform `|| 'win32'` | **6** | 6 | hanya salinan tertanam `sevm` 3 + `shm` 3 |
| default arch `|| 'x64'` | **10** | 10 | sevm 3, shm 3, mochinode 1, mochios 1, mochiprocess 1, mochiyuva 1 |
| default `mbjs.exe` | **33** | 29 | sevm 17, shm 16 (runtime JS hanya 2, sisanya manifest/generator) |
| `kernel32.dll` | **13** | 10 | sevm 9, shm 3, mochiprocess 1 |
| path absolut Windows `X:/…`/`X:\…` (source) | **284** | 143 | sevm 132, shm 102, cmochicode-aot 28, mochisand_shell 7, cmochicode 5, mochinode_sqlite 4, lain 6 |

Detail yang masih salah di POSIX:

- `sevm|shm/node_modules/mochios/index.js:11` `os.platform || 'win32'`,
  `mochipath/index.js:6` `__MOCHI_PLATFORM__ || 'win32'`,
  `mochiprocess/index.js:14` sama, `:32` `execPath … || 'mbjs.exe'`.
  Folder top-level `mochios`/`mochipath`/`mochiprocess` sudah **0**
  default win32 (sudah diperbaiki tahap sebelumnya; mochiprocess top-level
  execPath sudah bercabang win32→`mbjs.exe`/lain→`mbjs`, kernel32-nya
  di belakang guard `platform !== 'win32'`). Jadi sisa default platform
  murni masalah **salinan tertanam sevm/shm yang belum disinkronkan**.
- Default arch `'x64'` 10 titik: benar di x86_64, bohong di arm64 bila
  `__MOCHI_ARCH__`/`process.arch` kosong. Ini sisa lintas folder, bukan
  hanya sevm/shm.
- `mbjs.exe` di manifest: `sevm` 13 manifest + `shm` 12 manifest
  `"engine": "E:/bcf/mochiberry/build_manual/mbjs.exe"` plus generator
  `script/gen_manifests.py` di keduanya — perbaiki generatornya, jangan
  edit 25 manifest satu-satu.

## 4. Hardcode `.dll` tersisa

Binari di 50 folder lama: **`.dll` 52, `.so` 5, `.dylib` 0, `.exe` 178.**
`.so` yang sudah ada: `mochicrypto`, `mochinode_net`, `mochiossil`,
`mochitls`, `mochiws` (masing-masing `mochi_modules/lib/*_x86_64.so`).
`sevm` 18 dll + `shm` 15 dll, 0 `.so`/`.dylib` di keduanya.

Teks source (exclude generated/` (1)`):

| Kategori | baris | file |
|---|---:|---:|
| string `'…dll'` semua source | 384 | 216 |
| pemanggilan load/dynalib/ffi/import `'…dll'` semua source | 115 | 61 |
| string `'…dll'` runtime (tanpa docs/manifest/script-gen/examples/selftest/test) | 153 | 59 |
| pemanggilan `'…dll'` runtime | 38 | 16 |
| `.dll` di manifest JSON (`manifest/mochi/package.json`) | 123 | 94 |
| `.dll` di build file (`Makefile`/`CMakeLists.txt`/`*.cmake`) | 58 | 39 |
| `.dll` di docs `*.md` | 403 | 181 |

Yang menggembirakan: shim native top-level sudah bersih —
`loadNative('mochicrypto'|'mochifs'|'mochinode_dynalib'|'mochinode_net'|
'mochinode_sqlite'|'mochisandbox'|'mochitls'|'mochiwasmy'|'mochiws'|
'mochizlib')` tanpa ekstensi (loader yang memilih ext per platform).

Sisa hardcode runtime yang nyata (di luar komentar/docs):

1. `mochisand_shell/sandbox/runner.mjs:152` `loadNative('mochiws.dll', …)`
   dan `:230` `loadNative('mochisandbox.dll', …)` — padahal
   `mochisand_shell/script/index.js:106` sudah `loadNative('mochiws', …)`.
2. `mochicrypto/mochi_modules/lib/rp.js:1`
   `import("./mochicrypto_x86_64.dll")`.
3. `mochiprocess/node_modules/src/index.js:24` `dynalib('kernel32.dll', …)`
   (ter-guard platform, tapi tetap Windows-only path) dan salinan tertanam
   `sevm|shm/node_modules/mochiprocess/index.js:23` tanpa sinkronisasi.
4. `sevm|shm/mochi_modules/mochijsnative/script/native.js:9` +
   `node_modules/mochijsnative/native.js:9` `mrequire('mochijsnative.dll', …)`
   (4 titik).
5. `sevm/tools/aot/bundle-c99.cjs` 21 baris `ffi("msvcrt/kernel32/ws2_32.dll", …)`
   tertanam sebagai string shim + `sevm/tools/aot/mbshim_c99.js:1` —
   ini blok AOT Windows yang perlu cabang POSIX (libc/libSystem), bukan
   sekadar ganti ekstensi.
6. Kandidat library sistem Windows di C: mis.
   `mochinode_sqlite/…/mochinode_sqlite.c:83-86`
   `sqlite3.dll`, `C:/Python31x/DLLs/sqlite3.dll` (perlu kandidat
   `.so`/`.dylib` sejajar, pola mochizlib/yuva).

## Prioritas berry5 (urutan aman, tanpa push)

1. Sinkronkan salinan tertanam sevm/shm dari top-level yang sudah benar
   (mochios/mochipath/mochiprocess/mochinode): menghapus 6 default win32,
   2 execPath `mbjs.exe`, dan sebagian kernel32 sekaligus. Ini dedup
   293-identik yang paling berdampak.
2. Keputusan `mbjs.c` atomics vs tostring → pensiun atomics ke karantina
   reversibel + manifest (bukan hapus).
3. Diff `index.js` events-vs-mochievents dan fs-vs-mochifs → tetapkan
   kanonik `mochievents`/`mochifs`, `events`/`fs` jadi jembatan alias.
4. 5 titik hardcode runtime di atas (sand_shell 2, rp.js 1, mrequire 4)
   → nama tanpa ekstensi; AOT bundle-c99 diberi cabang POSIX terpisah.
5. Generator manifest (`gen_manifests.py` sevm/shm) → engine path per
   platform, lalu regenerasi; manifest `.dll` 123 baris menyusut dari
   sumbernya.
6. Default arch `'x64'` 10 titik → wajib dari host (`__MOCHI_ARCH__`),
   fallback jujur `unknown`, bukan x64.
7. Karantina 20 file ` (1)` identik di `.git` hanya bila Sensei eksplisit
   gas memproses konten uploads; nilai hematnya kecil (0,91 MiB).

## Belum terbukti / batas

- Audit ini teks+hash saja: tidak ada klaim build/test/runtime dari run ini.
- Apple macOS/iOS runtime tetap UNTESTED (`.dylib` 0 di uploads lama).
- 3 folder lama yang berganti nama `*2` tidak diaudit; angka di sini tidak
  mencakup mereka.
