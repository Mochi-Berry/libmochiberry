/* mochitls_posix.c — POSIX/OpenSSL backend, same JS surface as mochitls.c (Schannel).
 * tlsConnect/tlsWrite/tlsRead/tlsClose/tlsShutdown/tlsLastError/tlsVersion.
 * No throw: -1 / undefined on failure, message via tlsLastError. Handle is an
 * opaque generation-tagged number. Verify peer + hostname by default;
 * MOCHITLS_CA_FILE adds an explicit CA bundle (never disables verification). */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include "mbjs_runtime.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static MBJSRuntime rt;
#define MAX_SESS 64
typedef struct { int used; unsigned gen; int fd; SSL_CTX *ctx; SSL *ssl; char err[256]; char host[256]; } TlsSession;
static TlsSession g_sess[MAX_SESS];
static char g_err[256] = "";
static void g_seterr(const char *s) { snprintf(g_err, sizeof(g_err), "%s", s); }
static void sess_sslerr(TlsSession *s, const char *what) {
    unsigned long e = ERR_get_error();
    if (e) snprintf(s->err, sizeof(s->err), "%s: %s", what, ERR_reason_error_string(e));
    else snprintf(s->err, sizeof(s->err), "%s: %s", what, strerror(errno));
    g_seterr(s->err);
}
static TlsSession *sess_get(double h) {
    long v = (long)h; int idx; unsigned gen;
    if (h <= 0 || (double)v != h) return NULL;
    idx = (int)((v - 1) % MAX_SESS); gen = (unsigned)((v - 1) / MAX_SESS);
    if (!g_sess[idx].used || g_sess[idx].gen != gen) return NULL;
    return &g_sess[idx];
}
static double sess_new(TlsSession **out) {
    int i;
    for (i = 0; i < MAX_SESS; i++) if (!g_sess[i].used) {
        unsigned gen = g_sess[i].gen + 1;
        memset(&g_sess[i], 0, sizeof(g_sess[i]));
        g_sess[i].used = 1; g_sess[i].gen = gen; g_sess[i].fd = -1;
        *out = &g_sess[i];
        return (double)(gen * MAX_SESS + i + 1);
    }
    g_seterr("too many TLS sessions"); return 0;
}
static void sess_teardown(TlsSession *s) {
    if (s->ssl) { SSL_free(s->ssl); s->ssl = NULL; }
    if (s->ctx) { SSL_CTX_free(s->ctx); s->ctx = NULL; }
    if (s->fd >= 0) { close(s->fd); s->fd = -1; }
}
static int tcp_connect(const char *host, int port, TlsSession *s) {
    char portstr[16]; struct addrinfo hints, *res = NULL, *ai; int fd = -1;
    snprintf(portstr, sizeof(portstr), "%d", port);
    memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) { snprintf(s->err, sizeof(s->err), "resolve failed"); g_seterr(s->err); return -1; }
    for (ai = res; ai; ai = ai->ai_next) {
        struct timeval tv = { 10, 0 };
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) { snprintf(s->err, sizeof(s->err), "connect port %d: %s", port, strerror(errno)); g_seterr(s->err); }
    return fd;
}
static int is_ip_literal(const char *host) {
    struct in_addr a4; struct in6_addr a6;
    return inet_pton(AF_INET, host, &a4) == 1 || inet_pton(AF_INET6, host, &a6) == 1;
}

