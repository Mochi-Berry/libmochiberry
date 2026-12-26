/* Tes loopback mbnet_portable.h: listen 127.0.0.1:0, connect, kirim/terima. */
#if !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <string.h>
#include "include/mbnet_portable.h"

int main(void) {
    struct addrinfo *res = NULL;
    mbnet_socket_t srv, cli, acc;
    struct sockaddr_storage addr;
    mbnet_socklen_t alen = (mbnet_socklen_t)sizeof(addr);
    char port[16], buf[32];
    long n;

    if (mbnet_init() != 0) { puts("FAIL init"); return 1; }
    if (mbnet_resolve("127.0.0.1", "0", SOCK_STREAM, &res) != 0) {
        puts("FAIL resolve"); return 1;
    }
    srv = mbnet_socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (srv == MBNET_INVALID_SOCKET) { puts("FAIL socket"); return 1; }
    mbnet_set_reuseaddr(srv);
    if (bind(srv, res->ai_addr, (mbnet_socklen_t)res->ai_addrlen) != 0 ||
        listen(srv, 4) != 0) { puts("FAIL bind/listen"); return 1; }
    freeaddrinfo(res); res = NULL;
    if (getsockname(srv, (struct sockaddr *)&addr, &alen) != 0) {
        puts("FAIL getsockname"); return 1;
    }
    {
        unsigned p = ntohs(((struct sockaddr_in *)&addr)->sin_port);
        snprintf(port, sizeof(port), "%u", p);
    }
    if (mbnet_resolve("127.0.0.1", port, SOCK_STREAM, &res) != 0) {
        puts("FAIL resolve2"); return 1;
    }
    cli = mbnet_socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (cli == MBNET_INVALID_SOCKET ||
        connect(cli, res->ai_addr, (mbnet_socklen_t)res->ai_addrlen) != 0) {
        puts("FAIL connect"); return 1;
    }
    freeaddrinfo(res);
    acc = mbnet_accept(srv);
    if (acc == MBNET_INVALID_SOCKET) { puts("FAIL accept"); return 1; }
    if (mbnet_send(cli, "pyaaa~", 6) != 6) { puts("FAIL send"); return 1; }
    memset(buf, 0, sizeof(buf));
    n = mbnet_recv(acc, buf, sizeof(buf) - 1);
    if (n != 6 || memcmp(buf, "pyaaa~", 6) != 0) { puts("FAIL recv"); return 1; }
    mbnet_close(acc); mbnet_close(cli); mbnet_close(srv);
    puts("PASS mbnet loopback");
    return 0;
}
