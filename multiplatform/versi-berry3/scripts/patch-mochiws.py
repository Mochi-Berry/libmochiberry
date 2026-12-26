#!/usr/bin/env python3
"""berry3 patch for uploads mochiws_portable.c -> native/mochiws_portable.c.
Changes: TLS peer+hostname verify (MOCHIWS_CA_FILE, no verify-off),
unique opaque handle (url alone collided for duplicate connections),
open event precedes message/close. Input CRLF normalized to LF."""
import pathlib, sys
src = pathlib.Path(sys.argv[1]).read_bytes().decode().replace("\r\n", "\n")
s = src
def rep(old, new, tag):
    global s
    assert old in s, tag
    s = s.replace(old, new, 1)
rep("    char url[512];\n} wsconn;",
    "    char url[512];\n    char handle[600]; /* unique opaque handle */\n} wsconn;", "handle-field")
rep('strcmp(g_conns[i]->url, url)', 'strcmp(g_conns[i]->handle, url)', "find-handle")
helper = '''
/* berry3: verify peer + hostname by default (was verify-off).
   MOCHIWS_CA_FILE pins an explicit CA bundle; no verify-off path. */
static int ws_tls_setup(SSL_CTX **out_ctx, SSL **out_ssl, int fd,
                        const char *host, char *err, size_t errl) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) { snprintf(err, errl, "SSL_CTX_new failed"); return -1; }
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    const char *ca = getenv("MOCHIWS_CA_FILE");
    int ok = ca && *ca ? SSL_CTX_load_verify_locations(ctx, ca, NULL)
                       : SSL_CTX_set_default_verify_paths(ctx);
    if (!ok) { snprintf(err, errl, "CA load failed"); SSL_CTX_free(ctx); return -1; }
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    SSL *ssl = SSL_new(ctx);
    if (!ssl) { snprintf(err, errl, "SSL_new failed"); SSL_CTX_free(ctx); return -1; }
    SSL_set_fd(ssl, fd);
    SSL_set_tlsext_host_name(ssl, host);
    SSL_set1_host(ssl, host);
    if (SSL_connect(ssl) != 1 || SSL_get_verify_result(ssl) != X509_V_OK) {
        snprintf(err, errl, "TLS handshake/verify failed");
        SSL_free(ssl); SSL_CTX_free(ctx); return -1;
    }
    *out_ctx = ctx; *out_ssl = ssl; return 0;
}
'''
rep("static int ws_tcp_connect", helper + "\nstatic int ws_tcp_connect", "helper")
rep('''    if (tls) {
        c->ctx = SSL_CTX_new(TLS_client_method());
        if (!c->ctx) { snprintf(err, sizeof(err), "SSL_CTX_new failed"); goto fail; }
        SSL_CTX_set_verify(c->ctx, SSL_VERIFY_NONE, NULL);
        c->ssl = SSL_new(c->ctx);
        if (!c->ssl) { snprintf(err, sizeof(err), "SSL_new failed"); goto fail; }
        SSL_set_fd(c->ssl, fd);
        if (SSL_connect(c->ssl) != 1) { snprintf(err, sizeof(err), "SSL_connect failed"); goto fail; }
    }''',
    '    if (tls && ws_tls_setup(&c->ctx, &c->ssl, fd, host, err, sizeof(err)) != 0) goto fail;', "tls-ws")
rep('''    ws_register(c);
    MBJSValue h = rt.NewStringLen(ctx, url, ulen);''',
    '''    { static unsigned long seq = 0;
      snprintf(c->handle, sizeof(c->handle), "%s#%lu", url, ++seq); }
    ws_register(c);
    MBJSValue h = rt.NewStringLen(ctx, c->handle, strlen(c->handle));''', "unique-handle")
rep('''    if (tls) {
        sctx = SSL_CTX_new(TLS_client_method());
        ssl = SSL_new(sctx);
        SSL_CTX_set_verify(sctx, SSL_VERIFY_NONE, NULL);
        SSL_set_fd(ssl, fd);
        if (SSL_connect(ssl) != 1) { close(fd); SSL_free(ssl); SSL_CTX_free(sctx); rt.FreeCString(ctx, url); return rt.ThrowTypeError(ctx, "mochiws: tls failed"); }
    }''',
    '''    if (tls) {
        char terr[128] = "";
        if (ws_tls_setup(&sctx, &ssl, fd, host, terr, sizeof(terr)) != 0) {
            close(fd); rt.FreeCString(ctx, url);
            return rt.ThrowTypeError(ctx, "mochiws: %s", terr);
        }
    }''', "tls-http")
assert "SSL_VERIFY_NONE" not in s
rep('''static char *ws_poll_events(wsconn *c) {
    strbuf b = {0};
    for (;;) {''',
    '''static char *ws_poll_events(wsconn *c) {
    strbuf b = {0};
    if (!c->open_reported) { /* berry3: open precedes message/close */
        sb_putstr(&b, "{\\"type\\":\\"open\\"}");
        c->open_reported = 1;
    }
    for (;;) {''', "open-first")
rep('''    if (!c->open_reported) {
        if (b.len > 0) sb_putstr(&b, ",");
        sb_putstr(&b, "{\\"type\\":\\"open\\"}");
        c->open_reported = 1;
    }
''', "", "trailing-open")
s = s.replace('if (c->open_reported && b.len > 0) sb_putstr(&b, ",");',
              'if (b.len > 0) sb_putstr(&b, ",");')
pathlib.Path(sys.argv[2]).write_text(s)
print("patched", len(s), "bytes ->", sys.argv[2])
