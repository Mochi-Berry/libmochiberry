# OTA

`mochiyuva` pins libuv as a git submodule at `libuv/` (upstream, unpatched). A libuv update is done by swapping the built binary at that path; the adapter does not change.

## Flow

1. Pick the matching asset in `manifest.json`.
2. Fill in `sha256` and `size` from the official upstream build.
3. Download to a temporary file.
4. Verify the checksum.
5. Save the old binary as `<target>.prev`.
6. Atomically rename to `target`.
7. Restart the MBJS process.

## Active path

The default resolver looks for:

- `libuv/uv.dll`, `libuv/libuv.dll`, `libuv/libuv-1.dll`, `libuv/uv_x86_64.dll`
- `libuv/libuv.so.1`, `libuv/libuv.so`, `libuv/libuv.dylib`
- system fallback: `uv.dll`, `libuv.dll`, `libuv-1.dll`, `libuv.so.1`, `libuv.so`, `libuv.dylib`

A launcher can override the order with:

```bash
MOCHIYUVA_LIBUV=/path/to/uv.dll mbjs app.js
```

## Why OTA-friendly

- The `MBC1` ABI does not change when libuv minor/patch changes.
- `mochiyuva.dll` is not statically linked to libuv.
- libuv is unpatched, so it can be replaced with an upstream binary.
- Rollback is just swapping the old binary back.
