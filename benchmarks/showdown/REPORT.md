# MochiBerry Showdown — benchmark report (optimized)

Host: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik untuk semua engine (checksum diverifikasi):

- W1 `int_acc_1m`: `s=(s*31+i)%1000003` 1M iter → `256782`
- W2 `arr_dense_1m`: isi+jumlah Int32Array 1M → `121880`
- W3 `call_ret_1m`: 1M panggilan `stepHash` → `-495707855`
- W4 `fib28`: rekursif fib(28) → `317811`
- W5 `sumto_10m`: `sumTo(10_000_000)` → `50000005000000`

## 1. Matrix utama (ms, best-of-N; kecil = cepat)

| Engine / mode | W1 int_acc | W2 arr_dense | W3 call_ret | W4 fib28 | W5 sumTo 10M |
|---|---:|---:|---:|---:|---:|
| Node --max-opt=0 (Ignition) | 23.83 | 60.77 | 51.07 | 37.49 | 227.29 |
| Node --max-opt=1 (Sparkplug) | 14.50 | 44.17 | 38.26 | 15.45 | 147.60 |
| Node --max-opt=2 (Maglev) | 7.70 | 8.46 | 4.56 | 3.96 | 9.55 |
| Node default (TurboFan) | 4.70 | 5.09 | 4.06 | 4.41 | 36.24 |
| Node --jitless (no exec mem) | 23.73 | 62.65 | 54.24 | 36.26 | 195.81 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 13.70 | 40.92 | 50.23 | 32.21 | 79.93 |
| Bun default (JSC JIT) | 4.64 | 5.06 | 1.64 | 2.60 | 9.56 |
| Lumen --tier=interp | 332.00 | 802.00 | 831.00 | 531.00 | 2710.00 |
| Lumen --tier=bytecode | 104.00 | 267.00 | 292.00 | 241.00 | 645.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 27.00 | 16.00 | 43.00 | 13.00 |
| Lumen --tier=jit (thr 0) | 6.00 | 27.00 | 17.00 | 50.00 | 14.00 |
| QuickJS-ng 0.18.0 | 21.98 | 53.62 | 62.96 | 46.10 | 345.82 |
| MochiBerry mbjs --mochilli=off (stack interp) | 24.02 | 67.61 | 84.01 | 54.91 | 319.08 |
| MochiBerry interp + MochiLLI 0a threaded | 27.68 | 63.95 | 75.83 | 57.48 | 318.29 |
| MochiBerry interp + MochiLLI 0b native | 11.07 | 63.63 | 75.24 | 57.35 | 326.32 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.92 | 63.06 | 63.27 | 55.89 | 56.11 |
| MochiBerry mbvm AOT .mbc VM | 26.31 | 62.65 | 78.91 | 54.57 | 306.74 |
| MochiBerry standalone native (interp) | 24.28 | 61.97 | 74.58 | 51.85 | 318.99 |
| MochiBerry standalone native + JIT | 10.92 | 64.41 | 66.74 | 56.43 | 54.66 |
| Lua 5.5 stock -O2 | 21.00 | 57.00 | 52.00 | 24.00 | 61.00 |
| Lua 5.5 stock -Os | 21.00 | 51.00 | 58.00 | 29.00 | 56.00 |
| C gcc -O0 | 8.38 | 17.00 | 4.56 | 2.56 | 35.50 |
| C gcc -O1 | 5.25 | 7.75 | 1.02 | 2.22 | <0.001 |
| C gcc -O2 | 5.00 | 7.25 | 1.31 | 0.95 | <0.001 |
| C gcc -O3 | 5.25 | 5.75 | 1.11 | 0.80 | <0.001 |
| C gcc -O3 -march=native | 5.38 | 5.88 | 1.02 | 0.81 | <0.001 |
| mcc native -O0 | 13.75 | 20.50 | 4.81 | 3.25 | 36.50 |
| mcc native -O1 | 12.25 | 20.00 | 5.00 | 3.13 | 29.00 |
| mcc native -O2 | 12.50 | 15.00 | 4.50 | 2.88 | 33.50 |
| mcc native -O3 | 11.75 | 15.75 | 5.00 | 3.00 | 30.50 |
| mcc run (MBC bytecode VM) | 11.00 | 19.50 | 4.44 | 2.88 | 31.00 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O3 -march=native | 23.15x | 4.47 | 11.51 | 82.69 | 67.54 | <0.001 |
| C gcc -O3 | 23.02x | 4.58 | 11.76 | 75.76 | 68.90 | <0.001 |
| C gcc -O2 | 20.16x | 4.80 | 9.32 | 63.99 | 57.62 | <0.001 |
| C gcc -O1 | 16.91x | 4.58 | 8.72 | 82.69 | 24.75 | <0.001 |
| Bun default (JSC JIT) | 16.54x | 5.18 | 13.35 | 51.26 | 21.15 | 33.38 |
| Node default (TurboFan) | 11.50x | 5.11 | 13.27 | 20.70 | 12.45 | 8.80 |
| Node --max-opt=2 (Maglev) | 8.94x | 3.12 | 7.99 | 18.43 | 13.87 | 33.41 |
| C gcc -O0 | 8.19x | 2.87 | 3.98 | 18.41 | 21.43 | 8.99 |
| mcc native -O2 | 7.46x | 1.92 | 4.51 | 18.67 | 19.10 | 9.52 |
| mcc run (MBC bytecode VM) | 7.23x | 2.18 | 3.47 | 18.93 | 19.10 | 10.29 |
| mcc native -O3 | 7.21x | 2.04 | 4.29 | 16.80 | 18.30 | 10.46 |
| mcc native -O1 | 6.65x | 1.96 | 3.38 | 16.80 | 17.57 | 11.00 |
| mcc native -O0 | 6.42x | 1.75 | 3.30 | 17.46 | 16.90 | 8.74 |
| Lumen --tier=jit (thr 8) | 2.76x | 3.43 | 2.50 | 5.25 | 1.28 | 24.54 |
| Lumen --tier=jit (thr 0) | 2.72x | 4.00 | 2.50 | 4.94 | 1.10 | 22.79 |
| Node --max-opt=1 (Sparkplug) | 2.11x | 1.66 | 1.53 | 2.20 | 3.55 | 2.16 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.70x | 1.75 | 1.65 | 1.67 | 1.70 | 3.99 |
| Lua 5.5 stock -O2 | 1.50x | 1.14 | 1.19 | 1.62 | 2.29 | 5.23 |
| Lua 5.5 stock -Os | 1.43x | 1.14 | 1.33 | 1.45 | 1.89 | 5.70 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 1.32x | 2.20 | 1.07 | 1.33 | 0.98 | 5.69 |
| MochiBerry standalone native + JIT | 1.30x | 2.20 | 1.05 | 1.26 | 0.97 | 5.84 |
| Node --max-opt=0 (Ignition) | 1.28x | 1.01 | 1.11 | 1.65 | 1.46 | 1.40 |
| Node --jitless (no exec mem) | 1.27x | 1.01 | 1.08 | 1.55 | 1.51 | 1.63 |
| MochiBerry interp + MochiLLI 0b native | 1.25x | 2.17 | 1.06 | 1.12 | 0.96 | 0.98 |
| QuickJS-ng 0.18.0 | 1.22x | 1.09 | 1.26 | 1.33 | 1.19 | 0.92 |
| MochiBerry standalone native (interp) | 1.07x | 0.99 | 1.09 | 1.13 | 1.06 | 1.00 |
| MochiBerry mbvm AOT .mbc VM | 1.01x | 0.91 | 1.08 | 1.06 | 1.01 | 1.04 |
| MochiBerry interp + MochiLLI 0a threaded | 0.99x | 0.87 | 1.06 | 1.11 | 0.96 | 1.00 |
| Lumen --tier=bytecode | 0.25x | 0.23 | 0.25 | 0.29 | 0.23 | 0.49 |
| Lumen --tier=interp | 0.09x | 0.07 | 0.08 | 0.10 | 0.10 | 0.12 |

