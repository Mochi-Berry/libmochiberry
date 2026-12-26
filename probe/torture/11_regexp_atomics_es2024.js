// Torture 11: RegExp ES2025 + ES2024 arrays/strings + Atomics + corrected D11.
// Run: mbjs.exe probe/torture/11_regexp_atomics_es2024.js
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

  test("G1", "RegExp.escape produces literal match", function () {
    if (typeof RegExp.escape !== "function") return { skip: "no RegExp.escape" };
    var s = "a.b*c";
    var rx = new RegExp(RegExp.escape(s));
    return rx.test("a.b*c") && !rx.test("aXbXc") ? true :
      { esc: RegExp.escape(s) };
  });

  test("G2", "RegExp.escape special chars", function () {
    if (typeof RegExp.escape !== "function") return { skip: "no RegExp.escape" };
    var s = "hello world$ (x) [y] {z} ^ | \\ + ?";
    var rx = new RegExp("^" + RegExp.escape(s) + "$");
    return rx.test(s) && !rx.test(s + "!") ? true : { esc: RegExp.escape(s) };
  });

  test("G3", "duplicate named groups in alternatives (ES2025)", function () {
    try {
      var rx = new RegExp("(?<a>x)|(?<a>y)");
      var m1 = rx.exec("x");
      var m2 = rx.exec("y");
      return m1 && m1.groups.a === "x" &&
             m2 && m2.groups.a === "y" ? true :
        { m1: m1 && m1.groups, m2: m2 && m2.groups };
    } catch (e) {
      return { error: e.name };
    }
  });

  test("G4", "duplicate named groups same sequence -> SyntaxError", function () {
    try {
      new RegExp("(?<a>x)(?<a>y)");
      return { threw: false };
    } catch (e) {
      return e instanceof SyntaxError ? true : { name: e.name };
    }
  });

  test("G5", "lookbehind variable length + sticky", function () {
    try {
      var rx = new RegExp("(?<=foo\\d+)bar", "gy");
      var str = "foo123barfoo456bar";
      rx.lastIndex = { valueOf: function () { return 6; } };
      var m = rx.exec(str);
      return m && m[0] === "bar" && rx.lastIndex === 9 ? true :
        { m: m && m[0], lastIndex: rx.lastIndex };
    } catch (e) {
      return { error: e.name };
    }
  });

  test("G6", "unicode property escapes + dotAll + matchAll", function () {
    try {
      var letters = /\p{L}+/gu;
      var found = "abc123XYZ".match(letters);
      if (found.join(",") !== "abc,XYZ") return { found: found };
      if (!/^a.b$/s.test("a\nb")) return "dotAll failed";
      var all = [..."a1b2".matchAll(/([a-z])(\d)/g)];
      return all.length === 2 && all[1][2] === "2" ? true : "matchAll failed";
    } catch (e) {
      return { error: e.name };
    }
  });

  test("G7", "String.isWellFormed / toWellFormed", function () {
    if (typeof String.prototype.isWellFormed !== "function")
      return { skip: "no isWellFormed" };
    var lone = "\uD800";
    var paired = "\uD83D\uDE80";
    if (lone.isWellFormed() !== false) return "lone surrogate should be malformed";
    if (paired.isWellFormed() !== true) return "paired surrogate should be wellformed";
    if (typeof lone.toWellFormed === "function") {
      var fixed = lone.toWellFormed();
      if (fixed.isWellFormed() !== true) return "toWellFormed failed";
    }
    return true;
  });

  test("G8", "Array.toSpliced immutable", function () {
    if (typeof Array.prototype.toSpliced !== "function")
      return { skip: "no toSpliced" };
    var orig = [1, 2, 3, 4];
    var sp = orig.toSpliced(1, 2, 99);
    return orig.length === 4 && orig[1] === 2 &&
           sp.length === 3 && sp[1] === 99 ? true :
      { orig: orig, sp: sp };
  });

  test("G9", "Array.with out-of-bounds RangeError", function () {
    if (typeof Array.prototype.with !== "function")
      return { skip: "no Array.with" };
    try {
      [1, 2, 3].with(99, 0);
      return { threw: false };
    } catch (e) {
      return e instanceof RangeError ? true : { name: e.name };
    }
  });

  test("G10", "corrected D2: detached TA property access", function () {
    if (typeof ArrayBuffer.prototype.transfer !== "function")
      return { skip: "no AB.transfer" };
    var ab = new ArrayBuffer(16);
    var ta = new Int32Array(ab);
    ta[0] = 0x41414141;
    ab.transfer();
    var getR, setThrew = null, sliceThrew = null;
    try { getR = ta[0]; } catch (e) { getR = "THREW:" + e.name; }
    try { ta[0] = 1; } catch (e) { setThrew = e.name; }
    try { ta.slice(0, 1); } catch (e) { sliceThrew = e.name; }
    return (getR === undefined && setThrew === null &&
            sliceThrew === "TypeError") ? true :
      { getR: String(getR), setThrew: setThrew, sliceThrew: sliceThrew };
  });

  test("G11", "Atomics add/sub/compareExchange", function () {
    if (typeof SharedArrayBuffer !== "function" || typeof Atomics === "undefined")
      return { skip: "no Atomics/SAB" };
    var sab = new SharedArrayBuffer(16);
    var i32 = new Int32Array(sab);
    i32[0] = 10;
    Atomics.add(i32, 0, 5);
    Atomics.sub(i32, 0, 3);
    var cas = Atomics.compareExchange(i32, 0, 12, 100);
    var val = Atomics.load(i32, 0);
    return cas === 12 && val === 100 ? true : { cas: cas, val: val };
  });

  test("G12", "growable SharedArrayBuffer", function () {
    if (typeof SharedArrayBuffer !== "function")
      return { skip: "no SharedArrayBuffer" };
    try {
      var sab = new SharedArrayBuffer(16, { maxByteLength: 64 });
      var isGrow = sab.growable === true;
      var before = sab.byteLength;
      sab.grow(32);
      var after = sab.byteLength;
      return isGrow && before === 16 && after === 32 ? true :
        { isGrow: isGrow, before: before, after: after };
    } catch (e) {
      return { error: e.name };
    }
  });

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
  if (f > 0) throw new Error("torture 11 failed: " + f);
})();
