// Torture 05: ArrayBuffer/typed arrays + structuredClone transfer regressions.
// Run: mbjs.exe probe/torture/05_memory_buffers.js
(function () {
  "use strict";
  var results = [];
  function test(id, name, fn) {
    try {
      var r = fn();
      if (r === true) results.push([id, "PASS", name, ""]);
      else results.push([id, "FAIL", name, JSON.stringify(r)]);
    } catch (e) {
      results.push([id, "FAIL", name, "THREW " + e.name + ": " + e.message]);
    }
  }
  function expectThrow(fn, name) {
    try { fn(); return { threw: false }; }
    catch (e) { return e && e.name === name ? true : { threw: true, name: e.name }; }
  }

  test("A1", "resizable ArrayBuffer + views resize", function () {
    var rab = new ArrayBuffer(8, { maxByteLength: 16 });
    var ta = new Uint8Array(rab);
    var fixed = new Uint8Array(rab, 0, 4);
    var dv = new DataView(rab, 0, 4);
    if (rab.byteLength !== 8 || ta.length !== 8 || fixed.length !== 4) return "init";
    rab.resize(12);
    if (rab.byteLength !== 12 || ta.length !== 12 || fixed.length !== 4) return "grow";
    rab.resize(2);
    if (rab.byteLength !== 2 || ta.length !== 2 || fixed.length !== 0) return "shrink";
    if (fixed[0] !== undefined) return "fixed OOB read";
    if (expectThrow(function () { dv.getUint8(0); }, "TypeError") !== true)
      return "DataView OOB should throw TypeError";
    return true;
  });

  test("A2", "structuredClone transfer with shared views", function () {
    var ab = new ArrayBuffer(8);
    new Uint8Array(ab)[0] = 42;
    var view = new Uint8Array(ab);
    var out = structuredClone({ ab: ab, view: view }, { transfer: [ab] });
    var ok = ab.byteLength === 0 && view.length === 0 &&
             out.ab.byteLength === 8 &&
             out.view.length === 8 && out.view[0] === 42 &&
             out.view.buffer === out.ab;
    return ok ? true : {
      srcAb: ab.byteLength, srcView: view.length,
      dstAb: out.ab.byteLength, dstView: out.view.length,
      dstByte: out.view[0], shared: out.view.buffer === out.ab
    };
  });

  test("A3", "structuredClone transfer validation", function () {
    var ab = new ArrayBuffer(8);
    var rab = new ArrayBuffer(8, { maxByteLength: 16 });
    new Uint8Array(rab)[0] = 7;
    var out = structuredClone(rab, { transfer: [rab] });
    if (rab.byteLength !== 0 || out.byteLength !== 8 ||
        new Uint8Array(out)[0] !== 7) return "resizable transfer failed";
    var ab2 = new ArrayBuffer(4);
    var r1 = expectThrow(function () {
      structuredClone({}, { transfer: [{}] });
    }, "DataCloneError");
    if (r1 !== true) return { nonAB: r1 };
    var ab3 = new ArrayBuffer(4);
    var r2 = expectThrow(function () {
      structuredClone({}, { transfer: [ab3, ab3] });
    }, "DataCloneError");
    if (r2 !== true) return { duplicate: r2 };
    var ab4 = new ArrayBuffer(4);
    ab4.transfer();
    var r3 = expectThrow(function () {
      structuredClone({}, { transfer: [ab4] });
    }, "DataCloneError");
    if (r3 !== true) return { detached: r3 };
    return true;
  });

  test("A4", "structuredClone rejects functions and symbols", function () {
    var r1 = expectThrow(function () { structuredClone(function () {}); }, "DataCloneError");
    if (r1 !== true) return { fn: r1 };
    var r2 = expectThrow(function () { structuredClone(Symbol("s")); }, "DataCloneError");
    if (r2 !== true) return { sym: r2 };
    var r3 = expectThrow(function () { structuredClone({ f: function () {} }); }, "DataCloneError");
    if (r3 !== true) return { nestedFn: r3 };
    return true;
  });

  test("A5", "structuredClone cyclic transfer + Set transfer list", function () {
    var ab = new ArrayBuffer(4);
    var src = { ab: ab };
    src.self = src;
    var out = structuredClone(src, { transfer: new Set([ab]) });
    if (out.self !== out || ab.byteLength !== 0) return "cycle/set failed";
    if (out.ab.byteLength !== 4) return "clone length";
    return true;
  });

  test("A6", "structuredClone deep copy parity", function () {
    var m = new Map();
    var key = { k: 1 };
    m.set(key, { v: 2 });
    m.set("self", m);
    var s = new Set([1, "x"]);
    var dv = new DataView(new ArrayBuffer(4), 1, 2);
    var o = { m: m, s: s, d: new Date(123456789), r: /ab+c/gi, dv: dv };
    o.self = o;
    var c = structuredClone(o);
    var ok = c !== o && c.self === c && c.m !== m &&
             c.m.get("self") === c.m && c.s.size === 2 &&
             c.d.getTime() === 123456789 &&
             c.r.source === "ab+c" && c.r.flags === "gi" &&
             c.dv.byteOffset === 1 && c.dv.byteLength === 2;
    return ok ? true : "deep copy mismatch";
  });

  test("A7", "spread with iterator mutation (A9)", function () {
    var arr = [1, 2, 3, 4, 5];
    var fake = {};
    fake[Symbol.iterator] = function () {
      var i = 0;
      return {
        next: function () {
          if (i < arr.length) {
            var out = { idx: i, val: arr[i] };
            if (i === 0) arr.length = 2;
            i++;
            return { value: out, done: false };
          }
          return { done: true };
        }
      };
    };
    var got = [...fake];
    return got.length === 2 && got[0].val === 1 && got[1].val === 2 ? true :
      { len: got.length, got: got };
  });

  test("A8", "many ArrayBuffers GC stress", function () {
    var live = 0;
    for (var i = 0; i < 10000; i++) {
      var ab = new ArrayBuffer(64);
      var u = new Uint8Array(ab);
      u[0] = i & 255;
      if (u[0] === (i & 255)) live++;
    }
    return live === 10000 ? true : { live: live };
  });

  for (var k = 0; k < results.length; k++) {
    var r = results[k];
    console.log(r[1] + " " + r[0] + " " + r[2] + (r[3] ? " :: " + r[3] : ""));
  }
  var p = 0, f = 0;
  for (var j = 0; j < results.length; j++) {
    if (results[j][1] === "PASS") p++; else if (results[j][1] === "FAIL") f++;
  }
  console.log("SUMMARY " + p + " pass, " + f + " fail");
  if (f > 0) throw new Error("torture 05 failed: " + f);
})();
