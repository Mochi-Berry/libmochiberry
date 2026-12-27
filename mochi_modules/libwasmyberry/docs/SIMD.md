# SIMD `v128`

Runtime mendukung tipe `v128` (16 byte) dan seluruh opcode SIMD standar prefix `0xFD` (0x00–0xFF), ditambah relaxed SIMD 0x100–0x114 dengan pilihan deterministik yang diizinkan spesifikasi.

## Representasi

- Nilai wasm `v128` disimpan sebagai `u128` little-endian; lane ke-`k` diakses lewat helper `laneGet/laneSet` (u8/u16/u32/u64).
- Di C ABI, `WasmyValue.tag = 4` membawa 64 bit rendah v128 (`payload`). Nilai v128 penuh tetap dipakai di dalam wasm; untuk menguji/mengembalikan nilainya, gunakan fungsi wasm yang mengekstrak lane ke `i32/i64/f32/f64`.
- `v128.const` juga didukung di global initializer (`global.get` mengembalikan v128).
- Memory operand v128 menggunakan alignment log2 seperti spesifikasi (mis. `align=4` untuk 16 byte); runtime tidak mewajibkan alignment, hanya bounds check.

## Cakupan opcode standar (0x00–0xFF)

| Kelompok | Opcode | Isi |
|---|---|---|
| Load/store | `0x00`–`0x0B`, `0x5C`–`0x5D` | `v128.load/store`, load8x8/16x4/32x2 s/u, load8/16/32/64_splat, load32/64_zero |
| Load/store lane | `0x54`–`0x5B` | `load8/16/32/64_lane`, `store8/16/32/64_lane` |
| Konstanta & shuffle | `0x0C`–`0x0E` | `v128.const`, `i8x16.shuffle` (2 v128, indeks 0..31), `i8x16.swizzle` |
| Splat & lane | `0x0F`–`0x22` | splat i8/i16/i32/i64/f32/f64, extract_lane (s/u), replace_lane |
| Perbandingan | `0x23`–`0x4C`, `0xD6`–`0xDB` | eq/ne/lt/gt/le/ge untuk i8/i16/i32/f32/f64/i64 (hasil mask per lane) |
| Bitwise | `0x4D`–`0x53` | not, and, andnot, or, xor, bitselect, any_true |
| Integer unary | `0x60`–`0x64`, `0x80`–`0x84`, `0xA0`–`0xA4`, `0xC0`–`0xC4` | abs, neg, popcnt(i8), all_true, bitmask |
| Narrow/extend | `0x65`–`0x66`, `0x85`–`0x86`, `0x87`–`0x8A`, `0xA7`–`0xAA`, `0xC7`–`0xCA` | narrow s/u, extend low/high s/u |
| Shift | `0x6B`–`0x6D`, `0x8B`–`0x8D`, `0xAB`–`0xAD`, `0xCB`–`0xCD` | shl, shr_s, shr_u (jumlah shift dimodulo lebar lane) |
| Aritmetika int | `0x6E`–`0x73`, `0x8E`–`0x93`, `0x95`, `0xAE`, `0xB1`, `0xB5`, `0xCE`, `0xD1`, `0xD5` | add/sub/mul, add_sat/sub_sat s/u, avgr_u |
| Min/max & pairwise | `0x76`–`0x79`, `0x96`–`0x99`, `0xB6`–`0xB9`, `0x7B`–`0x7F`, `0x9B`, `0x82`, `0xBA` | min/max s/u, avgr_u, extadd_pairwise, q15mulr_sat_s, dot_i16x8_s |
| Extmul | `0x9C`–`0x9F`, `0xBC`–`0xBF`, `0xDC`–`0xDF` | extmul low/high s/u |
| Float f32x4/f64x2 | `0x67`–`0x6A`, `0x74`–`0x75`, `0x7A`, `0x94`, `0xE0`–`0xEB`, `0xEC`–`0xF7` | abs, neg, sqrt, ceil, floor, trunc, nearest, add/sub/mul/div, min/max, pmin/pmax |
| Konversi | `0x5E`–`0x5F`, `0xF8`–`0xFF` | demote/promote, trunc_sat f32/f64→i32 (s/u, zero), convert i32→f32/f64 (s/u), convert_low |
| Float compare | `0x41`–`0x4C` | eq/ne/lt/gt/le/ge f32x4/f64x2 (NaN sesuai IEEE) |

Opcode yang tidak valid (mis. celah `0x9A`) atau relaxed di luar jangkauan menghasilkan trap `UnsupportedSimd`.

## Relaxed SIMD (0x100–0x114)

Spesifikasi relaxed memberi kebebasan implementasi; runtime memilih hasil deterministik berikut:

| Opcode | Perilaku dipilih |
|---|---|
| `0x100` `i8x16.relaxed_swizzle` | Sama dengan `i8x16.swizzle` (indeks ≥16 → 0). |
| `0x101`–`0x104` relaxed trunc f32/f64 → i32 (s/u, `_zero`) | Saturating (`trunc_sat`) deterministik. |
| `0x105`–`0x108` `relaxed_madd` / `relaxed_nmadd` | `a*b+c` / `-(a*b)+c`, tanpa fusi. |
| `0x109`–`0x10C` `relaxed_laneselect` | Semantik bitselect per bit. |
| `0x10D`–`0x110` `relaxed_min/max` | Sama dengan `min/max` standar (NaN dipropagasi, signed zero). |
| `0x111` `i16x8.relaxed_q15mulr_s` | Sama dengan `q15mulr_sat_s`. |
| `0x112` `i16x8.relaxed_dot_i8x16_i7x16_s` | `a` lane i8 sign-extended, `b` lane i7 (7 bit rendah, non-negatif); hasil i16 = a[2k]*b[2k] + a[2k+1]*b[2k+1]. |
| `0x113` `i32x4.relaxed_dot_i8x16_i7x16_add_s` | Dua hasil dot i16 dijumlahkan per pasangan + v128 i32 ketiga (wrapping). |
| `0x114` `f32x4.relaxed_dot_bf16x8_add_f32x4` | Lane bf16 (u16 << 16 sebagai f32), pasangan `a*b` dijumlahkan + f32 lane ketiga. |

## Pengujian
`tests/tests_simd.zig` berisi 60+ fungsi uji yang merakit modul via `tests/wasm_builder.zig` dan menguji setiap keluarga opcode, termasuk:
- operasi integer/float, saturating, narrow/extend/extmul, pairwise, q15mulr, dot;
- load/store/splat/lane/zero dengan memori guest nyata dan trap out-of-bounds;
- shuffle/swizzle/lane replace, bitwise/bitselect/any_true/all_true/bitmask;
- global `v128.const`, konversi, NaN/signed-zero min/max;
- relaxed SIMD dan trap `UnsupportedSimd`.

Batasan saat ini: tipe `v128` belum diekspos penuh lewat `WasmyValue` C ABI (hanya 64 bit rendah), dan atomics `0xFE`/threads belum didukung.
