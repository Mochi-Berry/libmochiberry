// Torture 12: ES2024-2027 misc builtins + promise edge cases.
// Run: mbjs.exe probe/torture/12_misc_es2024_2027.js
(function () {
  "use strict";
  var results = [];
  function test(id, name, fn) {
    try {
      var r = fn();
      if (r === true) results.push([id, "PASS", name, ""]);
      else if (r && r.skip) results.push([id, "SKIP", name, r.skip]);
      else results.push([id, "FAIL", name, JSON.stringify(r)]);
    } catch (e) {
      results.push([id, "FAIL", name, "THREW " + e.name + ": " + e.message]);
    }
  }

  test("X1", "JSON.parse __proto__ stays own data property", function () {
    var j = JSON.parse('{"__proto__":{"polluted":true}}');
    var own = Object.prototype.hasOwnProperty.call(j, "__proto__");
    var clean = ({}).polluted === undefined;
    var protoOk = Object.getPrototypeOf(j) === Object.prototype;
    return own && clean && protoOk ? true :
      { own: own, clean: clean, protoOk: protoOk };
  });

  test("X2", "Map.getOrInsertComputed skips callback when present", function () {
    if (typeof Map.prototype.getOrInsertComputed !== "function")
      return { skip: "no Map.getOrInsertComputed" };
    var m = new Map();
    var calls = 0;
    m.set("a", 1);
    var v = m.getOrInsertComputed("a", function (k) { calls++; return 2; });
    var v2 = m.getOrInsertComputed("b", function (k) { calls++; return k + "1"; });
    return v === 1 && v2 === "b1" && calls === 1 && m.get("b") === "b1" ? true :
      { v: v, v2: v2, calls: calls };
  });

  test("X3", "Set methods union/intersection/difference", function () {
    if (typeof Set.prototype.union !== "function")
      return { skip: "no Set methods" };
    var a = new Set([1, 2, 3]);
    var b = new Set([3, 4]);
    var union = [...a.union(b)].sort().join(",");
    var inter = [...a.intersection(b)].join(",");
    var diff = [...a.difference(b)].sort().join(",");
    var sym = [...a.symmetricDifference(b)].sort().join(",");
    var sub = a.isSubsetOf(new Set([1, 2, 3, 4]));
    var ok = union === "1,2,3,4" && inter === "3" &&
             diff === "1,2" && sym === "1,2,4" && sub === true;
    return ok ? true : { union: union, inter: inter, diff: diff, sym: sym, sub: sub };
  });

  test("X4", "JSON.rawJSON round-trip", function () {
    if (typeof JSON.rawJSON !== "function") return { skip: "no JSON.rawJSON" };
    var s = JSON.stringify({ a: JSON.rawJSON("123"), b: JSON.rawJSON("true") });
    var raw = JSON.rawJSON("true").rawJSON;
    return s === '{"a":123,"b":true}' && raw === "true" ? true :
      { s: s, raw: raw };
  });

  test("X5", "Uint8Array.fromBase64", function () {
    if (typeof Uint8Array.fromBase64 !== "function")
      return { skip: "no Uint8Array.fromBase64" };
    var arr = [...Uint8Array.fromBase64("SGk=")];
    return arr.length === 2 && arr[0] === 72 && arr[1] === 105 ? true : arr;
  });

  test("X6", "Float16Array basics", function () {
    if (typeof Float16Array !== "function") return { skip: "no Float16Array" };
    var f = new Float16Array([1.5, -2.25]);
    return f.length === 2 && f[0] === 1.5 && f[1] === -2.25 ? true :
      { len: f.length, a: f[0], b: f[1] };
  });

  test("X7", "Math.sumPrecise accurate summation", function () {
    if (typeof Math.sumPrecise !== "function")
      return { skip: "no Math.sumPrecise" };
    var r = Math.sumPrecise([1e20, 1, -1e20]);
    return r === 1 ? true : { r: r };
  });

  test("X8", "Object.groupBy basic", function () {
    if (typeof Object.groupBy !== "function")
      return { skip: "no Object.groupBy" };
    var g = Object.groupBy([1, 2, 3, 4], function (x) {
      return x % 2 === 0 ? "even" : "odd";
    });
    return g.odd.join(",") === "1,3" && g.even.join(",") === "2,4" ? true : g;
  });

  test("X9", "Error cause option", function () {
    var e = new Error("outer", { cause: new Error("inner") });
    return e.cause && e.cause.message === "inner" ? true : { cause: e.cause };
  });

  var asyncChecks = [];
  asyncChecks.push(function () {
    if (typeof Promise.withResolvers !== "function")
      return Promise.resolve({ id: "X10", name: "Promise.withResolvers",
        res: { skip: "missing" } });
    var d = Promise.withResolvers();
    d.resolve(42);
    return d.promise.then(function (v) {
      return { id: "X10", name: "Promise.withResolvers",
        res: v === 42 ? true : { v: v } };
    });
  });
  asyncChecks.push(function () {
    if (typeof Promise.try !== "function")
      return Promise.resolve({ id: "X11", name: "Promise.try", res: { skip: "missing" } });
    return Promise.all([
      Promise.try(function (a, b) { return a + b; }, 20, 22),
      Promise.try(function () { throw new RangeError("sync"); }).then(
        function () { return "resolved"; },
        function (e) { return e.name; })
    ]).then(function (arr) {
      return { id: "X11", name: "Promise.try",
        res: arr[0] === 42 && arr[1] === "RangeError" ? true : arr };
    });
  });
  asyncChecks.push(function () {
    if (typeof Promise.allKeyed !== "function")
      return Promise.resolve({ id: "X12", name: "Promise.allKeyed",
        res: { skip: "missing" } });
    return Promise.allKeyed({
      a: Promise.resolve(1),
      b: 2,
      c: Promise.resolve("x")
    }).then(function (o) {
      return { id: "X12", name: "Promise.allKeyed",
        res: o.a === 1 && o.b === 2 && o.c === "x" ? true : o };
    });
  });
  asyncChecks.push(function () {
    // Promise.allSettled with a throwing getter in an element's then.
    var bad = {};
    Object.defineProperty(bad, "then", {
      get: function () { throw new TypeError("THEN_GETTER"); }
    });
    return Promise.allSettled([1, bad, Promise.reject("R")]).then(function (arr) {
      var ok = arr.length === 3 && arr[0].status === "fulfilled" &&
               arr[0].value === 1 &&
               arr[1].status === "rejected" &&
               arr[1].reason instanceof TypeError &&
               arr[2].status === "rejected" && arr[2].reason === "R";
      return { id: "X13", name: "Promise.allSettled throwing then getter",
        res: ok ? true : arr };
    });
  });
  asyncChecks.push(function () {
    // Promise.allSettled with iterator next() throwing -> outer rejects.
    var iterable = {};
    iterable[Symbol.iterator] = function () {
      return {
        next: function () { throw new EvalError("NEXT_BOOM"); }
      };
    };
    return Promise.allSettled(iterable).then(function () {
      return { id: "X14", name: "Promise.allSettled iterator throw",
        res: { resolved: true } };
    }, function (e) {
      return { id: "X14", name: "Promise.allSettled iterator throw",
        res: e instanceof EvalError ? true : { name: e.name } };
    });
  });

  Promise.all(asyncChecks.map(function (f) { return f(); })).then(function (rows) {
    for (var i = 0; i < rows.length; i++) {
      var row = rows[i];
      var res = row.res;
      if (res === true) results.push([row.id, "PASS", row.name, ""]);
      else if (res && res.skip) results.push([row.id, "SKIP", row.name, res.skip]);
      else results.push([row.id, "FAIL", row.name, JSON.stringify(res)]);
    }
    for (var k = 0; k < results.length; k++) {
      var r = results[k];
      console.log(r[1] + " " + r[0] + " " + r[2] + (r[3] ? " :: " + r[3] : ""));
    }
    var p = 0, f = 0, s = 0;
    for (var j = 0; j < results.length; j++) {
      if (results[j][1] === "PASS") p++;
      else if (results[j][1] === "SKIP") s++;
      else f++;
    }
    console.log("SUMMARY " + p + " pass, " + f + " fail, " + s + " skip");
    if (f > 0) throw new Error("torture 12 failed: " + f);
  });
})();
