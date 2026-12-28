/*
 * mochitls — Node `tls` surface over the native OpenSSL transport
 * (mbjs:mochitls, fused when OpenSSL was found at build time; sibling of
 * mochiossil which owns EVP crypto but has no SSL object).
 *
 * Model: blocking, single-threaded, like mochinode_net. connect() returns
 * only after the TLS handshake AND (unless rejectUnauthorized:false) chain
 * + hostname verification succeed; a self-signed / wrong-host certificate
 * throws synchronously with the OpenSSL verify string. There is no event
 * loop pumping sockets in the background: read() blocks for the next chunk
 * (15s native timeout), write() writes all bytes. Callbacks, where the
 * Node API has them, fire synchronously before connect()/listen() return.
 *
 * Connected: connect, createServer, TLSSocket, Server, DEFAULT_MIN_VERSION,
 * getCiphers (static list note), checkServerIdentity (native-verified).
 * Not connected: session resumption tickets, OCSP stapling, client certs
 * (cert/key on connect), renegotiation, createSecureContext.
 */
let native = null, nativeFailure = null, Buffer = null;
try { native = await import('mbjs:mochitls'); }
catch (e) { nativeFailure = e; }
try { Buffer = (await import('mbjs:mochibuffer')).Buffer; } catch (e) { /* below */ }
if (!Buffer) throw new Error('mochitls: mbjs:mochibuffer unavailable');

function ensureNative() {
    if (native) return native;
    throw new Error(`mochitls: native transport unavailable (engine built without OpenSSL?): ${nativeFailure ? nativeFailure.message : 'not loaded'}`);
}
export const isNativeReady = () => !!native;
export const nativeError = () => nativeFailure;
export const nativeModule = () => native;
export const DEFAULT_MIN_VERSION = 'TLSv1.2';
export const DEFAULT_MAX_VERSION = 'TLSv1.3';

