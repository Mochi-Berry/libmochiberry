# C ABI libwasmyberry (`include/wasmyberry.h`)

Header publik: `include/wasmyberry.h`. Semua fungsi memakai `extern "C"` dan aman dipanggil dari C/C++/Zig. Versi ABI dilaporkan oleh `wasmy_version()` (`"0.1.0"`).

## Tipe data

```c
typedef struct WasmyValue {
    uint8_t  tag;     /* 0=i32, 1=i64, 2=f32 bits, 3=f64 bits, 4=v128 low 64 bits */
    uint8_t  _pad[7];
    uint64_t payload; /* bit mentah; i32/f32 di 32 bit rendah */
} WasmyValue;

typedef int (*WasmyHostFunc)(void *ctx, const WasmyValue *args,
                             size_t nargs, WasmyValue *result);
```

- Helper inline: `wasmy_value`, `wasmy_i32/i64/f32/f64`, `wasmy_as_i32/i64/f32/f64`.
- `v128` penuh (128 bit) dipakai internal dan lewat fungsi wasm; `WasmyValue` tag 4 hanya membawa 64 bit rendah untuk interop host (mis. diteruskan kembali apa adanya).

## Siklus hidup

| Fungsi | Keterangan |
|---|---|
| `void *wasmy_module_parse(bytes, len)` | Parse + validasi `.wasm`; `NULL` bila gagal. Buffer boleh dibebaskan setelah parse (parser menyalin data yang perlu). |
| `void wasmy_module_free(mod)` | Bebaskan modul. |
| `void *wasmy_runtime_new(mod)` | Buat runtime untuk modul. |
| `void wasmy_runtime_free(rt)` | Bebaskan runtime, termasuk menutup semua fd/file Wasm. |
| `int wasmy_instantiate(rt)` | Inisialisasi memory/global/table, terapkan elem/data, jalankan `start`. `0` sukses; `-1` error (lihat `wasmy_last_error`). `proc_exit` saat start dianggap sukses (cek `wasmy_exited`). |

## Error & versi

| Fungsi | Keterangan |
|---|---|
| `const char *wasmy_version()` | `"0.1.0"`. |
| `const char *wasmy_last_error(rt)` | Nama error terakhir (mis. `"OutOfBounds"`, `"Trap"`), string kosong bila belum ada; pointer dimiliki runtime. |

Kode kembali umum:
- `wasmy_call`: `0` sukses (termasuk `proc_exit`), `-1` trap/error, `-2` argumen terlalu banyak.
- `wasmy_memory_read/write`: `0` sukses, `-2` out-of-bounds.
- `wasmy_global_set`: `0` sukses, `-1` index salah, `-2` global immutable.
- `wasmy_add_preopen`: fd baru (≥3) atau `-1` gagal.
- `wasmy_memory_grow`: jumlah halaman lama, atau `-1` melebihi max/4 GiB.

## Metadata modul

| Fungsi | Keterangan |
|---|---|
| `int wasmy_module_export_count(mod)` | Jumlah export. |
| `int wasmy_module_export_info(mod, idx, kind_out, index_out, name_buf, name_cap)` | Menulis `kind` (0=func,1=table,2=memory,3=global), `index`, dan nama export (dipotong ke `name_cap`). Mengembalikan jumlah byte nama yang disalin atau `-1`. |
| `int wasmy_export_func_index(rt, name)` | Index fungsi export, `-1` bila tak ada. |
| `int wasmy_export_global_index(rt, name)` | Index global export, `-1` bila tak ada. |

## Pemanggilan & host import

| Fungsi | Keterangan |
|---|---|
| `int wasmy_call(rt, func_idx, args, nargs, out, out_cap, out_len)` | Panggil fungsi (definisi wasm). Argumen di-coerce ke tipe parameter (mis. f64 → i32); hasil ditulis ke `out` (maks `out_cap`) dan jumlah hasil ke `out_len`. Mendukung multi-value result. |
| `int wasmy_register_host(rt, mod_name, fn_name, func, ctx)` | Daftarkan implementasi import `mod_name.fn_name`. Nama disalin ke heap. Callback mengembalikan `0` sukses; nilainya di-coerce ke tipe hasil fungsi wasm (mis. host boleh selalu mengembalikan f64). |

