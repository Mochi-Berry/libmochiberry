# 03 — Sandbox & Security (mochisandbox)

## Native plugin isolation rules

1. A plugin MUST NOT link/import `mbjs.exe` — all `MBJS_*` symbols are
   resolved at runtime through `mbjs_runtime.h` (prevents the plugin from
   bypassing the engine).
2. A plugin runs inside an engine-bounded realm; the isolation primitives
   live in the core, not the module:
   - `MBJS_SetMemoryLimit` (hard RAM cap per runtime)
   - `MBJS_SetInterruptHandler` (instruction budget — kills `while(true)`)
   - `MBJS_SetMaxStackSize` (stack cap per context)
3. For untrusted code, use `mochisandbox` (sibling repo): a fresh realm per
   sandbox, globals injected explicitly via `setGlobal()`, `eval` neutralized
   in strict mode.

## Capability model (this module)

| Capability | Mechanism (engine core) | Policy (this module) |
|---|---|---|
| Realm isolation | `MBJS_NewRuntime` + `MBJS_NewContext` (own atom table & GC) | `sandbox()` creates it |
| Memory limit | `MBJS_SetMemoryLimit` | option `memLimit` |
| Instruction budget | `MBJS_SetInterruptHandler` (VM back-edge deadline) | option `budgetMs` |
| No dynamic code | `eval`/`Function`/constructor chain neutralized | option `strict: true` |
| Microtask queue | `MBJS_ExecutePendingJob` per realm | `runAsync()` |

## Export policy for this module

0 runtime exports. The engine loader reads
`mochi_modules/manifest.json` (not `package.json`) to map symbols — sandbox
mode can block specific exports before binding happens.