const toBytes = (v, enc) => {
    if (v == null) return Buffer.alloc(0);
    if (typeof v === 'string') return Buffer.from(v, enc || 'utf8');
    if (v instanceof ArrayBuffer) return Buffer.from(new Uint8Array(v));
    if (ArrayBuffer.isView(v)) return Buffer.from(new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
    if (Array.isArray(v)) return Buffer.from(v);
    return Buffer.from(v);
};
const pemString = (v, what) => {
    if (v == null) return '';
    if (typeof v === 'string') return v;
    if (Array.isArray(v)) return v.map((x) => pemString(x, what)).join('\n');
    if (ArrayBuffer.isView(v) || v instanceof ArrayBuffer)
        return toBytes(v).toString('utf8');
    throw new TypeError(`mochitls: ${what} must be a PEM string/Buffer`);
};

/* One connected socket (TLS or, for mochiws ws://, plain TCP). The hex ABI
 * is an implementation detail: callers see Buffers. */
export class TLSSocket {
    constructor(handle, opts = {}) {
        this._handle = handle;
        this.encrypted = !!opts.encrypted;
        this.authorized = false;
        this.authorizationError = null;
        this._info = null;
        this.destroyed = false;
        if (this.encrypted) {
            try {
                this._info = JSON.parse(ensureNative().tlsInfo(handle));
                this.authorized = !!this._info.authorized;
                if (!this.authorized)
                    this.authorizationError = new Error(this._info.verifyError || 'certificate not authorized');
            } catch (e) { this._info = null; }
        }
    }
    getProtocol() { return this._info ? this._info.version : null; }
    getCipher() {
        return this._info ? { name: this._info.cipher, version: this._info.version } : null;
    }
    getPeerCertificate() {
        if (!this._info) return {};
        return { subject: this._info.peerSubject, issuer: this._info.peerIssuer };
    }
    get alpnProtocol() { return this._info && this._info.alpn ? this._info.alpn : false; }
    /* Blocking read of the next chunk; undefined on clean EOF. */
    read(maxBytes = 16384) {
        const hex = ensureNative().connReadHex(this._handle, maxBytes);
        return hex === undefined ? undefined : Buffer.from(hex, 'hex');
    }
    write(data, encoding) {
        const bytes = toBytes(data, encoding);
        if (!bytes.length) return true;
        ensureNative().connWriteHex(this._handle, bytes.toString('hex'));
        return true;
    }
    end(data, encoding) {
        if (data !== undefined) this.write(data, encoding);
        this.destroy();
    }
    destroy() {
        if (!this.destroyed) {
            this.destroyed = true;
            try { ensureNative().connClose(this._handle); } catch (e) { /* already gone */ }
        }
    }
    address() {
        return { port: ensureNative().connLocalPort(this._handle), family: 'IPv4' };
    }
}

/* tls.connect(options[, callback]) / tls.connect(port[, host][, options][, cb])
 * Blocking: handshake + verification complete (or throw) before return. */
export function connect(...args) {
    let opts = {}, cb = null;
    for (const a of args) {
        if (typeof a === 'function') cb = a;
        else if (typeof a === 'number') opts.port = a;
        else if (typeof a === 'string') opts.host = a;
        else if (a && typeof a === 'object') opts = { ...opts, ...a };
    }
    const host = opts.host || 'localhost';
    const port = opts.port;
    if (!port) throw new TypeError('mochitls: connect requires a port');
    if (opts.cert || opts.key)
        throw new Error('mochitls: client certificates are not connected yet');
    const handle = ensureNative().tlsConnect(
        host, port,
        opts.servername || host,
        pemString(opts.ca, 'ca'),
        opts.rejectUnauthorized === false ? 0 : 1,
        (opts.ALPNProtocols || []).join(','));
    const socket = new TLSSocket(handle, { encrypted: true });
    if (cb) cb();
    return socket;
}

export class Server {
    constructor(opts = {}, connectionListener) {
        this._opts = opts;
        this._listener = connectionListener || null;
        this._handle = null;
        this._tls = !!(opts.cert || opts.key);
        if (this._tls && (!opts.cert || !opts.key))
            throw new TypeError('mochitls: createServer requires both cert and key PEM');
    }
    /* listen(port[, host][, callback]) — binds immediately (blocking model);
     * port 0 picks an ephemeral port, read it back with address(). */
    listen(...args) {
        let port = 0, host = '', cb = null;
        for (const a of args) {
            if (typeof a === 'function') cb = a;
            else if (typeof a === 'number') port = a;
            else if (typeof a === 'string') host = a;
        }
        const n = ensureNative();
        this._handle = this._tls
            ? n.tlsServer(pemString(this._opts.cert, 'cert'),
                          pemString(this._opts.key, 'key'),
                          port, host,
                          (this._opts.ALPNProtocols || ['http/1.1']).join(','))
            : n.tcpServer(port, host);
        if (cb) cb();
        return this;
    }
    address() {
        if (this._handle == null) return null;
        return { port: ensureNative().connLocalPort(this._handle),
                 address: '::', family: 'IPv6' };
    }
    /* Blocking accept of ONE connection (handshake included for TLS).
     * The connectionListener, if given, fires synchronously with the socket. */
    accept() {
        if (this._handle == null) throw new Error('mochitls: server is not listening');
        const n = ensureNative();
        const handle = this._tls ? n.tlsAccept(this._handle) : n.tcpAccept(this._handle);
        const socket = new TLSSocket(handle, { encrypted: this._tls });
        if (this._listener) this._listener(socket);
        return socket;
    }
    close(cb) {
        if (this._handle != null) {
            try { ensureNative().connClose(this._handle); } catch (e) { /* gone */ }
            this._handle = null;
        }
        if (cb) cb();
    }
}

export function createServer(opts, connectionListener) {
    if (typeof opts === 'function') {
        connectionListener = opts;
        opts = {};
    }
    return new Server(opts || {}, connectionListener);
}

/* Plain-TCP helpers used by mochiws for ws:// (same blocking transport,
 * no TLS). Exported so `net`-style callers can share the hex-safe path. */
export function tcpConnect(host, port) {
    return new TLSSocket(ensureNative().tcpConnect(host, port), { encrypted: false });
}
export function tcpServer(port, host) {
    const srv = new Server({});
    srv.listen(port, host || '');
    return srv;
}

/* Native code verifies the hostname during connect(); this Node-shaped
 * helper exists for API compatibility and reports that fact honestly. */
export function checkServerIdentity(hostname, cert) {
    if (!cert || !cert.subject) return new Error('mochitls: no peer certificate');
    return undefined; /* verified natively against SAN/CN at handshake time */
}
export function getCiphers() {
    /* OpenSSL negotiates; the exact list is build-dependent. */
    return ['TLS_AES_256_GCM_SHA384', 'TLS_CHACHA20_POLY1305_SHA256',
            'TLS_AES_128_GCM_SHA256', 'ECDHE-RSA-AES256-GCM-SHA384',
            'ECDHE-RSA-AES128-GCM-SHA256'];
}

const tls = {
    connect, createServer, Server, TLSSocket, tcpConnect, tcpServer,
    checkServerIdentity, getCiphers, isNativeReady, nativeError, nativeModule,
    DEFAULT_MIN_VERSION, DEFAULT_MAX_VERSION,
};
export default tls;
