# MochiCC (mcc)

Migrasi + lebur **cmochicode** dan **cmochicode-aot** jadi satu alat
compiler JS -> C99 MochiBerry (Sensei, 2026-12-27).

```sh
mcc in.js -o out.c          # mode default, eks cmochicode
mcc aot in.js -o out.c      # mode AOT, eks cmochicode-aot
mcc --aot in.js --stdout
mochi mcc in.js             # lewat dispatcher @mochi/cli
```

Struktur lebur:

- `bin/mcc.js` — dispatcher mode default/aot.
- `src/codegen/` + `src/index.js` — SATU codegen fisik (versi-berry20);
  mode beda jadi flag --aot, bukan salinan. `lib/*/src` tinggal shim.
- `lib/default/` — pohon cmochicode verbatim.
- `lib/aot/` — pohon cmochicode-aot, file beda + khusus AOT diangkut
  verbatim (termasuk `src/mailard`, `stencils`, `bench`, `probe`).
- `MANIFEST-LEBUR.json` — 17 file identik kedua alat didedup, disimpan
  sekali di `lib/default`; daftar file beda dicatat di sana.

Folder lama `tools/cmochicode` dan `tools/cmochicode-aot` tidak dihapus,
ditandai deprecated dan mengarah ke sini.
