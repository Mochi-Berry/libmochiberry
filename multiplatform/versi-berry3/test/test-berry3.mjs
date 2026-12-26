// berry3 mochiws runtime test. Env: MOCHIWS_SO, WS_PORT, WSS_PORT (optional).
import * as std from "mbjs:std";
import * as os from "mbjs:os";
const so = std.getenv("MOCHIWS_SO") || "/tmp/berry3/mochiws_x86_64.so";
const port = std.getenv("WS_PORT") || "18765";
const wssPort = std.getenv("WSS_PORT") || "";
const ws = await import(so);
let pass = 0, fail = 0;
const ok = (n, c) => { console.log((c ? "PASS " : "FAIL ") + n); c ? pass++ : fail++; };
const hex = (s) => [...s].map((ch) => ch.charCodeAt(0).toString(16).padStart(2, "0")).join("");
const unhex = (h) => h.replace(/../g, (b) => String.fromCharCode(parseInt(b, 16)));
function pollUntil(handle, type, tries = 200) {
  const seen = [];
  for (let i = 0; i < tries; i++) {
    for (const ev of JSON.parse(ws.poll(handle))) {
      seen.push(ev);
      if (ev.type === type) return { ev, seen };
    }
    os.sleep(10);
  }
  return { ev: null, seen };
}

const url = `ws://127.0.0.1:${port}/echo`;
const h1 = ws.connect(url);
ok("connect returns handle", typeof h1 === "string" && h1.length > url.length);
const h2 = ws.connect(url); // duplicate URL must not collide (berry3)
ok("duplicate URL distinct handle", h2 !== h1);

ok("send text rc=0", ws.send(h1, hex("hello-berry3"), 1) === 0);
const r1 = pollUntil(h1, "text");
ok("open precedes text", r1.seen.length >= 2 && r1.seen[0].type === "open");
ok("echo text payload", r1.ev && unhex(r1.ev.data) === "hello-berry3");

ok("send binary rc=0", ws.send(h2, "00ff10ab", 0) === 0);
const r2 = pollUntil(h2, "binary");
ok("echo binary payload", r2.ev && r2.ev.data === "00ff10ab");
ok("h1 unaffected by h2 traffic", JSON.parse(ws.poll(h1)).every((e) => e.type !== "binary"));

const big = "x".repeat(1000); // 126-length frame path
ws.send(h1, hex(big), 1);
const r3 = pollUntil(h1, "text");
ok("echo 1000B frame", r3.ev && unhex(r3.ev.data) === big);

ok("close h1 rc=0", ws.close(h1) === 0);
let threw = false;
try { ws.poll(h1); } catch (e) { threw = /invalid handle/.test(String(e)); }
ok("poll closed handle throws", threw);
ws.close(h2);

threw = false;
try { ws.connect("http://127.0.0.1/"); } catch (e) { threw = /invalid websocket url/.test(String(e)); }
ok("invalid scheme throws", threw);
threw = false;
try { ws.connect("ws://127.0.0.1:1/"); } catch (e) { threw = /connect/.test(String(e)); }
ok("refused connect throws", threw);

const http = JSON.parse(ws.httpGet(`http://127.0.0.1:${port}/health`));
ok("httpGet status 200", http.status === 200 && http.ok === true);
ok("httpGet body", unhex(http.bodyHex) === "berry3-http-ok");

if (wssPort) {
  // Self-signed server cert: without MOCHIWS_CA_FILE it must be rejected;
  // the test runner sets the CA for the positive run separately.
  if (std.getenv("EXPECT_WSS_REJECT") === "1") {
    threw = false;
    try { ws.connect(`wss://localhost:${wssPort}/echo`); } catch (e) { threw = /TLS|verify/.test(String(e)); }
    ok("wss self-signed rejected (verify on)", threw);
  } else {
    const hs = ws.connect(`wss://localhost:${wssPort}/echo`);
    ws.send(hs, hex("secure-berry3"), 1);
    const rs = pollUntil(hs, "text");
    ok("wss echo with pinned CA", rs.ev && unhex(rs.ev.data) === "secure-berry3");
    ws.close(hs);
  }
}
console.log(`RESULT ${pass} PASS ${fail} FAIL`);
if (fail) throw new Error("berry3 failures: " + fail);
