# libwasmyberry (mochi_modules) — source layer marker

wasmyberry — the WebAssembly VM (Zig) that backs the mochiwasmy engine module

This repository is an **upstream source tree**, not an installable shim
module, so this directory contains no prebuilt binary and no plugin entry
point. It records the native build instead:

```text
mochi_modules/
├── manifest.json   build command + artifact map (no fake binary)
└── README.md       this note
```

## Build

```bash
zig build -Doptimize=Release
```

Produces:

* zig-out/lib/libwasmyberry.a (static library)
* zig-out/bin/* (test binaries)

## Consumers

mochiwasmy — the engine plugin that embeds this VM

## Note

This repository is the WebAssembly VM source. It ships no prebuilt binary and no JavaScript package; the two layer directories exist so every repo in the org has the same shape and the loader can resolve them uniformly.
