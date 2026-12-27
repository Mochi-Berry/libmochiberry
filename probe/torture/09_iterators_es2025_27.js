// Torture 09: Iterator / AsyncIterator / ES2025-2027 helpers (Batch E).
// Run: mbjs.exe probe/torture/09_iterators_es2025_27.js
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

  test("E1", "Iterator.from basic", function () {
    if (typeof Iterator === "undefined" || typeof Iterator.from !== "function")
      return { skip: "Iterator.from missing" };
    var arr = Iterator.from([10, 20, 30]).toArray();
    return arr.length === 3 && arr[0] === 10 && arr[2] === 30 ? true : arr;
  });

  test("E2", "Iterator.prototype helpers present", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var want = ["map", "filter", "take", "drop", "flatMap", "reduce",
                "toArray", "forEach", "some", "every", "find"];
    var missing = want.filter(function (m) {
      return typeof Iterator.prototype[m] !== "function";
    });
    return missing.length === 0 ? true : { missing: missing };
  });

  test("E3", "take() closes source when loop breaks", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var closed = 0;
    var src = {};
    src[Symbol.iterator] = function () {
      var i = 0;
      return {
        next: function () { return { value: i++, done: false }; },
        return: function () { closed++; return { done: true }; }
      };
    };
    var got = -1;
    for (var v of Iterator.from(src).take(5)) { got = v; break; }
    return got === 0 && closed >= 1 ? true : { got: got, closed: closed };
  });

  test("E4", "map() propagates source exception", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var err = new TypeError("SRC_ERR");
    var src = {};
    src[Symbol.iterator] = function () {
      return {
        next: function () { throw err; },
        return: function () { return { done: true }; }
      };
    };
    var caught = null;
    try {
      Iterator.from(src).map(function (x) { return x * 2; }).toArray();
    } catch (e) { caught = e; }
    return caught === err ? true : { same: caught === err };
  });

  test("E5", "take(0) never pulls next()", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var nexts = 0;
    var src = {};
    src[Symbol.iterator] = function () {
      return {
        next: function () { nexts++; return { value: 1, done: false }; },
        return: function () { return { done: true }; }
      };
    };
    var got = Iterator.from(src).take(0).toArray();
    return got.length === 0 && nexts === 0 ? true : { got: got, nexts: nexts };
  });

  test("E6", "AsyncIterator.prototype helpers (ES2027)", function () {
    if (typeof AsyncIterator !== "function")
      return { missing: "AsyncIterator global" };
    var want = ["map", "filter", "take", "drop", "flatMap", "reduce",
                "toArray", "forEach", "some", "every", "find"];
    var missing = want.filter(function (m) {
      return typeof AsyncIterator.prototype[m] !== "function";
    });
    return missing.length === 0 ? true : { missing: missing };
  });

  test("E7", "AsyncGenerator inherits async helpers (ES2027)", function () {
    if (typeof AsyncIterator !== "function")
      return { missing: "AsyncIterator global" };
    async function* gen() { yield 1; }
    var it = gen();
    var ok = typeof it.map === "function" &&
             typeof it.take === "function" &&
             typeof it.toArray === "function";
    return ok ? true : { missing: "async generator helpers" };
  });

  test("E9", "Iterator.zip with unequal lengths", function () {
    if (typeof Iterator === "undefined" || typeof Iterator.zip !== "function")
      return { skip: "Iterator.zip missing" };
    var z = Iterator.zip([[1, 2, 3], ["a", "b"]]).toArray();
    return z.length === 2 && z[0][0] === 1 && z[0][1] === "a" &&
           z[1][0] === 2 && z[1][1] === "b" ? true : z;
  });

  test("E10", "Iterator.flatMap nested", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var out = Iterator.from([1, 2, 3])
      .flatMap(function (x) { return [x, x * 10]; }).toArray();
    return out.length === 6 && out[0] === 1 && out[1] === 10 &&
           out[5] === 30 ? true : out;
  });

  test("E11", "Iterator.drop / chunks", function () {
    if (typeof Iterator === "undefined") return { skip: "no Iterator" };
    var dropped = Iterator.from([1, 2, 3, 4]).drop(2).toArray();
    if (dropped.join(",") !== "3,4") return { dropped: dropped };
    if (typeof Iterator.from([1, 2]).chunks !== "function")
      return { skip: "Iterator.chunks missing" };
    var chunks = Iterator.from([1, 2, 3, 4, 5]).chunks(2).toArray();
    return chunks.length === 3 && chunks[0].join(",") === "1,2" &&
           chunks[2].join(",") === "5" ? true : chunks;
  });

  var asyncChecks = [];

  asyncChecks.push(function () {
    if (typeof Array.fromAsync !== "function")
      return Promise.resolve({ id: "E8", name: "Array.fromAsync", res: { skip: "missing" } });
    return Array.fromAsync([1, 2, 3]).then(function (arr) {
      return { id: "E8", name: "Array.fromAsync", res:
        arr.length === 3 && arr[2] === 3 ? true : arr };
    });
  });

  asyncChecks.push(function () {
    if (typeof Array.fromAsync !== "function")
      return Promise.resolve({ id: "E12", name: "Array.fromAsync with async mapper",
        res: { skip: "missing" } });
    return Array.fromAsync([1, 2, 3], function (x) {
      return Promise.resolve(x * 2);
    }).then(function (arr) {
      return { id: "E12", name: "Array.fromAsync with async mapper", res:
        arr.length === 3 && arr[0] === 2 && arr[2] === 6 ? true : arr };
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
    if (f > 0) throw new Error("torture 09 failed: " + f);
  });
})();
