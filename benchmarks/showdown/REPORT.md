# MochiBerry Showdown — benchmark report

Host: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik untuk semua engine (checksum diverifikasi):

- W1 `int_acc_1m`: `s=(s*31+i)%1000003` 1M iter → `256782`
- W2 `arr_dense_1m`: isi+jumlah Int32Array 1M → `121880`
- W3 `call_ret_1m`: 1M panggilan `stepHash` → `-495707855`
- W4 `fib28`: rekursif fib(28) → `317811`
- W5 `sumto_10m`: `sumTo(10_000_000)` → `50000005000000`

## 1. Matrix utama (ms, best-of-N; lebih kecil lebih cepat)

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
| MochiBerry mbjs --mochilli=off (stack interp) | 25.58 | 70.59 | 77.46 | 58.50 | 357.71 |
| MochiBerry interp + MochiLLI 0a threaded | 26.50 | 69.28 | 85.38 | 92.28 | 317.96 |
| MochiBerry interp + MochiLLI 0b native | 10.72 | 68.51 | 84.51 | 92.03 | 315.99 |
| MochiBerry default auto (TurboJet first) | 20.23 | 69.28 | 58.33 | 96.03 | 53.42 |
| MochiBerry mbvm AOT .mbc VM | 26.65 | 75.46 | 94.41 | 58.89 | 376.63 |
| MochiBerry standalone native (interp) | 25.57 | 75.31 | 81.73 | 58.99 | 397.50 |
| MochiBerry standalone native + JIT | 20.82 | 71.07 | 62.38 | 112.16 | 56.07 |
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

## 2. Rasio vs MochiBerry (patokan): x lebih cepat dari baseline ( >1 = lebih cepat )

| Engine / mode | vs mbjs interp (W1..W5) | vs mbjs auto (W1..W5) |
|---|---|---|
| Node --max-opt=0 (Ignition) | 1.07 / 1.16 / 1.52 / 1.56 / 1.57 | 0.85 / 1.14 / 1.14 / 2.56 / 0.24 |
| Node --max-opt=1 (Sparkplug) | 1.76 / 1.60 / 2.02 / 3.79 / 2.42 | 1.39 / 1.57 / 1.52 / 6.21 / 0.36 |
| Node --max-opt=2 (Maglev) | 3.32 / 8.34 / 16.99 / 14.78 / 37.45 | 2.63 / 8.19 / 12.80 / 24.26 / 5.59 |
| Node default (TurboFan) | 5.44 / 13.85 / 19.08 / 13.27 / 9.87 | 4.30 / 13.60 / 14.37 / 21.78 / 1.47 |
| Node --jitless (no exec mem) | 1.08 / 1.13 / 1.43 / 1.61 / 1.83 | 0.85 / 1.11 / 1.08 / 2.65 / 0.27 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.87 / 1.73 / 1.54 / 1.82 / 4.48 | 1.48 / 1.69 / 1.16 / 2.98 / 0.67 |
| Bun default (JSC JIT) | 5.51 / 13.94 / 47.26 / 22.52 / 37.43 | 4.36 / 13.68 / 35.59 / 36.98 / 5.59 |
| Lumen --tier=interp | 0.08 / 0.09 / 0.09 / 0.11 / 0.13 | 0.06 / 0.09 / 0.07 / 0.18 / 0.02 |
| Lumen --tier=bytecode | 0.25 / 0.26 / 0.27 / 0.24 / 0.55 | 0.19 / 0.26 / 0.20 / 0.40 / 0.08 |
| Lumen --tier=jit (thr 8) | 3.65 / 2.61 / 4.84 / 1.36 / 27.52 | 2.89 / 2.57 / 3.65 / 2.23 / 4.11 |
| Lumen --tier=jit (thr 0) | 4.26 / 2.61 / 4.56 / 1.17 / 25.55 | 3.37 / 2.57 / 3.43 / 1.92 / 3.82 |
| QuickJS-ng 0.18.0 | 1.16 / 1.32 / 1.23 / 1.27 / 1.03 | 0.92 / 1.29 / 0.93 / 2.08 / 0.15 |
| MochiBerry interp + MochiLLI 0a threaded | 0.97 / 1.02 / 0.91 / 0.63 / 1.13 | 0.76 / 1.00 / 0.68 / 1.04 / 0.17 |
| MochiBerry interp + MochiLLI 0b native | 2.39 / 1.03 / 0.92 / 0.64 / 1.13 | 1.89 / 1.01 / 0.69 / 1.04 / 0.17 |
| MochiBerry mbvm AOT .mbc VM | 0.96 / 0.94 / 0.82 / 0.99 / 0.95 | 0.76 / 0.92 / 0.62 / 1.63 / 0.14 |
| MochiBerry standalone native (interp) | 1.00 / 0.94 / 0.95 / 0.99 / 0.90 | 0.79 / 0.92 / 0.71 / 1.63 / 0.13 |
| MochiBerry standalone native + JIT | 1.23 / 0.99 / 1.24 / 0.52 / 6.38 | 0.97 / 0.97 / 0.94 / 0.86 / 0.95 |
| Lua 5.5 stock -O2 | 1.22 / 1.24 / 1.49 / 2.44 / 5.86 | 0.96 / 1.22 / 1.12 / 4.00 / 0.88 |
| Lua 5.5 stock -Os | 1.22 / 1.38 / 1.34 / 2.02 / 6.39 | 0.96 / 1.36 / 1.01 / 3.31 / 0.95 |
| C gcc -O0 | 3.05 / 4.15 / 16.98 / 22.82 / 10.08 | 2.41 / 4.08 / 12.78 / 37.47 / 1.50 |
| C gcc -O1 | 4.87 / 9.11 / 76.24 / 26.36 / - | 3.85 / 8.94 / 57.42 / 43.28 / - |
| C gcc -O2 | 5.12 / 9.74 / 58.99 / 61.38 / - | 4.04 / 9.56 / 44.43 / 100.77 / - |
| C gcc -O3 | 4.87 / 12.28 / 69.85 / 73.40 / - | 3.85 / 12.05 / 52.60 / 120.49 / - |
| C gcc -O3 -march=native | 4.76 / 12.02 / 76.24 / 71.95 / - | 3.76 / 11.79 / 57.42 / 118.12 / - |
| mcc native -O0 | 1.86 / 3.44 / 16.09 / 18.00 / 9.80 | 1.47 / 3.38 / 12.12 / 29.55 / 1.46 |
| mcc native -O1 | 2.09 / 3.53 / 15.49 / 18.72 / 12.33 | 1.65 / 3.46 / 11.67 / 30.73 / 1.84 |
| mcc native -O2 | 2.05 / 4.71 / 17.21 / 20.35 / 10.68 | 1.62 / 4.62 / 12.96 / 33.40 / 1.59 |
| mcc native -O3 | 2.18 / 4.48 / 15.49 / 19.50 / 11.73 | 1.72 / 4.40 / 11.67 / 32.01 / 1.75 |
| mcc run (MBC bytecode VM) | 2.33 / 3.62 / 17.45 / 20.35 / 11.54 | 1.84 / 3.55 / 13.14 / 33.40 / 1.72 |

