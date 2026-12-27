# The store

Everything TGPM installs lands in one content-addressed store:

```
~/.takegawa/
├── store/                     # one directory per tree hash
│   ├── b4eb1f192dd6e122d2a7a72bd4c6c16ba879bcb08409e94542c9967e3f8dbd37/
│   └── dbb1f00afa1e6855b2b8f57f546c1b95905617ea3abd45b22d27c59676f8d8ff/
├── cache/                     # downloaded tarballs, keyed by SHA-256
└── global/                    # globally installed packages
```

The key is `treeHash(dir)` — a SHA-256 over the whole directory: sorted paths,
sizes, modes and file contents. Two identical packages from two different
registries share one entry, which is exactly what you want.

## Linking

`install` links each package from the store into the project. Which directory
depends on what it is:

| package kind | linked into | link type |
|---|---|---|
| native module | `mochi_modules/<name>` | junction |
| JS package | `node_modules/<name>` | junction |
| either, with `--copy` | same, real files | copy |

A **junction** is a directory reparse point on Windows. It is what GNU `ln -s`
would be on Unix. Junctions are used instead of symlinks because symlinks need
either administrator rights or Developer Mode on Windows; junctions do not.

## Why `rm -rf` on a junction is dangerous

`rm -rf` **follows** a junction: it deletes the contents of the link target,
not the link. Deleting `mochi_modules/memcore` the naive way therefore deletes
the store entry and every other project that links it.

TGPM never does this. Installer and `remove` use `removeLink`/`removeLinkSafe`,
which call `os.remove` on the link only — `os.stat` on a junction returns
`null` (it does not follow), and `os.remove` on a junction unlinks the
reparse point while leaving the store entry intact.

To clear a project by hand:

```sh
cmd /c "rmdir /s mochi_modules"     # rmdir removes the link, not the target
```

## Garbage collection

```sh
takegawa gc
```

deletes store entries that no `package-lock.json` in the given roots
references, and reports both what it removed and what it kept. Run it after
deleting projects.

## Commands

| command | what it does |
|---|---|
| `takegawa store` | print the four paths |
| `takegawa verify` | re-hash referenced store entries against the lockfile |
| `takegawa gc` | delete unreferenced entries |
| `takegawa doctor` | check the store exists and is writable |
