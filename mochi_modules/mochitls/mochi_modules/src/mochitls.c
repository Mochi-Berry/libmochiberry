/*
 * mochitls.c — OpenSSL TLS + plain-TCP transport backend for MochiBerry
 * (fused + plugin), sibling of mochiossil (EVP crypto). mochiossil has no
 * SSL object; this module owns sockets and SSL* so the JS layers
 * (mochi_modules/mochitls = Node `tls`, mochi_modules/mochiws = `ws`)
 * never touch a raw fd.
 *
 * Model matches mochinode_net: blocking, single-threaded, one connection
 * at a time driven by a JS loop. Sockets carry a 15s recv/send timeout so
 * a stuck peer surfaces as an error instead of hanging the engine.
 *
 * Hex-in/hex-out ABI (like mochiossil): JS strings are UTF-8 at the C
 * boundary, so binary frames (WS masking bytes >= 0x80) would be mangled
 * by a string ABI. Read/write therefore move hex; the JS shim converts
 * to/from Buffer.
 *
 * Exports:
 *   tlsVersion() -> "OpenSSL x.y.z"
 *   tcpConnect(host, port) -> handle          (throws on failure)
 *   tcpServer(port, host) -> listen handle    (host "" = all, port 0 = ephemeral)
 *   tcpAccept(listenHandle) -> handle
 *   tlsConnect(host, port, servername, caPem, rejectUnauthorized, alpnCsv)
 *       -> handle; full handshake + (when rejectUnauthorized) chain and
 *          hostname verification before returning; throws with the
 *          OpenSSL verify string (e.g. self-signed) on failure.
 *          caPem "" = system default trust store.
 *   tlsServer(certPem, keyPem, port, host, alpnCsv) -> listen handle
 *   tlsAccept(listenHandle) -> handle         (SSL_accept handshake; throws)
 *   connReadHex(handle, maxBytes) -> hex string | undefined (EOF)
 *   connWriteHex(handle, hex) -> bytes written (throws on error)
 *   connClose(handle)                         (TLS close_notify best effort)
 *   connLocalPort(handle) -> port             (for ephemeral listen sockets)
 *   tlsInfo(handle) -> JSON {version,cipher,alpn,authorized,verifyResult,
 *                            peerSubject,peerIssuer} | "{}" for plain TCP
 *
 * Fused into the engine when MBJS_RUNTIME_EMBEDDED (registered as
 * mbjs:mochitls from mbjs-cli.c, only when OpenSSL was found at build
 * time); otherwise a loadNative plugin exporting mbjs_init_module.
 */
#include "mbjs_runtime.h"

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/crypto.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t_;
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <signal.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#define closesocket close
#endif

static MBJSRuntime rt;

/* ---------- handle table ---------- */
#define MOCHITLS_MAX_HANDLES 64
#define MOCHITLS_IO_TIMEOUT_SEC 15

typedef struct {
    int used;
    int is_tls;
    int is_listen;
    SOCKET fd;
    SSL *ssl;        /* connection handles */
    SSL_CTX *ctx;    /* listen handles (server) / connection (client) */
    char *alpn;      /* server ALPN list, comma separated, or NULL */
    unsigned char *alpn_wire_buf; /* persistent ALPN wire list (callback
                                     out-pointer must outlive the call) */
    unsigned int alpn_wire_len;
    long verify_result;
} MochiConn;

static MochiConn mochitls_handles[MOCHITLS_MAX_HANDLES];

static int handle_alloc(void)
{
    int i;
    for (i = 0; i < MOCHITLS_MAX_HANDLES; i++)
        if (!mochitls_handles[i].used) {
            memset(&mochitls_handles[i], 0, sizeof(MochiConn));
            mochitls_handles[i].used = 1;
            mochitls_handles[i].fd = INVALID_SOCKET;
            return i + 1; /* handles are 1-based; 0/-1 never valid */
        }
    return 0;
}

static MochiConn *handle_get(MBJSContext *ctx, MBJSValueConst v)
{
    double d = 0;
    int h;
    if (rt.ToFloat64(ctx, &d, v) != 0)
        return NULL;
    h = (int)d;
    if (h < 1 || h > MOCHITLS_MAX_HANDLES || !mochitls_handles[h - 1].used)
        return NULL;
    return &mochitls_handles[h - 1];
}

