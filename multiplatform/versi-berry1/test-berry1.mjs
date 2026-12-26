const loadNative = async (n) => import('/tmp/berry1/' + n + '_x86_64.so');
let pass = 0, fail = 0;
function check(name, cond) { console.log((cond ? 'PASS ' : 'FAIL ') + name); cond ? pass++ : fail++; }

const crypto = await loadNative('mochicrypto');
check('crypto sha256 abc', crypto.sha256Hex('616263') === 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
const ossil = await loadNative('mochiossil');
check('ossil sha256 abc', ossil.sha256Hex('616263') === 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');

const net = await loadNative('mochinode_net');
const srv = net.httpServer(0);
check('net server fd', srv >= 0);
const port = net.httpServerPort(srv);
check('net ephemeral port', port > 0);
check('net accept EAGAIN -1', net.httpAccept(srv) === -1);
const cli = net.tcpConnect('127.0.0.1', port);
check('net tcpConnect', cli >= 0);
let conn = -1;
for (let i = 0; i < 100 && conn < 0; i++) conn = net.httpAccept(srv);
check('net accept', conn >= 0);
check('net write', net.httpWrite(cli, 'hello mochi') === 11);
let got = '';
for (let i = 0; i < 100 && got.length < 11; i++) { const r = net.httpRead(conn, 4096); if (typeof r === 'string') got += r; }
check('net read echo data', got === 'hello mochi');
check('net read EAGAIN -2', net.httpRead(conn, 4096) === -2);
net.httpWrite(conn, 'pong');
let got2 = '';
for (let i = 0; i < 100 && got2.length < 4; i++) { const r = net.httpRead(cli, 4096); if (typeof r === 'string') got2 += r; }
check('net reply', got2 === 'pong');
net.httpClose(cli); net.httpClose(conn); net.httpClose(srv);

const tls = await loadNative('mochitls');
const bad = tls.tlsConnect('localhost', 1);
check('tls connect refused -1', bad === -1);
check('tls lastError nonempty', typeof tls.tlsLastError() === 'string' && tls.tlsLastError().length > 0);
const h = tls.tlsConnect('localhost', 18443);
check('tls connect local s_server', h > 0);
if (h > 0) {
  check('tls version', /^TLSv1\.[23]$/.test(tls.tlsVersion(h)));
  check('tls write', tls.tlsWrite(h, 'GET / HTTP/1.0\r\n\r\n') === 18);
  let echo = '';
  for (let i = 0; i < 50 && !echo.includes('HTTP'); i++) { const r = tls.tlsRead(h, 4096); if (typeof r === 'string') echo += r; }
  check('tls echo', echo.includes('HTTP'));
  tls.tlsClose(h);
  check('tls read after close undefined', tls.tlsRead(h, 4096) === undefined);
}
console.log(`RESULT pass=${pass} fail=${fail}`);
if (fail) throw new Error('failures');
