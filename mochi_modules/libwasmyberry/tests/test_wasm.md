# Catatan pengujian libwasmyberry

Dokumen ini merangkum cakupan test dan verifikasi manual. Referensi teknis lengkap ada di [`docs/`](../docs/).

**Toolchain:** Zig 0.13.0 · **Target uji:** Windows x86_64 + cross build `x86_64-linux-gnu` · **Status:** 22 test pure-Zig lulus.

## Perintah

```sh
zig build -Doptimize=ReleaseFast
zig build test --cache-dir /tmp/zc --global-cache-dir /tmp/zgc
```

## Artefak yang diverifikasi

| Artefak | Catatan |
|---|---|
| `zig-out/bin/wasmyberry(.exe)` | CLI; diuji `--version`, `--list`, `--help`, pemanggilan export, `--preopen` pada modul WASI nyata |
| `zig-out/lib/wasmyberry_static.lib` (Windows) / `libwasmyberry.a` | Di-link dengan program C nyata (gcc) + `include/wasmyberry.h`; sukses `add=42`, `wasmy_add_preopen` → fd 3 |
| `wasmyberry.dll` / `libwasmyberry.so` | Dibangun via `zig build -Doptimize=ReleaseFast`; cross Linux menghasilkan `.a` + `.so` |
| `tests/test.wasm` (749 B) | Baseline 21 export; `abs` sudah diperbaiki (`abs(-42)=42`), `.b64` sinkron |
| `tests/wrb_main.wasm` (747 KB) | Modul besar 987 funcs / 99 imports; parse + instantiate + metadata teruji |

## Cakupan test (`tests/`)

| File | Cakupan utama |
|---|---|
| `tests.zig` | `test.wasm` baseline, `wrb_main.wasm`, start section (valid/invalid), elem flag 0/4, call_indirect + trap |
| `tests_bulk.zig` | `memory.init/data.drop/copy/fill`, `memory.grow` max, `table.init/elem.drop/copy/fill/grow/size`, elem flag 5/7, ref & table.get/set |
| `tests_imports.zig` | imported global/memory/table, host callback add/mul, coercion f64→i32, missing host → `UnsupportedImport` |
| `tests_cabi.zig` | version, last_error, export metadata, global get/set, memory read/write/grow, table metadata, exit helpers |
| `tests_wasi.zig` | args/env, clock res/time, fdstat/filestat, random, ESPIPE/EBADF/ENOSYS, `proc_exit(7)` |
| `tests_wasi_fs.zig` | preopen + prestat, `path_open` sandbox & flags (CREAT/DIRECTORY/EXCL/TRUNC/APPEND), file write/read/seek/tell/close, `fd_pread/pwrite` (cursor tetap), `fd_filestat_set_times`, `fd_readdir` urut + cookie + buffer parsial, `path_create_directory/remove_directory/unlink_file/rename`, `path_symlink/readlink`, penolakan traversal/absolut/colon |
| `tests_numeric.zig` | trapping vs saturating truncation, div/rem overflow, bit ops, reinterpret, f64 min/NaN/signed zero, select, multi-value |
| `tests_validation.zig` | `call_indirect` tipe struktural (dua entri tipe identik), penolakan export index/duplikat/limits/elem/type index, global init `ref.null` |
| `tests_simd.zig` | 60+ fungsi uji SIMD: load/store/lane/splat/zero, const/global, shuffle/swizzle, compare, bitwise/bitselect, int i8/i16/i32/i64, f32x4/f64x2, konversi, relaxed SIMD 0x100–0x114, trap OOB & `UnsupportedSimd` |
| `tests_c_header.zig` | `@cImport("wasmyberry.h")` + panggilan API nyata (header & ABI sinkron) |
| `wasm_builder.zig` | perakit binary WASM pure-Zig (termasuk helper SIMD, global v128, ref.null) |

## Perbaikan & hardening yang tercakup

1. Decoder `ref.null`/`ref.func` (`0xD0`/`0xD2`) diluruskan.
2. `memory.copy`/`table.copy` memakai arah salin benar untuk overlap.
3. `doReturn` mengembalikan `StackUnderflow` alih-alih panic.
4. `memory.grow` menghormati `max`; `memory.init`/`table.init` bounds-check segmen dropped.
5. `call_indirect` membandingkan signature secara struktural, bukan index tipe.
6. Validasi modul: export duplikat/index salah, `limits` tidak valid, type index, elem func index.
7. `fd_readdir` deterministic (sort nama) + cookie pagination.
8. `fd_pread`/`fd_pwrite` menjaga posisi file di Windows; `fd_filestat_set_times` membuka mode r/w bila rights meta-write diminta.
9. `path_open` tidak pernah membuat direktori; sandbox menolak absolut/`..`/`:`/NUL.
10. SIMD opcode tidak valid (mis. `0x9A`) → `UnsupportedSimd`; relaxed SIMD memilih hasil deterministik yang diizinkan spec.

## Catatan bug environment saat bring-up
- Test WASM yang menulis ke stdout mengotori protokol `zig build` `--listen=-`; test `hello` dihapus dari suite otomatis.
- `std.testing.tmpDir` memakai `.zig-cache` relatif (sudah di `.gitignore`).
- Build butuh ruang di drive cache (`--cache-dir`/`--global-cache-dir` bisa diarahkan ke drive lain bila drive sistem penuh).
