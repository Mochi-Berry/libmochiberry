# versi-berry3

Basis `versi-berry2` (`95bbbcd`). Main tidak disentuh.

## Isi
- `mbjs-libc.c` (root): fix poll scan — `poll()` mengembalikan ready-count,
  loop lama hanya memeriksa entri pertama sebanyak itu, handler pipe kedua
  tidak pernah terpanggil (`tests/test_std.js:254`). Terbukti pre-existing:
  gagal sama di berry1 dan basis pra-berry `04b148f`; PASS sesudah fix.
  Retry `EINTR` sekalian.
- `native/mochiws_portable.c`: salinan uploads + TLS verify peer/hostname/
  SNI/TLS>=1.2 (`MOCHIWS_CA_FILE` pin CA, tanpa verify-off; sebelumnya
  verify-off), handle unik `url#seq` (sebelumnya handle=url), open event
  sebelum message. `scripts/patch-mochiws.py` mereproduksi patch dari
  sumber uploads. `native/mbjs_runtime.h` disertakan agar build mandiri.
- `native/mochinode_dynalib_arch_guard.h`: `#error` jelas di non-x86_64
  (trampoline JIT x86-64 saja).
- `scripts/canonical-shim.py`: layout kanonik `<folder>/src/index.js`
  re-export legacy `node_modules/src/index.js` + `package.json` main;
  idempotent, skip `*2`, manifest + backup package.json.
- `scripts/retire-atomics.py`: pensiun `mochiberry_atomics` ke karantina
  (rename + manifest, bukan hapus) sesudah verifikasi merge tostring.
- `scripts/patch-loader-native-layout.py`: loader mochinode kenal layout
  `uploads/<name>/mochi_modules/lib/<name>_<arch>.<ext>`, nama divalidasi
  anti-traversal.
- `test/`: WS echo server RFC6455 + `test-berry3.mjs` (16 PASS lokal
  termasuk wss self-signed ditolak & wss CA-pin echo; 15 PASS di VPS).

## Belum
- Apple macOS/iOS runtime UNTESTED (tidak ada toolchain).
- mochilara ada sebagai `MochiLara2` di VPS (folder `*2`, tidak disentuh);
  Winsock guard-nya belum dikerjakan.
- events/fs vs mochievents/mochifs beda implementasi (54/160 dan 64/293
  baris), tidak di-merge buta; alias engine sudah membedakan.
- Frame WS parsial di socket nonblocking belum di-buffer penuh.
