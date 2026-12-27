# versi-berry9 — kori + zip + file tes (2026-12-27)

Sensei: "Gas versi-berry9 saja dulu (kori + zip + file tes), commit repo modul jangan dulu"
Commit repo modul TIDAK dilakukan. Main tidak disentuh. Tidak ada file dihapus.
Isi zip TIDAK diekstrak, TIDAK dijalankan; hanya daftar entri dibaca.

Catatan jujur: branch versi-berry9 sudah ada di remote sejak dini hari
(`650e4fd`, inventaris KORI-UPLOADS-20261227.md) dan rangkaian lanjut sampai
versi-berry22. Run ini memverifikasi ulang + melengkapi hash/karantina yang
di dokumen itu tertulis "menyusul", lalu push commit susulan ke branch
versi-berry9 yang sama.

## Bukti hash read-only VPS takashi ~/uploads
- mochiberry.zip 107.242.736 byte
  sha256 1cc2d639c01c9578c03e8fe89f6561b69dac63cf9ff0f689f6c24e73a2bc9cec
  58.420 entri (mochiberry/ 57.816 + libmochiberry/ 604), uncompressed
  210.230.033 byte, nama entri duplikat 0.
- mymses.txt 1.464.904 byte
  sha256 4417457703bc23d63b7cbcf6722bfcd1639a9273eda3f4125f2bd19ae0dcd01d
  Isi tidak dicatat.
- kori 3,2M, HEAD e85d149, working tree bersih (0 dirty), 63 file di luar
  .git/node_modules, hash sha256 per file dicatat di run ini.
  Dedup internal: 1 pasang identik persis
  tests/tmp/bun/fixed_4.kori.ts == tests/tmp/node/bot_fixed.kori.ts
  (6e7fc30a…), keduanya artefak tes di repo kori sendiri — tidak
  dikarantina/dihapus, dicatat saja. Kori repo sendiri, bukan duplikat
  libmochiberry.

## Karantina file tes (sudah di VPS, diverifikasi)
~/quarantine-uploads-tes-berry9-20261227/
- berry-upload-test-20261226.txt 156 byte
  sha256 d15546d6504a8258e861cfffddea69094438cdeea9c0e1b9e7c022e68fa9757e
- berry-upload-test-30mb.bin 31.457.280 byte
  sha256 1bfc0d5ff69d467b2e27d7117e3bb42081cea940f2e04728ae24ca1949b0b2ff
- MANIFEST.sha256 cocok dengan hash ulang; ROLLBACK.txt:
  mv ~/quarantine-uploads-tes-berry9-20261227/berry-upload-test-* ~/uploads/
File tes sudah tidak ada di ~/uploads, utuh di karantina.

## Belum / ditandai
- Isi mochiberry.zip belum dilebur (perintah: tanpa ekstrak/jalankan).
- Commit 46 repo modul dirty: ditahan sesuai perintah Sensei.
- Sinkron VPS: fetch branch versi-berry9 di ~/libmochiberry (lihat laporan akhir).
