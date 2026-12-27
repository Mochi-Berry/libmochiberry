# Kesiapan merge main — versi-berry0..16 (2026-12-27)

Tanpa merge; keputusan Sensei.

## Diff vs main (04b148f)
- 17 commit versi-berry0..15 di atas main, ~1530 file, +140.329/−9 baris.
- Isi: modules/@mochi (20 modul shim), mochi_modules (20 native),
  tools (cmochicode, cmochicode-aot, takegawa, kori, mochi-cli),
  CI modules.yml, guard visibilitas MBJS_*, dokumen lebur/karantina.
- Hampir semua aditif (folder baru); file lama yang disentuh sedikit
  (9 baris terhapus) sehingga konflik merge diperkirakan rendah.

## Bukti
- CI Modules & Tools run 52045084005 (versi-berry15): success.
- Smoke Node: 10 modul import OK; sisanya gagal hanya skema `mbjs:`
  (target MBJS, bukan Node) setelah path sibling dibetulkan berry16.
- Native build smoke: mochizlib + mochifs .so/.dll terbangun di Linux;
  mochicrypto + mochiws Windows-only (windows.h), belum POSIX.
- Impl JS native yang kelewat waktu pindah tree (15 modul) diangkut
  masuk berry16 dari uploads VPS.

## Risiko
1. Ukuran diff besar; review per folder, bukan per baris.
2. Layout node_modules/src sebagai impl adalah warisan uploads;
   berfungsi, tapi membingungkan kontributor baru.
3. Modul `mbjs:` belum smoke di MBJS satu per satu.
4. Apple/iOS runtime, publish npm, hotspot HP nyata belum terbukti.
5. Deploy Docs workflow di main masih gagal sejak 04b148f.

## Saran urutan
Merge versi-berry16 ke main sebagai satu PR aditif, lalu CI main,
lalu smoke MBJS per modul, lalu POSIX-kan crypto/ws.
