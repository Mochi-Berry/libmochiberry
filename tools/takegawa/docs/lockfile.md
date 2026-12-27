# The lockfile

`package-lock.json` is npm-v3 shaped, so the shape stays familiar:

```json
{
  "name": "berry-app",
  "version": "0.1.0",
  "lockfileVersion": 3,
  "packages": {
    "": {
      "name": "berry-app",
      "version": "0.1.0",
      "dependencies": { "memcore": "^1.0.0" }
    },
    "node_modules/left-pad": {
      "version": "1.3.0",
      "resolved": "registry",
      "integrity": "sha256-dbb1f00af…"
    },
    "mochi_modules/memcore": {
      "version": "1.0.0",
      "resolved": "file:./vendor/memcore",
      "integrity": "sha256-b4eb1f192d…",
      "native": true
    }
  }
}
```

Three things are TGPM-specific:

1. **The key is the install path**, not the package name —
   `node_modules/<name>` for JS, `mochi_modules/<name>` for native. TGPM accepts
   the bare name as a fallback so hand-written and older lockfiles still resolve.
2. **`integrity` is a SHA-256 tree hash** — not the npm SHA-512 digest. It is the
   hash of the *extracted directory*, computed by `treeHash`, and it is the key
   into `~/.takegawa/store`.
3. **`native: true`** marks a `mochi_modules` entry.

## What reads the lockfile

| command | behaviour |
|---|---|
| `install` | resolves, reusing recorded versions when they still satisfy the range |
| `install --frozen-lockfile` | refuses if the lockfile would change |
| `ci` | compares the on-disk tree against the lockfile, no network |
| `verify` | re-hashes every store entry the lockfile references |
| `update` | ignores the lockfile and re-resolves |

## Rules

- The root entry (key `""`) never carries an `integrity`, and records the
  dependency ranges the resolution must still satisfy.
- `install` without `--update` never upgrades past a recorded version.
- Two projects that install the same content share one store entry, because the
  store key is the tree hash, not the package name.
