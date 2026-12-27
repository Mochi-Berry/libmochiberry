# 02 — ABI Reference (mochinode_net)

- Native entry point: `mbjs_init_module()`
- ABI version: `MBC1`
- Header ABI:
- `include/mochinode_net.h`
- `include/mochinode_net_abi.h`

## Runtime exports (5 — from manifest.json)

- `httpAccept`
- `httpClose`
- `httpRead`
- `httpServer`
- `httpWrite`

Symbols above are exposed by `mochi_modules/src/mochinode_net.c` through
`MBJS_AddModuleExportList()` inside `mbjs_init_module()`; the values are
recorded by `MBJS_SetModuleExportList()` in the module init func.

## Build variables (no absolute host paths)

- `ENGINE_INC`: directory holding `mbjs.h` + `mbjs_runtime.h` (default
  `../libmochiberry`; override at build time).
- Windows link libs: ws2_32.
