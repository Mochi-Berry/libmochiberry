// Torture 08: structuredClone / transfer semantics (corrected Batch D).
// Run: mbjs.exe probe/torture/08_structuredclone_batch_d.js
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
  function expectErrorName(fn, name) {
    try { fn(); return { threw: false }; }
    catch (e) { return e && e.name === name ? true : { threw: true, name: e.name }; }
  }

  test("D1", "primitive + composite deep copy", function () {
    var ab = new ArrayBuffer(8);
    new Uint8Array(ab)[0] = 42;
    var o = {
      n: 1, s: "x", b: true, z: null, u: undefined, bi: 10n,
      a: [1, [2, { x: 3 }]],
      ab: ab,
      u8: new Uint8Array([1, 2, 3]),
      dv: new DataView(new ArrayBuffer(4), 1, 2),
      d: new Date(123456789),
      r: /ab+c/gi,
      m: new Map([["k", { v: 2 }]]),
      st: new Set([1, "x"])
    };
    o.self = o;
    var c = structuredClone(o);
    var ok = c !== o && c.self === c &&
             c.a !== o.a && c.a[1][1].x === 3 &&
             c.ab !== ab && c.ab.byteLength === 8 &&
             new Uint8Array(c.ab)[0] === 42 &&
             c.u8.length === 3 && c.u8[2] === 3 &&
             c.dv.byteOffset === 1 && c.dv.byteLength === 2 &&
             c.d.getTime() === 123456789 &&
             c.r.source === "ab+c" && c.r.flags === "gi" &&
             c.m.get("k").v === 2 && c.st.has("x") &&
             c.bi === 10n && c.u === undefined;
    return ok ? true : "deep copy mismatch";
  });

  test("D2", "detached TypedArray property semantics (corrected)", function () {
    var ab = new ArrayBuffer(16);
    var ta = new Int32Array(ab);
    ta[0] = 0x41414141;
    ab.transfer();
    var getR = ta[0];
    var setThrew = null;
    try { ta[0] = 1; } catch (e) { setThrew = e.name; }
    var sliceThrew = null;
    try { ta.slice(0, 1); } catch (e) { sliceThrew = e.name; }
    // Spec: get -> undefined, set -> silent no-op, slice -> TypeError
    return (getR === undefined && setThrew === null &&
            sliceThrew === "TypeError") ? true :
      { get: String(getR), setThrew: setThrew, sliceThrew: sliceThrew };
  });

  test("D3", "transfer detaches source and preserves bytes", function () {
    var ab = new ArrayBuffer(8);
    new Uint8Array(ab)[0] = 42;
    var out = structuredClone(ab, { transfer: [ab] });
    return (ab.byteLength === 0 && out.byteLength === 8 &&
            new Uint8Array(out)[0] === 42) ? true : "transfer failed";
  });

  test("D4", "non-transferable transfer item", function () {
    var r = expectErrorName(function () {
      structuredClone({ a: 1 }, { transfer: [{}] });
    }, "DataCloneError");
    return r === true ? true : { result: r };
  });

  test("D5", "duplicate transfer item", function () {
    var ab = new ArrayBuffer(8);
    var r = expectErrorName(function () {
      structuredClone({}, { transfer: [ab, ab] });
    }, "DataCloneError");
    return r === true ? true : { result: r };
  });

  test("D6", "transfer with value referencing buffer and view", function () {
    var ab = new ArrayBuffer(8);
    new Uint8Array(ab)[0] = 42;
    var view = new Uint8Array(ab);
    var out = structuredClone({ ab: ab, view: view }, { transfer: [ab] });
    return (ab.byteLength === 0 && view.length === 0 &&
            out.ab.byteLength === 8 && out.view.length === 8 &&
            out.view[0] === 42 && out.view.buffer === out.ab) ? true : "view mismatch";
  });

  test("D7", "transferred cyclic graph", function () {
    var ab = new ArrayBuffer(4);
    var src = { ab: ab };
    src.self = src;
    var out = structuredClone(src, { transfer: [ab] });
    return (ab.byteLength === 0 && out.self === out &&
            out.ab.byteLength === 4) ? true : "cycle failed";
  });

  test("D8", "transfer accepts generic iterable (Set)", function () {
    var ab = new ArrayBuffer(4);
    var out = structuredClone({ ab: ab }, { transfer: new Set([ab]) });
    return (ab.byteLength === 0 && out.ab.byteLength === 4) ? true : "set transfer failed";
  });

  test("D9", "functions and symbols reject with DataCloneError", function () {
    var r1 = expectErrorName(function () { structuredClone(function () {}); }, "DataCloneError");
    if (r1 !== true) return { fn: r1 };
    var r2 = expectErrorName(function () { structuredClone(Symbol("x")); }, "DataCloneError");
    if (r2 !== true) return { sym: r2 };
    var r3 = expectErrorName(function () {
      structuredClone({ nested: { fn: function () {} } });
    }, "DataCloneError");
    return r3 === true ? true : { nested: r3 };
  });

  test("D10", "detached DataView semantics", function () {
    var ab = new ArrayBuffer(8);
    var dv = new DataView(ab);
    ab.transfer();
    var bl = dv.byteLength;
    var threw = null;
    try { dv.getInt8(0); } catch (e) { threw = e.name; }
    return (bl === 0 && threw === "TypeError") ? true : { bl: bl, threw: threw };
  });

  test("D11", "transfer already-detached source", function () {
    var ab = new ArrayBuffer(4);
    ab.transfer();
    var r = expectErrorName(function () {
      structuredClone({}, { transfer: [ab] });
    }, "DataCloneError");
    return r === true ? true : { result: r };
  });

  test("D12", "clone detached ArrayBuffer without transfer rejects", function () {
    var ab = new ArrayBuffer(4);
    ab.transfer();
    var r = expectErrorName(function () {
      structuredClone(ab);
    }, "DataCloneError");
    return r === true ? true : { result: r };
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
  if (f > 0) throw new Error("torture 08 failed: " + f);
})();
