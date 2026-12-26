// Native TCP client test: DNS + connect + HTTP GET via mbjs:mochinode_net.
// No curl, no shell: getaddrinfo + socket + connect in mochinode_net.c
// (POSIX on Linux/macOS, Winsock2 on Windows).
// Direct first; if the host network forces an egress proxy (http_proxy
// env), retry through it with an absolute-form request, still over the
// same native socket. Proxy credentials are read from the environment at
// runtime and never printed.
import * as net from "mbjs:mochinode_net";
import * as std from "mbjs:std";

function httpGet(host, port, request) {
    const fd = net.tcpConnect(host, port);
    if (fd < 0) return null;
    net.httpWrite(fd, request);
    let resp = "";
    for (;;) {
        const chunk = net.httpRead(fd, 8192);
        if (chunk === undefined) break;
        resp += chunk;
    }
    net.httpClose(fd);
    return resp;
}

function b64(s) {
    const t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let out = "";
    for (let i = 0; i < s.length; i += 3) {
        const a = s.charCodeAt(i), b = s.charCodeAt(i + 1) || 0,
              c = s.charCodeAt(i + 2) || 0;
        out += t[a >> 2] + t[((a & 3) << 4) | (b >> 4)] +
               (i + 1 < s.length ? t[((b & 15) << 2) | (c >> 6)] : "=") +
               (i + 2 < s.length ? t[c & 63] : "=");
    }
    return out;
}

const host = "example.com";
let resp = httpGet(host, 80,
    "GET / HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n");
let via = "direct";
if (!resp || resp.indexOf("Example Domain") < 0) {
    const proxy = std.getenv("http_proxy") || std.getenv("HTTP_PROXY");
    if (proxy) {
        const m = proxy.match(/^https?:\/\/(?:([^:@\/]+)(?::([^@\/]*))?@)?([^:\/]+)(?::(\d+))?/);
        if (m) {
            let req = "GET http://" + host + "/ HTTP/1.0\r\nHost: " + host +
                      "\r\nConnection: close\r\n";
            if (m[1]) req += "Proxy-Authorization: Basic " +
                             b64(m[1] + ":" + (m[2] || "")) + "\r\n";
            req += "\r\n";
            resp = httpGet(m[3], m[4] ? +m[4] : 80, req);
            via = "egress proxy";
        }
    }
}
if (!resp) throw new Error("tcpConnect failed");
const status = resp.split("\r\n")[0];
const hasTitle = resp.indexOf("Example Domain") >= 0;
console.log("NET-CLIENT via", via, "status:", status,
            "body", resp.length, "bytes, Example Domain:", hasTitle);
if (status.indexOf("200") < 0 || !hasTitle)
    throw new Error("unexpected HTTP response");
console.log("NET-CLIENT PASS");
