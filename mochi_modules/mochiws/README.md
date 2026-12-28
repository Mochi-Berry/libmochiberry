# mochiws — the `ws` package (RFC 6455) over mochitls

- Shim: `src/index.js`, pure JS framing over the mochitls blocking
  transport (`ws://` plain TCP, `wss://` TLS with full verification —
  self-signed rejected unless `ca` given or `rejectUnauthorized:false`).
  Handshake accept key via native mochiossil SHA-1/random.
- Names that reach it: `ws`, `node:ws` (resolver override), `mochiws`
  (via the `mochi_modules/` walk), `@mochi/ws`, `@mochi/mochiws`.

## Model (honest limits)

Blocking, single-threaded: `new WebSocket(url)` returns after the
upgrade handshake (Sec-WebSocket-Accept verified) or throws; `recv()`
blocks for the next complete message and returns
`{data, isBinary}` or `null` on close; `WebSocketServer.accept()`
blocks for one client. `onmessage`/`onclose`, if set, fire from inside
`recv()`. Servers therefore run in their own process/thread of control
(the test spawns them as subprocesses).

Connected: text/binary, 125/126/127 frame lengths, fragmentation
reassembly, client masking (server rejects unmasked client frames),
ping→pong, close code/reason, subprotocol selection, `maxPayload`
(default 16 MiB).
Not connected: permessage-deflate, `noServer` HTTP sharing,
`verifyClient`, async event emission.

## Test

`tests/test_tls_ws.js`: ws echo (text/binary/70 000-byte/ping/close),
wss echo with CA, wss self-signed rejected, insecure mode explicit.
Cross-checked against Python `ssl` + hand-rolled frames both directions.
