# mochiworker_threads — architecture

node:worker_threads shim: Worker throws unavailable, isMainThread=true

```
JS face                          native core
node_modules/src/index.js   ->   (none: pure JavaScript module)
```

Everything runs inside the MochiBerry engine's JS runtime; there is no
native plugin for this module. The `mochi_modules/` directory exists only as
a structural marker so every repo in the org has the same two-layer shape.

## Data flow

1. The caller imports `mochiworker_threads` (package name, resolved by the loader).
2. `src/index.js` exports the module surface — plain functions and
   EventEmitter-style objects where the API calls for them.
3. No native boundary is crossed, so no ABI or marshalling concerns apply.

## Portability

The module uses only engine-provided globals (`console`, `JSON`, `Math`,
`Date`, `TextEncoder`/`TextDecoder` where available), so it runs unchanged on
every architecture the engine targets — no per-arch build step.
