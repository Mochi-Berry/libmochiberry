#!/usr/bin/env bash
# Regression guard: native modules resolve MBJS_* from the host image via
# dlopen, so the mbjs executable must export the public API in .dynsym
# (ELF) with GLOBAL DEFAULT visibility. -rdynamic alone cannot export
# hidden symbols; MBJS_EXTERN must stay visibility("default") under
# MBJS_NG_BUILD (mbjs.h) and the exe link must keep -rdynamic /
# -export_dynamic (Makefile MBJS_EXPORT_LDFLAGS, CMake ENABLE_EXPORTS).
# Usage: tests/check-host-exports.sh [path-to-mbjs]
set -eu
MBJS=${1:-./build/mbjs}
case "$(uname -s)" in
  Linux)
    count=$(nm -D "$MBJS" | grep -c ' MBJS_' || true)
    echo "MBJS_* in .dynsym: $count"
    [ "$count" -ge 100 ] || { echo "FAIL: host MBJS_* exports missing/hidden"; exit 1; }
    for sym in MBJS_NewRuntime MBJS_NewContext MBJS_FreeRuntime; do
      readelf -sW "$MBJS" | grep -q "GLOBAL DEFAULT.* $sym\$" \
        || { echo "FAIL: $sym not GLOBAL DEFAULT"; exit 1; }
    done
    ;;
  Darwin)
    count=$(nm -gU "$MBJS" | grep -c ' _MBJS_' || true)
    echo "MBJS_* exported: $count"
    [ "$count" -ge 100 ] || { echo "FAIL: host MBJS_* exports missing"; exit 1; }
    ;;
  *) echo "skip: unsupported host $(uname -s)"; exit 0 ;;
esac
echo "OK: host MBJS_* exports present"
