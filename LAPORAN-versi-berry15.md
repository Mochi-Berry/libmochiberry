# LAPORAN versi-berry15 — 2026-12-27

Sensei: "Mana ga dilanjutin" "Bedah lagi" + "Sama alat atau modul awalan C ga di cek".

## 1. Visibilitas MBJS_* Linux — fix permanen + guard regresi
- Akar lama (berry1): simbol MBJS_* GLOBAL HIDDEN meski -rdynamic,
  nm -D = 0, import .so gagal.
- Fix sumber sudah masuk versi-berry2 (95bbbcd): MBJS_EXTERN =
  visibility("default") di bawah MBJS_NG_BUILD (mbjs.h), Makefile
  MBJS_EXPORT_LDFLAGS=-rdynamic (Linux) / -export_dynamic (Apple),
  CMake ENABLE_EXPORTS + link option eksplisit.
- Berry15 menambahkan guard permanen supaya tidak regresi diam-diam:
  tests/check-host-exports.sh + job CI host-exports.
- Bukti build segar CMake Release: nm -D = 270 MBJS_*,
  MBJS_NewRuntime/NewContext GLOBAL DEFAULT, fib.so native module
  load + jalan: fib10=55.

## 2. CI modules/@mochi + mochi_modules + tools
.github/workflows/modules.yml: host-exports (build+visibility+load .so),
mochi-cli (--help, alat tak dikenal ditolak), module-tree (package.json
@mochi/* cocok nama, native/tools hadir). Uji lokal ketiganya lulus.

## 3. README peta @mochi/native/alat + npx
Seksi "Peta Modul" di README.md: tabel tiga kelompok, cara
npx @mochi/cli / mbjs bin / takegawa run.

## 4. Alat/modul awalan C
- Di org/uploads/repo hanya dua awalan C: cmochicode dan
  cmochicode-aot. Keduanya ALAT (compiler JS->C99), bukan modul.
  Tidak ada modul native awalan c lain.
- Status VPS uploads: keduanya branch versi-berry0, working tree
  bersih 0 (cmochicode 9ee20a9, cmochicode-aot 690b838), sudah
  ter-push sebelumnya; di tree libmochiberry keduanya di tools/.
- cmochicode test gate: tests/run.sh (transpile->gcc -O2/-O3 vs node),
  acorn terpasang berry13, dispatcher @mochi/cli terbukti jalan.

## Belum
- Publish npm @mochi/cli (akun Sensei), merge main (keputusan Sensei),
  runtime Apple hardware nyata, hotspot join HP nyata.
