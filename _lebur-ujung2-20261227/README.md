# Cek ulang folder *2 karantina berry7 — 2026-12-27

Hash per file (di luar .git/node_modules) vs kanonik uploads:
- mochiide2: 6961 file, 0 unik, 1 beda gradlew.bat = CRLF saja.
- MochiLara2: 150 file, 0 unik, 4 beda nyata (CMakeLists, manifest,
  mochilara.c, mochilara_features.c) — versi lama, kanonik lebih besar/baru.
- mochijsnative2: 31 file, 0 unik, 0 beda.
- mochimetal2: 17 file, 0 unik, 10 test/*.mjs beda nyata — versi lama
  memakai path absolut E:/mochimetal, kanonik sudah relatif ../.

File beda diangkut verbatim di folder ini, kode aktif tidak diregresi.
Sisanya identik, tetap karantina dengan MANIFEST.json + ROLLBACK.txt di VPS.

mochijava2 / cmochicode-verify: tidak ditemukan di VPS (find), tidak ada
di mochiberry.zip (hanya test262 verify*), tidak ada repo java/verify
di org Mochi-Berry (API check 2026-12-27).
