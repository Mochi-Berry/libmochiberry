// Torture 01: engine quirks - number tags, NaN payloads, polymorphic deopt,
// holey arrays. Run: mbjs.exe probe/torture/01_engine_quirks.js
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

  test("Q1", "int boundary loop (no Smi/HeapNumber crash)", function () {
    var ITER = 2000000;
    var sum = 0;
    for (var i = 0; i < ITER; i++) {
      var val = 1073741824 + (i & 1023);
      sum = (sum + val) | 0;
    }
    // Deterministic modular sum; verify it's a finite int32 number.
    return typeof sum === "number" && (sum | 0) === sum;
  });

  test("Q2", "custom NaN payload isolation", function () {
    var buf = new ArrayBuffer(8);
    var u32 = new Uint32Array(buf);
    var f64 = new Float64Array(buf);
    u32[0] = 0x00001337;
    u32[1] = 0xFFFE0000;
    var poisonedNaN = f64[0];
    var arr = [poisonedNaN, { marker: "safe" }, 42];
    var ok = Number.isNaN(arr[0]) && arr[1] && arr[1].marker === "safe" &&
             arr[2] === 42;
    if (!ok) return { isNaN: Number.isNaN(arr[0]), obj: arr[1] };
    if (Number.isNaN(arr[1]) || arr[1].marker !== "safe") return "corrupted";
    return true;
  });

  test("Q3", "polymorphic object shapes deopt", function () {
    var total = 0;
    for (var i = 0; i < 200000; i++) {
      var obj = (i % 4 === 0) ? { a: i, b: 1 } :
                (i % 4 === 1) ? { b: 1, a: i } :
                (i % 4 === 2) ? { a: i, c: 2, b: 1 } :
                                { a: i, b: 1, d: 3 };
      total += obj.a + obj.b;
    }
    // sum (i+1) for i=0..199999 = 199999*200000/2 + 200000
    var expected = 199999 * 100000 + 200000;
    return total === expected ? true : { total: total, expected: expected };
  });

  test("Q4", "holey array / hole semantics", function () {
    var sparse = new Array(1000);
    sparse[0] = 10;
    sparse[999] = 20;
    delete sparse[0];
    var acc = 0;
    for (var i = 0; i < sparse.length; i++) {
      if (sparse[i] !== undefined) acc += sparse[i];
    }
    if (acc !== 20) return { acc: acc };
    if (0 in sparse) return "0 in sparse should be false";
    if (1 in sparse) return "1 in sparse should be false";
    if (!(999 in sparse)) return "999 in sparse should be true";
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
  if (f > 0) throw new Error("torture 01 failed: " + f);
})();
