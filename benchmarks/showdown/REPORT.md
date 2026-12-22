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
| Node --max-opt=0 (Ignition) | 23.36 | 58.13 | 48.18 | 35.35 | 213.31 |
| Node --max-opt=1 (Sparkplug) | 14.42 | 40.97 | 29.90 | 15.25 | 140.35 |
| Node --max-opt=2 (Maglev) | 7.69 | 8.50 | 4.40 | 4.00 | 9.43 |
| Node default (TurboFan) | 4.68 | 5.18 | 4.06 | 4.49 | 34.27 |
| Node --jitless (no exec mem) | 23.49 | 58.11 | 47.49 | 35.05 | 196.37 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 13.65 | 40.34 | 50.03 | 32.24 | 78.67 |
| Bun default (JSC JIT) | 4.64 | 4.97 | 1.60 | 2.54 | 9.63 |
| Lumen --tier=interp | 324.00 | 775.00 | 805.00 | 510.00 | 2667.00 |
| Lumen --tier=bytecode | 105.00 | 264.00 | 285.00 | 244.00 | 641.00 |
| Lumen --tier=jit (thr 8) | 6.00 | 26.00 | 16.00 | 44.00 | 14.00 |
| Lumen --tier=jit (thr 0) | 7.00 | 26.00 | 16.00 | 43.00 | 13.00 |
| QuickJS-ng 0.18.0 | 21.57 | 52.88 | 62.02 | 45.60 | 338.60 |
| MochiBerry mbjs --mochilli=off (stack interp) | 24.25 | 54.46 | 74.87 | 52.62 | 306.38 |
| MochiBerry interp + MochiLLI 0a threaded | 25.92 | 54.02 | 72.79 | 54.96 | 304.80 |
| MochiBerry interp + MochiLLI 0b native | 10.65 | 54.22 | 77.21 | 54.36 | 305.10 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.69 | 54.30 | 54.53 | 2.92 | 22.23 |
| MochiBerry mbvm AOT .mbc VM | 24.19 | 61.38 | 76.61 | 55.34 | 308.78 |
| MochiBerry standalone native (interp) | 24.39 | 54.44 | 73.22 | 52.97 | 304.47 |
| MochiBerry standalone native + JIT | 10.65 | 54.06 | 52.20 | 2.94 | 22.25 |
| Lua 5.5 stock -O2 | 19.00 | 41.00 | 42.00 | 22.00 | 51.00 |
| Lua 5.5 stock -Os | 19.00 | 45.00 | 47.00 | 26.00 | 47.00 |
| C gcc -O0 | 6.88 | 10.00 | 3.56 | 1.91 | 24.50 |
| C gcc -O1 | 4.19 | 5.00 | 0.84 | 1.72 | <0.001 |
| C gcc -O2 | 4.13 | 5.00 | 0.84 | 0.67 | <0.001 |
| C gcc -O3 | 4.19 | 5.13 | 0.83 | 0.66 | <0.001 |
| C gcc -O3 -march=native | 4.19 | 4.94 | 0.83 | 0.66 | <0.001 |
| mcc native -O0 | 9.50 | 12.00 | 3.56 | 2.38 | 24.50 |
| mcc native -O1 | 9.63 | 12.25 | 3.63 | 2.34 | 25.00 |
| mcc native -O2 | 9.50 | 12.00 | 3.69 | 2.38 | 24.50 |
| mcc native -O3 | 9.75 | 12.25 | 3.63 | 2.34 | 24.50 |
| mcc run (MBC bytecode VM) | 9.75 | 12.25 | 3.63 | 2.34 | 24.50 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O3 -march=native | 26.09x | 5.79 | 11.03 | 90.42 | 80.22 | <0.001 |
| C gcc -O3 | 25.85x | 5.79 | 10.63 | 90.42 | 80.22 | <0.001 |
| C gcc -O2 | 25.82x | 5.88 | 10.89 | 88.71 | 78.31 | <0.001 |
| C gcc -O1 | 20.34x | 5.79 | 10.89 | 88.71 | 30.61 | <0.001 |
| Bun default (JSC JIT) | 15.33x | 5.23 | 10.96 | 46.65 | 20.70 | 31.82 |
| Node default (TurboFan) | 10.42x | 5.18 | 10.50 | 18.45 | 11.73 | 8.94 |
| C gcc -O0 | 10.27x | 3.53 | 5.45 | 21.01 | 27.61 | 12.51 |
| mcc native -O0 | 8.57x | 2.55 | 4.54 | 21.01 | 22.16 | 12.51 |
| mcc native -O2 | 8.50x | 2.55 | 4.54 | 20.30 | 22.16 | 12.51 |
| mcc native -O1 | 8.49x | 2.52 | 4.45 | 20.65 | 22.45 | 12.26 |
| mcc native -O3 | 8.46x | 2.49 | 4.45 | 20.65 | 22.45 | 12.51 |
| mcc run (MBC bytecode VM) | 8.46x | 2.49 | 4.45 | 20.65 | 22.45 | 12.51 |
| Node --max-opt=2 (Maglev) | 8.20x | 3.15 | 6.41 | 17.01 | 13.16 | 32.49 |
| MochiBerry standalone native + JIT | 2.77x | 2.28 | 1.01 | 1.43 | 17.87 | 13.77 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 2.74x | 2.27 | 1.00 | 1.37 | 18.05 | 13.78 |
| Lumen --tier=jit (thr 8) | 2.62x | 4.04 | 2.09 | 4.68 | 1.20 | 21.88 |
| Lumen --tier=jit (thr 0) | 2.54x | 3.46 | 2.09 | 4.68 | 1.22 | 23.57 |
| Node --max-opt=1 (Sparkplug) | 2.10x | 1.68 | 1.33 | 2.50 | 3.45 | 2.18 |
| Lua 5.5 stock -O2 | 1.64x | 1.28 | 1.33 | 1.78 | 2.39 | 6.01 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.56x | 1.78 | 1.35 | 1.50 | 1.63 | 3.89 |
| Lua 5.5 stock -Os | 1.49x | 1.28 | 1.21 | 1.59 | 2.02 | 6.52 |
| Node --jitless (no exec mem) | 1.23x | 1.03 | 0.94 | 1.58 | 1.50 | 1.56 |
| Node --max-opt=0 (Ignition) | 1.22x | 1.04 | 0.94 | 1.55 | 1.49 | 1.44 |
| MochiBerry interp + MochiLLI 0b native | 1.21x | 2.28 | 1.00 | 0.97 | 0.97 | 1.00 |
| QuickJS-ng 0.18.0 | 1.13x | 1.12 | 1.03 | 1.21 | 1.15 | 0.90 |
| MochiBerry standalone native (interp) | 1.00x | 0.99 | 1.00 | 1.02 | 0.99 | 1.01 |
| MochiBerry interp + MochiLLI 0a threaded | 0.98x | 0.94 | 1.01 | 1.03 | 0.96 | 1.01 |
| MochiBerry mbvm AOT .mbc VM | 0.95x | 1.00 | 0.89 | 0.98 | 0.95 | 0.99 |
| Lumen --tier=bytecode | 0.23x | 0.23 | 0.21 | 0.26 | 0.22 | 0.48 |
| Lumen --tier=interp | 0.08x | 0.07 | 0.07 | 0.09 | 0.10 | 0.11 |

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

- switch reference: **32.584 ms**
- tier 0a threaded: **22.468 ms**
- tier 0b copy-and-patch native: **9.338 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
