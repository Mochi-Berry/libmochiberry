/*
 * mochiws — the `ws` package surface (WebSocket client + server, RFC 6455)
 * over the mochitls blocking transport: ws:// is plain TCP, wss:// is TLS
 * with the same verification rules as tls.connect (self-signed rejected
 * unless rejectUnauthorized:false / ca given).
 *
 * Model: blocking, single-threaded, like the rest of the mochinode stack.
 * `new WebSocket(url)` returns after the upgrade handshake (or throws);
 * recv() blocks for the next message; WebSocketServer.accept() blocks for
 * the next client. No background event loop: onmessage handlers, if set,
 * are invoked from recv() — call recv() in a loop (see README).
 *
 * Connected: client + server handshake (Sec-WebSocket-Accept verified),
 * text/binary frames, 125/126/127 lengths, fragmentation reassembly,
 * client masking (server rejects unmasked client frames), ping->pong,
 * close handshake with code/reason, subprotocol selection, maxPayload.
 * Not connected: permessage-deflate, HTTP server sharing (noServer),
 * verifyClient hooks, async event emission.
 */
import tls, { tcpConnect, tcpServer } from '../../mochitls/src/index.js';

let ossil = null, Buffer = null;
try { ossil = await import('mbjs:mochiossil'); } catch (e) { /* checked below */ }
try { Buffer = (await import('mbjs:mochibuffer')).Buffer; } catch (e) { /* below */ }
if (!Buffer) throw new Error('mochiws: mbjs:mochibuffer unavailable');
if (!ossil) throw new Error('mochiws: native mochiossil unavailable (engine built without OpenSSL?)');

const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
const OP = { CONTINUATION: 0, TEXT: 1, BINARY: 2, CLOSE: 8, PING: 9, PONG: 10 };
const DEFAULT_MAX_PAYLOAD = 16 * 1024 * 1024;

const acceptFor = (key) =>
    Buffer.from(ossil.sha1Hex(Buffer.from(key + GUID, 'utf8').toString('hex')), 'hex')
        .toString('base64');
const randomKey = () => Buffer.from(ossil.randomHex(16), 'hex').toString('base64');
const randomMask = () => Buffer.from(ossil.randomHex(4), 'hex');

/* Buffered byte reader over a blocking TLSSocket. */
class Reader {
    constructor(socket) {
        this.socket = socket;
        this.buf = Buffer.alloc(0);
    }
    _fill(min) {
        while (this.buf.length < min) {
            const chunk = this.socket.read(16384);
            if (chunk === undefined) return false; /* EOF */
            this.buf = Buffer.concat([this.buf, chunk]);
        }
        return true;
    }
    readExact(n) {
        if (!this._fill(n)) return null;
        const out = this.buf.subarray(0, n);
        this.buf = Buffer.from(this.buf.subarray(n));
        return Buffer.from(out);
    }
    /* Read through the first \r\n\r\n (HTTP upgrade headers). */
    readHeaders(maxBytes = 65536) {
        for (;;) {
            const idx = this.buf.indexOf('\r\n\r\n');
            if (idx >= 0) {
                const head = this.buf.subarray(0, idx).toString('utf8');
                this.buf = Buffer.from(this.buf.subarray(idx + 4));
                return head;
            }
            if (this.buf.length > maxBytes)
                throw new Error('mochiws: HTTP headers too large');
            const chunk = this.socket.read(16384);
            if (chunk === undefined)
                throw new Error('mochiws: connection closed during handshake');
            this.buf = Buffer.concat([this.buf, chunk]);
        }
    }
}

function parseHeaders(head) {
    const lines = head.split('\r\n');
    const map = {};
    for (let i = 1; i < lines.length; i++) {
        const c = lines[i].indexOf(':');
        if (c > 0)
            map[lines[i].slice(0, c).trim().toLowerCase()] =
                lines[i].slice(c + 1).trim();
    }
    return { firstLine: lines[0], headers: map };
}

