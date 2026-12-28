# @mochi/mochirountine (alias `@mochi:mochirountine`)

MochiRountine: runtime fiber **stateful/stackful penuh**, hybrid
`mochi_modules` (JS package) + shared lib native `libMochiRountine.so`.

## Stackful, bukan stackless

Tiap rountine punya **stack sendiri yang utuh**. Bukan generator/async
state machine yang state-nya dipecah ke heap per titik yield:

- local variable, call frame, nested call hidup apa adanya di stack fiber;
- `mr_yield` bisa dipanggil dari kedalaman berapa pun (nested, rekursi);
- resume persis di titik yield, termasuk sesudah **migrasi thread**;
- bukti probe di `tests/test_mochirountine.c`: nested 3 lapis + buffer
  frame utuh sesudah yield, `fib(10)` rekursi yield 177 kali = 55,
  fiber jalan di 4 thread berbeda dengan local tetap benar.

Beda vs coroutine stackless JS/C++: generator/`co_await` hanya suspend di
frame teratas yang ditandai, state dipecah compiler ke heap, yield dari
nested call biasa tidak bisa. Di sini fungsi C biasa apa pun bisa yield.

Beda vs goroutine: goroutine juga stackful, tapi terikat runtime Go,
stack tumbuh/shrink oleh runtime, scheduler+GC satu paket bahasa.
MochiRountine library C99 kecil yang bisa dipakai dari C, cmochicode AOT,
dan mbjsc bytecode; stack kelas tetap 16–256 KiB + guard page + pool,
tanpa GC. Kekurangan jujur: stack tidak tumbuh otomatis (overflow =
SIGSEGV di guard page, terdeteksi), preemption kooperatif (bukan
preemptive seperti Go), integrasi GC/engine JS belum.

## Arsitektur

- Context switch asm x86_64 (callee-saved + rsp) dan aarch64
  (x19–x30 + sp, belum dites di hardware), fallback ucontext portabel
  (`-DMR_USE_UCONTEXT`, scheduler dipin 1 worker).
- Stack pool per kelas ukuran (16/32/64/256 KiB), guard page `PROT_NONE`,
  `madvise(MADV_DONTNEED)` saat release: RSS hanya halaman yang dipakai.
- Scheduler M:N work-stealing: deque per worker, steal dari tail,
  wake disebar round-robin (multicontext + migrasi), timer untuk sleep.
- Channel/mailbox capacity 0 = rendezvous, >0 = buffered; close, try_*.
- Cancellation kooperatif, join + result/error propagation lewat nilai.
- ABI versioned: `mr_abi_version()` / `MR_ABI_VERSION` (semi-permanen).

## Integrasi compiler Mochi (semi-permanen)

Lihat `native/mochirountine_intrinsic.h`:

1. **MochiCC/mcc emit** (jalan, versi-berry30): intrinsic JS
   `mr_yield/mr_go/mr_fiber_create/mr_resume/mr_fiber_done/mr_join/
   mr_sleep/mr_run/mr_cancel` di-lowering codegen ke fiber stack native
   (trampoline per fungsi user, subset numerik intptr_t). Contoh +
   parity lawan twin C native: `tools/mochicc/tests/examples/
   mochirountine.js`, `tools/mochicc/tests/test_mochirountine_emit.sh`.
2. **mbjsc bytecode** (rancangan, desain lama tabrakan): opcode
   `OP_MR_*` 0xD0–0xD7 tidak muat — `mbjs-opcode.h` sudah 252 DEF.
   Butuh escape prefix/BC_VERSION naik. Jalur bytecode hari ini lewat
   modul ini (binding `native/mochirountine_mbjs.c`).
3. **ABI stabil**: compiler/runtime cek `mr_abi_version()` saat load.

Status jujur: emit mcc + header intrinsic + ABI sudah jalan dan dites;
opcode mbjsc asli belum, aarch64 belum dites hardware.

## Pakai

```sh
./build.sh            # libMochiRountine.so (+ mochirountine.node bila ada header Node)
gcc -std=c99 -Wall -Wextra -O2 tests/test_mochirountine.c -o /tmp/test_mr \
    -L. -lMochiRountine -Wl,-rpath,. -pthread && /tmp/test_mr
gcc -std=c99 -Wall -Wextra -O2 bench/bench.c -o /tmp/bench_mr \
    -L. -lMochiRountine -Wl,-rpath,. -pthread && /tmp/bench_mr
node tests/test_js.js
```

JS Node (`index.cjs`): `spawn/yield/sleep/channel/parallelMap` scheduler
kooperatif di atas generator (**stackless fallback**, `isNativeStackful:
false`); `nativeParallelSum/nativeInfo` fiber native beneran via N-API.

JS mbjs (`index.js`, ESM): closure JS jalan **di stack fiber native**
(binding `native/mochirountine_mbjs.c` -> `mochirountine.so`, build
`./build_js.sh`, butuh `mbjs.h` engine via `MBJS_INCLUDE`):
`fiber/resume/yieldValue/go/run/chan/sleep`, `isNativeStackful: true`.
Tes: `~/workspace/mbjs tests/test_mbjs.js`; bench:
`~/workspace/mbjs bench/bench_js.js`. Batas: scheduler JS workers=1
(satu MBJSContext), stack JS minimum 32KiB, JIT dimatikan binding
(kode JIT segfault di stack fiber), specifier `@mochi:mochirountine`
belum didukung loader mbjs (pakai `@mochi/mochirountine`).
