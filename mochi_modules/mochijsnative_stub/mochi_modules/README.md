# mochijsnative_stub (mochi_modules) — no native core

`mochijsnative_stub` is a **pure JavaScript module**: it ships no C source and no binary,
so this directory carries only the manifest that keeps the repo shape uniform
across the org.

```text
mochi_modules/
├── manifest.json    {"layer": "js_only"} — records that no binary exists
└── README.md        this file
```

If a native core is added later, it belongs here as `src/mochijsnative_stub.c`,
`lib/mochijsnative_stub_x86_64.dll` and `include/mochijsnative_stub.h`, and the manifest layer changes
from `js_only` to `native_core` with the entry point `mbjs_init_module`.