static void handle_release(MochiConn *c)
{
    if (c->ssl) {
        SSL_shutdown(c->ssl); /* best effort close_notify; peer may be gone */
        SSL_free(c->ssl);
    }
    if (c->ctx)
        SSL_CTX_free(c->ctx);
    if (c->fd != INVALID_SOCKET)
        closesocket(c->fd);
    free(c->alpn);
    free(c->alpn_wire_buf);
    memset(c, 0, sizeof(*c));
    c->fd = INVALID_SOCKET;
}

/* ---------- JS helpers ---------- */
static char *js_cstr(MBJSContext *ctx, MBJSValueConst v)
{
    size_t len = 0;
    const char *p = rt.ToCStringLen(ctx, &len, v, false);
    char *out;
    if (!p) return NULL;
    out = (char *)malloc(len + 1);
    if (!out) { rt.FreeCString(ctx, p); return NULL; }
    memcpy(out, p, len); out[len] = 0;
    rt.FreeCString(ctx, p);
    return out;
}
static MBJSValue js_str(MBJSContext *ctx, const char *s, size_t len)
{ return rt.NewStringLen(ctx, s ? s : "", s ? len : 0); }

static MBJSValue js_throw_ssl(MBJSContext *ctx, const char *what)
{
    unsigned long e = ERR_get_error();
    char buf[512];
    if (e)
        ERR_error_string_n(e, buf, sizeof(buf));
    else
        snprintf(buf, sizeof(buf), "no OpenSSL error queued");
    ERR_clear_error();
    rt.ThrowTypeError(ctx, "mochitls: %s: %s", what, buf);
    return MBJS_EXCEPTION;
}
static MBJSValue js_throw(MBJSContext *ctx, const char *fmt, const char *arg)
{
    rt.ThrowTypeError(ctx, fmt, arg);
    return MBJS_EXCEPTION;
}
static double js_number(MBJSContext *ctx, MBJSValueConst v)
{ double d = 0; if (rt.ToFloat64(ctx, &d, v) != 0) return 0; return d; }

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static unsigned char *hex_bytes(const char *text, size_t *out_len)
{
    size_t len = strlen(text), i;
    unsigned char *out;
    if (len % 2) return NULL;
    out = (unsigned char *)malloc(len / 2 + 1);
    if (!out) return NULL;
    for (i = 0; i < len; i += 2) {
        int hi = hexval(text[i]), lo = hexval(text[i + 1]);
        if (hi < 0 || lo < 0) { free(out); return NULL; }
        out[i / 2] = (unsigned char)(hi * 16 + lo);
    }
    *out_len = len / 2;
    return out;
}
static char *bytes_hex(const unsigned char *data, size_t len)
{
    static const char digits[] = "0123456789abcdef";
    char *out = (char *)malloc(len * 2 + 1);
    size_t i;
    if (!out) return NULL;
    for (i = 0; i < len; i++) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 15];
    }
    out[len * 2] = 0;
    return out;
}

/* ---------- socket helpers ---------- */
static int wsa_init(void)
{
    static int ready = 0;
#if !defined(_WIN32)
    /* A peer vanishing mid-write must surface as an EPIPE error, not kill
       the engine with SIGPIPE (Node does the same). SSL_write has no
       MSG_NOSIGNAL knob, so ignoring the signal is the portable half. */
    signal(SIGPIPE, SIG_IGN);
#endif
#if defined(_WIN32)
    WSADATA wsa;
    if (ready) return 0;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
#endif
    ready = 1;
    return 0;
}

static void sock_timeouts(SOCKET s)
{
#if defined(_WIN32)
    DWORD ms = MOCHITLS_IO_TIMEOUT_SEC * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms));
#else
    struct timeval tv;
    tv.tv_sec = MOCHITLS_IO_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    {
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    }
}

