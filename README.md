# Uploads baru VPS — cari ganda & rapihin (2026-12-27 00:01–00:05 WIB)

## Temuan file baru
Batch terbaru di `~/uploads` VPS (jam UTC di server, +7 = WIB):
- `kori` 16:28 UTC — 162 file (excl `.git`), 3.2M. Dialek TS/JS stiff/static, emit TS/JS untuk Node/Bun/mbjs (dari README).
- `mochijsnative2` 16:32 UTC — 145 file, 3.7M
- `MochiLara2` 16:35 UTC — 199 file, 23M
- `mochimetal2` 16:35 UTC — 25 file, 1.2M
- `mochiide2` 16:37 UTC — **masih upload** saat dicek 17:04 UTC (log uploader aktif, masuk `ide/.ide/extensions/...`), 5.895 file excl `.git`, ±872M (`.toolchain` 741M, `.git` 127M). Disk bebas 9.0G/14G (34% terpakai).
- Tidak ada zip baru: zip terbaru tetap `mochiberry.zip` lama (2026-12-26 01:52 UTC, 107.242.736 B). Folder berakhiran angka hanya empat ujung-2 di atas.

## Hasil cari ganda (SHA-256, excl `.git`, + hash ternormalisasi CRLF→LF)
Batch ujung-2 adalah versi **LF**, pasangan lama **CRLF**. Isi file bersama: **nol beda nyata**.

| Pasangan | Bersama | Exact | Beda CRLF saja | Beda nyata | Hanya lama | Hanya baru |
|---|---|---|---|---|---|---|
| mochijsnative → mochijsnative2 | 145 | 8 | 137 | 0 | 6 | 0 |
| mochilara → MochiLara2 | 91 | 13 | 78 | 0 | 10 | 108 |
| mochimetal → mochimetal2 | 24 | 0 | 24 | 0 | 0 | 1 (`test/probe.mjs`) |

- Hanya-lama mochijsnative: `.github/workflows/ci.yml`, `mochi.json` ×3, `schemas/*.schema.json` ×2.
- Hanya-lama mochilara: `LICENSE`, `mochi/app/routes.js`, modul `mochi_modules/bridge/*` (5), `scripts/bridge-*.js` (2), 1 session json `.suite-gen`.
- Hanya-baru MochiLara2: 108 file `.probe-*.js`, `.dbg-esc.js`, `.suite-gen/**` dll.
- Duplikat dalam folder baru: hanya LICENSE berulang (mochijsnative2, 6 file ekstra/6.462 B) dan migrasi `.suite-gen` berulang (MochiLara2, 57 ekstra/21.080 B) — wajar, bukan sampah ` (1)` (nol file ` (1)` di batch baru).

## Review SubQ (secure entry)
Helper `ai.takashii.cv` via connector secure entry, model `sb-q/subq-savant-latest`, **HTTP 200**. Ringkasan saran: ujung-2 + kori kanonis; mochiide2 kanonis setelah upload selesai; salin file hanya-lama unik ke kanonis dulu; karantina folder lama dengan `mv` (bukan `rm`) + manifest SHA-256 + retensi 30 hari; urutan mochimetal → mochijsnative → mochilara (paling hati-hati) → mochiide2 terakhir; tambah `.gitattributes` eol=lf; jangan dedup pakai raw hash saja karena CRLF/LF.

## Yang TIDAK dilakukan (butuh persetujuan Sensei)
Konten upload baru gagal cek risiko eksekusi: tidak dijalankan/dibangun/dites/di-git-kan, tidak disalin/dipindah. Jadi belum ada file dipindah/dikarantina/dihapus, dan file hanya-lama belum disalin ke kanonis. Rapihin tahap berikutnya perlu izin eksplisit Sensei untuk: (1) salin 6+10 file hanya-lama ke folder ujung-2, (2) karantina folder lama CRLF (mochimetal, mochijsnative, mochilara) retensi ≥30 hari, (3) tunggu mochiide2 selesai upload lalu audit `.toolchain` 741M-nya.

## Eksekusi rapihkan (2026-12-27 00:05 WIB, izin Sensei "Rapihkan karantina ujung-2 kanonis")
- Verifikasi ulang sebelum pindah: nol beda nyata di 3 pasangan (hash ternormalisasi CRLF→LF, excl `.git`).
- Salin 16 file hanya-lama unik ke kanonis ujung-2 (6 mochijsnative2 + 10 MochiLara2), dinormalisasi CRLF→LF, hash ternormalisasi cocok, tanpa overwrite.
- Tambah `.gitattributes` (`* text=auto eol=lf`) ke mochimetal2, mochijsnative2, MochiLara2 (sebelumnya tidak ada).
- Karantina `mv` (bukan hapus) folder lama ke `~/quarantine-uploads-ujung2-20261227/`: mochimetal (52 file/336.827 B), mochijsnative (179/912.863 B), mochilara (188/19.212.647 B), total 419 file ±20,5 MB. Manifest SHA-256 per file `MANIFEST.json` + `ROLLBACK.txt`, retensi sampai 2027-01-26.
- Verifikasi: folder lama hilang dari `~/uploads`, kanonis utuh (mochimetal2 26, mochijsnative2 152, MochiLara2 210 file excl `.git`), karantina ada.
- `mochiide2` tidak disentuh (masih upload); kori tetap kanonis apa adanya.