Contoh callback:

```c
static int host_add(void *ctx, const WasmyValue *args, size_t nargs, WasmyValue *out) {
    if (nargs != 2) return 1;
    out->tag = 0;
    out->payload = (uint64_t)(uint32_t)(wasmy_as_i32(args[0]) + wasmy_as_i32(args[1]));
    return 0;
}
wasmy_register_host(rt, "env", "add2", host_add, NULL);
```

Callback boleh memanggil balik fungsi wasm lewat runtime yang sama (re-entrancy didukung). Bila import tidak terdaftar dan bukan fungsi WASI, runtime trap `UnsupportedImport`.

## Memory, global, table

| Fungsi | Keterangan |
|---|---|
| `wasmy_memory_ptr(rt)` / `wasmy_memory_len(rt)` | Pointer dan panjang linear memory aktif (byte). Karena `memory.grow` memperpanjang di tempat, pointer tetap valid sampai runtime di-free. |
| `wasmy_memory_grow(rt, delta_pages)` | Tumbuhkan memory; menghormati `max` modul. |
| `wasmy_memory_read(rt, offset, dst, len)` / `wasmy_memory_write` | Salin bounds-checked. |
| `wasmy_global_count(rt)` | Jumlah global (termasuk imported). |
| `wasmy_global_get(rt, idx, &out)` / `wasmy_global_set(rt, idx, val)` | Baca/tulis global; `set` menolak immutable (`-2`) dan meng-coerce tipe. Untuk global `v128`, gunakan operasi wasm atau akses 64 bit rendah lewat tag 4. |
| `wasmy_table_count(rt)` / `wasmy_table_size(rt, table_idx)` | Jumlah table dan panjangnya (`-1` index salah). |
| `wasmy_table_get_func(rt, table_idx, elem_idx, &out_func)` | `1` = slot berisi fungsi (`out_func`), `0` = null ref, `-1` index salah. |

## WASI args/env/preeopen/exit

| Fungsi | Keterangan |
|---|---|
| `wasmy_set_args(rt, argc, argv)` | Set argv wasm (disalin); dipakai `args_sizes_get/args_get`. Maks 64 argumen. |
| `wasmy_set_env(rt, envc, envp)` | Set environ wasm (`KEY=VALUE`); dipakai `environ_sizes_get/environ_get`. |
| `wasmy_add_preopen(rt, guest, host)` | Buka direktori host sebagai fd preopen WASI (mis. guest `"/"` → host `"."`). Kembalikan fd ≥3 atau `-1`. Panggil sebelum `wasmy_instantiate` bila `start` membutuhkan file. |
| `wasmy_exit_code(rt)` / `wasmy_exited(rt)` | Kode dan status `proc_exit` terakhir. |

## Thread-safety & kepemilikan
- Runtime tidak thread-safe; setiap thread yang memakai runtime harus sinkron sendiri.
- Module boleh dipakai beberapa runtime secara bersamaan (read-only setelah parse).
- String yang dikembalikan `wasmy_version`/`wasmy_last_error` dimiliki runtime/modul; jangan di-`free`.

## Contoh pemakaian

```c
#include "wasmyberry.h"

void *mod = wasmy_module_parse(bytes, len);
void *rt = wasmy_runtime_new(mod);
wasmy_add_preopen(rt, "/", ".");
wasmy_instantiate(rt);

int idx = wasmy_export_func_index(rt, "add");
WasmyValue args[2] = { wasmy_i32(20), wasmy_i32(22) }, out[1];
size_t n = 0;
if (wasmy_call(rt, (uint32_t)idx, args, 2, out, 1, &n) == 0)
    printf("%d\n", wasmy_as_i32(out[0]));   /* 42 */

wasmy_runtime_free(rt);
wasmy_module_free(mod);
```
