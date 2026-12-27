# 02 — ABI Reference (mochiwasmy)

- Native entry point: `mbjs_init_module()`
- ABI version: `MBC1`
- Header ABI:
- `include/mochiwasmy.h`
- `include/mochiwasmy_abi.h`
- Host library: `wasmyberry.dll`, resolved from the host image at load time;
  `load(path)` binds the `wasmy_*` function pointers below.

## Runtime exports (12 — from the C function table)

All are exposed by `mochi_modules/src/mochiwasmy.c` via
`rt.SetModuleExportList()` inside `mbjs_init_module()`.

| export | signature | notes |
| --- | --- | --- |
| `load` | `(dllPath)` | loads `wasmyberry.dll`; returns 1 on success |
| `parseModule` | `(bytes)` | Uint8Array → module handle (bigint) |
| `moduleFree` | `(mod)` | |
| `runtimeNew` | `(mod)` | module handle → RUNTIME handle (bigint) |
| `runtimeFree` | `(rt)` | |
| `instantiate` | `(rt)` | returns 0 on success |
| `call` | `(rt, funcIdx, args[])` | → `{rc,count,value}`; args and `value` are i32/i64/f64 |
| `exportFuncIndex` | `(rt, name)` | export NAME → func index, or -1 |
| `memoryLen` | `(rt)` | bytes in the instance linear memory |
| `memoryRead` | `(rt, off, len)` | → Uint8Array copy |
| `memoryWrite` | `(rt, off, bytes)` | Uint8Array/ArrayBuffer |
| `registerHost` | `(rt, module, name, fnObj, userdata)` | installs a host function |

## Handle types (the trap that returns -1)

`exportFuncIndex` forwards to the host `wasmy_export_func_index`, whose real
signature is `(RUNTIME*, const char*)` — it walks `rt->mod`'s export list.
**Pass a runtime handle from `runtimeNew()`, not a module handle from
`parseModule()`**; with a module handle the host reads garbage and answers
-1. Verified working: `runtimeNew(parseModule(bytes))` →
`instantiate` → `exportFuncIndex(rt, "fact")` → 4, and
`call(rt, 4, [5]).value` → 120.

## Build variables (no absolute host paths)

- `ENGINE_INC`: directory holding `mbjs.h` + `mbjs_runtime.h` (default
  `../libmochiberry`; override at build time).
- Windows link libs: `libmbjs_hostapi.a` (the module resolves the MBJS_*
  runtime table from the host image; it must NOT link `libmbjs.a`).