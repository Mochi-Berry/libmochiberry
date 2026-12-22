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
| Node --max-opt=0 (Ignition) | 29.39 | 64.13 | 56.01 | 42.76 | 235.33 |
| Node --max-opt=1 (Sparkplug) | 14.67 | 42.70 | 33.94 | 16.70 | 157.83 |
| Node --max-opt=2 (Maglev) | 7.70 | 8.74 | 4.56 | 4.32 | 10.49 |
| Node default (TurboFan) | 4.93 | 5.40 | 4.18 | 4.56 | 39.00 |
| Node --jitless (no exec mem) | 24.26 | 64.44 | 48.27 | 35.93 | 208.47 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 14.09 | 41.31 | 58.21 | 33.49 | 89.10 |
| Bun default (JSC JIT) | 4.62 | 4.97 | 1.64 | 2.56 | 9.88 |
| Lumen --tier=interp | 391.00 | 884.00 | 887.00 | 539.00 | 2768.00 |
| Lumen --tier=bytecode | 106.00 | 269.00 | 299.00 | 268.00 | 665.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 28.00 | 18.00 | 50.00 | 14.00 |
| Lumen --tier=jit (thr 0) | 6.00 | 27.00 | 16.00 | 45.00 | 13.00 |
| QuickJS-ng 0.18.0 | 24.28 | 60.35 | 72.86 | 57.20 | 402.09 |
| MochiBerry mbjs --mochilli=off (stack interp) | 23.72 | 57.37 | 75.95 | 53.37 | 323.95 |
| MochiBerry interp + MochiLLI 0a threaded | 27.93 | 55.55 | 76.78 | 71.99 | 366.76 |
| MochiBerry interp + MochiLLI 0b native | 4.94 | 62.53 | 76.61 | 53.95 | 311.70 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 4.94 | 54.91 | 10.05 | 3.07 | 25.21 |
| MochiBerry mbvm AOT .mbc VM | 25.34 | 69.54 | 81.52 | 65.53 | 314.07 |
| MochiBerry standalone native (interp) | 23.87 | 56.95 | 77.91 | 55.50 | 320.23 |
| MochiBerry standalone native + JIT | 4.93 | 56.35 | 9.95 | 2.89 | 23.06 |
| Lua 5.5 stock -O2 | 20.00 | 45.00 | 43.00 | 24.00 | 53.00 |
| Lua 5.5 stock -Os | 23.00 | 57.00 | 51.00 | 28.00 | 55.00 |
| C gcc -O0 | 7.25 | 16.75 | 4.31 | 2.69 | 33.00 |
| C gcc -O1 | 4.63 | 6.00 | 0.97 | 1.78 | <0.001 |
| C gcc -O2 | 7.38 | 7.75 | 0.97 | 0.80 | <0.001 |
| C gcc -O3 | 4.31 | 5.38 | 0.83 | 0.69 | <0.001 |
| C gcc -O3 -march=native | 4.19 | 5.38 | 0.86 | 0.67 | <0.001 |
| mcc native -O0 | 10.25 | 13.00 | 3.81 | 2.50 | 25.50 |
| mcc native -O1 | 10.00 | 14.75 | 3.94 | 2.56 | 26.00 |
| mcc native -O2 | 10.38 | 12.75 | 4.19 | 2.50 | 27.50 |
| mcc native -O3 | 11.75 | 16.00 | 4.81 | 2.69 | 27.00 |
| mcc run (MBC bytecode VM) | 10.00 | 13.50 | 3.69 | 2.41 | 25.00 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O3 -march=native | 25.52x | 5.66 | 10.67 | 88.42 | 79.42 | <0.001 |
| C gcc -O3 | 25.42x | 5.50 | 10.67 | 91.73 | 77.57 | <0.001 |
| C gcc -O2 | 18.80x | 3.22 | 7.40 | 78.38 | 66.96 | <0.001 |
| C gcc -O1 | 18.42x | 5.13 | 9.56 | 78.38 | 29.97 | <0.001 |
| Bun default (JSC JIT) | 15.48x | 5.13 | 11.53 | 46.45 | 20.87 | 32.80 |
| Node default (TurboFan) | 10.21x | 4.81 | 10.62 | 18.16 | 11.71 | 8.31 |
| mcc run (MBC bytecode VM) | 8.24x | 2.37 | 4.25 | 20.59 | 22.18 | 12.96 |
| mcc native -O0 | 8.12x | 2.31 | 4.41 | 19.92 | 21.35 | 12.70 |
| Node --max-opt=2 (Maglev) | 8.03x | 3.08 | 6.56 | 16.66 | 12.35 | 30.89 |
| mcc native -O2 | 7.94x | 2.29 | 4.50 | 18.14 | 21.35 | 11.78 |
| C gcc -O0 | 7.91x | 3.27 | 3.43 | 17.61 | 19.85 | 9.82 |
| mcc native -O1 | 7.80x | 2.37 | 3.89 | 19.29 | 20.82 | 12.46 |
| mcc native -O3 | 6.90x | 2.02 | 3.59 | 15.78 | 19.85 | 12.00 |
| MochiBerry standalone native + JIT | 5.12x | 4.81 | 1.02 | 7.63 | 18.45 | 14.05 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 5.07x | 4.80 | 1.04 | 7.56 | 17.38 | 12.85 |
| Lumen --tier=jit (thr 0) | 2.62x | 3.95 | 2.12 | 4.75 | 1.19 | 24.92 |
| Lumen --tier=jit (thr 8) | 2.36x | 3.39 | 2.05 | 4.22 | 1.07 | 23.14 |
| Node --max-opt=1 (Sparkplug) | 1.99x | 1.62 | 1.34 | 2.24 | 3.20 | 2.05 |
| Lua 5.5 stock -O2 | 1.56x | 1.19 | 1.27 | 1.77 | 2.22 | 6.11 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.49x | 1.68 | 1.39 | 1.30 | 1.59 | 3.64 |
| MochiBerry interp + MochiLLI 0b native | 1.44x | 4.80 | 0.92 | 0.99 | 0.99 | 1.04 |
| Lua 5.5 stock -Os | 1.31x | 1.03 | 1.01 | 1.49 | 1.91 | 5.89 |
| Node --jitless (no exec mem) | 1.19x | 0.98 | 0.89 | 1.57 | 1.49 | 1.55 |
| Node --max-opt=0 (Ignition) | 1.05x | 0.81 | 0.89 | 1.36 | 1.25 | 1.38 |
| MochiBerry standalone native (interp) | 0.98x | 0.99 | 1.01 | 0.97 | 0.96 | 1.01 |
| QuickJS-ng 0.18.0 | 0.97x | 0.98 | 0.95 | 1.04 | 0.93 | 0.81 |
| MochiBerry interp + MochiLLI 0a threaded | 0.90x | 0.85 | 1.03 | 0.99 | 0.74 | 0.88 |
| MochiBerry mbvm AOT .mbc VM | 0.87x | 0.94 | 0.82 | 0.93 | 0.81 | 1.03 |
| Lumen --tier=bytecode | 0.22x | 0.22 | 0.21 | 0.25 | 0.20 | 0.49 |
| Lumen --tier=interp | 0.08x | 0.06 | 0.06 | 0.09 | 0.10 | 0.12 |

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

- switch reference: **33.420 ms**
- tier 0a threaded: **22.986 ms**
- tier 0b copy-and-patch native: **9.398 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
