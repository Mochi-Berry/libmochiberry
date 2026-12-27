# TGPM documentation

Start here, then follow the link that matches what you are trying to do.

- [quick start](quickstart.md) — install the engine, build the launcher, make a package
- [mochi.json and package.json](manifests.md) — the three sides, field by field
- [the lockfile](lockfile.md) — what the npm-v3 keys mean and how `ci` uses them
- [spec formats](specs.md) — every dependency string TGPM accepts, with real resolutions
- [the store](store.md) — content addressing, junctions, and why `rm -rf` is dangerous
- [native modules](native-modules.md) — building, tagging and shipping a `mochi_modules` package
- [registries](registries.md) — GitHub Releases and local registries
- [embedding TGPM](embedding.md) — using `lib/takegawa.js` from another engine module

## The one-paragraph version

TGPM installs **two kinds** of package into **two directories**:

| what | where | manifest |
|---|---|---|
| JS (ESM) packages | `node_modules/` | `package.json` + `mochi.json` (`kind: js-package`) |
| native modules | `mochi_modules/` | `package.json` + `mochi.json` (`kind: native-module`) |
| the app itself | `./` | `package.json` + `mochi.json` (`kind: project`) |

Installed content is content-addressed in `~/.takegawa/store` and linked into
the project, so shared dependencies cost disk space once.

## No Node.js

There is no `node` anywhere in this repository. The CLI is ESM JavaScript that
runs on the MochiBerry engine and embeds the same engine as a native binary.
`build_manual/libmbjs.a` is the only artifact the launcher needs.
