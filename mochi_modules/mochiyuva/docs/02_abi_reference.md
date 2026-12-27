# 02 — ABI Reference

## Version

- `ABI_VERSION = MBC1` (stable; unchanged when libuv is upgraded)
- `adapter version = 0.2.0`
- libuv upstream: `v1.51.0` (`0x013300`)
- registry: 296 `uv_*` symbols

## Three API layers

### 1. Stable C ABI

Typed functions are still exported for the most-used paths:

```c
int mochiyuva_load(const char *path);
int mochiyuva_is_loaded(void);
unsigned int mochiyuva_libuv_version(void);
const char *mochiyuva_libuv_version_string(void);
const char *mochiyuva_status(void);

uv_loop_t *mochiyuva_default_loop(void);
int mochiyuva_run(uv_loop_t *loop, int mode);
int mochiyuva_loop_close(uv_loop_t *loop);
int mochiyuva_loop_init(uv_loop_t *loop);
int mochiyuva_loop_alive(uv_loop_t *loop);
void mochiyuva_loop_stop(uv_loop_t *loop);
int mochiyuva_loop_size(void);

int mochiyuva_timer_init(uv_loop_t *loop);
int mochiyuva_timer_start(void *timer, double cbPtr, double timeout, double repeat);
int mochiyuva_timer_stop(void *timer);
int mochiyuva_poll_init(uv_loop_t *loop, double fd);
int mochiyuva_poll_init_socket(uv_loop_t *loop, double socket);
int mochiyuva_async_init(uv_loop_t *loop, double cbPtr);
int mochiyuva_async_send(void *handle);
void mochiyuva_close(void *handle);

const char *mochiyuva_strerror(int err);
const char *mochiyuva_err_name(int err);
int mochiyuva_translate_sys_error(int err);
void mochiyuva_update_time(uv_loop_t *loop);
uint64_t mochiyuva_now(uv_loop_t *loop);
uint64_t mochiyuva_hrtime(void);
int mochiyuva_handle_size(int type);
int mochiyuva_req_size(int type);
```

The C names above are adapter wrappers; the original libuv symbols are not replaced. All structs stay opaque and owned by libuv.

### 2. Generic registry

`mochiyuva.c` keeps a `YSymbol` table holding the name, metadata, and the symbol address resolved by `dlsym`/`GetProcAddress`.

Registry exports:

| Function | Return |
|---|---|
| `available(name)` | boolean; name may be `uv_*` or without the prefix |
| `symbolCount()` | number of registered symbols |
| `symbolName(index)` | symbol name, or empty string |
| `symbolMeta(index)` | `name\|ret\|args\|nargs\|available` |
| `symbols()` | JSON array of `{name,ret,args,nargs,available}` |
| `invoke(name, ...)` | calls the symbol; `uv_` is auto-prepended if missing |

Metadata `ret`: `i` int, `p` pointer, `u` unsigned/uint64, `s` string, `v` void.
Metadata `args`: each argument `n` number or `s` string; extra arguments are passed as `void*`/double by position.

Generic C/JS example:

```js
yuva.invoke('version');                       // -> 78592
yuva.invoke('uv_version_string');             // -> "1.51.0"
yuva.invoke('uv_fs_open', req, path, flags, 0o644);
yuva.available('uv_timer_start');             // -> true
```

### 3. JS face

`node_modules/src/index.js` and `mochi_modules/script/index.js` export:

- `constants` — libuv constants (`UV_RUN_*`, handle/req types, errno, fs flags, etc.)
- `uv` — per-group namespace: `loop`, `handle`, `req`, `timer`, `prepare`, `check`, `idle`, `poll`, `async`, `signal`, `stream`, `tcp`, `udp`, `pipe`, `tty`, `fs`, `fsEvent`, `fsPoll`, `process`, `thread`, `mutex`, `rwlock`, `sem`, `cond`, `barrier`, `key`, `os`, `dns`, `util`, `misc`
- `flat` — every symbol under two keys: `uv_version` and `version`
- `invoke`, `available`, `symbolCount`, `symbolName`, `symbolMeta`, `symbols`
- helpers `alloc`, `free`, `bufAlloc`, `bufData`, `bufLen`, `bufSet`, `bufFree`, `readString`, `writeString`, `readDouble`, `readInt`, `readUInt`

Example:

```js
import * as yuva from 'mochiyuva';

yuva.load();
const loop = yuva.uv.loop.default();
yuva.uv.loop.run(loop, yuva.constants.UV_RUN_NOWAIT);
yuva.uv.loop.close(loop);

yuva.uv.timer.start(timer, cbPtr, 1000, 0);
yuva.uv.fs.open(req, path, yuva.constants.UV_FS_O_RDONLY, 0o644, cbPtr);
yuva.invoke('uv_os_homedir', buffer, size);
```

Callback `cbPtr` is a native function address as a number. Plain JS cannot pass a closure as a callback; use the C ABI or a native addon for real callbacks.

## libuv lookup

Order:

1. `load(path)` argument if given
2. `MOCHIYUVA_LIBUV` environment variable
3. built-in candidates: `libuv/uv.dll`, `libuv/libuv.dll`, `libuv/libuv-1.dll`, `libuv/libuv.so.1`, `libuv/libuv.so`, `libuv/libuv.dylib`
4. system-name fallback: `uv.dll`, `libuv.dll`, `libuv-1.dll`, `libuv.so.1`, `libuv.so`, `libuv.dylib`

## Handles and memory

- Handles/pointers travel as `double`; pointers stay below 2^53 on supported targets.
- Handles created by a typed wrapper are released by `close()` using an internal callback.
- For APIs with `uv_buf_t`, use `bufAlloc(size)`, `bufSet(buf, data, len)`, `bufData(buf)`, `bufLen(buf)`, then `bufFree(buf)`.
- For APIs with `char*`, use `alloc`/`readString`/`writeString` or `free`.
