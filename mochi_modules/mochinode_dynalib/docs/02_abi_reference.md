# 02 — ABI Reference (mochinode_dynalib)

- Native entry point: `mbjs_init_module()`
- ABI version: `MBC1`
- Header ABI:
- `include/mochinode_dynalib.h`
- `include/mochinode_dynalib_abi.h`

## Runtime exports (13 — from manifest.json)

- `abiParse`
- `callSymbol`
- `closeModule`
- `freeSymbol`
- `lastError`
- `moduleBase`
- `moduleExports`
- `openModule`
- `resolveSymbol`
- `symbolAbi`
- `symbolBase`
- `symbolOffset`
- `symbolPtr`

Symbols above are exposed by `mochi_modules/src/mochinode_dynalib.c` through
`MBJS_AddModuleExportList()` inside `mbjs_init_module()`; the values are
recorded by `MBJS_SetModuleExportList()` in the module init func.

## Build variables (no absolute host paths)

- `ENGINE_INC`: directory holding `mbjs.h` + `mbjs_runtime.h` (default
  `../libmochiberry`; override at build time).
- Windows link libs: (none additional).
