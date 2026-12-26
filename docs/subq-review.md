# Review SubQ — shim socket portable C99

Model sb-q/subq-savant-latest via ai.takashii.cv, 2026-12-26.
5 risiko + mitigasi (sudah diterapkan di mbnet_portable.h):

1. Tipe handle beda SOCKET vs int → opaque + sentinel sendiri.
2. socklen_t vs int* → typedef mbnet_socklen_t.
3. SIGPIPE → MSG_NOSIGNAL (Linux), SO_NOSIGPIPE (Darwin).
4. Nonblocking connect → would_block + getsockopt(SO_ERROR).
5. getaddrinfo/WSAStartup → mbnet_resolve + mbnet_init idempoten.
Tambahan: retry EINTR; shutdown sebelum close fd dipakai thread lain.