## 3. MochiJIT tier ladder (blok affine 1M iter: s=s*7+i, hasil -3066700340676458226)

Cold = cache `.mbcd` kosong; warm = dictionary sudah ada (cache hit, tanpa spawn gcc).

| Value | Tier | Nama | Storage | Cold startup (ms) | Cold latency min (ms) | Warm startup (ms) | Warm latency min (ms) |
|---:|---:|---|---|---:|---:|---:|---:|
| 0 | 0 | MochiLLI(0) | internal | 4.67 | 1.09 | 4.83 | 1.08 |
| 2 | 1 | VectorJet(1) | internal | 16.27 | 0.14 | 19.17 | 0.14 |
| 3 | 1.5 | LLVM(1.5) | internal | 16.38 | 0.14 | 16.23 | 0.14 |
| 4 | 2 | VectorJet(2) | external | 570.28 | 0.20 | 12.79 | 0.20 |
| 6 | 3 | VectorJet(3) | external | 460.10 | 0.20 | 13.14 | 0.20 |
| 8 | 4 | MochiTurboJ(4) | external | 593.26 | 0.20 | 12.38 | 0.20 |
| 10 | 5 | TurboJet(5) | external | 676.83 | 0.20 | 12.17 | 0.20 |
| 12 | 6 | MochiTurboJ-PGO(6) | external | 476.05 | 0.20 | 13.28 | 0.20 |
| 14 | 7 | LLVM(1.5) | internal | 17.02 | 0.14 | 16.76 | 0.14 |

## 4. MochiLLI microbench (lli_test: 1M iter `(s*31+i)%1000003`)

- switch reference: **37.365 ms**
- tier 0a threaded: **25.915 ms**
- tier 0b copy-and-patch native: **10.063 ms** (target <10 ms)

## 5. Perubahan optimasi ronde ini

- **AUTO tier order**: MochiLLI dulu (0b native / 0a threaded), lalu TurboJet, lalu stack interp. Efek: W1 auto 20.2 → 10.9 ms; W5 auto tetap TurboJet ~56 ms (LLI bailout int32 overflow lalu lempar ke TurboJet sekali, tidak diulang).
- **Skip flag per fungsi** (`jit_skip` di bytecode): TurboJet return code 3-state (1 ok, 0 sementara, 2 permanen ditolak) → W4 auto 96 → ~56 ms (overhead per-call hilang); W3 58 → 63; FULL 0b fib 92 → 57 ms; W3 FULL 84 → 75 ms.
- **Satu pass cache MochiLLI** (`mbjs_lli_prepare`): gabung lookup IR + compile cp; inisialisasi VM targeted (bukan memset ~1 KB per panggilan) → jalur panggilan cepat.
- **Fusi compare+branch diperluas** di cp: `lte/gt/gte/checked_lt` + `checked_if_false`, plus fusi sebelumnya.
- **MochiJIT**: Tier 1 VectorJet(1) affine memakai LLVM ORC in-process (startup cold 428 → 16.3 ms, latency 0.135 ms); fallback C99 untuk blok non-affine. **Auto** tidak lagi memanggil `mj_llvm_available()` dua kali (startup 56.2 → 17.0 ms). Warm `.mbcd` cache hit: startup tier external 460–677 → 12–13 ms.
- **TurboJet trace**: `MBJS_TJ_TRACE=1` mencetak reject/compiled/deopt; fast cache pointer-identity.
