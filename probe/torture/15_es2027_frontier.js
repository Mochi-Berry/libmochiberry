// Torture 15: ES2026/2027+ frontier surface (Temporal, Promise keyed,
// AsyncDisposableStack, Iterator.fromAsync/zip, Atomics, RegExp, typed arrays,
// stage proposals).
// Run: mbjs.exe probe/torture/15_es2027_frontier.js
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

  await test("Z1", "Temporal PlainDate arithmetic + compare", async function () {
    if (typeof Temporal === "undefined") return { skip: "no Temporal" };
    var d = Temporal.PlainDate.from("2026-01-31");
    var feb = d.add({ months: 1 });
    if (feb.toString() !== "2026-02-28") return { feb: feb.toString() };
    if (Temporal.PlainDate.compare(d, feb) !== -1) return "compare";
    if (feb.dayOfWeek !== 6) return { dow: feb.dayOfWeek };
    var dur = feb.since(d);
    if (dur.days !== 28) return { days: dur.days };
    return true;
  });

  await test("Z2", "Temporal Duration + Instant", async function () {
    if (typeof Temporal === "undefined") return { skip: "no Temporal" };
    var dur = Temporal.Duration.from({ hours: 1, minutes: 30 });
    if (dur.toString() !== "PT1H30M") return dur.toString();
    var inst = Temporal.Instant.from("2026-01-01T00:00:00Z");
    if (inst.epochMilliseconds !== 1767225600000) return inst.epochMilliseconds;
    var later = inst.add({ hours: 2 });
    if (later.epochMilliseconds - inst.epochMilliseconds !== 7200000)
      return "instant add";
    var diff = later.since(inst);
    if (diff.total({ unit: "second" }) !== 7200 &&
        diff.seconds !== 7200 &&
        diff.hours !== 2) return { diff: diff.toString() };
    return true;
  });

  await test("Z3", "Promise.allKeyed / allSettledKeyed", async function () {
    if (typeof Promise.allKeyed !== "function" ||
        typeof Promise.allSettledKeyed !== "function")
      return { skip: "keyed promise combinators missing" };
    var vals = await Promise.allKeyed({
      a: Promise.resolve(1), b: 2, c: Promise.resolve("x")
    });
    if (vals.a !== 1 || vals.b !== 2 || vals.c !== "x") return vals;
    var settled = await Promise.allSettledKeyed({
      a: Promise.resolve(3),
      b: Promise.reject(new RangeError("bad")),
      c: Promise.resolve(4)
    });
    if (settled.a.status !== "fulfilled" || settled.a.value !== 3) return "a";
    if (settled.b.status !== "rejected" ||
        !(settled.b.reason instanceof RangeError)) return "b";
    if (settled.c.status !== "fulfilled" || settled.c.value !== 4) return "c";
    var rejected = false;
    try {
      await Promise.allKeyed({ a: Promise.reject(new Error("x")) });
    } catch (e) { rejected = true; }
    return rejected ? true : "allKeyed should reject";
  });

  await test("Z4", "Promise.withResolvers + Promise.try", async function () {
    if (typeof Promise.withResolvers !== "function" ||
        typeof Promise.try !== "function")
      return { skip: "Promise helpers missing" };
    var d = Promise.withResolvers();
    d.resolve(42);
    var v = await d.promise;
    if (v !== 42) return { v: v };
    var ok = await Promise.try(function (a, b) { return a + b; }, 20, 22);
    var err = null;
    try {
      await Promise.try(function () { throw new RangeError("sync"); });
    } catch (e) { err = e.name; }
    return ok === 42 && err === "RangeError" ? true : { ok: ok, err: err };
  });

  await test("Z5", "await using + AsyncDisposableStack", async function () {
    if (typeof AsyncDisposableStack !== "function")
      return { skip: "no AsyncDisposableStack" };
    var log = [];
    {
      await using a = {
        [Symbol.asyncDispose]: function () {
          return Promise.resolve().then(function () { log.push("A"); });
        }
      };
      await using b = {
        [Symbol.asyncDispose]: function () {
          log.push("B");
          return Promise.resolve();
        }
      };
      void a; void b;
    }
    if (log.join(",") !== "B,A") return { log: log };
    var stack = new AsyncDisposableStack();
    var order = [];
    for (var i = 0; i < 5; i++) {
      stack.defer((function (n) {
        return function () {
          return Promise.resolve().then(function () { order.push(n); });
        };
      })(i));
    }
    await stack.disposeAsync();
    if (order.join(",") !== "4,3,2,1,0") return { order: order };
    return true;
  });

  await test("Z6", "Iterator.fromAsync awaits values + closes", async function () {
    if (typeof Iterator.fromAsync !== "function")
      return { skip: "no Iterator.fromAsync" };
    async function* g() {
      yield Promise.resolve(10);
      yield 20;
    }
    var it = Iterator.fromAsync(g());
    var a = await it.next();
    var b = await it.next();
    if (a.value !== 10 || b.value !== 20) return { a: a, b: b };
    var closed = 0;
    var src = {};
    src[Symbol.asyncIterator] = function () {
      return {
        next: function () { return Promise.resolve({ value: 1, done: false }); },
        return: function () { closed++; return Promise.resolve({ done: true }); }
      };
    };
    var it2 = Iterator.fromAsync(src);
    await it2.next();
    var r = await it2.return();
    return closed === 1 && r.done === true ? true : { closed: closed, r: r };
  });

  await test("Z7", "Iterator.zip / zipKeyed / chunks / windows / concat", async function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    if (typeof Iterator.zip === "function") {
      var z = Iterator.zip([[1, 2], ["a", "b"]]).toArray();
      if (z.length !== 2 || z[1][0] !== 2 || z[1][1] !== "b") return { z: z };
      var zk = Iterator.zipKeyed({ x: [1, 2], y: ["a", "b"] }).toArray();
      if (zk.length !== 2 || zk[0].x !== 1 || zk[1].y !== "b") return { zk: zk };
    }
    if (typeof Iterator.concat === "function") {
      var cc = Iterator.concat([1, 2], [3]).toArray();
      if (cc.join(",") !== "1,2,3") return { cc: cc };
    }
    if (Iterator.prototype.chunks && Iterator.prototype.windows) {
      var ch = Iterator.from([1, 2, 3, 4, 5]).chunks(2).toArray();
      if (ch.length !== 3 || ch[2].join(",") !== "5") return { ch: ch };
      var win = Iterator.from([1, 2, 3]).windows(2).toArray();
      if (win.length !== 2 || win[0].join(",") !== "1,2" ||
          win[1].join(",") !== "2,3") return { win: win };
    }
    return true;
  });

  await test("Z8", "Atomics waitAsync/pause + growable SAB", async function () {
    if (typeof SharedArrayBuffer !== "function")
      return { skip: "no SharedArrayBuffer" };
    var sab = new SharedArrayBuffer(16);
    var i32 = new Int32Array(sab);
    i32[0] = 1;
    if (typeof Atomics.waitAsync === "function") {
      var r = Atomics.waitAsync(i32, 0, 0, 0);
      if (!(r && r.async === false && r.value === "not-equal"))
        return { waitAsync: r };
    }
    if (typeof Atomics.pause === "function") {
      for (var i = 0; i < 100; i++) Atomics.pause();
    }
    var gsab = new SharedArrayBuffer(16, { maxByteLength: 64 });
    if (gsab.growable !== true) return "not growable";
    gsab.grow(32);
    return i32[0] === 1 && gsab.byteLength === 32 ? true :
      { len: gsab.byteLength };
  });

  await test("Z9", "Math.f16round / sumPrecise + Float16Array", async function () {
    if (typeof Math.f16round !== "function" ||
        typeof Math.sumPrecise !== "function")
      return { skip: "missing Math helpers" };
    if (Math.f16round(1.337) !== 1.3369140625) return Math.f16round(1.337);
    if (Math.sumPrecise([1e20, 1, -1e20]) !== 1) return "sumPrecise";
    if (typeof Float16Array === "function") {
      var f = new Float16Array([1.5, -2.25]);
      if (f[0] !== 1.5 || f[1] !== -2.25) return { a: f[0], b: f[1] };
    }
    return true;
  });

  await test("Z10", "Error.isError + cause", async function () {
    if (typeof Error.isError !== "function") return { skip: "no Error.isError" };
    if (Error.isError(new TypeError("x")) !== true) return "true case";
    if (Error.isError({ name: "Error", message: "x" }) !== false) return "false case";
    var e = new Error("outer", { cause: new RangeError("inner") });
    return e.cause instanceof RangeError ? true : { cause: e.cause };
  });

  await test("Z11", "RegExp escape/legacy/modifiers/duplicate names", async function () {
    if (typeof RegExp.escape !== "function") return { skip: "no RegExp.escape" };
    var esc = RegExp.escape("a.b*c");
    if (!new RegExp(esc).test("a.b*c") || new RegExp(esc).test("aXbXc"))
      return { esc: esc };
    var m = /(a)(b)/.exec("zabx");
    if (m[0] !== "ab" || RegExp.lastMatch !== "ab" ||
        RegExp["$1"] !== "a" || RegExp.leftContext !== "z" ||
        RegExp.rightContext !== "x") return "legacy statics";
    if (!new RegExp("(?i:a)b").test("Ab") ||
        new RegExp("(?i:a)b").test("AB")) return "inline modifiers";
    var dup = new RegExp("(?<x>a)|(?<x>b)");
    if (dup.exec("a").groups.x !== "a" || dup.exec("b").groups.x !== "b")
      return "duplicate named groups";
    return true;
  });

  await test("Z12", "Uint8Array base64/hex + setFromBase64", async function () {
    if (typeof Uint8Array.fromBase64 !== "function" ||
        typeof Uint8Array.fromHex !== "function")
      return { skip: "base64/hex missing" };
    var hex = "00ff10ab";
    var h = Uint8Array.fromHex(hex);
    if (h.toHex() !== hex) return h.toHex();
    var bytes = new Uint8Array([0, 1, 2, 250, 255]);
    var b64 = bytes.toBase64();
    var back = Uint8Array.fromBase64(b64);
    if (back.length !== 5 || back[3] !== 250 || back[4] !== 255)
      return { b64: b64, back: [...back] };
    if (typeof Uint8Array.prototype.setFromBase64 === "function") {
      var dst = new Uint8Array(4);
      var res = dst.setFromBase64("SGk=");
      if (res.read !== 4 || res.written !== 2 ||
          dst[0] !== 72 || dst[1] !== 105) return { res: res, dst: [...dst] };
    }
    return true;
  });

  await test("Z13", "String.dedent + prototype.dedent", async function () {
    if (typeof String.dedent !== "function") return { skip: "no String.dedent" };
    if (String.dedent("    a\n      b") !== "a\n  b") return String.dedent("    a\n      b");
    if (typeof String.prototype.dedent === "function") {
      if ("  x\n   y".dedent() !== "x\n y") return "prototype.dedent";
    }
    return true;
  });

  await test("Z14", "JSON.rawJSON / JSON.isRawJSON", async function () {
    if (typeof JSON.rawJSON !== "function") return { skip: "no JSON.rawJSON" };
    var raw = JSON.rawJSON("12345678901234567890");
    if (JSON.stringify({ n: raw }) !== '{"n":12345678901234567890}')
      return JSON.stringify({ n: raw });
    if (typeof JSON.isRawJSON === "function" && JSON.isRawJSON(raw) !== true)
      return "isRawJSON";
    var threw = false;
    try { JSON.rawJSON("\"unterminated"); } catch (e) { threw = e instanceof SyntaxError; }
    return threw ? true : "invalid rawJSON should throw SyntaxError";
  });

  await test("Z15", "Stage shims: ShadowRealm/Compartment/Decimal/Observable", async function () {
    if (typeof ShadowRealm === "function") {
      var sr = new ShadowRealm();
      if (sr.evaluate("1+2") !== 3) return "ShadowRealm";
    }
    if (typeof Compartment === "function") {
      var c = new Compartment({ x: 5 });
      if (c.evaluate("x+1") !== 6) return "Compartment";
    }
    if (typeof Decimal === "function") {
      var a = Decimal.fromString("0.1"), b = Decimal.fromString("0.2");
      if (a.add(b).toString() !== "0.3") return "Decimal";
    }
    if (typeof Observable === "function") {
      var got = 0;
      var o = new Observable(function (sub) { sub.next(42); });
      o.subscribe(function (v) { got = v; });
      if (got !== 42) return { got: got };
    }
    if (typeof Signal !== "undefined" && Signal.State) {
      var st = new Signal.State(1);
      if (st.get() !== 1) return "Signal";
    }
    return true;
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
  if (f > 0) throw new Error("torture 15 failed: " + f);
})();
