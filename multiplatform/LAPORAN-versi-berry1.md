# versi-berry1 — OpenSSL mochiossil + backend POSIX (2026-12-27)

Branch terpisah versi-nama: `versi-berry1` (dari `versi-berry0`). Main tidak disentuh,
diff Archana di VPS `~/libmochiberry` tidak di-overwrite, folder `*2`/`mochiide2` tidak disentuh.

## OpenSSL di VPS
- Sebelumnya: runtime `libssl3t64` 3.0.13 ada, header tidak ada (`openssl/evp.h` FAIL di berry0).
- `apt-get install libssl-dev pkg-config` (sudo nopass di VPS): header terpasang,
  `pkg-config --modversion openssl` = 3.0.13. Tidak perlu vendored/build source di Linux.
  Apple: tetap perlu vendored OpenSSL static/XCFramework (runtime UNTESTED, tak ada toolchain).

## Build nyata (Linux VPS x86_64, gcc -O2 -fPIC -shared, include takegawa/include)
- `mochiossil_x86_64.so` 31.600 B (-lcrypto)
- `mochiws_x86_64.so` 26.552 B dari mochiws_portable.c (-lssl -lcrypto; 1 warning format-truncation lama)
- `mochitls_x86_64.so` 26.840 B dari mochitls_posix.c BARU (-lssl -lcrypto, -Wall -Werror bersih)
- `mochinode_net_x86_64.so` 21.608 B dari mochinode_net_posix.c BARU (-Wall -Werror bersih)
- `mochicrypto_x86_64.so` 31.600 B = mochiossil drop-in (export surface identik, ABI sama)
- Semua export `mbjs_init_module`, .so juga disalin ke `~/uploads/<modul>/mochi_modules/lib/`.

## Backend POSIX baru (surface JS sama persis versi Windows)
- `mochitls_posix.c`: tlsConnect/tlsWrite/tlsRead/tlsClose/tlsShutdown/tlsLastError/tlsVersion.
  OpenSSL TLS_client, min TLS1.2, verify peer + hostname + SNI default (tidak ada jalur
  verify-off), `MOCHITLS_CA_FILE` CA eksplisit, handle opaque generation-tagged,
  SIGPIPE diabaikan, -1/undefined + tlsLastError (tidak throw).
- `mochinode_net_posix.c`: httpServer/httpAccept/httpRead/httpWrite/httpClose/tcpConnect
  + httpServerPort/netLastError. Listener nonblocking, httpRead -2 saat EAGAIN
  (paritas Winsock), getaddrinfo IPv4/IPv6, MSG_NOSIGNAL, SOCK_CLOEXEC.
- `mochicrypto`: backend POSIX = mochiossil (BCrypt digantikan OpenSSL EVP).
- SubQ helper dipakai review desain (7.052 token): generation handle, SIGPIPE,
  verify hostname, bedakan EAGAIN — semua diterapkan.

## Temuan host (penting)
- `~/libmochiberry/build/mbjs` stok TIDAK bisa load native module di Linux:
  simbol `MBJS_*` GLOBAL HIDDEN (visibility), walau link -rdynamic. `nm -D` = 0 MBJS_*,
  import .so gagal "initialization error".
- Bukti: relink host dari object yang sama dengan visibility MBJS_* dibuka
  (275 simbol terexport) -> module load + jalan. Perbaikan permanen di engine:
  build host dengan default visibility untuk MBJS_* + -rdynamic (Linux) /
  -Wl,-export_dynamic (Apple). Belum dipatch di engine (di luar scope berry1).

## Tes nyata (mbjs-host relink di atas, .so hasil build)
- 18 PASS 0 FAIL: crypto+ossil sha256("abc") vektor dikenal; net loopback
  server port ephemeral, accept EAGAIN -1, tcpConnect, accept, write/read
  "hello mochi", read EAGAIN -2, reply "pong"; TLS connect refused -1 +
  lastError, handshake ke openssl s_server lokal (cert SAN localhost +
  MOCHITLS_CA_FILE), tlsVersion TLSv1.x, write GET, read HTTP, read sesudah
  close undefined.
- Negatif TLS: tanpa CA, cert self-signed ditolak -1
  "TLS handshake: certificate verify failed".
- Loader JS mochinode di uploads rusak duluan (`./lib/process.js` hilang),
  jadi tes import .so langsung; jalur loadNative belum terbukti end-to-end.

## Belum terbukti
- Apple macOS/iOS runtime UNTESTED (tak ada toolchain; iOS static/XCFramework,
  vendored OpenSSL, host -export_dynamic).
- Engine host visibility belum dipatch permanen (baru bukti relink).
- mochiws baru build, belum tes runtime WS; mochitls server-side belum ada
  (paritas Schannel client-only).
- Shim JS/loader loadNative end-to-end di Linux belum (loader uploads rusak).
