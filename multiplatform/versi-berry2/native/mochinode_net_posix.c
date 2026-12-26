/* mochinode_net_posix.c — POSIX backend, same JS surface as mochinode_net.c (Winsock).
 * httpServer/httpAccept/httpRead/httpWrite/httpClose/tcpConnect + netLastError/httpServerPort.
 * httpRead: string | -2 (EAGAIN, retry) | undefined (EOF/error). fd is a JS number. */
#ifndef _WIN32
#define _GNU_SOURCE
#include "mbjs_runtime.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

static MBJSRuntime rt;
static char g_err[256] = "";
static void seterr(const char *what) { snprintf(g_err, sizeof(g_err), "%s: %s", what, strerror(errno)); }
static int get_fd(MBJSValueConst v, int *out) {
    double d = 0;
    if (!rt.ready || rt.ToFloat64(NULL, &d, v) < 0 || d < 0 || d > 1048576) return -1;
    *out = (int)d; return 0;
}
static int set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    return fl < 0 ? -1 : fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static MBJSValue net_httpServer(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    double d = 0; int s, one = 1; struct sockaddr_in addr;
    (void)this_val; signal(SIGPIPE, SIG_IGN);
    if (argc < 1 || rt.ToFloat64(ctx, &d, argv[0]) < 0) return MBJS_NewInt32(ctx, -1);
    s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) { seterr("socket"); return MBJS_NewInt32(ctx, -1); }
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)(int)d);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(s, 64) < 0) {
        seterr("bind/listen"); close(s); return MBJS_NewInt32(ctx, -1);
    }
    set_nonblock(s);
    return MBJS_NewFloat64(ctx, (double)s);
}
static MBJSValue net_httpServerPort(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    int s; struct sockaddr_in addr; socklen_t len = sizeof(addr); (void)this_val;
    if (argc < 1 || get_fd(argv[0], &s) < 0 || getsockname(s, (struct sockaddr *)&addr, &len) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, ntohs(addr.sin_port));
}
static MBJSValue net_httpAccept(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    int srv, conn; (void)this_val;
    if (argc < 1 || get_fd(argv[0], &srv) < 0) return MBJS_NewInt32(ctx, -1);
    for (;;) {
        conn = accept4(srv, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (conn >= 0) return MBJS_NewFloat64(ctx, (double)conn);
        if (errno == EINTR) continue;
        seterr("accept"); return MBJS_NewInt32(ctx, -1); /* EAGAIN: retry later */
    }
}
static MBJSValue net_httpRead(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    int s, cap = 4096; char *buf; ssize_t n; (void)this_val;
    if (argc < 1 || get_fd(argv[0], &s) < 0) return MBJS_UNDEFINED;
    if (argc >= 2) { double d = 0; if (rt.ToFloat64(ctx, &d, argv[1]) == 0 && d > 1 && d < (1 << 24)) cap = (int)d; }
    buf = (char *)malloc((size_t)cap + 1);
    if (!buf) return MBJS_UNDEFINED;
    for (;;) {
        n = recv(s, buf, (size_t)cap, 0);
        if (n > 0) { MBJSValue v = rt.NewStringLen(ctx, buf, (size_t)n); free(buf); return v; }
        if (n == 0) { free(buf); return MBJS_UNDEFINED; }
        if (errno == EINTR) continue;
        free(buf);
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBJS_NewInt32(ctx, -2);
        seterr("recv"); return MBJS_UNDEFINED;
    }
}
static MBJSValue net_httpWrite(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    int s; const char *data; size_t len, sent = 0; int waited = 0; (void)this_val;
    if (argc < 2 || get_fd(argv[0], &s) < 0) return MBJS_NewInt32(ctx, -1);
    data = rt.ToCStringLen(ctx, &len, argv[1], 0);
    if (!data) return MBJS_NewInt32(ctx, -1);
    while (sent < len) {
        ssize_t rc = send(s, data + sent, len - sent, MSG_NOSIGNAL);
        if (rc > 0) { sent += (size_t)rc; continue; }
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && waited < 2000) {
            struct pollfd pfd = { s, POLLOUT, 0 };
            poll(&pfd, 1, 1); waited++; continue;
        }
        seterr("send"); break;
    }
    rt.FreeCString(ctx, data);
    return MBJS_NewFloat64(ctx, (double)sent);
}
static MBJSValue net_httpClose(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    int s; (void)ctx; (void)this_val;
    if (argc >= 1 && get_fd(argv[0], &s) == 0 && s > 2) { shutdown(s, SHUT_WR); close(s); }
    return MBJS_UNDEFINED;
}
static MBJSValue net_tcpConnect(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    const char *host; size_t hostLen; double d = 0; char portstr[16];
    struct addrinfo hints, *res = NULL, *ai; int s = -1; (void)this_val;
    signal(SIGPIPE, SIG_IGN);
    if (argc < 2) return MBJS_NewInt32(ctx, -1);
    host = rt.ToCStringLen(ctx, &hostLen, argv[0], 0);
    if (!host || rt.ToFloat64(ctx, &d, argv[1]) < 0) { rt.FreeCString(ctx, host); return MBJS_NewInt32(ctx, -1); }
    snprintf(portstr, sizeof(portstr), "%d", (int)d);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) { seterr("getaddrinfo"); rt.FreeCString(ctx, host); return MBJS_NewInt32(ctx, -1); }
    rt.FreeCString(ctx, host);
    for (ai = res; ai; ai = ai->ai_next) {
        s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (s < 0) continue;
        set_nonblock(s);
        if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) break;
        if (errno == EINPROGRESS) {
            struct pollfd pfd = { s, POLLOUT, 0 }; int soerr = 0; socklen_t sl = sizeof(soerr);
            if (poll(&pfd, 1, 5000) > 0 && getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &sl) == 0 && soerr == 0) break;
            errno = soerr ? soerr : ETIMEDOUT;
        }
        seterr("connect"); close(s); s = -1;
    }
    freeaddrinfo(res);
    return s < 0 ? MBJS_NewInt32(ctx, -1) : MBJS_NewFloat64(ctx, (double)s);
}
static MBJSValue net_netLastError(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return rt.NewStringLen(ctx, g_err, strlen(g_err));
}
static const MBJSCFunctionListEntry net_tab[] = {
        MBJS_CFUNC_DEF("httpServer", 1, net_httpServer),
        MBJS_CFUNC_DEF("httpServerPort", 1, net_httpServerPort),
        MBJS_CFUNC_DEF("httpAccept", 1, net_httpAccept),
        MBJS_CFUNC_DEF("httpRead", 2, net_httpRead),
        MBJS_CFUNC_DEF("httpWrite", 2, net_httpWrite),
        MBJS_CFUNC_DEF("httpClose", 1, net_httpClose),
        MBJS_CFUNC_DEF("tcpConnect", 2, net_tcpConnect),
        MBJS_CFUNC_DEF("netLastError", 0, net_netLastError),
};
static int net_mod_init(MBJSContext *ctx, MBJSModuleDef *m) {
    return rt.SetModuleExportList(ctx, m, net_tab, (int)(sizeof(net_tab) / sizeof(net_tab[0])));
}
MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx, const char *name) {
    MBJSModuleDef *m;
    if (mbjs_runtime_resolve(&rt)) return NULL;
    m = rt.NewCModule(ctx, name ? name : "mochinode_net", net_mod_init);
    if (!m) return NULL;
    if (rt.AddModuleExportList(ctx, m, net_tab, (int)(sizeof(net_tab) / sizeof(net_tab[0]))) != 0) return NULL;
    return m;
}
#endif /* !_WIN32 */