static SOCKET sock_connect(const char *host, int port)
{
    char port_str[16];
    struct addrinfo hints, *res = NULL, *ai;
    SOCKET s = INVALID_SOCKET;
    if (wsa_init() < 0) return INVALID_SOCKET;
    snprintf(port_str, sizeof(port_str), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (getaddrinfo(host, port_str, &hints, &res) != 0)
        return INVALID_SOCKET;
    for (ai = res; ai; ai = ai->ai_next) {
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        sock_timeouts(s);
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0)
            break;
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return s;
}

static SOCKET sock_listen(const char *host, int port)
{
    char port_str[16];
    struct addrinfo hints, *res = NULL, *ai;
    SOCKET s = INVALID_SOCKET;
    int one = 1;
    if (wsa_init() < 0) return INVALID_SOCKET;
    snprintf(port_str, sizeof(port_str), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(host && host[0] ? host : NULL, port_str, &hints, &res) != 0)
        return INVALID_SOCKET;
    for (ai = res; ai; ai = ai->ai_next) {
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
        if (bind(s, ai->ai_addr, (int)ai->ai_addrlen) == 0 &&
            listen(s, 64) == 0)
            break;
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return s;
}

/* "http/1.1,h2" -> ALPN wire format; returns malloc'd or NULL */
static unsigned char *alpn_wire(const char *csv, unsigned int *out_len)
{
    size_t len = strlen(csv), i, start = 0, pos = 0;
    unsigned char *out;
    if (!len) return NULL;
    out = (unsigned char *)malloc(len + 8);
    if (!out) return NULL;
    for (i = 0; i <= len; i++) {
        if (csv[i] == ',' || csv[i] == '\0') {
            size_t n = i - start;
            if (n == 0 || n > 255) { free(out); return NULL; }
            out[pos++] = (unsigned char)n;
            memcpy(out + pos, csv + start, n);
            pos += n;
            start = i + 1;
        }
    }
    *out_len = (unsigned int)pos;
    return out;
}

/* Server ALPN: pick the first client protocol also in our list.
   |arg| is the listen handle; its wire buffer is persistent because the
   selected-protocol out-pointer must stay valid after the callback. */
static int alpn_select_cb(SSL *ssl, const unsigned char **out,
                          unsigned char *outlen, const unsigned char *in,
                          unsigned int inlen, void *arg)
{
    MochiConn *srv = (MochiConn *)arg;
    int rc;
    (void)ssl;
    if (!srv || !srv->alpn_wire_buf)
        return SSL_TLSEXT_ERR_NOACK;
    rc = SSL_select_next_proto((unsigned char **)out, outlen,
                               srv->alpn_wire_buf, srv->alpn_wire_len,
                               in, inlen);
    return rc == OPENSSL_NPN_NEGOTIATED ? SSL_TLSEXT_ERR_OK
                                        : SSL_TLSEXT_ERR_NOACK;
}

static int is_ip_literal(const char *host)
{
    unsigned char buf[16];
    return inet_pton(AF_INET, host, buf) == 1 ||
           inet_pton(AF_INET6, host, buf) == 1;
}

/* ---------- exports ---------- */
static MBJSValue fn_tlsVersion(MBJSContext *ctx, MBJSValueConst this_val,
                               int argc, MBJSValueConst *argv)
{
    const char *v = OpenSSL_version(OPENSSL_VERSION);
    (void)this_val; (void)argc; (void)argv;
    return js_str(ctx, v, strlen(v));
}

static MBJSValue fn_tcpConnect(MBJSContext *ctx, MBJSValueConst this_val,
                               int argc, MBJSValueConst *argv)
{
    char *host;
    int port, h;
    SOCKET s;
    (void)this_val;
    if (argc < 2) return js_throw(ctx, "mochitls: tcpConnect(host, port)%s", "");
    host = js_cstr(ctx, argv[0]);
    port = (int)js_number(ctx, argv[1]);
    if (!host || port < 1 || port > 65535) {
        free(host);
        return js_throw(ctx, "mochitls: tcpConnect bad host/port%s", "");
    }
    s = sock_connect(host, port);
    if (s == INVALID_SOCKET) {
        MBJSValue e = js_throw(ctx, "mochitls: tcpConnect failed to %s", host);
        free(host);
        return e;
    }
    free(host);
    h = handle_alloc();
    if (!h) { closesocket(s); return js_throw(ctx, "mochitls: too many handles%s", ""); }
    mochitls_handles[h - 1].fd = s;
    return MBJS_NewInt32(ctx, h);
}

static MBJSValue fn_tcpServer(MBJSContext *ctx, MBJSValueConst this_val,
                              int argc, MBJSValueConst *argv)
{
    char *host = NULL;
    int port, h;
    SOCKET s;
    (void)this_val;
    if (argc < 1) return js_throw(ctx, "mochitls: tcpServer(port, host)%s", "");
    port = (int)js_number(ctx, argv[0]);
    if (argc >= 2) host = js_cstr(ctx, argv[1]);
    if (port < 0 || port > 65535) {
        free(host);
        return js_throw(ctx, "mochitls: tcpServer bad port%s", "");
    }
    s = sock_listen(host, port);
    free(host);
    if (s == INVALID_SOCKET)
        return js_throw(ctx, "mochitls: tcpServer listen failed (port in use?)%s", "");
    h = handle_alloc();
    if (!h) { closesocket(s); return js_throw(ctx, "mochitls: too many handles%s", ""); }
    mochitls_handles[h - 1].fd = s;
    mochitls_handles[h - 1].is_listen = 1;
    return MBJS_NewInt32(ctx, h);
}

static MBJSValue accept_common(MBJSContext *ctx, MBJSValueConst v, int want_tls)
{
    MochiConn *srv = handle_get(ctx, v);
    SOCKET conn;
    int h;
    if (!srv || !srv->is_listen)
        return js_throw(ctx, "mochitls: accept on non-listen handle%s", "");
    if (want_tls != srv->is_tls)
        return js_throw(ctx, "mochitls: accept kind mismatch (tls vs tcp)%s", "");
    conn = accept(srv->fd, NULL, NULL);
    if (conn == INVALID_SOCKET)
        return js_throw(ctx, "mochitls: accept failed%s", "");
    sock_timeouts(conn);
    h = handle_alloc();
    if (!h) { closesocket(conn); return js_throw(ctx, "mochitls: too many handles%s", ""); }
    mochitls_handles[h - 1].fd = conn;
    mochitls_handles[h - 1].is_tls = want_tls;
    if (want_tls) {
        SSL *ssl = SSL_new(srv->ctx);
        if (!ssl || SSL_set_fd(ssl, (int)conn) != 1 ||
            SSL_accept(ssl) != 1) {
            if (ssl) SSL_free(ssl);
            mochitls_handles[h - 1].fd = INVALID_SOCKET;
            closesocket(conn);
            mochitls_handles[h - 1].used = 0;
            return js_throw_ssl(ctx, "TLS handshake (server) failed");
        }
        mochitls_handles[h - 1].ssl = ssl;
        mochitls_handles[h - 1].verify_result = SSL_get_verify_result(ssl);
    }
    return MBJS_NewInt32(ctx, h);
}

static MBJSValue fn_tcpAccept(MBJSContext *ctx, MBJSValueConst this_val,
                              int argc, MBJSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return js_throw(ctx, "mochitls: tcpAccept(handle)%s", "");
    return accept_common(ctx, argv[0], 0);
}
static MBJSValue fn_tlsAccept(MBJSContext *ctx, MBJSValueConst this_val,
                              int argc, MBJSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return js_throw(ctx, "mochitls: tlsAccept(handle)%s", "");
    return accept_common(ctx, argv[0], 1);
}

static int mochitls_accept_all_verify_cb(int preverify_ok, X509_STORE_CTX *store)
{
    (void)preverify_ok; (void)store;
    return 1;
}

static MBJSValue fn_tlsConnect(MBJSContext *ctx, MBJSValueConst this_val,
                               int argc, MBJSValueConst *argv)
{
    char *host = NULL, *servername = NULL, *ca = NULL, *alpn = NULL;
    int port, reject = 1, h;
    SOCKET s;
    SSL_CTX *ssl_ctx = NULL;
    SSL *ssl = NULL;
    long verify;
    (void)this_val;
    if (argc < 2)
        return js_throw(ctx, "mochitls: tlsConnect(host, port, servername, caPem, rejectUnauthorized, alpnCsv)%s", "");
    host = js_cstr(ctx, argv[0]);
    port = (int)js_number(ctx, argv[1]);
    if (argc >= 3) servername = js_cstr(ctx, argv[2]);
    if (argc >= 4) ca = js_cstr(ctx, argv[3]);
    if (argc >= 5) reject = js_number(ctx, argv[4]) != 0;
    if (argc >= 6) alpn = js_cstr(ctx, argv[5]);
    if (!host || port < 1 || port > 65535) {
        free(host); free(servername); free(ca); free(alpn);
        return js_throw(ctx, "mochitls: tlsConnect bad host/port%s", "");
    }
    if (!servername || !servername[0]) {
        free(servername);
        servername = (char *)malloc(strlen(host) + 1);
        if (servername) strcpy(servername, host);
    }

    ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (!ssl_ctx) goto ssl_fail;
    SSL_CTX_set_min_proto_version(ssl_ctx, TLS1_2_VERSION);
    /* rejectUnauthorized:false still requests + records verification
       (authorized=false, verifyResult set) but must not abort the
       handshake, hence the accept-all callback in that mode only. */
    SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER,
                       reject ? NULL : mochitls_accept_all_verify_cb);
    if (ca && ca[0]) {
        X509_STORE *store = SSL_CTX_get_cert_store(ssl_ctx);
        BIO *bio = BIO_new_mem_buf(ca, -1);
        X509 *cert;
        int added = 0;
        if (!bio) goto ssl_fail;
        while ((cert = PEM_read_bio_X509(bio, NULL, NULL, NULL)) != NULL) {
            if (X509_STORE_add_cert(store, cert) == 1)
                added++;
            X509_free(cert);
        }
        BIO_free(bio);
        ERR_clear_error(); /* PEM EOF is expected */
        if (!added) {
            free(host); free(servername); free(ca); free(alpn);
            SSL_CTX_free(ssl_ctx);
            return js_throw(ctx, "mochitls: ca option contained no PEM certificate%s", "");
        }
    } else if (SSL_CTX_set_default_verify_paths(ssl_ctx) != 1) {
        goto ssl_fail;
    }

    s = sock_connect(host, port);
    if (s == INVALID_SOCKET) {
        MBJSValue e = js_throw(ctx, "mochitls: tlsConnect TCP failed to %s", host);
        free(host); free(servername); free(ca); free(alpn);
        SSL_CTX_free(ssl_ctx);
        return e;
    }
    ssl = SSL_new(ssl_ctx);
    if (!ssl) { closesocket(s); goto ssl_fail; }
    SSL_set_fd(ssl, (int)s);
    if (!is_ip_literal(servername))
        SSL_set_tlsext_host_name(ssl, servername); /* SNI */
    /* Hostname verification against SAN/CN (IP SANs included). */
    SSL_set1_host(ssl, servername);
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    if (alpn && alpn[0]) {
        unsigned int wire_len = 0;
        unsigned char *wire = alpn_wire(alpn, &wire_len);
        if (wire) {
            SSL_set_alpn_protos(ssl, wire, wire_len);
            free(wire);
        }
    }
    if (SSL_connect(ssl) != 1) {
        verify = SSL_get_verify_result(ssl);
        if (reject && verify != X509_V_OK) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "mochitls: TLS certificate rejected for %s: %s (%ld)",
                     servername, X509_verify_cert_error_string(verify), verify);
            SSL_free(ssl);
            closesocket(s);
            SSL_CTX_free(ssl_ctx);
            free(host); free(servername); free(ca); free(alpn);
            ERR_clear_error();
            rt.ThrowTypeError(ctx, "%s", msg);
            return MBJS_EXCEPTION;
        }
        SSL_free(ssl);
        closesocket(s);
        SSL_CTX_free(ssl_ctx);
        free(host); free(servername); free(ca); free(alpn);
        return js_throw_ssl(ctx, "TLS handshake (client) failed");
    }
    verify = SSL_get_verify_result(ssl);
    if (reject && verify != X509_V_OK) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "mochitls: TLS certificate rejected for %s: %s (%ld)",
                 servername, X509_verify_cert_error_string(verify), verify);
        SSL_free(ssl);
        closesocket(s);
        SSL_CTX_free(ssl_ctx);
        free(host); free(servername); free(ca); free(alpn);
        ERR_clear_error();
        rt.ThrowTypeError(ctx, "%s", msg);
        return MBJS_EXCEPTION;
    }
    free(host); free(servername); free(ca); free(alpn);
    h = handle_alloc();
    if (!h) {
        SSL_free(ssl); closesocket(s); SSL_CTX_free(ssl_ctx);
        return js_throw(ctx, "mochitls: too many handles%s", "");
    }
    mochitls_handles[h - 1].fd = s;
    mochitls_handles[h - 1].is_tls = 1;
    mochitls_handles[h - 1].ssl = ssl;
    mochitls_handles[h - 1].ctx = ssl_ctx;
    mochitls_handles[h - 1].verify_result = verify;
    return MBJS_NewInt32(ctx, h);

