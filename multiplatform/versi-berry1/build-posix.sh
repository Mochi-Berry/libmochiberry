#!/bin/sh
# Build POSIX .so modules on Linux. Requires: libssl-dev (OpenSSL 3), mbjs.h include dir.
# Usage: MBJS_INCLUDE=/path/to/include UPLOADS=/path/to/uploads sh build-posix.sh [outdir]
set -eu
OUT="${1:-/tmp/berry1}"
INC="${MBJS_INCLUDE:?set MBJS_INCLUDE to dir containing mbjs.h}"
UP="${UPLOADS:?set UPLOADS to uploads root}"
mkdir -p "$OUT"
build() { # name dir src libs
  gcc -O2 -fPIC -shared -Wall -I"$UP/$2/mochi_modules/include" -I"$INC" \
    "$UP/$2/mochi_modules/src/$3" -o "$OUT/$1_x86_64.so" $4 -ldl
  echo "built $OUT/$1_x86_64.so"
}
build mochiossil    mochiossil    mochiossil.c          "-lcrypto"
build mochiws       mochiws       mochiws_portable.c    "-lssl -lcrypto -lpthread"
build mochitls      mochitls      mochitls_posix.c      "-lssl -lcrypto"
build mochinode_net mochinode_net mochinode_net_posix.c ""
# mochicrypto POSIX is the mochiossil drop-in (identical export surface)
build mochicrypto   mochiossil    mochiossil.c          "-lcrypto"
# NOTE host: mbjs must export MBJS_* symbols dynamically (default visibility +
# -rdynamic / -Wl,-export_dynamic on Apple). A host built with hidden
# visibility loads no native module: mbjs_runtime_resolve() fails.
