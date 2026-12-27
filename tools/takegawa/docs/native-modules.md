# Native modules

A native module is a compiled library the engine loads directly. It lives in
`mochi_modules/`, tagged with the engine ABI it was built against.

## Layout

```
memcore/
├── package.json          # normal manifest
├── mochi.json            # kind: native-module, abi, entrySymbol, targets
└── native/
    └── windows-x86_64/
        └── memcore.dll
```

`mochi.json` is the gate:

```json
{
  "kind": "native-module",
  "abi": "MB_ABI",
  "entrySymbol": "mb_init_module_memcore",
  "targets": {
    "windows-x86_64": { "dll": "native/windows-x86_64/memcore.dll" }
  }
}
```

- `entrySymbol` follows the convention `mb_init_module_<name>`; the loader
  calls it to get the module's exports.
- `targets` maps platform → artifact. On Linux the key is `so`, on Windows `dll`.

## ABI compatibility

`abi` is compared against the engine's own ABI. If it does not match, the
package is **not linked** — and nothing crashes later. The `doctor` command
reports ABI mismatches before you try to load.

## Build it

The example in [`../examples/berry-app`](../examples/berry-app) links a native
module from source with plain `gcc`. There is no build system beyond the one
you already use: `mochi.json` names the artifacts, and the C source in the
repository is what the test fixture compiles.

## Publish it

The tarball must contain the built artifact:

```sh
cd vendor/memcore
takegawa pack          # excludes .git, node_modules, mochi_modules
takegawa publish       # to a GitHub Releases registry
```
