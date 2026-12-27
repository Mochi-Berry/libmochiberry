# libwasmyberry / WasmyBerry

Runtime WebAssembly kecil, embeddable, untuk ekosistem MochiBerry/Berry Lab. Seluruh interpreter, CLI, dan test suite ditulis **full Zig 0.13** — tanpa dependency C/Python/Node saat build maupun test.

- **C ABI stabil** (`include/wasmyberry.h`) untuk plugin native `mochiwasmy` di MBJS.
- **WASM MVP+**: reference types, bulk memory/table, multi-value, **SIMD `v128` lengkap** (termasuk relaxed SIMD).
- **WASI preview1** lengkap dengan **filesystem ber-sandbox** (preopen + `path_open` dkk).
- **22 test pure-Zig** (`zig build test`), tanpa `wat2wasm`.

## Daftar isi
- [Ringkasan fitur](#ringkasan-fitur)
- [Build & artefak](#build--artefak)
- [CLI](#cli)
- [C ABI](#c-abi)
- [WASI](#wasi)
- [SIMD `v128`](#simd-v128)
- [Validasi & hardening](#validasi--hardening)
- [Test suite](#test-suite)
- [Batasan](#batasan)
- [Integrasi MochiBerry](#integrasi-mochiberry)
- [Layout repo](#layout-repo)
- [Dokumentasi lanjutan](#dokumentasi-lanjutan)

## Ringkasan fitur

| Area | Cakupan |
|---|---|
| Tipe nilai | `i32`, `i64`, `f32`, `f64`, `v128`, `funcref`/`externref` (`ref.null`, `ref.func`, `ref.is_null`, `ref.eq`) |
| Kontrol | block/loop/if/else/br/br_if/br_table/return/call/call_indirect/unreachable/nop, multi-value result |
| Call indirect | Type check **struktural** + trap `OutOfBounds` / `UninitializedTable` / `IndirectTypeMismatch` |
| Section | type, import, function, table, memory, global, export, **start**, elem, code, data, datacount (custom skip) |
| Table/elem | Elem spec 2.0 flags 0..7 (active/passive/declarative × funcidx/expr), `table.init/elem.drop/copy/fill/grow/get/set/size` |
| Bulk memory | `memory.init/data.drop/copy/fill` (overlap = memmove), `memory.grow` menghormati `max` |
| Numeric | Semua operasi i32/i64/f32/f64, trapping vs saturating truncation, rotasi, clz/ctz/popcnt, reinterpret, sign-extension |
| SIMD | Semua opcode standar `0xFD` 0x00–0xFF + relaxed SIMD `0x100`–`0x114` |
| Imported | Global/memory/table import (default 0 / null), host callback dengan re-entrancy & coercion hasil |
| WASI | Stdio/file I/O, `fd_pread/pwrite`, metadata, `fd_readdir` deterministic, path ops ber-sandbox, args/env, clocks, CSPRNG, `proc_exit` |
| Validasi | Export unik & in-range, limits `max >= min`, type index, elem func index, start signature, datacount |

## Build & artefak

```sh
zig build -Doptimize=ReleaseFast
zig build test                        # 22 test pure-Zig
zig build test -Doptimize=ReleaseSafe
```

Artefak:

| Artefak | Lokasi |
|---|---|
| CLI | `zig-out/bin/wasmyberry` (root `src/cli.zig`) |
| Shared library | `zig-out/bin/wasmyberry.dll` (Windows) / `zig-out/lib/libwasmyberry.{so,dylib}` |
| Static library | `zig-out/lib/libwasmyberry.a` (Linux/macOS) / `zig-out/lib/wasmyberry_static.lib` (Windows) |
| Import library DLL (Windows) | `zig-out/lib/wasmyberry.lib` |

> Windows: static lib sengaja dinamai `wasmyberry_static.lib` agar tidak tertimpa import library DLL. CLI dipisah ke `src/cli.zig` supaya library tidak mengekspor symbol `main`.

Cross build Linux diverifikasi: `zig build -Doptimize=ReleaseFast -Dtarget=x86_64-linux-gnu` menghasilkan `libwasmyberry.a` + `libwasmyberry.so`.

## CLI

```sh
wasmyberry --version
wasmyberry --help
wasmyberry tests/test.wasm --list          # info modul + signature export
wasmyberry tests/test.wasm add 1 2         # 3
wasmyberry tests/test.wasm fact 10         # 3628800
wasmyberry tests/test.wasm abs -42         # 42
wasmyberry tests/test.wasm f64_div         # 2.5
wasmyberry --preopen /=. prog.wasm run     # preopen WASI (bisa diulang)
wasmyberry --preopen /data=D:/tmp/data prog.wasm run
```

- Argumen export di-parse sesuai tipe parameter (`i32/i64/f32/f64`, desimal atau `0x` hex); jumlah dan tipe divalidasi.
- `--preopen GUEST=HOST` dapat diulang sebelum path `.wasm`.
- Di Git Bash gunakan `MSYS_NO_PATHCONV=1` bila guest path diawali `/` (mis. `--preopen /=.`) agar tidak dikonversi shell.

## C ABI

Header publik: [`include/wasmyberry.h`](include/wasmyberry.h). Referensi lengkap: [`docs/ABI.md`](docs/ABI.md).

```c
/* inti */
wasmy_module_parse / wasmy_module_free
wasmy_runtime_new / wasmy_runtime_free / wasmy_instantiate
wasmy_register_host(rt, mod, name, fn, ctx)
wasmy_call(rt, func_idx, args, nargs, out, out_cap, &out_len)
wasmy_export_func_index(rt, name)
wasmy_memory_ptr / wasmy_memory_len

/* perluasan */
wasmy_version()                      -> "0.1.0"
wasmy_last_error(rt)                 -> nama error terakhir
wasmy_module_export_count / wasmy_module_export_info
wasmy_export_global_index
wasmy_global_count / get / set
wasmy_memory_grow / read / write
wasmy_table_count / size / get_func
wasmy_set_args / wasmy_set_env / wasmy_add_preopen
wasmy_exit_code / wasmy_exited
```

`WasmyValue { tag, payload }`: `0`=i32, `1`=i64, `2`=f32 bits, `3`=f64 bits, `4`=v128 (64 bit rendah). Helper inline `wasmy_i32/i64/f32/f64`, `wasmy_as_*`.

## WASI

Detail lengkap: [`docs/WASI.md`](docs/WASI.md).

- **File**: `fd_read/write/close/seek/tell/pread/pwrite/sync/datasync`, `fd_fdstat_get/set_flags`, `fd_filestat_get/set_size/set_times`, `fd_prestat_get/dir_name`, `fd_readdir`.
- **Path (sandbox)**: `path_open`, `path_filestat_get`, `path_create_directory`, `path_remove_directory`, `path_unlink_file`, `path_rename`, `path_symlink`, `path_readlink`.
- **Lainnya**: `args_*`, `environ_*`, `clock_*`, `random_get` (CSPRNG), `proc_exit` (graceful + kode exit), `sched_yield`, `fd_advise/allocate`; fungsi dikenal lain → `ENOSYS` (52).
- **Sandbox**: path absolut, `..`, NUL, dan `:` (drive/ADS) ditolak dengan `ENOTCAPABLE`/`EINVAL`; operasi relatif terhadap handle dirfd preopen. `path_open` tidak membuat direktori.
- `fd_readdir` diurutkan berdasarkan nama sehingga cookie `d_next` stabil untuk pagination.
- `fd_pread`/`fd_pwrite` tidak mengubah posisi file (cursor dipulihkan di Windows).

## SIMD `v128`

Detail lengkap: [`docs/SIMD.md`](docs/SIMD.md).

- Semua opcode SIMD standar `0xFD` 0x00–0xFF: load/store + lane/zero/splat/extend, `v128.const` (termasuk global init), shuffle/swizzle, splat/extract/replace lane, perbandingan int/float, bitwise/bitselect, aritmetika integer (sat/min/max/avgr/abs/neg/popcnt/q15mulr/dot/pairwise/extend/narrow/extmul/shift), operasi f32x4/f64x2, dan konversi float-int.
- Relaxed SIMD `0x100`–`0x114` dengan pilihan deterministik yang diizinkan spec.
- `v128.const` didukung di global initializer.

## Validasi & hardening

`parseModule` menolak modul malformed sebelum instantiate: export duplikat/index salah, `limits` dengan `max < min`, type index fungsi di luar jangkauan, elem segment merujuk fungsi tak ada, `start` tidak valid, `datacount` tidak cocok. Saat runtime, `call_indirect` membandingkan tipe fungsi secara struktural (dua entri tipe identik tetap cocok) dan `doReturn` menjaga stack underflow.

## Test suite

`zig build test` menjalankan **22 test pure-Zig**. Modul WASM dirakit langsung dengan `tests/wasm_builder.zig` (tanpa `wat2wasm`).

| File | Cakupan |
|---|---|
| `tests/tests.zig` | baseline `test.wasm`, `wrb_main.wasm` (987 funcs / 99 imports), start section, elem flags 0/4, call_indirect + trap |
| `tests/tests_bulk.zig` | bulk memory/table, segment passive/declarative, limits, elem flag 5/7, ref ops, table.get/set |
| `tests/tests_imports.zig` | imported global/memory/table, host callback, coercion f64→i32, missing host trap |
| `tests/tests_cabi.zig` | metadata export, global, memory, table, `last_error`, `exit_code/exited` |
| `tests/tests_wasi.zig` | args/env, clock, fdstat/filestat, random, ESPIPE/EBADF/ENOSYS, `proc_exit` |
| `tests/tests_wasi_fs.zig` | preopen, `path_open` sandbox, file r/w/seek/tell/append/truncate/pread/pwrite, set_times, `fd_readdir` sorted+cookie, create/rename/unlink/rmdir, symlink/readlink |
| `tests/tests_numeric.zig` | trap vs saturating truncation, div/rem overflow, bit ops, reinterpret, select, multi-value |
| `tests/tests_validation.zig` | call_indirect tipe struktural, validasi export/limits/elem/type, global `ref.null` |
| `tests/tests_simd.zig` | 60+ fungsi uji seluruh keluarga SIMD standar + relaxed + trap OOB/`UnsupportedSimd` |
| `tests/tests_c_header.zig` | verifikasi header C lewat `@cImport` |

Verifikasi tambahan: program C nyata (gcc + `wasmyberry_static.lib`, termasuk `wasmy_add_preopen`), cross build Linux, dan uji CLI `--preopen` membuat direktori di host.

## Batasan

- Belum ada: threads/atomics (`0xFE`), GC proposal, WASI `poll_oneoff`, socket, `path_link`, `path_filestat_set_times`, rename lintas dirfd (`EXDEV`).
- `v128` penuh di C ABI belum diekspos (hanya 64 bit rendah pada tag 4).
- Runtime tidak thread-safe per instance.
- `path_symlink` di Windows memerlukan hak istimewa; tanpa itu mengembalikan `EPERM`/`EACCES`.

## Integrasi MochiBerry

Plugin native `mochiwasmy` (MBJS native module) memuat `wasmyberry.dll`/static lib lewat `load()`, lalu mengekspos `parseModule/runtimeNew/instantiate/registerHost/call/exportFuncIndex/memoryRead/memoryWrite` serta API global/table/args/env/preopen/exit. Shim JS `WebAssembly` dibangun di atas API ini untuk jalur `whatsapp-rust-bridge`.

## Layout repo

```
src/main.zig        interpreter, WASI shim, SIMD, C ABI export, cliMain
src/cli.zig         entry point CLI (tanpa symbol main di library)
src/wasmyberry.zig  re-export untuk konsumen Zig
include/wasmyberry.h  public C header (diuji via @cImport)
build.zig           build CLI + shared/static lib + test step
docs/               ABI.md, WASI.md, SIMD.md, ARCHITECTURE.md
tests/              test WASM artifacts + pure-Zig suite & wasm_builder
schemas/, mochi.json, manifest.json, package.json, mochi_modules/, node_modules/  struktur TGPM
```

## Dokumentasi lanjutan

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — pipeline parse/instantiate/eksekusi, model state, arsitektur test.
- [`docs/ABI.md`](docs/ABI.md) — referensi C ABI lengkap & contoh embedding.
- [`docs/WASI.md`](docs/WASI.md) — daftar fungsi WASI, sandbox, errno, catatan platform.
- [`docs/SIMD.md`](docs/SIMD.md) — tabel opcode SIMD standar & relaxed.
- [`tests/test_wasm.md`](tests/test_wasm.md) — catatan cakupan & hasil pengujian.
