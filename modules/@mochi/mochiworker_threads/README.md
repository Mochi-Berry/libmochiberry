# mochiworker_threads

node:worker_threads shim: Worker throws unavailable, isMainThread=true

One installable package with two layers:

| layer   | directory       | holds                                        |
|---------|-----------------|----------------------------------------------|
| JS face | `node_modules/` | `src/index.js`, `package.json`, `README.md`  |
| native  | `mochi_modules/`| manifest-only stub — this module has no binary |

Install with TGPM; the engine resolves whichever layer it needs from the
single checkout. No Node.js runtime is required on the host.

## Use

```javascript
import * as mod from 'mochiworker_threads';
```

## Layout

```text
mochiworker_threads/
├── package.json      umbrella package, main -> node_modules/src/index.js
├── manifest.json     umbrella manifest, layers -> js face + native stub
├── docs/             architecture, surface reference, sandbox notes
├── mochiberry/svg/   architecture asset
├── node_modules/     the module itself
└── mochi_modules/    manifest-only stub (no native core)
```

Docs: [architecture](docs/01_architecture.md) ·
[surface reference](docs/02_abi_reference.md) ·
[sandbox & security](docs/03_sandbox_security.md)