ssl_fail:
    free(host); free(servername); free(ca); free(alpn);
    if (ssl_ctx) SSL_CTX_free(ssl_ctx);
    return js_throw_ssl(ctx, "tlsConnect setup failed");
}

static MBJSValue fn_tlsServer(MBJSContext *ctx, MBJSValueConst this_val,
                              int argc, MBJSValueConst *argv)
{
    char *cert_pem = NULL, *key_pem = NULL, *host = NULL, *alpn = NULL;
    int port, h;
    SOCKET s;
    SSL_CTX *ssl_ctx = NULL;
    BIO *bio;
    X509 *cert = NULL;
    EVP_PKEY *key = NULL;
    (void)this_val;
    if (argc < 3)
        return js_throw(ctx, "mochitls: tlsServer(certPem, keyPem, port, host, alpnCsv)%s", "");
    cert_pem = js_cstr(ctx, argv[0]);
    key_pem = js_cstr(ctx, argv[1]);
    port = (int)js_number(ctx, argv[2]);
    if (argc >= 4) host = js_cstr(ctx, argv[3]);
    if (argc >= 5) alpn = js_cstr(ctx, argv[4]);
    if (!cert_pem || !key_pem || port < 0 || port > 65535) {
        free(cert_pem); free(key_pem); free(host); free(alpn);
        return js_throw(ctx, "mochitls: tlsServer bad cert/key/port%s", "");
    }
    ssl_ctx = SSL_CTX_new(TLS_server_method());
    if (!ssl_ctx) goto ssl_fail;
    SSL_CTX_set_min_proto_version(ssl_ctx, TLS1_2_VERSION);
    bio = BIO_new_mem_buf(cert_pem, -1);
    if (bio) {
        cert = PEM_read_bio_X509(bio, NULL, NULL, NULL);
        BIO_free(bio);
    }
    if (!cert || SSL_CTX_use_certificate(ssl_ctx, cert) != 1) {
        if (cert) X509_free(cert);
        goto ssl_fail;
    }
    /* Extra PEM certs in the same blob become chain intermediates. */
    bio = BIO_new_mem_buf(cert_pem, -1);
    if (bio) {
        X509 *extra;
        int first = 1;
        while ((extra = PEM_read_bio_X509(bio, NULL, NULL, NULL)) != NULL) {
            if (first) { first = 0; X509_free(extra); continue; }
            if (SSL_CTX_add_extra_chain_cert(ssl_ctx, extra) != 1)
                X509_free(extra);
        }
        BIO_free(bio);
        ERR_clear_error();
    }
    X509_free(cert);
    bio = BIO_new_mem_buf(key_pem, -1);
    if (bio) {
        key = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
        BIO_free(bio);
    }
    if (!key || SSL_CTX_use_PrivateKey(ssl_ctx, key) != 1 ||
        SSL_CTX_check_private_key(ssl_ctx) != 1) {
        if (key) EVP_PKEY_free(key);
        goto ssl_fail;
    }
    EVP_PKEY_free(key);
    if (alpn && alpn[0]) {
        /* The csv copy lives in the handle; the callback arg points at it,
           so set the callback after handle_alloc below. */
    }
    s = sock_listen(host, port);
    if (s == INVALID_SOCKET) {
        free(cert_pem); free(key_pem); free(host); free(alpn);
        SSL_CTX_free(ssl_ctx);
        return js_throw(ctx, "mochitls: tlsServer listen failed (port in use?)%s", "");
    }
    h = handle_alloc();
    if (!h) {
        closesocket(s); SSL_CTX_free(ssl_ctx);
        free(cert_pem); free(key_pem); free(host); free(alpn);
        return js_throw(ctx, "mochitls: too many handles%s", "");
    }
    mochitls_handles[h - 1].fd = s;
    mochitls_handles[h - 1].is_tls = 1;
    mochitls_handles[h - 1].is_listen = 1;
    mochitls_handles[h - 1].ctx = ssl_ctx;
    mochitls_handles[h - 1].alpn = alpn; /* ownership moves */
    if (alpn && alpn[0]) {
        mochitls_handles[h - 1].alpn_wire_buf =
            alpn_wire(alpn, &mochitls_handles[h - 1].alpn_wire_len);
        SSL_CTX_set_alpn_select_cb(ssl_ctx, alpn_select_cb,
                                   &mochitls_handles[h - 1]);
    }
    free(cert_pem); free(key_pem); free(host);
    return MBJS_NewInt32(ctx, h);

ssl_fail:
    free(cert_pem); free(key_pem); free(host); free(alpn);
    if (ssl_ctx) SSL_CTX_free(ssl_ctx);
    return js_throw_ssl(ctx, "tlsServer setup failed (bad cert/key PEM?)");
}

