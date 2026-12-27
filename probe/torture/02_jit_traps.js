// Torture 02: JIT/mutation traps (corrected expectations vs Node).
// Run: mbjs.exe probe/torture/02_jit_traps.js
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

  test("J1", "bounds-check bypass via evil valueOf", function () {
    var arr = new Array(10, 20, 30, 40, 50);
    function sumRange(a, limit) {
      var total = 0;
      for (var i = 0; i < limit; i++) total += a[i];
      return total;
    }
    for (var w = 0; w < 10000; w++) sumRange(arr, 5);
    var sliced = false;
    var evilLimit = {
      valueOf: function () {
        if (!sliced) { sliced = true; arr.length = 1; }
        return 5;
      }
    };
    var res = sumRange(arr, evilLimit);
    if (!Number.isNaN(res)) return { res: res };
    if (arr.length !== 1) return { len: arr.length };
    return true;
  });

  test("J2", "closure upvalue sync during hot loop", function () {
    var x = 1;
    var mutator = function () { x += 100; };
    function hotCompute(fn) {
      var acc = 0;
      for (var i = 0; i < 50000; i++) {
        x++;
        if (i === 49999) fn();
        acc += x;
      }
      return acc;
    }
    var result = hotCompute(mutator);
    // sum(2..50001) + 100 = 1250075100 (original 1250025100 was wrong).
    var expected = 1250075100;
    return result === expected ? true : { result: result, expected: expected };
  });

  test("J3", "Array.prototype hole fallthrough", function () {
    var holey = new Array(3);
    holey[0] = 1;
    holey[2] = 3;
    function readMid(a) { return a[1]; }
    for (var i = 0; i < 10000; i++) readMid(holey);
    Array.prototype[1] = "POISONED_PROTO";
    var leaked = readMid(holey);
    delete Array.prototype[1];
    return leaked === "POISONED_PROTO" ? true : { leaked: leaked };
  });

  test("J4", "re-entrant JSON.stringify array mutation", function () {
    var list = [1, 2, 3, 4];
    var output = JSON.stringify(list, function (key, value) {
      if (key === "1") {
        list.length = 1;
        list.push(99, 100);
      }
      return value;
    });
    // Node reference: [1,2,100,null]
    var expected = "[1,2,100,null]";
    return output === expected ? true : { output: output, expected: expected };
  });

  test("J5", "Object.setPrototypeOf mid-use is observed", function () {
    var proto = { y: 10 };
    var base = Object.create(proto);
    var target = Object.create(base);
    target.x = 5;
    function readProp(o) { return o.x + o.y; }
    var sum = 0;
    for (var i = 0; i < 20000; i++) sum += readProp(target);
    if (sum !== 300000) return { warmupSum: sum };
    Object.setPrototypeOf(base, {
      get y() { delete target.x; return 999; }
    });
    // o.x is evaluated first (5), then the getter runs (999) -> 1004.
    var after = readProp(target);
    return after === 1004 ? true : { after: after };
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
  if (f > 0) throw new Error("torture 02 failed: " + f);
})();
