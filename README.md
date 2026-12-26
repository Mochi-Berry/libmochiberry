# MochiBerry Linux/Unix port (Archana, SubQ)
Audit gap + shim platform portable C99. Detail: docs/audit-gap-linux-unix.md
- `include/mbplat.h` header-only: dynlib name/ext, dlopen, clock, random, stat.
- `mochi_modules/@mochi/platform` resolver loadNative per platform/arch.
Tes: `cc -std=c99 -Wall -Wextra -Werror test/test_mbplat.c -o /tmp/t -ldl && /tmp/t`
dan `node test/test_platform.js`. Belum uji Windows/macOS/iOS, belum integrasi engine asli.