static MBJSValue fn_connReadHex(MBJSContext *ctx, MBJSValueConst this_val,
                                int argc, MBJSValueConst *argv)
{
    MochiConn *c;
    int cap = 16384, n;
    unsigned char *buf;
    char *hex;
    MBJSValue v;
    (void)this_val;
    if (argc < 1 || !(c = handle_get(ctx, argv[0])) || c->is_listen)
        return js_throw(ctx, "mochitls: connReadHex bad handle%s", "");
    if (argc >= 2) {
        int want = (int)js_number(ctx, argv[1]);
        if (want > 0 && want <= 1048576) cap = want;
    }
    buf = (unsigned char *)malloc((size_t)cap);
    if (!buf) return js_throw(ctx, "mochitls: out of memory%s", "");
    if (c->is_tls) {
        n = SSL_read(c->ssl, buf, cap);
        if (n <= 0) {
            int err = SSL_get_error(c->ssl, n);
            free(buf);
            if (err == SSL_ERROR_ZERO_RETURN || err == SSL_ERROR_SYSCALL)
                return MBJS_UNDEFINED; /* clean EOF / peer vanished */
            return js_throw_ssl(ctx, "TLS read failed");
        }
    } else {
        n = (int)recv(c->fd, (char *)buf, cap, 0);
        if (n == 0) { free(buf); return MBJS_UNDEFINED; }
        if (n < 0) {
            free(buf);
            return js_throw(ctx, "mochitls: TCP read failed (timeout?)%s", "");
        }
    }
    hex = bytes_hex(buf, (size_t)n);
    free(buf);
    if (!hex) return js_throw(ctx, "mochitls: out of memory%s", "");
    v = js_str(ctx, hex, strlen(hex));
    free(hex);
    return v;
}

