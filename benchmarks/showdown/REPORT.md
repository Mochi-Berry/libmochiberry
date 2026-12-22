# MochiBerry Showdown — benchmark report (optimized, ronde 2)

Host: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik untuk semua engine (checksum diverifikasi):

- W1 `int_acc_1m`: `s=(s*31+i)%1000003` 1M iter -> `256782`
- W2 `arr_dense_1m`: isi+jumlah Int32Array 1M -> `121880`
- W3 `call_ret_1m`: 1M panggilan `stepHash` -> `-495707855`
- W4 `fib28`: rekursif fib(28) -> `317811`
- W5 `sumto_10m`: `sumTo(10_000_000)` -> `50000005000000`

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
| MochiBerry mbjs --mochilli=off (stack interp) | 24.50 | 71.59 | 84.63 | 59.48 | 334.36 |
| MochiBerry interp + MochiLLI 0a threaded | 27.63 | 66.06 | 79.18 | 53.87 | 342.04 |
| MochiBerry interp + MochiLLI 0b native | 11.19 | 69.59 | 83.95 | 56.87 | 354.73 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.90 | 69.26 | 63.93 | 60.72 | 57.09 |
| MochiBerry mbvm AOT .mbc VM | 26.31 | 62.65 | 78.91 | 54.57 | 306.74 |
| MochiBerry standalone native (interp) | 26.14 | 63.58 | 74.96 | 52.88 | 308.81 |
| MochiBerry standalone native + JIT | 10.73 | 62.78 | 61.38 | 55.27 | 55.13 |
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
| C gcc -O3 -march=native | 24.12x | 4.56 | 12.19 | 83.30 | 73.16 | <0.001 |
| C gcc -O3 | 23.98x | 4.67 | 12.45 | 76.31 | 74.62 | <0.001 |
| C gcc -O2 | 21.00x | 4.90 | 9.87 | 64.46 | 62.41 | <0.001 |
| C gcc -O1 | 17.61x | 4.67 | 9.24 | 83.30 | 26.80 | <0.001 |
| Bun default (JSC JIT) | 17.23x | 5.28 | 14.14 | 51.64 | 22.90 | 34.99 |
| Node default (TurboFan) | 11.98x | 5.21 | 14.05 | 20.85 | 13.49 | 9.23 |
| Node --max-opt=2 (Maglev) | 9.31x | 3.18 | 8.46 | 18.57 | 15.02 | 35.00 |
| C gcc -O0 | 8.53x | 2.92 | 4.21 | 18.55 | 23.21 | 9.42 |
| mcc native -O2 | 7.77x | 1.96 | 4.77 | 18.81 | 20.69 | 9.98 |
| mcc run (MBC bytecode VM) | 7.54x | 2.23 | 3.67 | 19.07 | 20.69 | 10.79 |
| mcc native -O3 | 7.51x | 2.08 | 4.55 | 16.93 | 19.83 | 10.96 |
| mcc native -O1 | 6.93x | 2.00 | 3.58 | 16.93 | 19.03 | 11.53 |
| mcc native -O0 | 6.69x | 1.78 | 3.49 | 17.58 | 18.30 | 9.16 |
| Lumen --tier=jit (thr 8) | 2.87x | 3.50 | 2.65 | 5.29 | 1.38 | 25.72 |
| Lumen --tier=jit (thr 0) | 2.83x | 4.08 | 2.65 | 4.98 | 1.19 | 23.88 |
| Node --max-opt=1 (Sparkplug) | 2.20x | 1.69 | 1.62 | 2.21 | 3.85 | 2.27 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.77x | 1.79 | 1.75 | 1.68 | 1.85 | 4.18 |
| Lua 5.5 stock -O2 | 1.56x | 1.17 | 1.26 | 1.63 | 2.48 | 5.48 |
| Lua 5.5 stock -Os | 1.49x | 1.17 | 1.40 | 1.46 | 2.05 | 5.97 |
| MochiBerry standalone native + JIT | 1.40x | 2.28 | 1.14 | 1.38 | 1.08 | 6.06 |
| Node --max-opt=0 (Ignition) | 1.34x | 1.03 | 1.18 | 1.66 | 1.59 | 1.47 |
| Node --jitless (no exec mem) | 1.32x | 1.03 | 1.14 | 1.56 | 1.64 | 1.71 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 1.32x | 2.25 | 1.03 | 1.32 | 0.98 | 5.86 |
| QuickJS-ng 0.18.0 | 1.27x | 1.11 | 1.34 | 1.34 | 1.29 | 0.97 |
| MochiBerry interp + MochiLLI 0b native | 1.24x | 2.19 | 1.03 | 1.01 | 1.05 | 0.94 |
| MochiBerry standalone native (interp) | 1.08x | 0.94 | 1.13 | 1.13 | 1.12 | 1.08 |
| MochiBerry mbvm AOT .mbc VM | 1.06x | 0.93 | 1.14 | 1.07 | 1.09 | 1.09 |
| MochiBerry interp + MochiLLI 0a threaded | 1.03x | 0.89 | 1.08 | 1.07 | 1.10 | 0.98 |
| Lumen --tier=bytecode | 0.26x | 0.24 | 0.27 | 0.29 | 0.25 | 0.52 |
| Lumen --tier=interp | 0.09x | 0.07 | 0.09 | 0.10 | 0.11 | 0.12 |

