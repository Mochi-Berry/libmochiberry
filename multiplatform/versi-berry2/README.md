# versi-berry2 — host visibility + loader + @mochi alias

- Host: `MBJS_EXTERN` default visibility saat `MBJS_NG_BUILD` (mbjs.h),
  `-rdynamic` Linux / `-Wl,-export_dynamic` Apple (CMake mbjs_exe + Makefile).
  Internal tetap hidden; hanya API publik yang dibuka untuk dlopen plugin.
- Alias: `mbjs_module_normalize` (mbjs-libc.c) kanonikalisasi
  `@mochi:<nama>`, `@mochi/<nama>`, `node:<nama>` (node-compat) sebelum
  cache lookup: builtin -> `mbjs:mochi<nama>`, package -> resolved file
  path yang sama (singleton). Nama lowercase; subpath tolak `..`, `:`,
  backslash, `//`, `/./`, `?`, `#`. Unknown `@mochi:`/`node:` throw.
  Catatan: engine node-compat lebih luas dari mochi-alias JS resolver
  (crypto/tls/zlib + core lain yang bare resolver sudah petakan).
- Loader uploads: `mochinode-loader/lib/process.js` adalah file yang
  hilang; install ke `mochinode/node_modules/src/lib/process.js`.
- Native fixture: `native/mochinode_net_posix.c` = backend berry1 dengan
  argumen `ToCStringLen(..., 0)` menyesuaikan mbjs_runtime.h repo
  (header uploads lama 3 argumen).

## Tes
```
cmake -S . -B build && cmake --build build --target mbjs_exe
gcc -O2 -fPIC -shared -Imochi_modules/libmochiberry/mochinode -I. \
  multiplatform/versi-berry2/native/mochinode_net_posix.c \
  -o multiplatform/versi-berry2/test/fixture/mochi_modules/mochinode_net/lib/mochinode_net_x86_64.so -ldl
cd multiplatform/versi-berry2/test/fixture && ../../../../build/mbjs test-berry2.mjs
```
