# mochitls — Node `tls` over native OpenSSL transport

Sibling of mochiossil (EVP crypto, no SSL object): this package owns
sockets + `SSL*`.

- Native: `mochi_modules/src/mochitls.c`, fused into the engine as
  `mbjs:mochitls` when OpenSSL is found at build time (CMake
  `MBJS_WITH_MOCHIOSSL` now links `OpenSSL::SSL` too; Makefile
  `pkg-config libssl libcrypto`). Also buildable as a loadNative plugin.
  Hex-in/hex-out transport ABI (binary-safe; JS strings are UTF-8 at the
  C boundary), plain-TCP helpers included so mochiws `ws://` shares the
  same path.
- Shim: `src/index.js`. Names that reach it: `tls`, `node:tls`,
  `mochitls` (all via the resolver's `mochi_modules/` walk),
  `@mochi/tls`, `@mochi/mochitls` (re-export faces in `node_modules/`).

## Model (honest limits)

Blocking, single-threaded, like mochinode_net: `connect()` returns after
handshake **and** verification, `read()` blocks for the next chunk
(15 s native timeout), `Server.accept()` blocks for one connection.
Callbacks fire synchronously. No background socket pumping.

Verification is on by default: chain against system trust store (or the
`ca` PEM option) + hostname against SAN/CN (IP SANs included) + SNI.
Self-signed / wrong-host throws synchronously with the OpenSSL verify
string, e.g. `TLS certificate rejected for localhost: self-signed
certificate (18)`. `rejectUnauthorized:false` connects but reports
`authorized=false`. TLS >= 1.2, ALPN client + server selection.

Not connected: client certificates, session tickets/resumption, OCSP,
renegotiation, `createSecureContext`.

## Test

`tests/test_tls_ws.js` (33 checks with mochiws): handshake + ALPN +
binary echo, self-signed rejected, wrong-host rejected, resolver names.
