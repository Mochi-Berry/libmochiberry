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
| Node --max-opt=0 (Ignition) | 22.85 | 57.65 | 48.06 | 35.11 | 209.90 |
| Node --max-opt=1 (Sparkplug) | 14.35 | 41.76 | 29.94 | 15.15 | 136.73 |
| Node --max-opt=2 (Maglev) | 7.66 | 8.31 | 4.41 | 3.98 | 9.47 |
| Node default (TurboFan) | 4.64 | 5.19 | 3.98 | 4.34 | 35.20 |
| Node --jitless (no exec mem) | 22.98 | 57.55 | 47.28 | 35.47 | 189.35 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 13.65 | 40.07 | 49.37 | 31.77 | 78.39 |
| Bun default (JSC JIT) | 4.63 | 5.02 | 1.59 | 2.60 | 9.73 |
| Lumen --tier=interp | 320.00 | 760.00 | 795.00 | 500.00 | 2612.00 |
| Lumen --tier=bytecode | 103.00 | 260.00 | 280.00 | 240.00 | 646.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 26.00 | 16.00 | 42.00 | 13.00 |
| Lumen --tier=jit (thr 0) | 6.00 | 26.00 | 16.00 | 42.00 | 14.00 |
| QuickJS-ng 0.18.0 | 21.27 | 52.27 | 62.34 | 44.98 | 333.31 |
| MochiBerry mbjs --mochilli=off (stack interp) | 23.76 | 55.51 | 72.02 | 53.04 | 300.69 |
| MochiBerry interp + MochiLLI 0a threaded | 26.07 | 54.41 | 73.67 | 52.42 | 301.88 |
| MochiBerry interp + MochiLLI 0b native | 10.83 | 54.28 | 75.82 | 52.40 | 300.09 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.72 | 54.82 | 57.75 | 3.58 | 22.02 |
| MochiBerry mbvm AOT .mbc VM | 24.19 | 61.36 | 75.53 | 54.58 | 304.75 |
| MochiBerry standalone native (interp) | 23.90 | 54.20 | 72.13 | 51.27 | 299.92 |
| MochiBerry standalone native + JIT | 10.63 | 54.66 | 55.91 | 3.54 | 21.87 |
| Lua 5.5 stock -O2 | 21.00 | 39.00 | 42.00 | 23.00 | 56.00 |
| Lua 5.5 stock -Os | 19.00 | 46.00 | 47.00 | 27.00 | 47.00 |
| C gcc -O0 | 6.88 | 10.25 | 3.63 | 1.88 | 24.50 |
| C gcc -O1 | 4.13 | 4.94 | 0.83 | 1.69 | <0.001 |
| C gcc -O2 | 4.13 | 4.94 | 0.83 | 0.64 | <0.001 |
| C gcc -O3 | 4.13 | 4.81 | 0.84 | 0.64 | <0.001 |
| C gcc -O3 -march=native | 4.13 | 4.75 | 0.83 | 0.67 | <0.001 |
| mcc native -O0 | 9.50 | 12.00 | 3.56 | 2.31 | 24.50 |
| mcc native -O1 | 9.38 | 12.00 | 3.56 | 2.31 | 25.00 |
| mcc native -O2 | 9.38 | 11.75 | 3.56 | 2.31 | 25.00 |
| mcc native -O3 | 9.50 | 12.00 | 3.56 | 2.31 | 25.00 |
| mcc run (MBC bytecode VM) | 9.50 | 12.00 | 3.50 | 2.31 | 24.50 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O3 | 26.17x | 5.76 | 11.53 | 85.33 | 82.74 | <0.001 |
| C gcc -O2 | 26.13x | 5.76 | 11.24 | 86.98 | 82.74 | <0.001 |
| C gcc -O3 -march=native | 26.07x | 5.76 | 11.69 | 86.98 | 78.93 | <0.001 |
| C gcc -O1 | 20.51x | 5.76 | 11.24 | 86.98 | 31.42 | <0.001 |
| Bun default (JSC JIT) | 15.14x | 5.14 | 11.05 | 45.32 | 20.43 | 30.90 |
| Node default (TurboFan) | 10.49x | 5.12 | 10.69 | 18.11 | 12.23 | 8.54 |
| C gcc -O0 | 10.13x | 3.46 | 5.42 | 19.87 | 28.29 | 12.27 |
| mcc native -O2 | 8.63x | 2.53 | 4.72 | 20.21 | 22.93 | 12.03 |
| mcc run (MBC bytecode VM) | 8.60x | 2.50 | 4.63 | 20.58 | 22.93 | 12.27 |
| mcc native -O1 | 8.59x | 2.53 | 4.63 | 20.21 | 22.93 | 12.03 |
| mcc native -O0 | 8.56x | 2.50 | 4.63 | 20.21 | 22.93 | 12.27 |
| mcc native -O3 | 8.56x | 2.50 | 4.63 | 20.21 | 22.93 | 12.03 |
| Node --max-opt=2 (Maglev) | 8.20x | 3.10 | 6.68 | 16.33 | 13.33 | 31.74 |
| Lumen --tier=jit (thr 0) | 2.63x | 3.96 | 2.13 | 4.50 | 1.26 | 21.48 |
| MochiBerry standalone native + JIT | 2.57x | 2.24 | 1.02 | 1.29 | 15.00 | 13.75 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 2.54x | 2.22 | 1.01 | 1.25 | 14.82 | 13.66 |
| Lumen --tier=jit (thr 8) | 2.53x | 3.39 | 2.13 | 4.50 | 1.26 | 23.13 |
| Node --max-opt=1 (Sparkplug) | 2.08x | 1.66 | 1.33 | 2.41 | 3.50 | 2.20 |
| Lua 5.5 stock -O2 | 1.59x | 1.13 | 1.42 | 1.71 | 2.31 | 5.37 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.56x | 1.74 | 1.39 | 1.46 | 1.67 | 3.84 |
| Lua 5.5 stock -Os | 1.46x | 1.25 | 1.21 | 1.53 | 1.96 | 6.40 |
| Node --jitless (no exec mem) | 1.23x | 1.03 | 0.96 | 1.52 | 1.50 | 1.59 |
| Node --max-opt=0 (Ignition) | 1.23x | 1.04 | 0.96 | 1.50 | 1.51 | 1.43 |
| MochiBerry interp + MochiLLI 0b native | 1.21x | 2.19 | 1.02 | 0.95 | 1.01 | 1.00 |
| QuickJS-ng 0.18.0 | 1.13x | 1.12 | 1.06 | 1.16 | 1.18 | 0.90 |
| MochiBerry standalone native (interp) | 1.01x | 0.99 | 1.02 | 1.00 | 1.03 | 1.00 |
| MochiBerry interp + MochiLLI 0a threaded | 0.98x | 0.91 | 1.02 | 0.98 | 1.01 | 1.00 |
| MochiBerry mbvm AOT .mbc VM | 0.95x | 0.98 | 0.90 | 0.95 | 0.97 | 0.99 |
| Lumen --tier=bytecode | 0.23x | 0.23 | 0.21 | 0.26 | 0.22 | 0.47 |
| Lumen --tier=interp | 0.08x | 0.07 | 0.07 | 0.09 | 0.11 | 0.12 |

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

- switch reference: **32.705 ms**
- tier 0a threaded: **22.484 ms**
- tier 0b copy-and-patch native: **9.281 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