## 3. MochiJIT tier ladder (affine 1M iter; compiler default gcc)

Cold = `.mbcd` kosong; warm = dictionary sudah ada (cache hit tanpa spawn compiler).

| Value | Tier | Nama | Storage | Cold startup | Cold lat.min | Warm startup | Warm lat.min |
|---:|---:|---|---|---:|---:|---:|---:|
| 0 | 0 | MochiLLI(0) | internal | 4.67 ms | 1.087 ms | 4.83 ms | 1.083 ms |
| 2 | 1 | VectorJet(1) | internal | 16.27 ms | 0.135 ms | 19.17 ms | 0.135 ms |
| 3 | 1.5 | LLVM(1.5) | internal | 16.38 ms | 0.139 ms | 16.23 ms | 0.135 ms |
| 4 | 2 | VectorJet(2) | external | 570.28 ms | 0.203 ms | 12.79 ms | 0.203 ms |
| 6 | 3 | VectorJet(3) | external | 460.10 ms | 0.203 ms | 13.14 ms | 0.203 ms |
| 8 | 4 | MochiTurboJ(4) | external | 593.26 ms | 0.203 ms | 12.38 ms | 0.203 ms |
| 10 | 5 | TurboJet(5) | external | 676.83 ms | 0.203 ms | 12.17 ms | 0.203 ms |
| 12 | 6 | MochiTurboJ-PGO(6) | external | 476.05 ms | 0.203 ms | 13.28 ms | 0.203 ms |
| 14 | 7 | LLVM(1.5) | internal | 17.02 ms | 0.135 ms | 16.76 ms | 0.135 ms |

## 4. Tier external dengan compiler cepat `MJ_CC=mcc` (mochicc/TCC core)

| Value | Tier | Cold startup (gcc) | Cold startup (mcc) | Warm startup (mcc) | lat.min (gcc) | lat.min (mcc) |
|---:|---|---:|---:|---:|---:|---:|
| 4 | 2 | 570 ms | 54.7 ms | 1.95 ms | 0.203 ms | 0.338 ms |
| 6 | 3 | 460 ms | 42.8 ms | 1.94 ms | 0.203 ms | 0.338 ms |
| 8 | 4 | 593 ms | 48.6 ms | 2.00 ms | 0.203 ms | 0.338 ms |
| 10 | 5 | 677 ms | 40.9 ms | 2.09 ms | 0.203 ms | 0.340 ms |
| 12 | 6 | 476 ms | 55.6 ms | 3.17 ms | 0.203 ms | 0.338 ms |

## 5. MochiLLI microbench (lli_test: 1M iter `(s*31+i)%1000003`)

- switch reference: **37.365 ms**
- tier 0a threaded: **25.915 ms**
- tier 0b copy-and-patch native: **10.063 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` dibaca inline di call path.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` untuk cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms).
- Warm `.mbcd` cache hit: startup external turun ke ~2 ms (mcc) / ~12-13 ms (gcc).
