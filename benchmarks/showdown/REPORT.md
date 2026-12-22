# MochiBerry Showdown - benchmark report

Host: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik (checksum diverifikasi):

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
| MochiBerry mbjs --mochilli=off (stack interp) | 25.23 | 70.10 | 81.43 | 54.26 | 314.72 |
| MochiBerry interp + MochiLLI 0a threaded | 26.84 | 63.24 | 76.52 | 54.30 | 328.34 |
| MochiBerry interp + MochiLLI 0b native | 11.08 | 67.81 | 84.68 | 63.39 | 360.88 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 11.14 | 68.89 | 65.22 | 60.11 | 61.84 |
| MochiBerry mbvm AOT .mbc VM | 26.31 | 62.65 | 78.91 | 54.57 | 306.74 |
| MochiBerry standalone native (interp) | 26.47 | 69.10 | 86.85 | 59.63 | 329.88 |
| MochiBerry standalone native + JIT | 10.79 | 67.61 | 64.72 | 55.89 | 56.76 |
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
| C gcc -O3 -march=native | 23.40x | 4.69 | 11.93 | 80.15 | 66.74 | <0.001 |
| C gcc -O3 | 23.26x | 4.81 | 12.19 | 73.43 | 68.08 | <0.001 |
| C gcc -O2 | 20.37x | 5.05 | 9.67 | 62.02 | 56.94 | <0.001 |
| C gcc -O1 | 17.09x | 4.81 | 9.04 | 80.15 | 24.45 | <0.001 |
| Bun default (JSC JIT) | 16.72x | 5.44 | 13.84 | 49.68 | 20.89 | 32.93 |
| Node default (TurboFan) | 11.62x | 5.37 | 13.76 | 20.06 | 12.31 | 8.68 |
| Node --max-opt=2 (Maglev) | 9.03x | 3.28 | 8.28 | 17.87 | 13.71 | 32.95 |
| C gcc -O0 | 8.28x | 3.01 | 4.12 | 17.85 | 21.17 | 8.87 |
| mcc native -O2 | 7.53x | 2.02 | 4.67 | 18.10 | 18.87 | 9.39 |
| mcc run (MBC bytecode VM) | 7.31x | 2.29 | 3.59 | 18.35 | 18.87 | 10.15 |
| mcc native -O3 | 7.28x | 2.15 | 4.45 | 16.29 | 18.09 | 10.32 |
| mcc native -O1 | 6.72x | 2.06 | 3.50 | 16.29 | 17.36 | 10.85 |
| mcc native -O0 | 6.49x | 1.84 | 3.42 | 16.92 | 16.70 | 8.62 |
| Lumen --tier=jit (thr 8) | 2.78x | 3.60 | 2.60 | 5.09 | 1.26 | 24.21 |
| Lumen --tier=jit (thr 0) | 2.74x | 4.21 | 2.60 | 4.79 | 1.09 | 22.48 |
| Node --max-opt=1 (Sparkplug) | 2.13x | 1.74 | 1.59 | 2.13 | 3.51 | 2.13 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.71x | 1.84 | 1.71 | 1.62 | 1.68 | 3.94 |
| Lua 5.5 stock -O2 | 1.51x | 1.20 | 1.23 | 1.57 | 2.26 | 5.16 |
| Lua 5.5 stock -Os | 1.44x | 1.20 | 1.37 | 1.40 | 1.87 | 5.62 |
| MochiBerry standalone native + JIT | 1.31x | 2.34 | 1.04 | 1.26 | 0.97 | 5.55 |
| Node --max-opt=0 (Ignition) | 1.30x | 1.06 | 1.15 | 1.59 | 1.45 | 1.38 |
| Node --jitless (no exec mem) | 1.28x | 1.06 | 1.12 | 1.50 | 1.50 | 1.61 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 1.27x | 2.26 | 1.02 | 1.25 | 0.90 | 5.09 |
| QuickJS-ng 0.18.0 | 1.23x | 1.15 | 1.31 | 1.29 | 1.18 | 0.91 |
| MochiBerry interp + MochiLLI 0b native | 1.18x | 2.28 | 1.03 | 0.96 | 0.86 | 0.87 |
| MochiBerry interp + MochiLLI 0a threaded | 1.03x | 0.94 | 1.11 | 1.06 | 1.00 | 0.96 |
| MochiBerry mbvm AOT .mbc VM | 1.02x | 0.96 | 1.12 | 1.03 | 0.99 | 1.03 |
| MochiBerry standalone native (interp) | 0.95x | 0.95 | 1.01 | 0.94 | 0.91 | 0.95 |
| Lumen --tier=bytecode | 0.25x | 0.24 | 0.26 | 0.28 | 0.23 | 0.49 |
| Lumen --tier=interp | 0.09x | 0.08 | 0.09 | 0.10 | 0.10 | 0.12 |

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

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
