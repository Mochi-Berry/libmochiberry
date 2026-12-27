# The manifests

A TGPM package has two files.

## `package.json` — the npm-facing side

TGPM reads an ordinary `package.json`, so nothing about the npm ecosystem breaks.
The only TGPM-specific thing is the optional `tgpm` block:

```json
{
  "name": "left-pad",
  "version": "1.3.0",
  "exports": { ".": { "mbjs": "./dist/mbjs.js", "default": "./index.js" } },
  "tgpm": { "linkMode": "junction", "registry": "github" }
}
```

`exports` conditions are honoured in this order: `mbjs`, then `import`,
`require`, then `default`. The `mbjs` condition exists because the MochiBerry
runtime can require a different build from Node.

## `mochi.json` — the MochiBerry side

Exactly one `kind` per file.

### `kind: "project"` (the app)

```json
{
  "kind": "project",
  "moduleDirs": ["mochi_modules", "node_modules"],
  "runtime": { "engine": "mbjs", "abi": "MB_ABI" }
}
```

### `kind: "js-package"` (under `node_modules/`)

```json
{ "kind": "js-package", "entry": "mbjs", "nodePolyfills": false }
```

`nodePolyfills: false` is **required** — a js-package cannot load Node
built-ins, and TGPM will not install one that claims it can.

### `kind: "native-module"` (under `mochi_modules/`)

```json
{
  "kind": "native-module",
  "abi": "MB_ABI",
  "entrySymbol": "mb_init_module_memcore",
  "targets": {
    "windows-x86_64": { "dll": "native/windows-x86_64/memcore.dll" },
    "linux-aarch64":   { "so":  "native/linux-aarch64/memcore.so" }
  }
}
```

The `abi` tag is a compatibility gate: a module built against a different ABI
will not be linked into a tree, instead of failing at load time.

## Validation

`takegawa doctor` reports manifest problems. JSON Schemas live in
[`../schemas`](../schemas) for editor integration:

```json
{ "$schema": "./schemas/package.schema.json" }
```

## Writing the manifests

```sh
takegawa init --mochi                  # project
takegawa init                          # package.json only
```
