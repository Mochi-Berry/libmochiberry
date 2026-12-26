# Rencana dokumentasi akhir multiplatform MochiBerry (berry5)

Tujuan: satu paket dokumentasi akhir yang bisa diaudit ulang angkanya,
bukan kumpulan laporan per-versi yang saling menimpa. Semua angka di
dokumen akhir wajib berasal dari bukti yang disimpan (hash/grep/test log),
dengan tanggal + scope eksplisit. Tanpa push sampai Sensei bilang gas.

## Struktur paket akhir (usulan)

```
multiplatform/
  LAPORAN-AKHIR.md            <- pintu masuk: status, matriks platform, sisa
  versi-berry5/
    AUDIT-SISA.md             <- audit dedup/default/.dll (sudah dibuat)
    RENCANA-DOKUMENTASI-AKHIR.md
    audit-berry5-raw.txt      <- bukti mentah pass 1
    audit-berry5b-raw.txt     <- bukti mentah pass 2 (source-only)
    MANIFEST-DEDUP.md         <- (berikutnya) keputusan per pasangan folder
    BURN-DOWN.md              <- (berikutnya) hitung mundur default/.dll
```

## Isi LAPORAN-AKHIR.md

1. **Ringkasan eksekutif** — apa yang multiplatform sekarang, apa yang belum,
   dalam tabel per platform: Windows x86_64 / Linux x86_64 / Linux arm64 /
   macOS arm64+x86_64 / iOS / Android. Kolom: build, runtime test, bukti
   (file log), status jujur (proven/compile-only/untested).
2. **Arsitektur loader** — alias `@mochi:`/`@mochi/*`, `loadNative(name)`
   tanpa ekstensi, urutan ext per platform, host globals
   (`__MOCHI_PLATFORM__`/`__MOCHI_ARCH__`/`__MOCHI_EXEC_PATH__`) sebagai
   satu-satunya sumber kebenaran platform/arch (default bohong dilarang).
3. **Inventaris folder** — 53 folder lama + folder `*2` + kori: kanonik /
   alias-jembatan / pensiun-karantina / superset, dengan angka dedup dari
   AUDIT-SISA.md (events, fs, sevm/shm, atomics/tostring).
4. **Burn-down sisa** — tabel angka awal→sekarang→target untuk: file ` (1)`,
   default win32, default x64, `mbjs.exe`, path `X:/`, hardcode `.dll`
   runtime/manifest/build/docs, binari `.dll`/`.so`/`.dylib`.
   Baseline berry5: ` (1)` 21 (20 identik/1 beda), win32-default 6,
   x64-default 10, mbjs.exe 33, path Windows source 284, dll-load runtime
   38 baris/16 file, binari 52 dll / 5 so / 0 dylib.
5. **Protokol karantina** — tidak ada hapus permanen: manifest
   asal→`~/uploads-quarantine-<tanggal>/…`, sha256 sebelum/sesudah,
   alasan (identik terbukti/keputusan Sensei), cara restore satu perintah.
6. **Cara reproduksi audit** — perintah read-only persisnya (scope folder
   lama, exclude `.git/build/results`, pola regex default/.dll), supaya
   angka bisa dicek ulang siapa pun tanpa menjalankan konten uploads.
7. **Batas jujur** — Apple runtime untested, iOS butuh SDK asli, folder
   `*2` di luar scope audit berry5, diff Archana `~/libmochiberry` milik
   Archana tidak disentuh, execution-risk gate untuk build/test/push.
8. **Checklist rilis** — syarat sebelum push branch berry5: test suite
   hijau di Linux, smoke Windows, matriks platform terisi bukti, manifest
   dedup ditandatangani Sensei, tidak ada default bohong tersisa di
   runtime, `.dylib` ada atau Apple dinyatakan untested secara eksplisit.

## Urutan pengerjaan dokumentasi

1. [x] AUDIT-SISA.md + bukti mentah (berry5, run ini).
2. [ ] MANIFEST-DEDUP.md — keputusan tertulis per pasangan:
   events→mochievents, fs→mochifs, sevm/shm sumber bersama,
   atomics pensiun (keputusan `mbjs.c`), 20 file ` (1)` di `.git`.
3. [ ] BURN-DOWN.md — diisi ulang tiap tahap perbaikan sinkronisasi
   sevm/shm, hardcode runtime, generator manifest, default arch.
4. [ ] LAPORAN-AKHIR.md — ditulis terakhir dari MANIFEST + BURN-DOWN +
   bukti test, menggantikan peran LAPORAN-versi-berry0..3 sebagai pintu
   masuk (laporan lama tetap disimpan sebagai sejarah, tidak dihapus).
5. [ ] Review SubQ (bansos) atas LAPORAN-AKHIR sebelum diserahkan Sensei.
6. [ ] Push hanya setelah Sensei bilang gas; branch `versi-berry5`,
   basis branch terakhir yang disetujui, `main` tidak disentuh.
