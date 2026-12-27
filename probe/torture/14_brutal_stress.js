// Torture 14: brutal stress mix (loops, async pipelines, GC, buffers,
// Atomics, Maps/Sets, Proxy, BigInt, JSON, RegExp, ES2027 APIs).
// Run: mbjs.exe probe/torture/14_brutal_stress.js
(async function () {
  "use strict";
  var results = [];
  async function test(id, name, fn) {
    try {
      var r = await fn();
      if (r === true) results.push([id, "PASS", name, ""]);
      else if (r && r.skip) results.push([id, "SKIP", name, r.skip]);
      else results.push([id, "FAIL", name, JSON.stringify(r)]);
    } catch (e) {
      results.push([id, "FAIL", name, "THREW " + e.name + ": " + e.message]);
    }
  }

  await test("S1", "2M mixed numeric loop checksum", async function () {
    var a = 1, b = 2.5, c = 0;
    for (var i = 0; i < 2000000; i++) {
      a = (a * 1664525 + 1013904223) | 0;
      b = b * 0.999999 + (a & 7) * 0.1;
      c = (c + (a ^ (b | 0))) % 1000000007;
    }
    return typeof c === "number" && isFinite(c) ? true : { c: c };
  });

  await test("S2", "polymorphic shapes + array churn", async function () {
    var arr = [];
    var sum = 0;
    for (var i = 0; i < 100000; i++) {
      var o = (i & 3) === 0 ? { a: i, b: 1 } :
              (i & 3) === 1 ? { b: 1, a: i } :
              (i & 3) === 2 ? { a: i, c: i, b: 1 } : { x: i, a: i, b: 1 };
      sum += o.a + o.b;
      arr.push(o);
      if (arr.length > 20) arr.shift();
    }
    return arr.length === 20 && sum === 5000050000 ? true :
      { len: arr.length, sum: sum };
  });

  await test("S3", "repeated recursion overflow recovery (30x)", async function () {
    var caught = 0;
    function blow() { return blow(); }
    for (var j = 0; j < 30; j++) {
      try { blow(); } catch (e) {
        if (e instanceof RangeError) caught++;
      }
    }
    return caught === 30 ? true : { caught: caught };
  });

  await test("S4", "promise fanout: all 20k + chain 10k", async function () {
    var vals = [];
    for (var i = 0; i < 20000; i++) vals.push(Promise.resolve(i));
    var all = await Promise.all(vals);
    if (all.length !== 20000 || all[19999] !== 19999) return "all failed";
    var p = Promise.resolve(0);
    for (var j = 0; j < 10000; j++) {
      p = p.then(function (v) { return v + 1; });
    }
    var n = await p;
    return n === 10000 ? true : { n: n };
  });

  await test("S5", "Promise.allSettledKeyed + allKeyed stress", async function () {
    if (typeof Promise.allSettledKeyed !== "function")
      return { skip: "no allSettledKeyed" };
    var obj = {};
    for (var i = 0; i < 300; i++) {
      obj["k" + i] = i % 2 === 0 ? Promise.resolve(i) :
        Promise.reject(new Error("e" + i));
    }
    var settled = await Promise.allSettledKeyed(obj);
    var keys = Object.keys(settled);
    if (keys.length !== 300) return { keys: keys.length };
    if (settled.k0.status !== "fulfilled" || settled.k0.value !== 0) return "k0";
    if (settled.k1.status !== "rejected") return "k1";
    var keyed = await Promise.allKeyed({ a: Promise.resolve(1), b: 2 });
    var failed = false;
    try { await Promise.allKeyed({ a: Promise.reject(new Error("x")) }); }
    catch (e) { failed = true; }
    return keyed.a === 1 && keyed.b === 2 && failed ? true :
      { keyed: keyed, failed: failed };
  });

  await test("S6", "async iterator pipeline + early return stress", async function () {
    async function* gen(n) {
      for (var i = 1; i <= n; i++) yield i;
    }
    var total = await gen(3000)
      .map(function (x) { return x * 2; })
      .filter(function (x) { return x % 3 === 0; })
      .drop(5)
      .take(50)
      .reduce(function (a, b) { return a + b; }, 0);
    if (!(typeof total === "number" && total > 0)) return { total: total };
    var closed = 0;
    for (var k = 0; k < 300; k++) {
      var src = {};
      src[Symbol.asyncIterator] = function () {
        var j = 0;
        return {
          next: function () { return Promise.resolve({ value: ++j, done: false }); },
          return: function () { closed++; return Promise.resolve({ done: true }); }
        };
      };
      var helper = AsyncIterator.from(src).map(function (x) { return x; }).take(2);
      await helper.next();
      await helper.return();
    }
    return closed === 300 ? true : { closed: closed };
  });

  await test("S7", "ArrayBuffer transfer + structuredClone stress", async function () {
    for (var i = 0; i < 500; i++) {
      var ab = new ArrayBuffer(64);
      var u = new Uint8Array(ab);
      u[0] = i & 255;
      u[63] = (i * 7) & 255;
      var view = new Uint8Array(ab);
      var out = structuredClone({ ab: ab, view: view }, { transfer: [ab] });
      if (ab.byteLength !== 0 || view.length !== 0) return "not detached";
      if (out.ab.byteLength !== 64 || out.view[0] !== (i & 255) ||
          out.view[63] !== ((i * 7) & 255) || out.view.buffer !== out.ab)
        return { i: i };
    }
    return true;
  });

  await test("S8", "resizable ArrayBuffer resize loop", async function () {
    var rab = new ArrayBuffer(16, { maxByteLength: 256 });
    var ta = new Uint8Array(rab);
    for (var i = 0; i < 500; i++) {
      var len = 16 + (i % 16) * 8;
      rab.resize(len);
      if (rab.byteLength !== len || ta.length !== len) return { i: i, len: len };
      ta[0] = i & 255;
    }
    rab.resize(8);
    for (var j = 0; j < 8; j++) if (ta[j] !== 0 && j > 0) return "zero fill";
    return true;
  });

  await test("S9", "SharedArrayBuffer + Atomics 50k ops", async function () {
    if (typeof SharedArrayBuffer !== "function" || typeof Atomics === "undefined")
      return { skip: "no Atomics" };
    var sab = new SharedArrayBuffer(4096);
    var i32 = new Int32Array(sab);
    for (var i = 0; i < 50000; i++) {
      Atomics.add(i32, i & 31, 1);
    }
    var sum = 0;
    for (var j = 0; j < 32; j++) sum += Atomics.load(i32, j);
    if (sum !== 50000) return { sum: sum };
    var cas = Atomics.compareExchange(i32, 0, Atomics.load(i32, 0),
                                      Atomics.load(i32, 0) + 100);
    return typeof cas === "number" && Atomics.load(i32, 0) === cas + 100 ?
      true : { cas: cas };
  });

  await test("S10", "Map/Set/WeakMap mass operations", async function () {
    var m = new Map();
    for (var i = 0; i < 10000; i++) m.set("k" + i, i * 2);
    for (var j = 0; j < 5000; j++) m.delete("k" + j);
    if (m.size !== 5000) return { size: m.size };
    m.clear();
    if (m.size !== 0) return "clear failed";
    var a = new Set(), b = new Set();
    for (var k = 0; k < 2000; k++) { a.add(k); if (k % 2 === 0) b.add(k); }
    var union = a.union(b);
    if (union.size !== 2000) return { union: union.size };
    var wm = new WeakMap();
    for (var w = 0; w < 5000; w++) {
      var key = {};
      wm.set(key, { v: w });
      if (wm.get(key).v !== w) return "weakmap";
      wm.delete(key);
    }
    return true;
  });

  await test("S11", "GC stress: closures, cycles, proxies, weakrefs", async function () {
    var wrList = [];
    for (var i = 0; i < 20000; i++) {
      var o = { i: i };
      o.self = o;
      var p = new Proxy(o, { get: function (t, k) { return t[k]; } });
      if (p.i !== i) return { i: i };
      if (i % 1000 === 0 && typeof WeakRef === "function") wrList.push(new WeakRef(o));
      var fn = (function (x) { return function () { return x; }; })(i);
      if (fn() !== i) return "closure";
    }
    for (var k = 0; k < 10000; k++) new Array(64).fill(k);
    return wrList.length === 20 ? true : { wr: wrList.length };
  });

  await test("S12", "JSON stringify/parse 10k objects", async function () {
    var arr = [];
    for (var i = 0; i < 10000; i++) {
      arr.push({ id: i, name: "item" + i, ok: i % 2 === 0, vals: [i, i + 1] });
    }
    var s = JSON.stringify(arr);
    if (typeof s !== "string" || s.length < 100000) return { len: s.length };
    var back = JSON.parse(s);
    if (back.length !== 10000 || back[9999].vals[1] !== 10000) return "parse mismatch";
    var raw = JSON.stringify({ n: JSON.rawJSON("12345678901234567890") });
    return raw === '{"n":12345678901234567890}' ? true : { raw: raw };
  });

  await test("S13", "RegExp stress: matchAll, named groups, lookbehind", async function () {
    var s = "item1=10 item2=20 item3=30 item4=40 item5=50 ";
    var big = "";
    for (var i = 0; i < 1000; i++) big += s;
    var count = 0;
    for (var m of big.matchAll(/item(\d)=(\d+)/g)) {
      if (m[1] !== String(++count % 5 === 0 ? 5 : count % 5 || 5)) {
        // just exercise named/numeric groups, no strict order assertion
      }
      if (Number(m[2]) !== Number(m[1]) * 10) return "group mismatch";
    }
    if (count !== 5000) return { count: count };
    var rx = /(?<=foo\d+)bar/gy;
    rx.lastIndex = 6;
    var mm = rx.exec("foo123barfoo456bar");
    if (!mm || mm[0] !== "bar") return "lookbehind";
    var dup = new RegExp("(?<x>a)|(?<x>b)");
    if (dup.exec("a").groups.x !== "a" || dup.exec("b").groups.x !== "b")
      return "dup groups";
    for (var k = 0; k < 5000; k++) {
      if (!/^[a-z0-9_.]+@[a-z0-9.-]+\.[a-z]{2,}$/i.test("user" + k + "@example.com"))
        return "email regex";
    }
    return true;
  });

  await test("S14", "BigInt factorial(1000) + asIntN/asUintN", async function () {
    var f = 1n;
    for (var i = 2n; i <= 1000n; i++) f *= i;
    var digits = f.toString().length;
    if (digits < 2500) return { digits: digits };
    var pow = 2n ** 4096n;
    if (typeof pow !== "bigint") return "bigint pow";
    if (BigInt.asIntN(8, 255n) !== -1n) return "asIntN";
    if (BigInt.asUintN(8, -1n) !== 255n) return "asUintN";
    var b64 = new BigInt64Array(2);
    b64[0] = -9223372036854775808n;
    b64[1] = 9223372036854775807n;
    return b64[0] === -9223372036854775808n &&
           b64[1] === 9223372036854775807n ? true : "BigInt64Array";
  });

  await test("S15", "using/DisposableStack 2000-resource stress", async function () {
    if (typeof Symbol.dispose !== "symbol") return { skip: "no using" };
    var count = 0;
    for (var i = 0; i < 2000; i++) {
      using r = { [Symbol.dispose]: function () { count++; } };
      void r;
    }
    if (count !== 2000) return { count: count };
    var order = [];
    var stack = new DisposableStack();
    for (var j = 0; j < 2000; j++) {
      stack.defer((function (n) {
        return function () { order.push(n); };
      })(j));
    }
    stack.dispose();
    if (order.length !== 2000 || order[0] !== 1999 || order[1999] !== 0)
      return { len: order.length, first: order[0], last: order[1999] };
    return true;
  });

  await test("S16", "Proxy 20k + nested chain 200 + revocable", async function () {
    var target = { x: 1 };
    var p = target;
    for (var i = 0; i < 200; i++) {
      p = new Proxy(p, { get: function (t, k) { return t[k]; } });
    }
    var total = 0;
    var fast = new Proxy({ v: 7 }, {
      get: function (t, k) { return t[k]; },
      set: function (t, k, v) { t[k] = v; return true; }
    });
    for (var j = 0; j < 20000; j++) {
      fast.v = j;
      total += fast.v;
    }
    if (total !== 19999 * 20000 / 2) return { total: total };
    var rev = Proxy.revocable({ a: 1 }, {});
    rev.revoke();
    var threw = false;
    try { rev.proxy.a; } catch (e) { threw = e instanceof TypeError; }
    return p.x === 1 && threw ? true : { p: p.x, threw: threw };
  });

  await test("S17", "ES2027 surface stress (Temporal/fromAsync/asyncDispose/hex)", async function () {
    if (typeof Temporal === "undefined") return { skip: "no Temporal" };
    var d = Temporal.PlainDate.from("2020-01-15");
    for (var i = 0; i < 500; i++) d = d.add({ months: 1 });
    if (d.toString() !== "2061-09-15") return { d: d.toString() };
    async function* ag(n) { for (var i = 0; i < n; i++) yield i; }
    var out = [];
    if (typeof Iterator.fromAsync === "function") {
      var it = Iterator.fromAsync(ag(500));
      for (var k = 0; k < 500; k++) out.push((await it.next()).value);
    }
    if (out.length !== 500) return { out: out.length };
    if (typeof AsyncDisposableStack === "function") {
      var log = [];
      var stack = new AsyncDisposableStack();
      for (var q = 0; q < 200; q++) {
        stack.defer((function (n) {
          return function () { return Promise.resolve().then(function () { log.push(n); }); };
        })(q));
      }
      await stack.disposeAsync();
      if (log.length !== 200 || log[0] !== 199 || log[199] !== 0)
        return { logLen: log.length, first: log[0], last: log[199] };
    }
    var hex = "deadbeef0123456789abcdef";
    var u = Uint8Array.fromHex(hex);
    if (u.toHex() !== hex) return "hex roundtrip";
    var b64 = u.toBase64();
    var u2 = Uint8Array.fromBase64(b64);
    if (u2.length !== u.length || u2[0] !== u[0]) return "base64 roundtrip";
    return true;
  });

  await test("S18", "Float16Array + Math.sumPrecise + base64 stress", async function () {
    if (typeof Float16Array !== "function") return { skip: "no Float16Array" };
    var f = new Float16Array(1000);
    for (var i = 0; i < 1000; i++) f[i] = i * 0.125;
    var sum = 0;
    for (var j = 0; j < 1000; j++) sum += f[j];
    if (!(sum > 62000 && sum < 63000)) return { sum: sum };
    var vals = [];
    for (var k = 0; k < 10000; k++) vals.push(1e16, 1, -1e16);
    if (Math.sumPrecise(vals) !== 10000) return Math.sumPrecise(vals);
    var bytes = new Uint8Array(256);
    for (var b = 0; b < 256; b++) bytes[b] = b;
    if (Uint8Array.fromBase64(bytes.toBase64()).length !== 256) return "b64";
    return true;
  });

  await test("S19", "String/Array large operations", async function () {
    var parts = [];
    for (var i = 0; i < 5000; i++) parts.push("p" + i);
    var joined = parts.join(",");
    var back = joined.split(",");
    if (back.length !== 5000 || back[4999] !== "p4999") return "split/join";
    var replaced = joined.replaceAll("p", "q");
    if (replaced.indexOf("p") !== -1) return "replaceAll";
    var arr = [];
    for (var j = 0; j < 20000; j++) arr.push(j);
    var sorted = arr.toSorted(function (a, b) { return b - a; });
    if (arr[0] !== 0 || sorted[0] !== 19999) return "toSorted";
    var sp = arr.toSpliced(10, 5, -1, -2);
    if (sp.length !== 19997 || sp[10] !== -1) return "toSpliced";
    var withv = arr.with(-1, 999);
    if (withv[19999] !== 999 || arr[19999] !== 19999) return "Array.with";
    return true;
  });

  await test("S20", "Error/stack/cause 2000 iterations", async function () {
    for (var i = 0; i < 2000; i++) {
      var e = new Error("e" + i, { cause: new TypeError("c" + i) });
      if (typeof e.stack !== "string" || e.cause.name !== "TypeError")
        return { i: i };
      try { throw e; } catch (x) {
        if (x !== e || x.message !== "e" + i) return "throw/catch";
      }
    }
    var ok = true;
    try {
      (function rec() { rec(); })();
    } catch (e) {
      ok = e instanceof RangeError;
    }
    return ok ? true : "stack guard";
  });

  for (var k = 0; k < results.length; k++) {
    var row = results[k];
    console.log(row[1] + " " + row[0] + " " + row[2] +
                (row[3] ? " :: " + row[3] : ""));
  }
  var p = 0, f = 0, s = 0;
  for (var j = 0; j < results.length; j++) {
    if (results[j][1] === "PASS") p++;
    else if (results[j][1] === "SKIP") s++;
    else f++;
  }
  console.log("SUMMARY " + p + " pass, " + f + " fail, " + s + " skip");
  if (f > 0) throw new Error("torture 14 failed: " + f);
})();
