# Dedup + karantina + lebur folder *2 (2026-12-27)

Aturan Sensei: lebur; dedup hanya kalau kode ganda DAN sama persis;
yang berbeda tetap diangkut, jangan dibuang. Karantina = dipindah
dengan manifest + rollback, bukan dihapus permanen.

## Karantina VPS takashi

Empat folder *2 dipindah dari `~/uploads/` ke
`~/quarantine-uploads-ujung2-berry7-20261227/` (MANIFEST.json sha256
per file excl .git/node_modules/build + ROLLBACK.txt):

- MochiLara2 23M, 114 file ter-hash, subset mochilara (sama 110, beda 4
  patch Winsock POSIX di kanonik dari lebur versi-berry6, hanya-*2 0)
- mochijsnative2 3,7M, 31 file, subset mochijsnative (31 sama, 0 beda)
- mochimetal2 1,2M, 17 file, subset mochimetal (7 sama, 10 beda path
  test relatif di kanonik)
- mochiide2 964M, 6923 file, subset mochiide (6923 sama, 0 beda)

Verifikasi: `~/uploads/*2` tidak ada lagi; karantina utuh ukuran sama;
kanonik mochilara/mochijsnative/mochimetal/mochiide utuh.

## Tidak didedup (bukan duplikat identik)

events/mochievents (sama 3, beda 9), fs/mochifs (sama 2, beda 10),
sevm/shm (sama 182, beda 18) — perbedaan tetap diangkut/dibiarkan.

## Basis

Branch versi-berry7 dari versi-berry6 `2a84018` (lebur folder *2 +
karantina jadi satu, diff CRLF-only, patch Winsock mochilara POSIX,
build/test Linux). Dokumen ini mencatat karantina fisiknya di VPS.
