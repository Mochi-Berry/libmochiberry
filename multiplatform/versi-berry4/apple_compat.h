/* apple_compat.h — berry4: Darwin/iOS shim for the berry1 POSIX backends.
 * Force-include (-include apple_compat.h) so versi-berry1 sources stay untouched.
 * Linux-isms in berry1: SOCK_CLOEXEC, SOCK_NONBLOCK, accept4(), MSG_NOSIGNAL,
 * _GNU_SOURCE (harmless). Darwin has none of the first four.
 * Semantics kept: CLOEXEC/NONBLOCK applied via fcntl after socket()/accept();
 * there is a tiny race window vs the atomic Linux flags (another thread could
 * fork/exec in between) — acceptable for the module, noted honestly.
 * MSG_NOSIGNAL -> 0: berry1 already signal(SIGPIPE, SIG_IGN) in entry points;
 * per-socket SO_NOSIGPIPE would be stricter (TODO when sources are patched
 * in-tree, not via this shim). */
#ifndef MOCHI_APPLE_COMPAT_H
#define MOCHI_APPLE_COMPAT_H
#ifdef __APPLE__
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1 /* expose RTLD_DEFAULT etc.; berry1 sets _POSIX_C_SOURCE which hides them on Darwin */
#endif
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0x10000000 /* private bit, stripped before socket() below */
#endif
#ifndef SOCK_NONBLOCK
#define SOCK_NONBLOCK 0x20000000
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static inline int mochi_apple_socket(int domain, int type, int proto) {
    int cloexec = (type & SOCK_CLOEXEC) != 0;
    int nonblock = (type & SOCK_NONBLOCK) != 0;
    int fd = socket(domain, type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK), proto);
    if (fd >= 0) {
        if (cloexec) { int fl = fcntl(fd, F_GETFD, 0); if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC); }
        if (nonblock) { int fl = fcntl(fd, F_GETFL, 0); if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
    }
    return fd;
}
static inline int mochi_apple_accept4(int srv, struct sockaddr *addr,
                                      socklen_t *len, int flags) {
    int fd = accept(srv, addr, len);
    if (fd >= 0) {
        if (flags & SOCK_CLOEXEC) { int fl = fcntl(fd, F_GETFD, 0); if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC); }
        if (flags & SOCK_NONBLOCK) { int fl = fcntl(fd, F_GETFL, 0); if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
    }
    return fd;
}
/* Rename only call sites in the TU being compiled; libc decls already seen. */
#define socket mochi_apple_socket
#define accept4 mochi_apple_accept4
#endif /* __APPLE__ */
#endif
