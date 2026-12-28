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
dan mbjsc bytecode; stack **dinamis**: reservasi virtual 1–64 MiB,
commit awal 16–256 KiB, tumbuh otomatis saat rekursi dalam (SIGSEGV
handler + mprotect, altstack per thread), menyusut saat yield dangkal/
idle, guard page di dasar reservasi, pool reuse. Kekurangan jujur:
preemption kooperatif (bukan preemptive seperti Go), tumbuh dibatasi
reservasi (overflow = SIGSEGV guard, terdeteksi), handler SIGSEGV
diambil alih library (handler lama di-chain untuk fault bukan stack
fiber), integrasi GC belum.

## Arsitektur

- Portable assembly ala `.mbcd`: .mbcd isinya kode mesin per-arch yang
  ditag arch, bukan satu assembly untuk semua CPU. Pola sama di sini:
  satu API C, backend asm per-arch (x86_64 inline callee-saved SysV
  rbx/rbp/r12–r15+rsp, aarch64 x19–x30+d8–d15+sp, riscv64 ra/s0–s11+sp;
  aarch64 dites emulasi qemu-user 2026-12-28, riscv64 belum), fallback ucontext portabel
  (`-DMR_USE_UCONTEXT`, scheduler dipin 1 worker).
- Stack dinamis + pool: reservasi RW `MAP_NORESERVE` 1/4/16/64 MiB per
  kelas + guard page, commit awal 16/32/64/256 KiB, tumbuh via demand
  paging kernel (watermark committed dari sp), menyusut
  `madvise(MADV_DONTNEED)` saat dangkal/release. (Desain lama tumbuh via
  SIGSEGV handler+`PROT_NONE` diganti: qemu-user aarch64 mati internal
  saat fault dengan sp di area PROT_NONE.)
  `mr_fiber_stack_committed/reserved()` untuk observasi.
- Switch ringan (versi-berry31): TLS initial-exec (tanpa
  `__tls_get_addr` per yield), inline asm tanpa call/PLT, store/load
  offset paralel, continuation `jmp` (bukan `ret` tanpa call pasangan).
  Terukur VM ini: yield/resume ~14–16 ns/switch (dari 26,8 ns), raw
  switch ~11 ns. Koreksi versi-berry32: TSC VM ini 1,198 GHz itu
  invariant, bukan freq core; core terukur ~2,85 GHz (add-chain
  dependen 0,35 ns/add), jadi tick TSC bukan siklus core dan
  ekstrapolasi lama berbasis TSC tidak dipakai lagi.
- Fast-path naked (versi-berry32, x86_64 GNU): `mr_fast_create` +
  `mr_fast_switch` inline di caller, tanpa call/PLT/TLS/scheduler,
  simpan hanya rsp+continuation+rbp, callee-saved lain clobber ke
  compiler (spill hanya bila live), frame di bawah red zone, stack
  tetap dinamis (tumbuh via handler, menyusut saat destroy/pool,
  tanpa cek shrink di jalur panas). Terukur VM ini median:
  pingpong panas + nilai tukar **1,40 ns/switch** (di bawah 3 ns),
  64 fiber round-robin 5,79 ns, API penuh 15,2 ns, raw
  `mr_ctx_switch` 11,9 ns, ucontext ~787 ns. Pingpong = best case
  (L1 panas, branch predictor hafal target); beban nyata lebih
  lambat. Kontrak pakai di `native/mochirountine.h`. Perbaikan
  sekalian: frame switch library lama slotnya di dalam red zone
  (rsp-56..rsp-8), sekarang di bawah red zone (rsp-184..rsp-128).
- Scheduler M:N work-stealing: deque per worker, steal dari tail,
  wake disebar round-robin (multicontext + migrasi), timer untuk sleep.
- Channel/mailbox capacity 0 = rendezvous, >0 = buffered; close
  membangunkan receiver DAN sender blocked (`MR_DONE`), try_*.
- Cancellation kooperatif yang membangunkan fiber blocked sekarang juga
  (sleep/channel/join -> `MR_CANCELLED`, klaim wake anti-enqueue-ganda),
  join + result/error propagation lewat nilai. Guard: destroy fiber
  berjalan/ter-suspend, resume fiber berjalan/diri, dan self-join
  ditolak/no-op, bukan crash/hang. Resume bersarang (fiber resume
  fiber manual lain) didukung.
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
opcode mbjsc asli belum, aarch64 baru dites emulasi qemu (bukan hardware).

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
Tes: `~/workspace/mbjs tests/test_mbjs.js`. Batas: scheduler JS
workers=1 (satu MBJSContext), stack JS minimum 32KiB. Alias
`@mochi:mochirountine` = singleton yang sama dengan
`@mochi/mochirountine` di resolver engine tree rehearsal
(`mbjs-libc.c` normalizer + cache path hasil resolve), tapi binary
`~/workspace/mbjs` lama (27 Des) belum memuat resolver itu sehingga
bare specifier gagal di binary tersebut — terbukti gagal, belum
terbukti singleton di binary; pakai import relatif/`@mochi/...` dari
tree engine baru. Overhead struct per fiber 232 B (termasuk mutex
klaim wake). Tes ekstrem regresi audit: `tests/test_extreme.c`
(cancel/close/self-join/destroy/resume guard/stress, jalankan
dengan timeout, ulangi berkali-kali untuk race).

## arm64 (versi-berry34, 2026-12-28)

Cross-compile `aarch64-linux-gnu-gcc`, jalan di `qemu-aarch64-static`
(emulasi, BUKAN hardware asli; angka bench qemu tidak valid sebagai ns):

```sh
CC=aarch64-linux-gnu-gcc ./build.sh
aarch64-linux-gnu-gcc -std=c99 -O2 tests/test_mochirountine.c -o /tmp/test_mr_arm64 \
    -L. -lMochiRountine -Wl,-rpath,. -pthread -lm
qemu-aarch64-static -L /usr/aarch64-linux-gnu /tmp/test_mr_arm64
```

Hasil: `backend=asm-aarch64`, ALL TESTS PASS (FP d8–d15 asm, nested,
fib(10) 177 yield, stack dinamis 16KiB→548KiB→32KiB, migrasi 4 thread,
scheduler, 10k fiber, guard signal 11), tes ekstrem ALL PASS 10/10 run,
ucontext arm64 ekstrem PASS. Bug ketemu+diperbaiki di jalur ini:
d8–d15 belum disimpan switch (AAPCS64), alamat TLS ter-cache compiler
melewati switch saat fiber migrasi (sp=0), stack-grow SIGSEGV rapuh di
qemu. Sisa: hardware arm64 asli, Windows/macOS, riscv64.
