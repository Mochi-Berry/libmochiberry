#!/bin/sh
# Build binding JS: mochirountine.so (di-import index.js sebagai ./mochirountine.so)
# Butuh mbjs.h engine: MBJS_INCLUDE=/path/ke/tree/engine (folder berisi mbjs.h)
set -e
cd "$(dirname "$0")"
CC=${CC:-gcc}
INC=${MBJS_INCLUDE:-../../../../es2027/rehearsal/tree}
if [ ! -f "$INC/mbjs.h" ]; then
  echo "mbjs.h tidak ketemu di $INC - set MBJS_INCLUDE" >&2; exit 1
fi
$CC -std=c99 -Wall -Wextra -O2 -fPIC -shared -I"$INC" -Inative \
  native/mochirountine.c native/mochirountine_mbjs.c \
  -o mochirountine.so -pthread -ldl
echo "built mochirountine.so (mbjs.h dari $INC)"
