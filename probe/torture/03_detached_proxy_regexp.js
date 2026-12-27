// Torture 03: detached buffers, Proxy invariants, RegExp, microtask order.
// Run: mbjs.exe probe/torture/03_detached_proxy_regexp.js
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

  test("D1", "detached ArrayBuffer view access is safe", function () {
    var ab = new ArrayBuffer(64);
    var view = new Uint32Array(ab);
    view[0] = 0xDEADBEEF;
    ab.transfer();
    if (ab.byteLength !== 0) return { abLen: ab.byteLength };
    if (view.byteLength !== 0) return { viewLen: view.byteLength };
    if (view[0] !== undefined) return { val: view[0] };
    view[0] = 0x12345678; // must be silent no-op
    return true;
  });

  test("D2", "structuredClone transfer detaches source", function () {
    var ab = new ArrayBuffer(64);
    var view = new Uint32Array(ab);
    view[0] = 0xDEADBEEF;
    var out = structuredClone(ab, { transfer: [ab] });
    if (ab.byteLength !== 0 || view.byteLength !== 0 || view[0] !== undefined)
      return { abLen: ab.byteLength, viewLen: view.byteLength };
    if (!(out instanceof ArrayBuffer) || out.byteLength !== 64) return "bad clone";
    if (new Uint32Array(out)[0] !== 0xDEADBEEF) return "data lost";
    return true;
  });

  test("D3", "Proxy must enforce get invariant", function () {
    var target = {};
    Object.defineProperty(target, "secret", {
      value: 42, writable: false, configurable: false
    });
    var lying = new Proxy(target, { get: function () { return 999; } });
    try {
      var got = lying.secret;
      return { invariantEnforced: false, got: got };
    } catch (e) {
      return e instanceof TypeError ? true : { error: e.name };
    }
  });

  test("R1", "RegExp unicode surrogate & ReDoS", function () {
    var rocket = "\uD83D\uDE80";
    var uni = /^.$/u.test(rocket);
    var nonUni = /^.$/.test(rocket);
    if (uni !== true || nonUni !== false) return { uni: uni, nonUni: nonUni };
    var start = performance.now();
    var matched = /^(a+)+$/.test("aaaaaaaaaaaaaaaaaa!");
    var ms = performance.now() - start;
    if (matched !== false) return "evil regex matched?!";
    if (ms > 5000) return { redosMs: ms };
    return true;
  });

  function microtaskOrder() {
    var trace = [];
    trace.push("sync-1");
    var chain = Promise.resolve().then(function () {
      trace.push("micro-1");
      Promise.resolve().then(function () {
        trace.push("micro-nested");
      });
    }).then(function () {
      trace.push("micro-2");
    });
    trace.push("sync-2");
    return chain.then(function () {
      var actual = trace.join(" -> ");
      var expected = "sync-1 -> sync-2 -> micro-1 -> micro-nested -> micro-2";
      return actual === expected ? true : { actual: actual, expected: expected };
    });
  }

  microtaskOrder().then(function (r) {
    if (r === true) results.push(["M1", "PASS", "microtask queue ordering", ""]);
    else results.push(["M1", "FAIL", "microtask queue ordering", JSON.stringify(r)]);

    for (var k = 0; k < results.length; k++) {
      var r2 = results[k];
      console.log(r2[1] + " " + r2[0] + " " + r2[2] + (r2[3] ? " :: " + r2[3] : ""));
    }
    var p = 0, f = 0;
    for (var j = 0; j < results.length; j++) {
      if (results[j][1] === "PASS") p++; else if (results[j][1] === "FAIL") f++;
    }
    console.log("SUMMARY " + p + " pass, " + f + " fail");
    if (f > 0) throw new Error("torture 03 failed: " + f);
  }, function (e) {
    throw e;
  });
})();
