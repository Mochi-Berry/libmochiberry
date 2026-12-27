# mochitls

Schannel TLS client over Winsock2: tlsConnect/tlsWrite/tlsRead/tlsClose/tlsShutdown/tlsLastError/tlsVersion with full certificate chain validation

One installable package with two layers:

| layer   | directory      | holds                                              |
|---------|----------------|----------------------------------------------------|
| JS face | `node_modules/`| `src/index.js` binding, `package.json`, `README.md`|
| native  | `mochi_modules/`| C source, prebuilt `mochitls_x86_64.dll`, ABI headers, `manifest.json`, `README.md` |

Install with TGPM; the engine resolves whichever layer it needs from the
single checkout. No Node.js runtime is required on the host.

## Runtime exports (measured)

  - `tlsConnect()`
  - `tlsWrite()`
  - `tlsRead()`
  - `tlsClose()`
  - `tlsShutdown()`
  - `tlsLastError()`
  - `tlsVersion()`

## Build the native core

```bash
cmake -S . -B build -DENGINE_INC=E:/bcf/mochiberry   # engine headers
cmake --build build
# output: mochi_modules/lib/mochitls_x86_64.dll
```

Requires Secur32, Crypt32, ws2_32 on Windows.

## Use

```javascript
import * as tls from 'mochitls';
await tls.init();            // loads the native core
const h = tls.tlsConnect('example.com', 443);
const bytes = tls.tlsWrite(h, request);
const resp = tls.tlsRead(h, 65536);
tls.tlsClose(h);
```

`init()` is idempotent; `isNativeReady()` reports whether the native DLL is
loaded yet.

## ABI contract

* plugin exports exactly one entry point: `mbjs_init_module`
* runtime `MBJS_*` symbols are resolved from the host engine at load time —
  never link against `mbjs.exe` (error 126 on Windows)
* C functions that throw MUST return `MBJS_EXCEPTION`, never `MBJS_UNDEFINED`
* specifier imports must end in `.dll`/`.so`/`.dylib`

Docs: [architecture](docs/01_architecture.md) ·
[ABI reference](docs/02_abi_reference.md) ·
[sandbox & security](docs/03_sandbox_security.md)
