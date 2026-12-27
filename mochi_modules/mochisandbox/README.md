# mochisandbox

Realm-isolated JS: fresh runtime+context per sandbox, memory limit, instruction
budget, strict mode, per-realm microtask queue.

**MochiBerry module** — one package, one repo: JS layer (`node_modules/`) +
native layer (`mochi_modules/`) + `manifest.json` at root and in both layers
for the engine loader. Status: `verified` · version `0.1.0` · native entry
`mbjs_init_module()`.

```
mochisandbox/
├── package.json · package-lock.json · manifest.json
├── CMakeLists.txt · Makefile · LICENSE · README.md
├── mochiberry/   asset diagrams (svg)
├── docs/         01_architecture · 02_abi_reference · 03_sandbox_security
├── node_modules/ JS face: manifest.json + src/index.js + native/ + lib/
└── mochi_modules/ native: manifest.json + include/ + src/ + native/ + script/ + lib/
```

## API

- `create(opts)` → new sandbox (fresh `MBJS_NewRuntime` + `MBJS_NewContext`).
  Options: `memLimit` (bytes), `budgetMs` (interrupt deadline), `strict`
  (neutralize dynamic code).
- `setGlobal(id, name, jsonValue)` — inject a literal into the realm.
- `clone(id, jsonText)` — **JSON deep-copy host → realm**: `JSON.stringify`
  on the host, parsed inside the realm, stored at `globalThis.__clone__`. The
  realm owns its own copy (no reference); a cyclic host value throws host-side.
- `run(id, src)` / `runAsync(id, src)` — sync / async eval (returns
  `{state,value}`; rejected promises throw on the host).
- `free(id)` / `count()`.

## Build

```sh
make ENGINE_INC=/path/to/engine/native-dir
# -> mochi_modules/lib/mochisandbox_x86_64.dll   (67767 B)
```

## Use (JS)

```js
import * as mochisandbox from 'mochisandbox';    // -> node_modules/src/index.js
```

## Verified (measured)

- `mochi_modules/script/test.js` → **14/14** (native: create/clone/run/runAsync/
  free/count, memory-limit survivor, interrupt-kill).
- `selftest/mochisandbox.js` → **50/50** (JS-first: clone + 13 `.constructor`
  chains denied + audit vectors + per-sandbox intrinsic isolation).
- Security audit (real findings): `eval`/`Function`/`GeneratorFunction`/
  `AsyncFunction`/`AsyncGeneratorFunction` + all native `.constructor` chains
  (`RegExp`/`Object`/`Array`/`Date`/`JSON`/`Promise`/`Error`/`String`/`Number`/
  `Boolean`/`ArrayBuffer`) → `deny()` (throws `mochisandbox: dynamic code
  disabled`); `Proxy` get-trap → `Function` denied; `defineProperty` cannot
  revive `Function`; `import()` blocked; host survived 31/31 vectors;
  prototype poison in one sandbox does NOT cross to another sandbox or the host.

## Docs

[docs/01_architecture.md](docs/01_architecture.md) ·
[docs/02_abi_reference.md](docs/02_abi_reference.md) ·
[docs/03_sandbox_security.md](docs/03_sandbox_security.md) ·
[mochi_modules/SECURITY.md](mochi_modules/SECURITY.md)

## License

MIT — see `LICENSE`.