static MBJSValue fn_connWriteHex(MBJSContext *ctx, MBJSValueConst this_val,
                                 int argc, MBJSValueConst *argv)
{
    MochiConn *c;
    char *hex;
    unsigned char *data;
    size_t len = 0, sent = 0;
    (void)this_val;
    if (argc < 2 || !(c = handle_get(ctx, argv[0])) || c->is_listen)
        return js_throw(ctx, "mochitls: connWriteHex bad handle%s", "");
    hex = js_cstr(ctx, argv[1]);
    if (!hex) return js_throw(ctx, "mochitls: connWriteHex bad hex%s", "");
    data = hex_bytes(hex, &len);
    free(hex);
    if (!data) return js_throw(ctx, "mochitls: connWriteHex bad hex%s", "");
    while (sent < len) {
        int n;
        if (c->is_tls)
            n = SSL_write(c->ssl, data + sent, (int)(len - sent));
        else
            n = (int)send(c->fd, (const char *)(data + sent),
                          (int)(len - sent),
#if defined(MSG_NOSIGNAL)
                          MSG_NOSIGNAL
#else
                          0
#endif
                          );
        if (n <= 0) {
            free(data);
            if (c->is_tls)
                return js_throw_ssl(ctx, "TLS write failed");
            return js_throw(ctx, "mochitls: TCP write failed%s", "");
        }
        sent += (size_t)n;
    }
    free(data);
    return MBJS_NewInt32(ctx, (int)sent);
}

