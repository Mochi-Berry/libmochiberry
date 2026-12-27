# 01 — Architecture

## Decision

MochiBerry does not build a full libuv shim. `mochiyuva` is an external adapter that loads the official libuv library via dynamic loading.

Rationale:

- libuv is already mature and neutral; replicating its whole API only adds bloat.
- The MBJS engine stays <1 MB and low-RAM; no extra event loop runs by default.
- OTA is safer because the libuv binary can be swapped independently of the adapter.
- No risk of losing an upstream patch when libuv updates.

## Boundary

```text
JS / native addon
        |
        v
mochiyuva.dll  (adapter, stable ABI, holds no libuv state)
        |
        v dlopen / LoadLibraryA
libuv/uv.dll | libuv/libuv.so | libuv/libuv.dylib  (from the upstream submodule)
```

`libuv/` is a git submodule of `https://github.com/libuv/libuv.git` pinned at tag `v1.51.0`. Its contents are unpatched; this repo only stores the commit pointer.

`mochiyuva` keeps one function-table of 296 `uv_*` symbols (v1.51.0) plus light metadata. No struct is copied; all opaque structs (`uv_loop_t`, `uv_timer_t`, `uv_poll_t`, `uv_async_t`, etc.) remain owned by libuv and the adapter only forwards pointers.

## Modes

- `UV_RUN_DEFAULT = 0`
- `UV_RUN_ONCE = 1`
- `UV_RUN_NOWAIT = 2`

## Current coverage

The registry covers the whole stable libuv API family at v1.51.0: loop, handle/req, timer, prepare/check/idle, poll, async, signal, stream, TCP, UDP, pipe, TTY, fs, fs-event, fs-poll, process, DNS, thread/synchronization, OS, utilities, error, and version.

Typed wrappers are provided for the hot paths; everything else is called through `invoke(name, ...)`. Adding a symbol only requires registering its name + metadata in `YUVA_SYMBOL_LIST`; the `MBC1` ABI and the package name stay fixed.
