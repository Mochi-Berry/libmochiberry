# Torture suite MochiBerry

Kumpulan skrip torture yang sudah dibersihkan dan dikoreksi. Semua file berdiri
sendiri (tanpa `.load`), ASCII-safe, dan mencetak `SUMMARY x pass, y fail, z skip`.
Jika ada FAIL, skrip melempar error sehingga exit code non-zero.

## Menjalankan

```sh
sh probe/torture/run.sh mbjs_fixed.exe
# atau memakai binary default ../../mbjs.exe
sh probe/torture/run.sh
```

## Daftar skrip

| File | Isi |
|---|---|
| `01_engine_quirks.js` | batas integer/Smi, custom NaN payload, polymorphic deopt, holey array |
| `02_jit_traps.js` | bounds-check bypass, upvalue sinkron (ekspektasi dikoreksi ke 1250075100), hole fallthrough, re-entrant JSON (koreksi `[1,2,100,null]`), mutasi prototype |
| `03_detached_proxy_regexp.js` | detached ArrayBuffer/transfer, invariant Proxy get, RegExp Unicode & ReDoS, urutan microtask (diperbaiki agar menunggu chain selesai) |
| `04_weakmap_species_eval.js` | WeakMap ephemeron GC, Symbol.species hijack, direct vs indirect eval, TypedArray sort evil, async finally override |
| `05_memory_buffers.js` | resizable ArrayBuffer + view, regresi structuredClone transfer/validasi/view sharing, deep copy, spread mutation (A9), GC stress |
| `06_proxy_invariants.js` | 15 invariant Proxy (get/set/defineProperty/deleteProperty/getPrototypeOf/setPrototypeOf/ownKeys/isExtensible/preventExtensions/has) |
| `07_stack_exhaustion.js` | rekursi dalam, JSON deep, apply 250k argumen, repeat invalid, proxy proto cycle, JSON cyclic |
| `08_structuredclone_batch_d.js` | Batch D dikoreksi: clone kompleks, D2 detached TA, transfer detach, non-transferable, duplikat, view sharing, loop, Set, function/symbol, DataView detached, detached source |
| `09_iterators_es2025_27.js` | Iterator helpers, Iterator.zip/chunks/flatMap, Array.fromAsync, AsyncIterator helpers (ES2027) |
| `10_using_gc.js` | `using` LIFO/loop/null/throw+SuppressedError, DisposableStack.move/use, FinalizationRegistry, WeakRef |
| `11_regexp_atomics_es2024.js` | RegExp.escape, duplicate named groups (ES2025), lookbehind+sticky, unicode props/dotAll/matchAll, isWellFormed, toSpliced, Array.with RangeError, D2 detached TA, Atomics, growable SharedArrayBuffer |
| `12_misc_es2024_2027.js` | JSON `__proto__`, Map.getOrInsertComputed, Set methods, JSON.rawJSON, Uint8Array.fromBase64, Float16Array, Math.sumPrecise, Object.groupBy, Error cause, Promise.withResolvers/try/allKeyed, Promise.allSettled edge cases |
| `13_async_iterator_es2027.js` | AsyncIterator global + seluruh helper async iterator ES2027: map/filter/take/drop/flatMap/reduce/toArray/forEach/some/every/find, from/concat, close/return/asyncDispose, sync-wrapper, lazy & error paths (29 uji) |
| `14_brutal_stress.js` | stress brutal: 2M loop, 100k objek polimorfik, 30x rekursi overflow, 20k Promise, 300 keyed promises, pipeline async 3000 + 300 early return, 500 transfer buffer, resize loop, 50k Atomics, Map/Set/WeakMap, GC/proxy/closure, JSON 10k, RegExp 5000 matchAll, BigInt 1000!, using 2000, proxy chain 200, Temporal/fromAsync/asyncDispose/hex (20 uji) |
| `15_es2027_frontier.js` | Temporal PlainDate/Instant/Duration, Promise.allKeyed/allSettledKeyed/try/withResolvers, await using + AsyncDisposableStack, Iterator.fromAsync/zip/zipKeyed/chunks/windows/concat, Atomics.waitAsync/pause, Math.f16round/sumPrecise, Float16Array, Error.isError, RegExp escape/legacy/modifiers, Uint8Array base64/hex, String.dedent, JSON.rawJSON, ShadowRealm/Compartment/Decimal/Observable/Signal (15 uji) |

## Koreksi dari skrip lama

- `testUpvalueSync`: hasil benar `1250075100` (bukan `1250025100`).
- Re-entrant `JSON.stringify`: hasil sesuai Node `[1,2,100,null]`.
- Microtask order: test lama membaca `trace` terlalu cepat; sekarang menunggu chain `.then()` selesai.
- D2/D10 detached TypedArray: `ta[0]` mengembalikan `undefined` dan `ta[0] = 1` no-op (bukan throw); `ta.slice()` yang melempar `TypeError`.
- RegExp.escape tidak idempoten; test diganti menjadi verifikasi match literal.
- `\A`/`\z` dan flag `/v` belum didukung reference V8/Node di lingkungan ini; tidak dijadikan hard fail (diganti lookbehind/sticky/unicode property escapes).
- Field `y` di `testProtoPoisoning` lama ter-shadow own property `base.y`; test J5 memakai rantai prototype yang benar.
- `String.repeat(1e9)` tidak error di engine; C6 diganti `repeat(Infinity)` untuk menguji RangeError.

## Engine fix yang menyertai suite ini

`AsyncIterator` global + async iterator helpers ES2027 diimplementasikan native
(`builtin-async-iterator.js` -> `builtin-async-iterator.h`, dipasang di akhir
`MBJS_AddIntrinsicPromise`): map/filter/take/drop/flatMap/reduce/toArray/
forEach/some/every/find, AsyncIterator.from/concat, helper prototype dengan
toStringTag "AsyncIterator Helper", close/return/asyncDispose, wrap sync iterable.

`structuredClone` native di `mbjs.c` diperbaiki:
- dukungan opsi `{ transfer: iterable }` (termasuk Set),
- validasi transfer list: item non-ArrayBuffer, duplikat, detached, SharedArrayBuffer/immutable -> `DOMException` `DataCloneError` (opsi non-iterable -> `TypeError`),
- sumber di-detach setelah serialisasi sehingga view/typed array di dalam nilai ikut menunjuk salinan buffer baru,
- function/symbol ditolak dengan `DataCloneError`,
- clone detached ArrayBuffer -> `DataCloneError`,
- perbaikan kebocoran objek saat error path (mencegah assertion `list_empty(&rt->gc_obj_list)` saat runtime free).

Catatan: dua proses `mbjs.exe` sedang berjalan sehingga `mbjs.exe` root terkunci
saat build; binary hasil patch di tempatkan di `mbjs_fixed.exe` dan source
`mbjs.c` sudah berisi perbaikan.