static MBJSValue fn_connClose(MBJSContext *ctx, MBJSValueConst this_val,
                              int argc, MBJSValueConst *argv)
{
    MochiConn *c;
    (void)this_val;
    if (argc >= 1 && (c = handle_get(ctx, argv[0])) != NULL)
        handle_release(c);
    return MBJS_UNDEFINED;
}

static MBJSValue fn_connLocalPort(MBJSContext *ctx, MBJSValueConst this_val,
                                  int argc, MBJSValueConst *argv)
{
    MochiConn *c;
    struct sockaddr_storage addr;
#if defined(_WIN32)
    int len = sizeof(addr);
#else
    socklen_t len = sizeof(addr);
#endif
    (void)this_val;
    if (argc < 1 || !(c = handle_get(ctx, argv[0])))
        return MBJS_NewInt32(ctx, -1);
    if (getsockname(c->fd, (struct sockaddr *)&addr, &len) != 0)
        return MBJS_NewInt32(ctx, -1);
    if (addr.ss_family == AF_INET)
        return MBJS_NewInt32(ctx, ntohs(((struct sockaddr_in *)&addr)->sin_port));
    if (addr.ss_family == AF_INET6)
        return MBJS_NewInt32(ctx, ntohs(((struct sockaddr_in6 *)&addr)->sin6_port));
    return MBJS_NewInt32(ctx, -1);
}

static void json_escape(char *dst, size_t dstsz, const char *src)
{
    size_t pos = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    while (*p && pos + 7 < dstsz) {
        if (*p == '"' || *p == '\\') {
            dst[pos++] = '\\'; dst[pos++] = (char)*p;
        } else if (*p < 0x20) {
            pos += (size_t)snprintf(dst + pos, dstsz - pos, "\\u%04x", *p);
        } else {
            dst[pos++] = (char)*p;
        }
        p++;
    }
    dst[pos] = 0;
}

