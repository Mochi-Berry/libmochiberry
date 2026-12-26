# MochiBerry integrasi mochinode_net (Archana, SubQ)
ABI beku `include/mochi_net.h` v1, adapter `src/mochi_net.c` POSIX/Apple/Win32,
modul JS `mochi_modules/@mochi/net` kanonik ke builtin `@mochi:net`.
Error internal dipetakan JS, nonblocking+poll, close idempoten.
Tes: `cc -std=c99 -Wall -Wextra -Werror src/mochi_net.c test/test_integration.c -o /tmp/t && /tmp/t`
dan `node test/test_js.js`. Belum uji Windows/macOS/iOS, belum integrasi engine asli.
Review SubQ: docs/subq-review.md (key secure entry, tidak di repo).
