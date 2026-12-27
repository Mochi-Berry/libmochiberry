#!/bin/sh
#
# update-version.sh — bump the MochiBerry release version everywhere it lives.
#
# Usage: ./update-version.sh <major.minor.patch[_suffix]>   e.g. 0.0.5_beta
#
# Source of truth: mbjs-version.h (MOCHIBERRY_VERSION_*). Every version-bearing
# file is updated in one go so a bump never leaves a file stuck on an old
# release:
#   mbjs-version.h            numbers, suffix, PREVIOUS, stringify comment
#   meson.build               project version
#   package.json, mochi.json  "version"
#   mbjs.rc, mbjsc.rc         FILEVERSION/PRODUCTVERSION/FileVersion/ProductVersion
#   benchmarks/BENCH_MATRIX.md  "Versions: ... MochiBerry <ver>" line
# Run scripts/check-version.sh afterwards to verify consistency.

set -e

if [ $# -ne 1 ]; then
    echo "Usage: $0 <major.minor.patch[_suffix]>"
    exit 1
fi

VERSION="$1"
BASE="${VERSION%%_*}"
SUFFIX=""
if [ "$VERSION" != "$BASE" ]; then
    SUFFIX="_${VERSION#*_}"
fi
MAJOR=$(echo "$BASE" | cut -d. -f1)
MINOR=$(echo "$BASE" | cut -d. -f2)
PATCH=$(echo "$BASE" | cut -d. -f3)

case "$BASE" in
    *[!0-9.]*|"")
        echo "Error: version must be in major.minor.patch[_suffix] format"
        exit 1
        ;;
esac
if [ -z "$MAJOR" ] || [ -z "$MINOR" ] || [ -z "$PATCH" ]; then
    echo "Error: version must be in major.minor.patch[_suffix] format"
    exit 1
fi

# Current release (for MOCHIBERRY_VERSION_PREVIOUS when the version changes).
OLD_MAJOR=$(sed -n 's/^#define MOCHIBERRY_VERSION_MAJOR \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
OLD_MINOR=$(sed -n 's/^#define MOCHIBERRY_VERSION_MINOR \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
OLD_PATCH=$(sed -n 's/^#define MOCHIBERRY_VERSION_PATCH \([0-9][0-9]*\).*/\1/p' mbjs-version.h | head -1)
OLD_SUFFIX=$(sed -n 's/^#define MOCHIBERRY_VERSION_SUFFIX "\(.*\)".*/\1/p' mbjs-version.h | head -1)
OLD_VERSION="${OLD_MAJOR}.${OLD_MINOR}.${OLD_PATCH}${OLD_SUFFIX}"

# Source of truth: mbjs-version.h (MOCHIBERRY_VERSION_*). The quickjs-ng base
# provenance (QUICKJS_NG_BASE_*) is intentionally NOT touched here.
if [ "$VERSION" != "$OLD_VERSION" ]; then
    sed -i.bak \
        -e "s/^#define MOCHIBERRY_VERSION_PREVIOUS .*/#define MOCHIBERRY_VERSION_PREVIOUS \"$OLD_VERSION\"/" \
        mbjs-version.h
fi
sed -i.bak \
    -e "s/^#define MOCHIBERRY_VERSION_MAJOR .*/#define MOCHIBERRY_VERSION_MAJOR $MAJOR/" \
    -e "s/^#define MOCHIBERRY_VERSION_MINOR .*/#define MOCHIBERRY_VERSION_MINOR $MINOR/" \
    -e "s/^#define MOCHIBERRY_VERSION_PATCH .*/#define MOCHIBERRY_VERSION_PATCH $PATCH/" \
    -e "s/^#define MOCHIBERRY_VERSION_SUFFIX .*/#define MOCHIBERRY_VERSION_SUFFIX \"$SUFFIX\"/" \
    -e "s|/\* \"[0-9][0-9A-Za-z._-]*\" — stringifies|/* \"$VERSION\" — stringifies|" \
    mbjs-version.h

sed -i.bak \
    -e "s/^  version: '.*'/  version: '$VERSION'/" \
    meson.build

sed -i.bak \
    -e "s/\"version\": \"[^\"]*\"/\"version\": \"$VERSION\"/" \
    package.json mochi.json

for rc in mbjs.rc mbjsc.rc; do
    [ -f "$rc" ] || continue
    sed -i.bak \
        -e "s/^FILEVERSION .*/FILEVERSION ${MAJOR},${MINOR},${PATCH},0/" \
        -e "s/^PRODUCTVERSION .*/PRODUCTVERSION ${MAJOR},${MINOR},${PATCH},0/" \
        -e "s/\(\"FileVersion\",[[:space:]]*\)\"[^\"]*\"/\1\"${BASE}.0\\\\0\"/" \
        -e "s/\(\"ProductVersion\",[[:space:]]*\)\"[^\"]*\"/\1\"${VERSION}\\\\0\"/" \
        "$rc"
done

if [ -f benchmarks/BENCH_MATRIX.md ]; then
    sed -i.bak \
        -e "s/MochiBerry [0-9][0-9A-Za-z._-]*/MochiBerry $VERSION/" \
        benchmarks/BENCH_MATRIX.md
fi

rm -f mbjs-version.h.bak meson.build.bak package.json.bak mochi.json.bak \
      mbjs.rc.bak mbjsc.rc.bak benchmarks/BENCH_MATRIX.md.bak

echo "MochiBerry version updated to $VERSION"
echo "run 'sh scripts/check-version.sh' to verify every version-bearing file"
