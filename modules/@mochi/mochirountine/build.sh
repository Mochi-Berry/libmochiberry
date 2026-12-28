#!/bin/sh
set -e
cd "$(dirname "$0")"
CC=${CC:-gcc}
EXTRA=""
case "$(uname -m)" in x86_64) EXTRA="-fcf-protection=none";; esac
$CC -std=c99 -Wall -Wextra -O2 $EXTRA -fPIC -shared native/mochirountine.c -o libMochiRountine.so -pthread
echo "built libMochiRountine.so"
if [ -f /usr/include/node/node_api.h ]; then
  $CC -std=c99 -Wall -Wextra -O2 -fPIC -shared -I/usr/include/node native/addon.c -o mochirountine.node -L. -lMochiRountine -Wl,-rpath,'$ORIGIN' -pthread
  echo "built mochirountine.node (N-API bridge)"
fi
