# MochiBerry Shim v2 — mbplat + mochi_net terpadu

Integrasi shim platform (`mbplat.h`) + ABI jaringan (`mochi_net`) jadi satu paket,
diperbagus dari review SubQ (`sb-q/subq-savant-latest`, 2026-12-26).

## Perbaikan v2
- `mochi_net`: errno **per-thread** (bukan global), `connect_check` via `SO_ERROR`,
  `shutdown` half-close, `resolve` DNS (`getaddrinfo`+`freeaddrinfo`, error `MN_EDNS`;
  sinkron — panggil dari worker, jangan jalur nonblocking), `peer_addr`,
  `set_opt` (nodelay/keepalive/reuse), `strerror` enum statis thread-safe,
  error baru `MN_ENOTCONN/MN_EDNS/MN_EUNKNOWN`.
- Bug lama diperbaiki: `mochi_net_socket(4,...)` kini memetakan 4→`AF_INET`, 6→`AF_INET6`.
- `mbplat`: semua fungsi `static inline` (aman `-Werror` multi-TU), `path_join`
  (absolut menang, separator platform), `mkdir_p` (EEXIST bukan-dir = gagal),
  `sleep_ms` (nanosleep sisa EINTR), `cpu_count`, `is_dir`, `getenv`,
  `dlerror` dibersihkan sebelum `dlopen`.
- JS: `@mochi/platform` resolver kandidat native (`.dll` lama → `.so`/`.dylib`/`.dll`
  per platform/arch), `@mochi/net` kanonik untuk `@mochi:net` + `@mochi/net`.

## Tes (Linux x86_64)
```
cc -std=c99 -Wall -Wextra -Werror -Iinclude test/test_shim.c src/mochi_net.c -ldl
# PASS mbplat+mochi_net shim v2 loopback+dns+shutdown
node test/test_js.js   # PASS @mochi/platform+net shim v2
```
Belum diuji Windows/macOS/iOS; belum digabung ke engine/mochinode_net asli.
DNS gagal tidak dites (resolver lingkungan wildcard).