function encodeFrame(opcode, payload, mask) {
    const len = payload.length;
    let head;
    if (len < 126) {
        head = Buffer.alloc(2);
        head[1] = len;
    } else if (len <= 0xffff) {
        head = Buffer.alloc(4);
        head[1] = 126;
        head.writeUInt16BE(len, 2);
    } else {
        head = Buffer.alloc(10);
        head[1] = 127;
        head.writeUInt32BE(Math.floor(len / 0x100000000), 2);
        head.writeUInt32BE(len >>> 0, 6);
    }
    head[0] = 0x80 | opcode;
    if (!mask) return Buffer.concat([head, payload]);
    head[1] |= 0x80;
    const masked = Buffer.from(payload);
    for (let i = 0; i < masked.length; i++) masked[i] ^= mask[i & 3];
    return Buffer.concat([head, mask, masked]);
}

export class WebSocket {
    static CONNECTING = 0;
    static OPEN = 1;
    static CLOSING = 2;
    static CLOSED = 3;

    /* Client: new WebSocket(url[, protocols][, options])
     * options: { rejectUnauthorized, ca, servername, headers, maxPayload }
     * Server side: constructed internally by WebSocketServer.accept(). */
    constructor(url, protocols, options) {
        if (url && typeof url === 'object' && url._serverSocket) {
            this._init(url._serverSocket, true, url);
            return;
        }
        if (protocols && !Array.isArray(protocols) && typeof protocols === 'object') {
            options = protocols;
            protocols = undefined;
        }
        options = options || {};
        const m = String(url).match(/^(wss?):\/\/([^\/:?#]+)(?::(\d+))?(\/[^#]*)?$/);
        if (!m) throw new TypeError(`mochiws: invalid WebSocket URL: ${url}`);
        const secure = m[1] === 'wss';
        const host = m[2];
        const port = m[3] ? +m[3] : (secure ? 443 : 80);
        const path = m[4] || '/';
        this.url = String(url);
        this._maxPayload = options.maxPayload || DEFAULT_MAX_PAYLOAD;

        const socket = secure
            ? tls.connect({ host, port, servername: options.servername || host,
                            ca: options.ca,
                            rejectUnauthorized: options.rejectUnauthorized })
            : tcpConnect(host, port);
        this._init(socket, false, options);
        try {
            const key = randomKey();
            let req = `GET ${path} HTTP/1.1\r\nHost: ${host}:${port}\r\n` +
                'Upgrade: websocket\r\nConnection: Upgrade\r\n' +
                `Sec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n`;
            if (protocols && protocols.length)
                req += `Sec-WebSocket-Protocol: ${protocols.join(', ')}\r\n`;
            for (const [k, v] of Object.entries(options.headers || {}))
                req += `${k}: ${v}\r\n`;
            req += '\r\n';
            socket.write(req);
            const { firstLine, headers } = parseHeaders(this._reader.readHeaders());
            if (!/^HTTP\/1\.1 101/.test(firstLine))
                throw new Error(`mochiws: upgrade rejected: ${firstLine}`);
            if (headers['sec-websocket-accept'] !== acceptFor(key))
                throw new Error('mochiws: bad Sec-WebSocket-Accept from server');
            this.protocol = headers['sec-websocket-protocol'] || '';
            this.readyState = WebSocket.OPEN;
        } catch (e) {
            socket.destroy();
            this.readyState = WebSocket.CLOSED;
            throw e;
        }
    }

    _init(socket, isServer, opts) {
        this._socket = socket;
        this._reader = new Reader(socket);
        this._isServer = isServer;
        this._maxPayload = (opts && opts.maxPayload) || DEFAULT_MAX_PAYLOAD;
        this.readyState = WebSocket.CONNECTING;
        this.protocol = (opts && opts.protocol) || '';
        this.onmessage = null;
        this.onclose = null;
        this.onerror = null;
        this._closeSent = false;
        this._closeReceived = null;
    }

    get encrypted() { return this._socket.encrypted; }
    get authorized() { return this._socket.authorized; }
    getProtocol() { return this._socket.getProtocol(); }
    getCipher() { return this._socket.getCipher(); }

    _sendFrame(opcode, payload) {
        if (this.readyState !== WebSocket.OPEN && opcode !== OP.CLOSE)
            throw new Error('mochiws: WebSocket is not open');
        this._socket.write(encodeFrame(opcode, payload,
                                       this._isServer ? null : randomMask()));
    }

    send(data) {
        if (typeof data === 'string')
            this._sendFrame(OP.TEXT, Buffer.from(data, 'utf8'));
        else if (ArrayBuffer.isView(data) || data instanceof ArrayBuffer)
            this._sendFrame(OP.BINARY,
                Buffer.from(data instanceof ArrayBuffer
                    ? new Uint8Array(data)
                    : new Uint8Array(data.buffer, data.byteOffset, data.byteLength)));
        else
            throw new TypeError('mochiws: send expects string or binary data');
    }

    ping(data) {
        this._sendFrame(OP.PING, data ? Buffer.from(String(data), 'utf8') : Buffer.alloc(0));
    }

    /* Blocking receive of the next complete message.
     * Returns { data: string|Buffer, isBinary } or null when the peer
     * closed (see closeCode/closeReason). Ping is answered with pong and
     * skipped. onmessage, if set, fires before returning. */
    recv() {
        let fragOpcode = -1;
        let fragParts = [];
        let fragLen = 0;
        for (;;) {
            const head = this._reader.readExact(2);
            if (!head) { /* EOF without close frame */
                this.readyState = WebSocket.CLOSED;
                this.closeCode = this.closeCode ?? 1006;
                this.closeReason = this.closeReason ?? '';
                if (this.onclose) this.onclose({ code: this.closeCode, reason: this.closeReason });
                return null;
            }
            const fin = (head[0] & 0x80) !== 0;
            const rsv = head[0] & 0x70;
            const opcode = head[0] & 0x0f;
            const masked = (head[1] & 0x80) !== 0;
            let len = head[1] & 0x7f;
            if (rsv) throw new Error('mochiws: RSV bits set without negotiated extension');
            if (len === 126) {
                const ext = this._reader.readExact(2);
                if (!ext) throw new Error('mochiws: truncated frame');
                len = ext.readUInt16BE(0);
            } else if (len === 127) {
                const ext = this._reader.readExact(8);
                if (!ext) throw new Error('mochiws: truncated frame');
                const hi = ext.readUInt32BE(0);
                if (hi !== 0) throw new Error('mochiws: frame too large');
                len = ext.readUInt32BE(4);
            }
            if (len > this._maxPayload)
                throw new Error(`mochiws: payload ${len} exceeds maxPayload ${this._maxPayload}`);
            if (this._isServer && !masked && opcode !== OP.CLOSE)
                throw new Error('mochiws: unmasked client frame (RFC 6455 5.1)');
            const maskKey = masked ? this._reader.readExact(4) : null;
            if (masked && !maskKey) throw new Error('mochiws: truncated frame');
            let payload = len ? this._reader.readExact(len) : Buffer.alloc(0);
            if (!payload) throw new Error('mochiws: truncated frame');
            if (maskKey)
                for (let i = 0; i < payload.length; i++) payload[i] ^= maskKey[i & 3];

            if (opcode === OP.PING) {
                this._sendFrame(OP.PONG, payload);
                continue;
            }
            if (opcode === OP.PONG) continue;
            if (opcode === OP.CLOSE) {
                this.closeCode = payload.length >= 2 ? payload.readUInt16BE(0) : 1005;
                this.closeReason = payload.length > 2 ? payload.subarray(2).toString('utf8') : '';
                if (!this._closeSent) {
                    this._closeSent = true;
                    try { this._sendFrame(OP.CLOSE, payload); } catch (e) { /* peer gone */ }
                }
                this.readyState = WebSocket.CLOSED;
                this._socket.destroy();
                if (this.onclose) this.onclose({ code: this.closeCode, reason: this.closeReason });
                return null;
            }
            if (opcode === OP.TEXT || opcode === OP.BINARY) {
                if (fragOpcode !== -1)
                    throw new Error('mochiws: new message before fragmented one finished');
                fragOpcode = opcode;
            } else if (opcode !== OP.CONTINUATION) {
                throw new Error(`mochiws: unknown opcode ${opcode}`);
            } else if (fragOpcode === -1) {
                throw new Error('mochiws: continuation without start frame');
            }
            fragParts.push(payload);
            fragLen += payload.length;
            if (fragLen > this._maxPayload)
                throw new Error('mochiws: fragmented message exceeds maxPayload');
            if (!fin) continue;
            const full = Buffer.concat(fragParts);
            const isBinary = fragOpcode === OP.BINARY;
            const msg = { data: isBinary ? full : full.toString('utf8'), isBinary };
            if (this.onmessage) this.onmessage(msg);
            return msg;
        }
    }

    close(code = 1000, reason = '') {
        if (this.readyState === WebSocket.CLOSED) return;
        this.readyState = WebSocket.CLOSING;
        if (!this._closeSent) {
            this._closeSent = true;
            const r = Buffer.from(String(reason), 'utf8').subarray(0, 123);
            const payload = Buffer.alloc(2 + r.length);
            payload.writeUInt16BE(code, 0);
            r.copy(payload, 2);
            try {
                this._socket.write(encodeFrame(OP.CLOSE, payload,
                                               this._isServer ? null : randomMask()));
            } catch (e) { /* peer already gone */ }
        }
        /* Drain until the peer's close echo / EOF, bounded by native timeout
         * only if the peer stays silent; a well-behaved peer echoes at once. */
        try {
            if (this.closeCode === undefined) this.recv();
        } catch (e) { /* timeout/reset while closing is not fatal */ }
        this.readyState = WebSocket.CLOSED;
        this._socket.destroy();
    }

    terminate() {
        this.readyState = WebSocket.CLOSED;
        this._socket.destroy();
    }
}

export class WebSocketServer {
    /* new WebSocketServer({ port, host, cert, key, maxPayload,
     *                       handleProtocols }) — cert+key makes it wss://.
     * Binds immediately; port 0 = ephemeral (read address().port). */
    constructor(options = {}) {
        this._opts = options;
        this._maxPayload = options.maxPayload || DEFAULT_MAX_PAYLOAD;
        this._server = (options.cert || options.key)
            ? tls.createServer({ cert: options.cert, key: options.key })
            : null;
        if (this._server) this._server.listen(options.port || 0, options.host || '');
        else this._server = tcpServer(options.port || 0, options.host || '');
    }
    address() { return this._server.address(); }

    /* Blocking accept of ONE client, upgrade handshake included. */
    accept() {
        const socket = this._server.accept();
        const ws = new WebSocket({ _serverSocket: socket,
                                   maxPayload: this._maxPayload });
        try {
            const { firstLine, headers } = parseHeaders(ws._reader.readHeaders());
            if (!/^GET /.test(firstLine) ||
                (headers['upgrade'] || '').toLowerCase() !== 'websocket' ||
                !headers['sec-websocket-key'])
                throw new Error(`mochiws: bad upgrade request: ${firstLine}`);
            let protocol = '';
            const offered = (headers['sec-websocket-protocol'] || '')
                .split(',').map((s) => s.trim()).filter(Boolean);
            if (offered.length) {
                protocol = this._opts.handleProtocols
                    ? (this._opts.handleProtocols(offered) || '')
                    : offered[0];
            }
            let resp = 'HTTP/1.1 101 Switching Protocols\r\n' +
                'Upgrade: websocket\r\nConnection: Upgrade\r\n' +
                `Sec-WebSocket-Accept: ${acceptFor(headers['sec-websocket-key'])}\r\n`;
            if (protocol) resp += `Sec-WebSocket-Protocol: ${protocol}\r\n`;
            resp += '\r\n';
            socket.write(resp);
            ws.protocol = protocol;
            ws.readyState = WebSocket.OPEN;
            return ws;
        } catch (e) {
            socket.destroy();
            throw e;
        }
    }

    /* Accept one client and echo every message until it closes. */
    serveEchoOnce() {
        const ws = this.accept();
        for (;;) {
            const msg = ws.recv();
            if (msg === null) break;
            ws.send(msg.data);
        }
        return ws;
    }

    close(cb) { this._server.close(cb); }
}

export const Server = WebSocketServer;
const ws = { WebSocket, WebSocketServer, Server };
export default WebSocket;
