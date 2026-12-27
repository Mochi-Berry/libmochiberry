# 03 — Sandbox Security

## Trust model

`mochiyuva` loads a native library from a path supplied by the application. This is not a crypto sandbox boundary; it is a runtime adapter. Ensure the path comes from a trusted source.

## Rules

- Never accept a libuv path from unvalidated user input.
- `ota/manifest.json` must carry a `sha256` before production use.
- Verification happens before the atomic rename to the active path.
- Do not overwrite an in-use `uv.dll` without a restart/atomic swap.
- `MOCHIYUVA_LIBUV` may only be set by a trusted launcher.

## Isolation

- The adapter writes no files.
- The adapter opens no network connections.
- The adapter never calls `system()` or exec.
- The adapter only calls libuv symbols present in the function-table.

## Failure mode

If libuv is not found or a required symbol is missing, `load()` returns `{loaded:false, error:"..."}`. `uv_*` functions called before a successful load return `NULL`, `0`, or an empty string depending on the return type.
