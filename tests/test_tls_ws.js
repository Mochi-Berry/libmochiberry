/* tests/test_tls_ws.js — mochitls (Node tls) + mochiws (ws) over the native
 * OpenSSL transport, plus the mochi_modules resolver.
 * Run from repo root:  ./build-tlsws/mbjs -m tests/test_tls_ws.js
 *
 * Blocking model => servers run as subprocesses of this same file
 * (server-tls / server-ws / server-wss modes), each on an ephemeral port
 * written to a port file. A self-signed cert (SAN localhost/127.0.0.1) is
 * generated at runtime with the openssl CLI into a temp dir; no private
 * key is committed. The same cert doubles as the CA for the accept cases.
 */
import * as os from 'mbjs:os';
import * as std from 'mbjs:std';
import { Buffer } from 'mbjs:mochibuffer';

const mode = scriptArgs[1] || 'main';
const readFile = (p) => std.loadFile(p);
function writeFile(p, s) {
    const f = std.open(p, 'w');
    f.puts(s);
    f.close();
}

/* ---------------- server modes ---------------- */
if (mode.startsWith('server-')) {
    const [, certPath, keyPath, portFile, attemptsStr] = scriptArgs.slice(1);
    const attempts = +attemptsStr;
    if (mode === 'server-tls') {
        const tls = (await import('tls')).default;
        const srv = tls.createServer({ cert: readFile(certPath), key: readFile(keyPath),
                                       ALPNProtocols: ['http/1.1'] });
        srv.listen(0, '127.0.0.1');
        writeFile(portFile, String(srv.address().port));
        for (let i = 0; i < attempts; i++) {
            try {
                const sock = srv.accept(); /* handshake; throws if client aborts */
                const data = sock.read();
                if (data) sock.write(data); /* echo */
                sock.destroy();
            } catch (e) {
                console.log('server-tls: handshake attempt rejected:', e.message);
            }
        }
        srv.close();
    } else {
        const { WebSocketServer } = await import('ws');
        const secure = mode === 'server-wss';
        const wss = new WebSocketServer(secure
            ? { port: 0, host: '127.0.0.1', cert: readFile(certPath), key: readFile(keyPath) }
            : { port: 0, host: '127.0.0.1' });
        writeFile(portFile, String(wss.address().port));
        for (let i = 0; i < attempts; i++) {
            try {
                const ws = wss.accept();
                for (;;) {
                    const msg = ws.recv();
                    if (msg === null) break;
                    ws.send(msg.data); /* echo text/binary verbatim */
                }
            } catch (e) {
                console.log(mode + ': connection rejected:', e.message);
            }
        }
        wss.close();
    }
    std.exit(0);
}

/* ---------------- main / client ---------------- */
let pass = 0, fail = 0;
function check(name, got, want) {
    const ok = got === want;
    console.log((ok ? 'PASS ' : 'FAIL ') + name +
                (ok ? '' : ` got=${got} want=${want}`));
    ok ? pass++ : fail++;
}
function checkThrows(name, fn, pattern) {
    try {
        fn();
        check(name, 'no-throw', 'throw');
    } catch (e) {
        const ok = !pattern || pattern.test(e.message);
        console.log((ok ? 'PASS ' : 'FAIL ') + name + ' threw: ' + e.message);
        ok ? pass++ : fail++;
    }
}

/* resolver: mochi_modules/ + node: prefix + @mochi faces */
const tlsMod = await import('tls');
const nodeTls = await import('node:tls');
const mochitls = await import('mochitls');
const atTls = await import('@mochi/tls');
const wsMod = await import('ws');
const mochiws = await import('mochiws');
const atWs = await import('@mochi/ws');
const nodeCrypto = await import('node:crypto');
check('resolver tls', typeof tlsMod.connect, 'function');
check('resolver node:tls', typeof nodeTls.connect, 'function');
check('resolver mochitls native ready', mochitls.isNativeReady(), true);
check('resolver @mochi/tls', typeof atTls.createServer, 'function');
check('resolver ws->mochiws', typeof wsMod.WebSocket, 'function');
check('resolver mochiws', typeof mochiws.WebSocketServer, 'function');
check('resolver @mochi/ws', typeof atWs.WebSocket, 'function');
check('resolver node:crypto (node: strip)', typeof nodeCrypto.createHash, 'function');

const tls = tlsMod.default;
const { WebSocket } = wsMod;

/* self-signed cert at runtime (SAN localhost + 127.0.0.1) */
const tmpRet = os.mkdtemp('/tmp/mochitls-test-XXXXXX');
const tmp = Array.isArray(tmpRet) ? tmpRet[0] : tmpRet;
const certPath = tmp + '/cert.pem', keyPath = tmp + '/key.pem';
const rc = os.exec(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                    '-keyout', keyPath, '-out', certPath, '-days', '2',
                    '-subj', '/CN=localhost',
                    '-addext', 'subjectAltName=DNS:localhost,IP:127.0.0.1'],
                   { block: true, usePath: true });
