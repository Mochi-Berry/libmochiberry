#!/bin/sh
# Build memcore for the current platform and drop the artifact where
# mochi.json says it lives. Needs MOCHIBERRY_DIR pointing at an engine checkout
# that provides mbjs.h and mbjs-libc.h.
set -e
cd "$(dirname "$0")"

: "${MOCHIBERRY_DIR:?set MOCHIBERRY_DIR to the MochiBerry engine checkout}"
: "${CC:=gcc}"

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*|Windows*) TRIPLET=windows-x86_64; EXT=dll ;;
  Linux*)                        TRIPLET=linux-x86_64;    EXT=so  ;;
  Darwin*)                       TRIPLET=darwin-arm64;    EXT=dylib ;;
  *) TRIPLET=unknown; EXT=so ;;
esac

OUT="native/$TRIPLET/memcore.$EXT"
mkdir -p "native/$TRIPLET"

# Three flags that matter, in order of how surprising they are:
#
#   -DMBJS_NG_MODULE_BUILD   turns MBJS_MODULE_EXTERN into __declspec(dllexport),
#                            so the host engine can find mbjs_init_module.
#   no library at all        the engine host exports its API by name (269
#                            MBJS_* symbols); memcore.c resolves the handful it
#                            needs with GetProcAddress from the host image.
#                            Linking libmbjs.a instead would put a SECOND
#                            engine inside this module and segfault on load.
#   -static                  keeps libgcc/libwinpthread out of the import table,
#                            so LoadLibrary does not fail with error 126.
$CC -O2 -shared -fPIC -static -DMBJS_NG_MODULE_BUILD \
    -o "$OUT" memcore.c -I"$MOCHIBERRY_DIR"
