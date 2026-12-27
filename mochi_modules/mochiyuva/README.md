# mochiyuva

`mochiyuva` is a thin libuv adapter layer for MochiBerry/MBJS. It is **not** a full libuv shim: libuv stays neutral, unpatched, unmodified, and not statically linked into the engine.

This module answers the question "does MochiBerry need a libuv shim layer?" with: **no full shim needed**. All that is required is a thin adapter that dynamically loads the official libuv library, forwards only the `uv_*` symbols actually used, and provides a safe OTA path to swap the libuv binary without touching the engine.

## Principles

- libuv stays 100% upstream; no patch, fork, or ABI modification.
- `mochiyuva.dll` only does `LoadLibraryA` / `dlopen` and symbol binding.
- libuv is available as a git submodule at `libuv/` — link to upstream only, never copied or patched source.
- OTA updates swap `uv.dll` / `libuv.so` per the manifest at `libuv/`.
- `MOCHIYUVA_LIBUV` can be used to pick a libuv path at runtime.
- The core engine stays small; no second event loop is forced onto MBJS.

## Layout

```text
mochiyuva/
├── libuv/                        # upstream git submodule, unpatched
├── mochi_modules/lib/            # native adapter, build output
├── mochi_modules/include/        # adapter header + ABI
├── mochi_modules/src/            # C implementation
├── mochi_modules/manifest.json   # module + ota manifest
├── node_modules/src/index.js     # JS face
├── ota/manifest.json             # OTA manifest
└── docs/                         # architecture, ABI, sandbox
```

Clone with submodules:

```bash
git clone --recurse-submodules https://github.com/Mochi-Berry/mochiyuva.git
```

If already cloned without submodules:

```bash
git submodule update --init --recursive
```

## Build

```bash
make build
```

Or with CMake:

```bash
cmake -S . -B build
cmake --build build
```

After building, copy `mochi_modules/lib/mochiyuva_x86_64.dll` to `mochi_modules/mochiyuva.dll`, or let the JS resolver find the arch-suffixed name.

## Use from MBJS

```js
import * as yuva from 'mochiyuva';

yuva.load();
const loop = yuva.uv.loop.default();
yuva.uv.loop.run(loop, yuva.constants.UV_RUN_ONCE);
yuva.uv.loop.close(loop);

// generic path for the 296 registered uv_* symbols
yuva.invoke('version');
yuva.invoke('uv_version_string');
yuva.uv.timer.start(timer, cbPtr, 1000, 0);
yuva.uv.fs.open(req, path, yuva.constants.UV_FS_O_RDONLY, 0o644, cbPtr);
```

`yuva.constants` holds the libuv constants, `yuva.uv` is the per-group namespace (`loop`, `timer`, `fs`, `tcp`, `udp`, `dns`, `thread`, `os`, etc.), and `yuva.flat` exposes every symbol under both a short and a full name. Callbacks remain native function pointers; JS closures are not auto-converted.

If libuv is not yet available, `load()` returns `{loaded:false, error:"..."}` and the module only throws when an adapter function is invoked directly.

## Use from a native addon

External addons can link to `mochiyuva.dll` and call the exported C ABI `uv_default_loop`, `uv_run`, `uv_timer_init`, `uv_poll_init`, `uv_async_init`, and more. The full list is in `docs/02_abi_reference.md`.

## OTA

See `ota/manifest.json` and `ota/README.md`. In short: the adapter ABI does not change when libuv is upgraded; only the external libuv binary is swapped.