check('openssl cert generated', rc, 0);
const certPem = readFile(certPath);

function spawnServer(serverMode, attempts) {
    const portFile = `${tmp}/${serverMode}.port`;
    const pid = os.exec([os.exePath(), '-m', scriptArgs[0], serverMode,
                         certPath, keyPath, portFile, String(attempts)],
                        { block: false, usePath: false });
    for (let i = 0; i < 200; i++) {
        const st = os.stat(portFile);
        if (st && st[1] === 0) {
            const port = +readFile(portFile);
            if (port > 0) return { pid, port };
        }
        os.sleep(50);
    }
    throw new Error('server ' + serverMode + ' did not start');
}
function reap(pid) {
    const [wpid, status] = os.waitpid(pid, 0);
    return status;
}

/* ---- TLS handshake + echo, self-signed rejection, wrong host ---- */
{
    const { pid, port } = spawnServer('server-tls', 3);
    const sock = tls.connect({ host: '127.0.0.1', port, servername: 'localhost',
                               ca: certPem, ALPNProtocols: ['http/1.1'] });
    check('tls authorized with ca', sock.authorized, true);
    check('tls protocol', /^TLSv1\.[23]$/.test(sock.getProtocol()), true);
    check('tls cipher present', typeof sock.getCipher().name, 'string');
    check('tls alpn', sock.alpnProtocol, 'http/1.1');
    const payload = Buffer.from(Array.from({ length: 256 }, (_, i) => i));
    sock.write(payload);
    const echoed = sock.read();
    check('tls binary echo 0..255', echoed && echoed.equals(payload), true);
    sock.destroy();

    checkThrows('tls self-signed rejected (no ca)', () =>
        tls.connect({ host: '127.0.0.1', port, servername: 'localhost' }),
        /self-signed|self signed|unable to verify|certificate/i);
    checkThrows('tls wrong hostname rejected (ca ok)', () =>
        tls.connect({ host: '127.0.0.1', port, servername: 'wrong.example',
                      ca: certPem }),
        /hostname|certificate|verify/i);
    check('tls server exit', reap(pid), 0);
}

/* ---- WS plain echo: text, binary, large, ping, close ---- */
{
    const { pid, port } = spawnServer('server-ws', 1);
    const ws = new WebSocket(`ws://127.0.0.1:${port}/echo`);
    check('ws open', ws.readyState, WebSocket.OPEN);
    ws.send('halo mochiws');
    let msg = ws.recv();
    check('ws text echo', msg && msg.data, 'halo mochiws');
    check('ws text not binary', msg && msg.isBinary, false);
    const bin = Buffer.from([0x00, 0x80, 0xff, 0xfe, 0x01, 0x7f]);
    ws.send(bin);
    msg = ws.recv();
    check('ws binary echo', !!(msg && msg.isBinary && msg.data.equals(bin)), true);
    const big = 'x'.repeat(70000); /* 127-length frame */
    ws.send(big);
    msg = ws.recv();
    check('ws large echo 70000', msg && msg.data.length, 70000);
    ws.ping('p');
    ws.send('after-ping');
    msg = ws.recv(); /* pong is consumed internally */
    check('ws ping/pong then echo', msg && msg.data, 'after-ping');
    ws.close(1000, 'done');
    check('ws closed', ws.readyState, WebSocket.CLOSED);
    check('ws server exit', reap(pid), 0);
}

/* ---- WSS: self-signed rejected, ca accepted, insecure explicit ---- */
{
    const { pid, port } = spawnServer('server-wss', 3);
    checkThrows('wss self-signed rejected (no ca)', () =>
        new WebSocket(`wss://127.0.0.1:${port}/echo`, { servername: 'localhost' }),
        /self-signed|self signed|unable to verify|certificate/i);

    const ws = new WebSocket(`wss://127.0.0.1:${port}/echo`,
                             { servername: 'localhost', ca: certPem });
    check('wss authorized with ca', ws.authorized, true);
    check('wss protocol', /^TLSv1\.[23]$/.test(ws.getProtocol()), true);
    ws.send('halo wss');
    const msg = ws.recv();
    check('wss text echo', msg && msg.data, 'halo wss');
    ws.close(1000, 'done');

    const insecure = new WebSocket(`wss://127.0.0.1:${port}/echo`,
                                   { servername: 'localhost',
                                     rejectUnauthorized: false });
    check('wss rejectUnauthorized:false connects', insecure.readyState, WebSocket.OPEN);
    check('wss rejectUnauthorized:false not authorized', insecure.authorized, false);
    insecure.send('insecure-ok');
    check('wss insecure echo', insecure.recv().data, 'insecure-ok');
    insecure.close(1000, 'done');
    check('wss server exit', reap(pid), 0);
}

console.log(`\ntest_tls_ws: ${pass} passed, ${fail} failed`);
if (fail) std.exit(1);
