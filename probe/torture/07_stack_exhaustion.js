// Torture 07: stack/resource exhaustion guards (must fail cleanly, no crash).
// Run: mbjs.exe probe/torture/07_stack_exhaustion.js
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

  test("C1", "deep self recursion -> clean RangeError", function () {
    var depth = 0;
    function ping(n) { depth = n; return ping(n + 1); }
    try {
      ping(0);
      return { caught: false, depth: depth };
    } catch (e) {
      return e instanceof RangeError ? true : { name: e.name, depth: depth };
    }
  });

  test("C2", "mutual recursion -> clean RangeError", function () {
    var depth = 0;
    function ping(n) { depth = n; return pong(n + 1); }
    function pong(n) { depth = n; return ping(n + 1); }
    try {
      ping(0);
      return { caught: false, depth: depth };
    } catch (e) {
      return e instanceof RangeError ? true : { name: e.name };
    }
  });

  test("C3", "deep JSON.stringify chain", function () {
    var root = {};
    var cur = root;
    for (var i = 0; i < 20000; i++) { cur.next = {}; cur = cur.next; }
    try {
      var s = JSON.stringify(root);
      return typeof s === "string" ? true : { type: typeof s };
    } catch (e) {
      if (e instanceof RangeError || e instanceof TypeError) return true;
      return { name: e.name };
    }
  });

  test("C4", "deep JSON.parse nesting", function () {
    var s = "";
    for (var i = 0; i < 20000; i++) s += "[";
    for (var j = 0; j < 20000; j++) s += "]";
    try {
      JSON.parse(s);
      return true;
    } catch (e) {
      if (e instanceof SyntaxError || e instanceof RangeError) return true;
      return { name: e.name };
    }
  });

  test("C5", "Function.apply with 250k args", function () {
    function target() { return arguments.length; }
    var huge = new Array(250000);
    try {
      var n = target.apply(null, huge);
      return n === 250000 ? true : { count: n };
    } catch (e) {
      if (e instanceof RangeError) return true;
      return { name: e.name };
    }
  });

  test("C6", "invalid/huge repeat count -> clean RangeError", function () {
    try {
      "a".repeat(Infinity);
      return { repeated: true };
    } catch (e) {
      if (e instanceof RangeError) return true;
      return { name: e.name };
    }
  });

  test("C7", "proxy getPrototypeOf self-cycle guarded", function () {
    var hops = 0;
    var proxy;
    proxy = new Proxy({}, {
      getPrototypeOf: function () {
        hops++;
        if (hops > 2000) throw new RangeError("cycle-break");
        return proxy;
      }
    });
    var victim = Object.create(proxy);
    try {
      var v = victim.nonexistent;
      return v === undefined ? true : { v: v, hops: hops };
    } catch (e) {
      return (e instanceof RangeError && hops <= 2001) ? true : { name: e.name, hops: hops };
    }
  });

  test("C8", "cyclic JSON.stringify throws TypeError", function () {
    var a = { id: 1 };
    a.self = a;
    try {
      JSON.stringify(a);
      return { threw: false };
    } catch (e) {
      return e instanceof TypeError ? true : { name: e.name };
    }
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
  if (f > 0) throw new Error("torture 07 failed: " + f);
})();
