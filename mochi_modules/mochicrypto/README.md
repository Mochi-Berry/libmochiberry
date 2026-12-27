# mochicrypto

OpenSSL-grade hash/HMAC/PBKDF2/AES primitives, C99 over the engine host image

**MochiBerry module** — one package, one repo: JS layer (`node_modules/`) +
native layer (`mochi_modules/`) + `manifest.json` at root and in both layers
for the engine loader. Status: `verified` · version `0.1.0` · native entry
`mbjs_init_module()`.

```
mochicrypto/
├── package.json · package-lock.json · manifest.json
├── CMakeLists.txt · Makefile · LICENSE · README.md
├── mochiberry/   asset diagrams (svg)
├── docs/         01_architecture · 02_abi_reference · 03_sandbox_security
├── node_modules/ JS face: manifest.json + src/index.js + native/ + lib/
└── mochi_modules/ native: manifest.json + include/ + src/ + native/ + script/ + lib/
```

## Build

```sh
make ENGINE_INC=/path/to/engine/native-dir
# -> mochi_modules/lib/mochicrypto_x86_64.dll   (73903 B)
```

## Use (JS)

```js
import * as mochicrypto from 'mochicrypto';    // -> node_modules/src/index.js
```

`node_modules/src/index.js` (original JS face)

## Docs

[docs/01_architecture.md](docs/01_architecture.md) ·
[docs/02_abi_reference.md](docs/02_abi_reference.md) ·
[docs/03_sandbox_security.md](docs/03_sandbox_security.md)


## Verified (measured)

Native source + DLL are byte-identical to the engine-tested build (`mbjs.exe`,
7,329,331 B). `selftest/mochicrypto_xcheck.js` → **22/22 ALL OK**: 15
primitives bit-exact vs a Python oracle (`hashlib`/`hmac`/`cryptography`) +
CTR tail-length checks. Native binding: 16 exports. JS face
(`node_modules/src/index.js`): `createHash('sha256')` = `ba7816bf8f01cfea…`.

Run the selftest from an engine tree that provides `node_modules/mochinode`:

```sh
cp -r <repo>/selftest <engine-root>/selftest
cd <engine-root> && mbjs -m selftest/mochicrypto_xcheck.js   # -> ALL OK
```

Layer install: repo `node_modules/` → engine `node_modules/mochicrypto/`;
repo `mochi_modules/` → engine `mochi_modules/mochicrypto/`. The JS face's
relative imports are written 2 levels up (`../../mochinode`, `../../mochibuffer`)
because the installed JS face sits one folder deeper than the engine root.

## License

MIT — see `LICENSE`.
