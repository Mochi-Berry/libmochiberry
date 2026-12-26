/* mbnet_portable.h - shim socket portable C99 untuk mochinode_net.
 *
 * Tujuan: satu interface di atas Winsock2 (Windows) dan POSIX
 * (Linux/macOS/iOS). Header-only, tanpa dependency selain libc/OS.
 * Hasil review helper SubQ (ai.takashii.cv) 2026-12-26:
 *  - handle opaque + sentinel sendiri (SOCKET vs int)
 *  - typedef socklen (int vs socklen_t)
 *  - SIGPIPE: MSG_NOSIGNAL (Linux) / SO_NOSIGPIPE (Darwin)
 *  - nonblocking connect: EINPROGRESS/WSAEWOULDBLOCK + SO_ERROR
 *  - getaddrinfo + init idempoten (WSAStartup di Windows)
 *  - retry EINTR di accept/recv
 */
#ifndef MBNET_PORTABLE_H
#define MBNET_PORTABLE_H

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif
#if defined(__GNUC__) || defined(__clang__)
#  define MBNET_UNUSED __attribute__((unused))
#else
#  define MBNET_UNUSED
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
typedef SOCKET mbnet_socket_t;
typedef int mbnet_socklen_t;
#  define MBNET_INVALID_SOCKET INVALID_SOCKET
#else
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <unistd.h>
typedef int mbnet_socket_t;
typedef socklen_t mbnet_socklen_t;
#  define MBNET_INVALID_SOCKET (-1)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Init sekali, idempoten. 0 = ok, -1 = gagal. */
static MBNET_UNUSED int mbnet_init(void) {
#if defined(_WIN32)
    static int done = 0;
    WSADATA wsa;
    if (done) return 0;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
    done = 1;
#endif
    return 0;
}

/* Kode error OS terakhir (errno / WSAGetLastError). */
static MBNET_UNUSED int mbnet_last_error(void) {
#if defined(_WIN32)
    return WSAGetLastError();
#else
    return errno;
#endif
}

/* 1 bila error terakhir artinya "coba lagi nanti" (nonblocking). */
static MBNET_UNUSED int mbnet_would_block(void) {
#if defined(_WIN32)
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
#endif
}

static MBNET_UNUSED mbnet_socket_t mbnet_socket(int family, int type, int proto) {
    mbnet_socket_t s = socket(family, type, proto);
#if defined(__APPLE__)
    if (s != MBNET_INVALID_SOCKET) {
        int on = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
    }
#endif
    return s;
}

static MBNET_UNUSED int mbnet_close(mbnet_socket_t s) {
    if (s == MBNET_INVALID_SOCKET) return 0;
#if defined(_WIN32)
    return closesocket(s);
#else
    return close(s);
#endif
}

static MBNET_UNUSED int mbnet_set_nonblock(mbnet_socket_t s, int on) {
#if defined(_WIN32)
    u_long mode = on ? 1UL : 0UL;
    return ioctlsocket(s, FIONBIO, &mode);
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return -1;
    if (on) flags |= O_NONBLOCK; else flags &= ~O_NONBLOCK;
    return fcntl(s, F_SETFL, flags);
#endif
}

static MBNET_UNUSED int mbnet_set_reuseaddr(mbnet_socket_t s) {
    int on = 1;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                      (const char *)&on, sizeof(on));
}

/* Hasil akhir nonblocking connect: 0 = tersambung, selain itu kode error. */
static MBNET_UNUSED int mbnet_connect_error(mbnet_socket_t s) {
    int err = 0;
    mbnet_socklen_t len = (mbnet_socklen_t)sizeof(err);
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0)
        return mbnet_last_error();
    return err;
}

static MBNET_UNUSED long mbnet_send(mbnet_socket_t s, const void *buf, size_t len) {
    int flags = 0;
#if defined(__linux__) && defined(MSG_NOSIGNAL)
    flags |= MSG_NOSIGNAL;
#endif
#if defined(_WIN32)
    return (long)send(s, (const char *)buf, (int)len, flags);
#else
    for (;;) {
        long n = (long)send(s, buf, len, flags);
        if (n < 0 && errno == EINTR) continue;
        return n;
    }
#endif
}

static MBNET_UNUSED long mbnet_recv(mbnet_socket_t s, void *buf, size_t len) {
#if defined(_WIN32)
    return (long)recv(s, (char *)buf, (int)len, 0);
#else
    for (;;) {
        long n = (long)recv(s, buf, len, 0);
        if (n < 0 && errno == EINTR) continue;
        return n;
    }
#endif
}

static MBNET_UNUSED mbnet_socket_t mbnet_accept(mbnet_socket_t s) {
#if defined(_WIN32)
    return accept(s, NULL, NULL);
#else
    for (;;) {
        mbnet_socket_t c = accept(s, NULL, NULL);
        if (c < 0 && errno == EINTR) continue;
#if defined(__APPLE__)
        if (c != MBNET_INVALID_SOCKET) {
            int on = 1;
            setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
        }
#endif
        return c;
    }
#endif
}

/* Resolve host:port (port numerik atau nama service). Caller freeaddrinfo. */
static MBNET_UNUSED int mbnet_resolve(const char *host, const char *port,
                         int socktype, struct addrinfo **out) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = socktype;
    if (host == NULL) hints.ai_flags = AI_PASSIVE;
    return getaddrinfo(host, port, &hints, out);
}

#ifdef __cplusplus
}
#endif
#endif /* MBNET_PORTABLE_H */
