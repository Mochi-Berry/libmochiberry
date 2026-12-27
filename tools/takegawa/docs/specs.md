# Spec formats

Every dependency value TGPM accepts. `<pkg>` means the spec; the table shows
what it resolves to against a registry holding `left-pad` 1.0.0, 1.1.0 and 2.0.0.

| spec | resolves to | kind |
|---|---|---|
| `1.2.3` | exactly 1.2.3 | exact |
| `=1.2.3` | exactly 1.2.3 | exact |
| `^1.0.0` | 1.1.0 | caret |
| `^0.2.3` | 0.2.3 (not 0.3.0) | caret, zero major |
| `~1.2.3` | 1.2.3 (not 1.3.0) | tilde |
| `>=1.2.0 <2.0.0` | 1.1.0 | conjunction |
| `1.x` | 1.1.0 | x-range |
| `1.2 - 1.8` | any 1.2.x through 1.8.x | hyphen |
| `1.0.0 || 2.x` | 2.0.0 | or |
| `*` | 2.0.0 | any |
| `file:./vendor/pkg` | that directory | local dir |
| `file:./pkg-1.2.3.tgz` | that tarball | local tarball |
| `https://x/pkg.tgz` | download and cache | remote tarball |

## Prerelease ordering

Prereleases compare per semver rules:

```js
compareVersions("1.0.0", "1.0.0-rc.1")     //  1  — a release outranks its prereleases
compareVersions("1.0.0-alpha.2", "1.0.0-alpha.10") // -1 — numeric identifiers compare numerically
```

A caret range does **not** match a prerelease of the same version:
`satisfies("1.0.0-alpha", "^1.0.0")` is `false`.

## Ranges are not patterns

TGPM has no parentheses in ranges. To put an `or` and a conjunction together,
use a hyphen range, which already expresses a bounded interval:

```
1.2 - 1.8          # >=1.2.0 <=1.8.x
```

or list the disjunction at the top level, which reads as `a || b`:

```
^1.0.0 || 2.x
```

If you need an unbounded upper pair **and** a lower bound, write the
conjunction with commas, then `or` it — TGPM splits on whitespace **and**
commas, so `>=1.2.0, <2.0.0` means the same as `>=1.2.0 <2.0.0`.