static MBJSValue fn_tlsInfo(MBJSContext *ctx, MBJSValueConst this_val,
                            int argc, MBJSValueConst *argv)
{
    MochiConn *c;
    char json[2048], esc1[512], esc2[512], esc3[128];
    const unsigned char *alpn = NULL;
    unsigned int alpn_len = 0;
    char alpn_str[128];
    X509 *peer;
    (void)this_val;
    if (argc < 1 || !(c = handle_get(ctx, argv[0])) || !c->is_tls || !c->ssl)
        return js_str(ctx, "{}", 2);
    SSL_get0_alpn_selected(c->ssl, &alpn, &alpn_len);
    if (alpn_len >= sizeof(alpn_str)) alpn_len = sizeof(alpn_str) - 1;
    memcpy(alpn_str, alpn, alpn_len);
    alpn_str[alpn_len] = 0;
    esc1[0] = esc2[0] = 0;
    peer = SSL_get_peer_certificate(c->ssl);
    if (peer) {
        char subj[256], iss[256];
        X509_NAME_oneline(X509_get_subject_name(peer), subj, sizeof(subj));
        X509_NAME_oneline(X509_get_issuer_name(peer), iss, sizeof(iss));
        json_escape(esc1, sizeof(esc1), subj);
        json_escape(esc2, sizeof(esc2), iss);
        X509_free(peer);
    }
    json_escape(esc3, sizeof(esc3), alpn_str);
    snprintf(json, sizeof(json),
             "{\"version\":\"%s\",\"cipher\":\"%s\",\"alpn\":\"%s\","
             "\"authorized\":%s,\"verifyResult\":%ld,"
             "\"verifyError\":\"%s\",\"peerSubject\":\"%s\","
             "\"peerIssuer\":\"%s\"}",
             SSL_get_version(c->ssl),
             SSL_get_cipher_name(c->ssl) ? SSL_get_cipher_name(c->ssl) : "",
             esc3,
             c->verify_result == X509_V_OK ? "true" : "false",
             c->verify_result,
             X509_verify_cert_error_string(c->verify_result),
             esc1, esc2);
    return js_str(ctx, json, strlen(json));
}

/* ---------- module plumbing ---------- */
static const MBJSCFunctionListEntry mochitls_tab[] = {
    MBJS_CFUNC_DEF("tlsVersion", 0, fn_tlsVersion),
    MBJS_CFUNC_DEF("tcpConnect", 2, fn_tcpConnect),
    MBJS_CFUNC_DEF("tcpServer", 2, fn_tcpServer),
    MBJS_CFUNC_DEF("tcpAccept", 1, fn_tcpAccept),
    MBJS_CFUNC_DEF("tlsConnect", 6, fn_tlsConnect),
    MBJS_CFUNC_DEF("tlsServer", 5, fn_tlsServer),
    MBJS_CFUNC_DEF("tlsAccept", 1, fn_tlsAccept),
    MBJS_CFUNC_DEF("connReadHex", 2, fn_connReadHex),
    MBJS_CFUNC_DEF("connWriteHex", 2, fn_connWriteHex),
    MBJS_CFUNC_DEF("connClose", 1, fn_connClose),
    MBJS_CFUNC_DEF("connLocalPort", 1, fn_connLocalPort),
    MBJS_CFUNC_DEF("tlsInfo", 1, fn_tlsInfo),
};
#define MOCHITLS_TAB_LEN (sizeof(mochitls_tab) / sizeof(mochitls_tab[0]))

static int mochitls_mod_init(MBJSContext *ctx, MBJSModuleDef *m)
{
    return rt.SetModuleExportList(ctx, m, mochitls_tab, (int)MOCHITLS_TAB_LEN);
}

static MBJSModuleDef *mbjs_init_module_mochitls_i(MBJSContext *ctx,
                                                  const char *name)
{
    const char *missing = mbjs_runtime_resolve(&rt);
    MBJSModuleDef *m;
    if (missing)
        return NULL;
    m = rt.NewCModule(ctx, name ? name : "mochitls", mochitls_mod_init);
    if (!m)
        return NULL;
    if (rt.AddModuleExportList(ctx, m, mochitls_tab, (int)MOCHITLS_TAB_LEN) != 0)
        return NULL;
    return m;
}

#ifndef MBJS_RUNTIME_EMBEDDED
MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx,
                                                   const char *name)
{
    return mbjs_init_module_mochitls_i(ctx, name);
}
#endif

MBJSModuleDef *mbjs_init_module_mochitls(MBJSContext *ctx, const char *name)
{
    return mbjs_init_module_mochitls_i(ctx, name ? name : "mbjs:mochitls");
}
