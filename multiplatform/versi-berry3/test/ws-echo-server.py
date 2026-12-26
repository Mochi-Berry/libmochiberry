#!/usr/bin/env python3
"""Minimal RFC6455 echo server (test fixture only).
Usage: ws-echo-server.py PORT [cert key]  -- prints READY, echoes text/binary,
answers ping with pong, close with close. Also serves plain HTTP GET /health
on the same port when the request is not an upgrade (httpGet test)."""
import base64, hashlib, socket, ssl, struct, sys, threading

PORT = int(sys.argv[1])
CTX = None
if len(sys.argv) > 3:
    CTX = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    CTX.load_cert_chain(sys.argv[2], sys.argv[3])

def recv_exact(c, n):
    buf = b""
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            raise ConnectionError("eof")
        buf += d
    return buf

def send_frame(c, opcode, payload):
    hdr = bytes([0x80 | opcode])
    n = len(payload)
    if n <= 125:
        hdr += bytes([n])
    elif n <= 0xFFFF:
        hdr += bytes([126]) + struct.pack(">H", n)
    else:
        hdr += bytes([127]) + struct.pack(">Q", n)
    c.sendall(hdr + payload)

def handle(c):
    try:
        if CTX:
            c = CTX.wrap_socket(c, server_side=True)
        req = b""
        while b"\r\n\r\n" not in req:
            d = c.recv(4096)
            if not d:
                return
            req += d
        head = req.decode("latin1")
        if "upgrade: websocket" not in head.lower():
            body = b"berry3-http-ok"
            c.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: " +
                      str(len(body)).encode() + b"\r\nConnection: close\r\n\r\n" + body)
            return
        key = [l.split(":", 1)[1].strip() for l in head.split("\r\n")
               if l.lower().startswith("sec-websocket-key:")][0]
        accept = base64.b64encode(hashlib.sha1(
            (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        c.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                   "Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept +
                   "\r\n\r\n").encode())
        while True:
            b0, b1 = recv_exact(c, 2)
            opcode, masked, ln = b0 & 0x0F, b1 & 0x80, b1 & 0x7F
            if ln == 126:
                ln = struct.unpack(">H", recv_exact(c, 2))[0]
            elif ln == 127:
                ln = struct.unpack(">Q", recv_exact(c, 8))[0]
            mask = recv_exact(c, 4) if masked else b"\0" * 4
            payload = bytes(x ^ mask[i & 3] for i, x in enumerate(recv_exact(c, ln)))
            if opcode == 0x8:
                send_frame(c, 0x8, payload[:2] or b"\x03\xe8")
                return
            if opcode == 0x9:
                send_frame(c, 0xA, payload)
            elif opcode in (0x1, 0x2):
                send_frame(c, opcode, payload)
    except Exception:
        pass
    finally:
        try:
            c.close()
        except Exception:
            pass

srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", PORT))
srv.listen(16)
print("READY", PORT, flush=True)
while True:
    conn, _ = srv.accept()
    threading.Thread(target=handle, args=(conn,), daemon=True).start()
