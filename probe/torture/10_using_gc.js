// Torture 10: Explicit Resource Management (using) + GC helpers (Batch F).
// Run: mbjs.exe probe/torture/10_using_gc.js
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

  test("F1", "using disposes in LIFO order", function () {
    if (typeof Symbol.dispose !== "symbol") return { skip: "no Symbol.dispose" };
    var order = [];
    {
      using a = { [Symbol.dispose]: function () { order.push("A"); } };
      using b = { [Symbol.dispose]: function () { order.push("B"); } };
      using c = { [Symbol.dispose]: function () { order.push("C"); } };
    }
    return order.join(",") === "C,B,A" ? true : order;
  });

  test("F2", "using throw wraps SuppressedError", function () {
    if (typeof Symbol.dispose !== "symbol" || typeof SuppressedError !== "function")
      return { skip: "no SuppressedError" };
    var sup = null;
    try {
      {
        using a = { [Symbol.dispose]: function () { throw new Error("DISPOSE_ERR"); } };
        throw new Error("BODY_ERR");
      }
    } catch (e) { sup = e; }
    if (!sup || sup.name !== "SuppressedError") return { name: sup && sup.name };
    return (sup.error && sup.error.message === "DISPOSE_ERR" &&
            sup.suppressed && sup.suppressed.message === "BODY_ERR") ? true :
      { errMsg: sup.error && sup.error.message,
        supMsg: sup.suppressed && sup.suppressed.message };
  });

  test("F3", "using null / undefined is skipped", function () {
    if (typeof Symbol.dispose !== "symbol") return { skip: "no Symbol.dispose" };
    var ok = false;
    {
      using x = null;
      using y = undefined;
      ok = true;
    }
    return ok ? true : { ok: ok };
  });

  test("F4", "using disposes per loop iteration", function () {
    if (typeof Symbol.dispose !== "symbol") return { skip: "no Symbol.dispose" };
    var order = [];
    for (var i = 0; i < 3; i++) {
      using x = { [Symbol.dispose]: function () { order.push(i); } };
      void x;
    }
    return order.join(",") === "0,1,2" ? true : order;
  });

  test("F5", "DisposableStack.move transfers ownership", function () {
    if (typeof DisposableStack !== "function") return { skip: "no DisposableStack" };
    var order = [];
    {
      using stack = new DisposableStack();
      stack.defer(function () { order.push("orig"); });
      var moved = stack.move();
      using stack2 = moved;
      stack2.defer(function () { order.push("moved"); });
    }
    // moved stack disposes in LIFO: added-last "moved", then "orig".
    return order.join(",") === "moved,orig" ? true : order;
  });

  test("F6", "Symbol.asyncDispose exists", function () {
    return typeof Symbol.asyncDispose === "symbol" ? true :
      { skip: "Symbol.asyncDispose missing" };
  });

  test("F7", "DisposableStack.use disposes resource", function () {
    if (typeof DisposableStack !== "function") return { skip: "no DisposableStack" };
    var called = 0;
    {
      var stack = new DisposableStack();
      stack.use({ [Symbol.dispose]: function () { called++; } });
      stack.dispose();
    }
    return called === 1 ? true : { called: called };
  });

  test("F8", "FinalizationRegistry register/unregister", function () {
    if (typeof FinalizationRegistry !== "function")
      return { skip: "no FinalizationRegistry" };
    var fr = new FinalizationRegistry(function () {});
    var obj = {};
    fr.register(obj, "token");
    fr.unregister(obj);
    return true;
  });

  test("F9", "WeakRef.deref returns live target", function () {
    if (typeof WeakRef !== "function") return { skip: "no WeakRef" };
    var target = { x: 1 };
    var wr = new WeakRef(target);
    return wr.deref() === target ? true : { same: wr.deref() === target };
  });

  test("F10", "SuppressedError constructor fields", function () {
    if (typeof SuppressedError !== "function") return { skip: "no SuppressedError" };
    var e = new SuppressedError(new Error("primary"), new Error("secondary"), "msg");
    return (e.name === "SuppressedError" &&
            e.error.message === "primary" &&
            e.suppressed.message === "secondary" &&
            e.message === "msg") ? true :
      { name: e.name, msg: e.message };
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
  if (f > 0) throw new Error("torture 10 failed: " + f);
})();
