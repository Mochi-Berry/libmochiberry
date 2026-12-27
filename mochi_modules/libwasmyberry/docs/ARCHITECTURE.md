# Arsitektur libwasmyberry

libwasmyberry adalah runtime WebAssembly yang dapat di-embed, ditulis 100% Zig 0.13. Dokumen ini menjelaskan alur eksekusi, model memori/state, dan arsitektur pengujian.

## 1. Pipeline eksekusi

```
bytes .wasm
   │
   ▼
parseModule()            validasi struktur + section
   │                     (type/import/func/table/memory/global/export/
   │                      start/elem/code/data/datacount)
   ▼
*Module                  data statis: types, func_types, locals, elems, data
   │
   ▼
Runtime.init()           state dinamis: memory, globals, tables, fds, args/env
   │
   ▼
instantiate()            alokasi memory/table, global init, terapkan elem/data,
   │                     jalankan start function
   ▼
invoke(rt, func_idx)     stack machine per-call-frame
   │
   ├── defined function ──► CallFrame (locals, value_stack, control_stack)
   └── imported function ─► callHost(): host callback → WASI shim
   ▼
hasil Value / error     (Trap, OutOfBounds, UninitializedTable, …)
```

### Parser & validasi
`parseModule()` membaca seluruh section ke struktur `Module` dan melakukan validasi ringan:

- magic/version, bentuk func type (`0x60`), tipe nilai (`i32/i64/f32/f64/v128/funcref/externref`)
- `limits`: flag hanya 0/1 dan `max >= min`
- jumlah `func_types == imported_funcs + code`
- semua type index fungsi menunjuk ke tipe yang ada
- nama export unik; index export valid sesuai ruangnya (func/table/memory/global)
- index fungsi pada elem segment valid (`0xFFFFFFFF` = null ref)
- `start` harus ada dan bertanda tangan `() -> ()`
- `datacount` harus sama dengan jumlah data segment

Section `custom` dilewati. Body fungsi didekode menjadi flat array `Instr` dengan precomputed target `block/loop/if/end/else`; eksekusi memakai `CallFrame` per fungsi.

### Tipe nilai
`Value` adalah union bertag: `i32`, `i64`, `f32`, `f64`, `v128: u128`, `ref: u32` (indeks fungsi atau sentinel `0xFFFFFFFF` untuk null). `v128` disimpan little-endian 16 byte di dalam `u128` dan diakses per lane lewat helper `laneGet/laneSet`.

### Kontrol & pemanggilan
- Control frame menyimpan `target_pc`, `height`, `arity`, `param_count`, `result_count`, `keep` (loop).
- `call_indirect` memeriksa **kesetaraan struktural** tipe fungsi (bukan sekadar index tipe), lalu trap `UninitializedTable` / `OutOfBounds` / `IndirectTypeMismatch` bila perlu.
- Host import bisa memanggil balik ke wasm (re-entrancy); `invoke()` mencatat kedalaman `base` dan unwind hanya sampai kedalaman entry-nya. `callHost()` selalu me-refresh pointer frame setelah callback karena `call_stack` bisa berpindah alamat.
- `doReturn()` menjaga underflow value stack (mengembalikan `error.StackUnderflow` alih-alih panic).

### Memori & table
- Linear memory dialokasikan dengan kapasitas `min + 2048` halaman (dibatasi `max`) agar `memory.grow` bisa memperpanjang **di tempat** — pointer/view yang dipegang embedder tetap valid.
- `memory.grow` menolak pertumbuhan melebihi `max` atau 4 GiB (`-1`).
- `memory.copy` / `table.copy` memakai arah salin yang benar untuk overlap (setara `memmove`).
- Elemen aktif dan deklaratif di-drop setelah instantiate; data aktif juga di-drop. `memory.init`/`table.init` pada segmen dropped selalu bounds-check terhadap panjang 0.

### Trap & error
Error runtime berupa nama error Zig yang juga ditulis ke `wasmy_last_error(rt)`:
`Trap`, `OutOfBounds`, `UninitializedTable`, `IndirectTypeMismatch`, `StackUnderflow`, `BadDataIndex`, `UnsupportedImport`, `HostCallFailed`, `ProcExit`, `UnsupportedSimd`, dll.
`proc_exit` bukan trap: runtime menandai `exited = true`, menyimpan `exit_code`, dan `wasmy_call` mengembalikan 0.

## 2. Model WASI

- `Runtime.fds` adalah tabel fd: index 0/1/2 = stdio (`stdin/stdout/stderr`), index ≥3 = preopen directory, directory yang dibuka via `path_open`, atau file.
- Preopen didaftarkan dengan `wasmy_add_preopen(rt, guest, host)`; path guest dipakai untuk `fd_prestat_get`/`fd_prestat_dir_name`.
- Semua path guest divalidasi `resolveGuestPath()`: menolak path absolut, `..`, byte NUL, dan `:` (drive/ADS Windows) → `ENOTCAPABLE`/`EINVAL`. Operasi file/dir memakai handle `std.fs.Dir` relatif sehingga preopen menjadi batas sandbox.
- `fd_readdir` mengurutkan entri berdasarkan nama agar `d_next` cookie stabil antar pemanggilan.
- `fd_pread`/`fd_pwrite` menyimpan dan memulihkan posisi file karena `File.pread` Zig di Windows mengubah file pointer.
- Detail fungsi & errno: lihat [WASI.md](WASI.md).

## 3. SIMD

- Prefix `0xFD` didekode menjadi `SimdInstr { op, memarg, lane, imm[16] }`; decoder membaca immediate sesuai kelompok opcode (memarg, lane, 16-byte const/shuffle).
- Implementasi standar mencakup seluruh opcode 0x00–0xFF; relaxed SIMD 0x100–0x114 memakai pilihan deterministik yang diizinkan spec.
- Detail per keluarga opcode: lihat [SIMD.md](SIMD.md).

## 4. C ABI & library
- `src/main.zig` berisi interpreter, WASI, dan export `wasmy_*` (`callconv(.C)`).
- `src/cli.zig` adalah root executable terpisah sehingga library statis/shared tidak mengekspor symbol `main`.
- Build menghasilkan CLI, shared library, dan static library (nama static di Windows `wasmyberry_static.lib` agar tidak tertimpa import lib DLL).
- Referensi ABI lengkap: [ABI.md](ABI.md).

## 5. Arsitektur pengujian
- Seluruh test memakai **pure Zig** (`zig build test`), tanpa `wat2wasm`/python/node.
- `tests/wasm_builder.zig` merakit modul `.wasm` byte-per-byte (type/import/func/table/memory/global/export/start/elem/code/data + helper SIMD & global v128/ref.null).
- `tests/common.zig` membungkus C ABI (`Ctx.fromWasm`, `invoke`, `callI32/I64/F32/F64`, `readMem`).
- Test dikelompokkan per area: baseline (`tests.zig`), bulk/table (`tests_bulk.zig`), imports/host (`tests_imports.zig`), C ABI (`tests_cabi.zig`), WASI (`tests_wasi.zig`), WASI FS (`tests_wasi_fs.zig`), numeric (`tests_numeric.zig`), hardening/validasi (`tests_validation.zig`), SIMD (`tests_simd.zig`), header C (`tests_c_header.zig` via `@cImport`).
- Verifikasi tambahan di luar suite: C smoke link dengan `wasmyberry_static.lib` (gcc), build cross `x86_64-linux-gnu` (mengecek `libwasmyberry.a` + `libwasmyberry.so`), dan uji CLI nyata dengan `--preopen`.
