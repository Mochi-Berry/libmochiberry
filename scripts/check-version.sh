#!/bin/sh
#
# check-version.sh — verify every version-bearing file matches mbjs-version.h.
# Exits non-zero when a file is stuck on an old release (e.g. mbjs.rc 0.0.3).

cd "$(dirname "$0")/.." || exit 1

MAJOR=$(sed -n 's/^#define MOCHIBERRY_VERSION_MAJOR \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
MINOR=$(sed -n 's/^#define MOCHIBERRY_VERSION_MINOR \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
PATCH=$(sed -n 's/^#define MOCHIBERRY_VERSION_PATCH \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
SUFFIX=$(sed -n 's/^#define MOCHIBERRY_VERSION_SUFFIX "\(.*\)".*/\1/p' mbjs-version.h | head -1)
BASE="${MAJOR}.${MINOR}.${PATCH}"
VERSION="${BASE}${SUFFIX}"
PREV=$(sed -n 's/^#define MOCHIBERRY_VERSION_PREVIOUS "\(.*\)".*/\1/p' mbjs-version.h | head -1)
RC_NUM="${MAJOR},${MINOR},${PATCH},0"
RC_FILE="${BASE}.0"

fail=0
check() { # label expected actual
    if [ "$3" != "$2" ]; then
        echo "MISMATCH $1: found '$3', expected '$2'"
        fail=1
    else
        echo "ok       $1 = $2"
    fi
}

echo "mbjs-version.h: $VERSION (previous: ${PREV:-?})"
check "package.json"    "$VERSION" "$(sed -n 's/.*"version": "\([^"]*\)".*/\1/p' package.json | head -1)"
check "mochi.json"      "$VERSION" "$(sed -n 's/.*"version": "\([^"]*\)".*/\1/p' mochi.json | head -1)"
check "meson.build"     "$VERSION" "$(sed -n "s/^  version: '\(.*\)',/\1/p" meson.build | head -1)"
for rc in mbjs.rc mbjsc.rc; do
    [ -f "$rc" ] || continue
    check "$rc FILEVERSION"    "$RC_NUM"  "$(sed -n 's/^FILEVERSION \(.*\)/\1/p' "$rc" | head -1)"
    check "$rc PRODUCTVERSION" "$RC_NUM"  "$(sed -n 's/^PRODUCTVERSION \(.*\)/\1/p' "$rc" | head -1)"
    check "$rc FileVersion"    "$RC_FILE" "$(sed -n 's/.*"FileVersion",[[:space:]]*"\([^"]*\)\\0".*/\1/p' "$rc" | head -1)"
    check "$rc ProductVersion" "$VERSION" "$(sed -n 's/.*"ProductVersion",[[:space:]]*"\([^"]*\)\\0".*/\1/p' "$rc" | head -1)"
done
if [ -f benchmarks/BENCH_MATRIX.md ]; then
    check "BENCH_MATRIX.md" "$VERSION" "$(sed -n 's/.*MochiBerry \([0-9][0-9A-Za-z._-]*\).*/\1/p' benchmarks/BENCH_MATRIX.md | head -1)"
fi
if [ -f mochi_modules/libmochiberry/manifest.json ]; then
    # layer manifest is independent (0.1.0); only report it, do not fail
    echo "note     mochi_modules/libmochiberry/manifest.json version $(sed -n 's/.*"version": "\([^"]*\)".*/\1/p' mochi_modules/libmochiberry/manifest.json | head -1) (layer manifest, not the engine release)"
fi

if [ "$fail" -ne 0 ]; then
    echo "VERSION CHECK FAILED — run ./update-version.sh $VERSION"
    exit 1
fi
echo "VERSION CHECK OK ($VERSION)"
exit 0
