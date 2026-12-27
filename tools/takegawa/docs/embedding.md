# Embedding TGPM

`lib/takegawa.js` is the whole CLI as a library. Import it and call the same
functions the commands call.

```js
import * as tg from "takegawa";               // or a relative path

const tree = tg.resolveTree(tg.readManifest("./my-app"), {
  baseDir: "./my-app",
  registry: "./registry",
  home: "~/.takegawa",
});

const result = tg.install("./my-app", {
  registry: "./registry",
  home: "~/.takegawa",
  mode: "linked",            // or "copy"
});

tg.verify("./my-app", { home });          // { ok, errors }
tg.garbageCollect({ home, root: "./" });  // { removed, kept }
```

## The public API

| area | functions |
|---|---|
| semver | `parseVersion`, `compareVersions`, `satisfies`, `maxSatisfying`, `rangeToComparatorSets` |
| integrity | `sha256`, `sha256Hex`, `treeHash` |
| manifests | `readManifest`, `validateManifest`, `findManifest`, `inferKind`, `writeMochiManifest` |
| resolve | `resolveTree`, `resolvePackage`, `sourceSpec` |
| install | `install`, `installGlobal`, `verify` |
| lockfile | `readLockfile`, `writeLockfile`, `buildLock` |
| store | `storePackage`, `storePaths`, `defaultHome`, `garbageCollect` |
| link | `linkDir`, `materialize`, `normalizeBin`, `writeBinShims` |
| run | `cmdRun`, `cmdExec` |

## Dependency injection

`readManifest`, `readLockfile`, `writeLockfile` and their friends accept an
optional trailing `fs` argument:

```js
const fake = { join, isFile, isDir, readText, writeText, stableStringify, parseJson };
const m = tg.readManifest("./x", fake);     // no real filesystem touched
```

That is how the unit tests exercise the core without touching disk.
