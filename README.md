# MochiBerry — bagian Archana Berry

Kerja paralel Archana + mochi chan atas perintah Takahashi (2026-12-26),
dibantu helper SubQ di ai.takashii.cv (key lewat secure entry, tidak di repo).

## Pembagian modul uploads

**Archana Berry (native/portable + dedup)**
- `mochinode_net` — shim socket Winsock2 → POSIX Linux/macOS/iOS (repo ini)
- `mochitls` — rencana backend TLS POSIX/Apple pengganti Schannel
- `mochiws` — perbaiki verify TLS (SNI + hostname, jangan SSL_VERIFY_NONE)
- Dedup varian engine: manifest karantina dry-run 280 file identik
  sha256 = 55,81 MB (Fase A regular, Fase B cache/build, Fase C .git ditahan);
  eksekusi karantina menunggu izin Takahashi per fase
- Audit varian `mochiberry_atomics` vs `mochiberry_tostring`
  (kanonis = keputusan Takahashi)

**mochi chan (JS face + loader)**
- Inventaris shim JS: mochinet, mochihttp, mochihttps, mochiws,
  mochifetch, mochievents, mochistream, dan modul shim lain
- Rule `mochi_modules/@mochi:*`, specifier `@mochi:` (builtin native)
  dan `@mochi/` (paket JS) dua-duanya didukung, target Apple macOS+iOS
- Module loader: probe 0.0.5_beta → canonical path/cache →
  manifest .mjs/.cjs → require+interop → error code

**Berry Chan / Founder**
- Repo org GitHub Mochi-Berry sebagai sumber utama, Papan Rilis,
  keputusan TLS library dan rilis multiplatform

## Isi repo ini

- `include/mbnet_portable.h` — shim socket portable C99 header-only
  (Windows Winsock2 / POSIX), memuat mitigasi review SubQ:
  handle opaque, typedef socklen, SIGPIPE, nonblocking connect
  + SO_ERROR, getaddrinfo, retry EINTR
- `test_mbnet.c` — tes loopback; lulus `cc -std=c99 -Wall -Wextra -Werror`
  di Linux: `PASS mbnet loopback`
- `docs/subq-review.md` — ringkasan review SubQ

Catatan: definisikan `_POSIX_C_SOURCE 200809L` sebelum include apa pun
di POSIX (lihat test_mbnet.c). Belum diuji di Windows/macOS/iOS.
