// Torture 06: Proxy invariant enforcement (ECMA-262 internal methods).
// Run: mbjs.exe probe/torture/06_proxy_invariants.js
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
  function throwsTypeError(fn) {
    try { fn(); return false; }
    catch (e) { return e instanceof TypeError; }
  }

  test("B1", "get invariant non-configurable data", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 42, writable: false, configurable: false });
    var p = new Proxy(t, { get: function () { return 999; } });
    if (!throwsTypeError(function () { return p.x; })) return "get should throw";
    var p2 = new Proxy(t, { get: function () { return 42; } });
    return p2.x === 42 ? true : "same value should succeed";
  });

  test("B2", "get invariant non-configurable accessor", function () {
    var t = {};
    Object.defineProperty(t, "x", { get: undefined, configurable: false });
    var pBad = new Proxy(t, { get: function () { return 1; } });
    if (!throwsTypeError(function () { return pBad.x; })) return "bad get should throw";
    var pOk = new Proxy(t, { get: function () { return undefined; } });
    return pOk.x === undefined ? true : "undefined get should pass";
  });

  test("B3", "set invariant non-writable data", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, writable: false, configurable: false });
    var p = new Proxy(t, { set: function () { return true; } });
    if (!throwsTypeError(function () { Reflect.set(p, "x", 2); })) return "set should throw";
    return t.x === 1 ? true : "target mutated";
  });

  test("B4", "set invariant accessor without setter", function () {
    var t = {};
    Object.defineProperty(t, "x", { get: function () { return 1; }, configurable: false });
    var p = new Proxy(t, { set: function () { return true; } });
    if (!throwsTypeError(function () { Reflect.set(p, "x", 2); })) return "set should throw";
    return true;
  });

  test("B5", "defineProperty invariant incompatible", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, writable: false, configurable: false });
    var p = new Proxy(t, {
      defineProperty: function () { return true; }
    });
    if (!throwsTypeError(function () {
      Object.defineProperty(p, "x", { value: 2 });
    })) return "should throw";
    return true;
  });

  test("B6", "defineProperty cannot add on non-extensible target", function () {
    var t = Object.preventExtensions({});
    var p = new Proxy(t, {
      defineProperty: function () { return true; }
    });
    if (!throwsTypeError(function () {
      Object.defineProperty(p, "x", { value: 1, configurable: true });
    })) return "should throw";
    return true;
  });

  test("B7", "deleteProperty non-configurable invariant", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, configurable: false });
    var p = new Proxy(t, {
      deleteProperty: function () { return true; }
    });
    if (!throwsTypeError(function () { delete p.x; })) return "delete should throw";
    return true;
  });

  test("B8", "getPrototypeOf non-extensible invariant", function () {
    var t = Object.preventExtensions({});
    var other = { z: 1 };
    var p = new Proxy(t, {
      getPrototypeOf: function () { return other; }
    });
    if (!throwsTypeError(function () { Object.getPrototypeOf(p); })) return "should throw";
    return true;
  });

  test("B9", "setPrototypeOf non-extensible invariant", function () {
    var t = Object.preventExtensions({});
    var p = new Proxy(t, {
      setPrototypeOf: function () { return true; }
    });
    if (!throwsTypeError(function () { Object.setPrototypeOf(p, {}); })) return "should throw";
    return true;
  });

  test("B10", "getOwnPropertyDescriptor non-configurable trap", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, configurable: false });
    var p = new Proxy(t, {
      getOwnPropertyDescriptor: function () { return undefined; }
    });
    if (!throwsTypeError(function () { Object.getOwnPropertyDescriptor(p, "x"); }))
      return "should throw";
    return true;
  });

  test("B11", "ownKeys missing non-configurable key", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, configurable: false });
    var p = new Proxy(t, {
      ownKeys: function () { return []; }
    });
    if (!throwsTypeError(function () { Object.keys(p); })) return "Object.keys should throw";
    if (!throwsTypeError(function () { Object.getOwnPropertyNames(p); })) return "gopn should throw";
    return true;
  });

  test("B12", "ownKeys extra key on non-extensible target", function () {
    var t = Object.preventExtensions({ a: 1 });
    var p = new Proxy(t, {
      ownKeys: function () { return ["a", "b"]; }
    });
    if (!throwsTypeError(function () { Object.getOwnPropertyNames(p); })) return "should throw";
    return true;
  });

  test("B13", "isExtensible trap consistency", function () {
    var t = {};
    var p = new Proxy(t, {
      isExtensible: function () { return false; }
    });
    if (!throwsTypeError(function () { Object.isExtensible(p); })) return "should throw";
    return true;
  });

  test("B14", "preventExtensions trap consistency", function () {
    var t = {};
    var p = new Proxy(t, {
      preventExtensions: function () { return true; }
    });
    if (!throwsTypeError(function () { Object.preventExtensions(p); })) return "should throw";
    return true;
  });

  test("B15", "has trap non-configurable invariant", function () {
    var t = {};
    Object.defineProperty(t, "x", { value: 1, configurable: false });
    var p = new Proxy(t, {
      has: function () { return false; }
    });
    if (!throwsTypeError(function () { return "x" in p; })) return "should throw";
    return true;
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
  if (f > 0) throw new Error("torture 06 failed: " + f);
})();
