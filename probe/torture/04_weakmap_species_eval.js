// Torture 04: WeakMap ephemeron GC, Symbol.species, async finally, eval scope.
// Run: mbjs.exe probe/torture/04_weakmap_species_eval.js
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

  test("G1", "WeakMap ephemeron cycle GC", function () {
    var wrKey = null;
    var wrVal = null;
    (function createCycle() {
      var wm = new WeakMap();
      var keyObj = { name: "ephemeron_key" };
      var valObj = { backRef: keyObj, payload: new Array(1000).fill(7) };
      wm.set(keyObj, valObj);
      if (typeof WeakRef === "function") {
        wrKey = new WeakRef(keyObj);
        wrVal = new WeakRef(valObj);
      }
      globalThis.__tempWM = wm;
    })();
    for (var i = 0; i < 20000; i++) new Array(32);
    delete globalThis.__tempWM;
    if (!wrKey) return true; // WeakRef unavailable: still must not crash
    var keyAlive = wrKey.deref() !== undefined;
    var valAlive = wrVal.deref() !== undefined;
    // Because the value refers back to the key, an ephemeron GC must collect both.
    return (!keyAlive && !valAlive) ? true :
      { keyAlive: keyAlive, valAlive: valAlive };
  });

  test("S1", "Symbol.species hijack in Array.map", function () {
    class EvilArray extends Array {
      static get [Symbol.species]() {
        return function () { return { length: 0 }; };
      }
    }
    var ea = new EvilArray(10, 20, 30, 40);
    var mapped = ea.map(function (x) { return x * 2; });
    var ok = typeof mapped === "object" &&
             !(mapped instanceof Array) &&
             Reflect.get(mapped, 0) === 20 &&
             Reflect.get(mapped, 3) === 80;
    return ok ? true : { mapped: mapped };
  });

  test("E1", "direct vs indirect eval scope isolation", function () {
    var localSecret = "LOCAL_SECRET_DO_NOT_LEAK";
    globalThis.__evalGlobal = "GLOBAL_ONLY";
    var indirectEval = eval;
    var directSawLocal = false;
    var indirectLeakedLocal = false;
    try {
      directSawLocal = (eval("localSecret") === "LOCAL_SECRET_DO_NOT_LEAK");
    } catch (e) { directSawLocal = false; }
    try {
      var val = indirectEval(
        "typeof localSecret !== 'undefined' ? localSecret : 'SAFE'");
      indirectLeakedLocal = (val === "LOCAL_SECRET_DO_NOT_LEAK");
    } catch (e) { indirectLeakedLocal = false; }
    delete globalThis.__evalGlobal;
    return (directSawLocal === true && indirectLeakedLocal === false) ? true :
      { directSawLocal: directSawLocal, indirectLeakedLocal: indirectLeakedLocal };
  });

  test("T1", "TypedArray.sort with mutating comparator", function () {
    var ta = new Int32Array([50, 10, 40, 20, 30]);
    var calls = 0;
    ta.sort(function (a, b) {
      calls++;
      if (calls === 3) ta.fill(-999);
      return a - b;
    });
    return ta.length === 5 ? true : { len: ta.length };
  });

  async function trickyAsync() {
    try {
      await Promise.reject(new Error("ORIGINAL_BOOM"));
    } finally {
      return "OVERRIDDEN_BY_FINALLY";
    }
  }

  function asyncFinally() {
    return trickyAsync().then(function (res) {
      return res === "OVERRIDDEN_BY_FINALLY" ? true : { value: res };
    }, function (e) {
      return { leakedError: e.message };
    });
  }

  asyncFinally().then(function (r) {
    if (r === true) results.push(["A1", "PASS", "async finally overrides rejection", ""]);
    else results.push(["A1", "FAIL", "async finally overrides rejection", JSON.stringify(r)]);
    for (var k = 0; k < results.length; k++) {
      var row = results[k];
      console.log(row[1] + " " + row[0] + " " + row[2] + (row[3] ? " :: " + row[3] : ""));
    }
    var p = 0, f = 0;
    for (var j = 0; j < results.length; j++) {
      if (results[j][1] === "PASS") p++; else if (results[j][1] === "FAIL") f++;
    }
    console.log("SUMMARY " + p + " pass, " + f + " fail");
    if (f > 0) throw new Error("torture 04 failed: " + f);
  });
})();
