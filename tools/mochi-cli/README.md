# @mochi/cli

Gabungan modul @mochi x alat MochiBerry, satu entry sekali perintah
ala npx opencode. Belum dipublish ke npm; paket ini siap publish.

    npx @mochi/cli <alat> [args]     # Node
    mbjs bin/mochi.js <alat> [args]  # MochiBerry

Alat: ide, takegawa, cmochicode, kori (pin di tools.json).
Modul library tetap di repo masing-masing: import '@mochi:fs'.

Lisensi mengikuti repo libmochiberry.

## Status app/engine repo sendiri (2026-12-27)
- mochilara: versi-berry0 8f568e2, 23M, app framework, repo sendiri.
- sevm: versi-berry1 c3c0cda, 21M, bersih, app/VM, repo sendiri.
- mochiberry_tostring: 90M, engine basis lebur atomics, bukan repo git
  di uploads; kanonik engine di libmochiberry.
