#!/bin/sh
# Run all MochiBerry torture scripts. Usage:
#   sh probe/torture/run.sh [path/to/mbjs.exe]
# Default engine path: ../../mbjs.exe relative to this directory.
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MBJS=${1:-"$DIR/../../mbjs.exe"}
case "$MBJS" in
  */*|*\\*) ;;
  *) MBJS="./$MBJS" ;;
esac
if [ ! -x "$MBJS" ]; then
  echo "mbjs not found or not executable: $MBJS" >&2
  exit 2
fi
fail=0
for f in "$DIR"/[0-9]*.js; do
  name=$(basename "$f")
  echo "=== $name"
  if "$MBJS" "$f"; then
    :
  else
    echo "*** FAILED: $name"
    fail=$((fail + 1))
  fi
done
echo "=== TORTURE DONE: $fail script(s) failed"
exit "$fail"