static MBJSValue tls_tlsConnect(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    const char *host; size_t hostLen; double d = 0, h; int port; TlsSession *s; const char *ca;
    (void)this_val; signal(SIGPIPE, SIG_IGN);
    if (argc < 2) return MBJS_NewInt32(ctx, -1);
    host = rt.ToCStringLen(ctx, &hostLen, argv[0]);
    if (!host || hostLen == 0 || hostLen > 255 || rt.ToFloat64(ctx, &d, argv[1]) < 0) {
        rt.FreeCString(ctx, host); g_seterr("invalid host/port"); return MBJS_NewInt32(ctx, -1);
    }
    port = (int)d;
    if (port <= 0 || port > 65535) { rt.FreeCString(ctx, host); g_seterr("port out of range"); return MBJS_NewInt32(ctx, -1); }
    h = sess_new(&s);
    if (h == 0) { rt.FreeCString(ctx, host); return MBJS_NewInt32(ctx, -1); }
    snprintf(s->host, sizeof(s->host), "%s", host);
    rt.FreeCString(ctx, host);
    s->fd = tcp_connect(s->host, port, s);
    if (s->fd < 0) { s->used = 0; return MBJS_NewInt32(ctx, -1); }
    s->ctx = SSL_CTX_new(TLS_client_method());
    if (!s->ctx) { sess_sslerr(s, "SSL_CTX_new"); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1); }
    SSL_CTX_set_min_proto_version(s->ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(s->ctx, SSL_VERIFY_PEER, NULL);
    if (SSL_CTX_set_default_verify_paths(s->ctx) != 1) { sess_sslerr(s, "default verify paths"); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1); }
    ca = getenv("MOCHITLS_CA_FILE");
    if (ca && *ca && SSL_CTX_load_verify_locations(s->ctx, ca, NULL) != 1) {
        sess_sslerr(s, "MOCHITLS_CA_FILE"); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1);
    }
    s->ssl = SSL_new(s->ctx);
    if (!s->ssl) { sess_sslerr(s, "SSL_new"); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1); }
    if (!is_ip_literal(s->host)) SSL_set_tlsext_host_name(s->ssl, s->host);
    SSL_set1_host(s->ssl, s->host);
    SSL_set_hostflags(s->ssl, X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
    SSL_set_fd(s->ssl, s->fd);
    if (SSL_connect(s->ssl) != 1) { sess_sslerr(s, "TLS handshake"); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1); }
    if (SSL_get_verify_result(s->ssl) != X509_V_OK) {
        snprintf(s->err, sizeof(s->err), "certificate verify: %s",
                 X509_verify_cert_error_string(SSL_get_verify_result(s->ssl)));
        g_seterr(s->err); sess_teardown(s); s->used = 0; return MBJS_NewInt32(ctx, -1);
    }
    return MBJS_NewFloat64(ctx, h);
}
static TlsSession *arg_sess(MBJSContext *ctx, int argc, MBJSValueConst *argv) {
    double d = 0;
    if (argc < 1 || rt.ToFloat64(ctx, &d, argv[0]) < 0) return NULL;
    return sess_get(d);
}
static MBJSValue tls_tlsWrite(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; const char *data; size_t len, sent = 0; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (!s || argc < 2) { g_seterr("invalid session handle"); return MBJS_NewInt32(ctx, -1); }
    data = rt.ToCStringLen(ctx, &len, argv[1]);
    if (!data) return MBJS_NewInt32(ctx, -1);
    while (sent < len) {
        int rc = SSL_write(s->ssl, data + sent, (int)(len - sent));
        if (rc > 0) { sent += (size_t)rc; continue; }
        if (SSL_get_error(s->ssl, rc) == SSL_ERROR_WANT_WRITE || SSL_get_error(s->ssl, rc) == SSL_ERROR_WANT_READ) continue;
        sess_sslerr(s, "SSL_write"); rt.FreeCString(ctx, data); return MBJS_NewInt32(ctx, -1);
    }
    rt.FreeCString(ctx, data);
    return MBJS_NewFloat64(ctx, (double)len);
}
static MBJSValue tls_tlsRead(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; int cap = 65536, rc; char *out; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (!s) return MBJS_UNDEFINED;
    if (argc >= 2) { double d = 0; if (rt.ToFloat64(ctx, &d, argv[1]) == 0 && d > 0 && d < (1 << 20)) cap = (int)d; }
    out = (char *)malloc((size_t)cap);
    if (!out) return MBJS_UNDEFINED;
    for (;;) {
        rc = SSL_read(s->ssl, out, cap);
        if (rc > 0) { MBJSValue v = rt.NewStringLen(ctx, out, (size_t)rc); free(out); return v; }
        {
            int e = SSL_get_error(s->ssl, rc);
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) continue;
            if (e != SSL_ERROR_ZERO_RETURN) sess_sslerr(s, "SSL_read");
            free(out); return MBJS_UNDEFINED;
        }
    }
}
static MBJSValue tls_tlsShutdown(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (s && s->ssl) SSL_shutdown(s->ssl);
    return MBJS_UNDEFINED;
}
static MBJSValue tls_tlsClose(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (s) { if (s->ssl) SSL_shutdown(s->ssl); sess_teardown(s); s->used = 0; }
    return MBJS_UNDEFINED;
}
static MBJSValue tls_tlsLastError(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; const char *msg = g_err; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (s && s->err[0]) msg = s->err;
    return rt.NewStringLen(ctx, msg, strlen(msg));
}
static MBJSValue tls_tlsVersion(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv) {
    TlsSession *s; const char *v = "unknown"; (void)this_val;
    s = arg_sess(ctx, argc, argv);
    if (s && s->ssl) v = SSL_get_version(s->ssl);
    return rt.NewStringLen(ctx, v, strlen(v));
}
static const MBJSCFunctionListEntry tls_tab[] = {
    MBJS_CFUNC_DEF("tlsConnect", 2, tls_tlsConnect),
    MBJS_CFUNC_DEF("tlsWrite", 2, tls_tlsWrite),
    MBJS_CFUNC_DEF("tlsRead", 2, tls_tlsRead),
    MBJS_CFUNC_DEF("tlsClose", 1, tls_tlsClose),
    MBJS_CFUNC_DEF("tlsShutdown", 1, tls_tlsShutdown),
    MBJS_CFUNC_DEF("tlsLastError", 0, tls_tlsLastError),
    MBJS_CFUNC_DEF("tlsVersion", 1, tls_tlsVersion),
};
static int tls_mod_init(MBJSContext *ctx, MBJSModuleDef *m) {
    return rt.SetModuleExportList(ctx, m, tls_tab, (int)(sizeof(tls_tab) / sizeof(tls_tab[0])));
}
MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx, const char *name) {
    MBJSModuleDef *m;
    if (mbjs_runtime_resolve(&rt)) return NULL;
    m = rt.NewCModule(ctx, name ? name : "mochitls", tls_mod_init);
    if (!m) return NULL;
    if (rt.AddModuleExportList(ctx, m, tls_tab, (int)(sizeof(tls_tab) / sizeof(tls_tab[0]))) != 0) return NULL;
    return m;
}
#endif /* !_WIN32 */