## 3. MochiJIT tier ladder (blok affine 1M iter, /tmp/aff.js: s=s*7+i)

| Value | Tier | Nama | Storage | Startup (ms) | Latency avg (ms) | Latency min (ms) |
|---:|---:|---|---|---:|---:|---:|
| 0 | 0 | MochiLLI(0) | internal | 4.651 | 1.117 | 1.085 |
| 2 | 1 | VectorJet(1) | internal | 428.210 | 0.896 | 0.209 |
| 3 | 1.5 | LLVM(1.5) | internal | 20.644 | 0.150 | 0.143 |
| 4 | 2 | VectorJet(2) | external | 481.458 | 0.228 | 0.203 |
| 6 | 3 | VectorJet(3) | external | 426.169 | 0.205 | 0.203 |
| 8 | 4 | MochiTurboJ(4) | external | 376.393 | 0.205 | 0.203 |
| 10 | 5 | TurboJet(5) | external | 390.099 | 0.208 | 0.203 |
| 12 | 6 | MochiTurboJ-PGO(6) | external | 397.261 | 0.226 | 0.208 |
| 14 | 7 | LLVM(1.5) (auto -> tier 1.5) | internal | 56.164 | 0.135 | 0.135 |

## 4. MochiLLI microbench (lli_test: 1M iter `(s*31+i)%1000003`)

- switch reference: **37.365 ms**
- tier 0a threaded: **25.915 ms**
- tier 0b copy-and-patch native: **10.063 ms**

## Catatan pengujian

- Semua checksum diverifikasi identik dengan oracle (`256782`, `121880`, `-495707855`, `317811`, `50000005000000`) pada semua engine/mode.
- Waktu adalah best-of-N eksekusi workload saja (startup tidak dihitung), timer di dalam engine (`performance.now`/`Date.now`, `os.clock`, `clock()`).
- C gcc -O1/-O2/-O3: `sumTo` 10M dioptimasi jadi closed form oleh compiler → <0.001 ms (wajar, bukan error pengukuran).
- `mbjs_auto` = default MochiBerry: TurboJet whole-call dulu, lalu MochiLLI 0b → fallback stack interp. `--mochilli=full` = MochiLLI dulu (TurboJet dimatikan); `MBJS_MOCHILLI_CP=0` memaksa tier 0a threaded.
- `standalone native` = `mbjsc -e` (bytecode tertanam di C) di-link gcc; `interp` via `MBJS_MOCHILLI=off`, `+JIT` default auto.
- W2 di Lua memakai table array (bukan Int32Array) dan di C array int32 — perbandingan W2 lintas-bahasa adalah pendekatan terdekat, bukan byte-identik.
- MochiJIT ladder memakai blok affine 1M iter (`s=s*7+i`, hasil `-3066700340676458226`): latency diukur per pemanggilan blok setelah kompilasi; startup = waktu kompilasi/persiapan tier.
- MochiLLI microbench (`lli_test`, 1M iter mod-loop): switch 37.37 ms, tier 0a threaded 25.92 ms, tier 0b copy-and-patch native 10.06 ms.
