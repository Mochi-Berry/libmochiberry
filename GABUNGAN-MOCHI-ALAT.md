# Gabungan @mochi x alat — pendekatan npx/npm (Sensei 2026-12-27)

Seperti opencode via npx: satu paket, satu perintah, tanpa instal global.

## Tiga lapis
1. Modul @mochi (library): shim JS node:-style + native mochi*, alias
   @mochi:/@mochi//node: (sudah ada versi-berry0). Import, bukan CLI.
2. Alat (CLI): mochiide, takegawa, cmochicode(-aot), kori, sevm, mochilara.
   Masing-masing repo/branch sendiri, tidak dicampur commit-nya.
3. Entry gabungan: @mochi/cli (tools/mochi-cli, bin "mochi").
   - Node:  npx @mochi/cli ide | takegawa | cmochicode | kori
   - MBJS:  mbjs tools/mochi-cli/bin/mochi.js ide
   - Takegawa: takegawa run @mochi/cli ide (takegawa = npx-nya MochiBerry)

## Mekanisme
Entry hanya dispatcher tipis: parse alat, resolve paket alat lewat
alias/takegawa, exec dengan args diteruskan. Library tetap diimpor
langsung oleh kode user; CLI tidak membawa salinan modul (dedup).
Versi alat di-pin di package.json entry, update = bump pin, bukan
lebur kode alat ke entry.

## Status
Prototipe dispatcher + package.json bin di versi-berry10, --help jalan.
Belum: publish npm @mochi/cli, resolve+exec alat nyata, pin versi.
