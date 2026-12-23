// Torture 13: ES2027 AsyncIterator global + async iterator helpers (brutal).
// Run: mbjs.exe probe/torture/13_async_iterator_es2027.js
(async function () {
  "use strict";
  var results = [];
  async function test(id, name, fn) {
    try {
      var r = await fn();
      if (r === true) results.push([id, "PASS", name, ""]);
      else if (r && r.skip) results.push([id, "SKIP", name, r.skip]);
      else results.push([id, "FAIL", name, JSON.stringify(r)]);
    } catch (e) {
      results.push([id, "FAIL", name, "THREW " + e.name + ": " + e.message]);
    }
  }
  async function* gen(n) {
    for (var i = 1; i <= n; i++) yield i;
  }
  function customAsync(n, onReturn) {
    var obj = {};
    obj[Symbol.asyncIterator] = function () {
      var i = 0;
      return {
        next: function () {
          return Promise.resolve(i < n ? { value: ++i, done: false } :
                                          { value: undefined, done: true });
        },
        return: function () {
          if (onReturn) onReturn();
          return Promise.resolve({ value: undefined, done: true });
        }
      };
    };
    return obj;
  }

  await test("AI1", "map + toArray", async function () {
    var a = await gen(5).map(function (x) { return x * 2; }).toArray();
    return a.join(",") === "2,4,6,8,10" ? true : a;
  });
  await test("AI2", "filter + drop + toArray", async function () {
    var b = await AsyncIterator.from(gen(6))
      .filter(function (x) { return x % 2 === 0; }).drop(1).toArray();
    return b.join(",") === "4,6" ? true : b;
  });
  await test("AI3", "take(n)", async function () {
    var c = await gen(5).take(2).toArray();
    return c.join(",") === "1,2" ? true : c;
  });
  await test("AI4", "flatMap mixed sync/async", async function () {
    var d = await (async function* () {
      yield 1; yield 2; yield 3;
    })().flatMap(function (x) {
      if (x === 1) return [10, 20];
      if (x === 2) return Promise.resolve([30]);
      return (async function* () { yield 40; yield x * 100; })();
    }).toArray();
    return d.join(",") === "10,20,30,40,300" ? true : d;
  });
  await test("AI5", "reduce without initial + index", async function () {
    var idx = [];
    var r = await gen(4).reduce(function (a, v, i) {
      idx.push(i); return a + v;
    });
    return r === 10 && idx.join(",") === "1,2,3" ? true : { r: r, idx: idx };
  });
  await test("AI6", "reduce with initial + index", async function () {
    var idx = [];
    var r = await gen(3).reduce(function (a, v, i) {
      idx.push(i); return a + v;
    }, 100);
    return r === 106 && idx.join(",") === "0,1,2" ? true : { r: r, idx: idx };
  });
  await test("AI7", "some / every / find", async function () {
    var s = await gen(5).some(function (x) { return x === 3; });
    var e = await gen(5).every(function (x) { return x < 6; });
    var f = await gen(5).find(function (x) { return x > 3; });
    return s === true && e === true && f === 4 ? true : { s: s, e: e, f: f };
  });
  await test("AI8", "forEach + thisArg", async function () {
    var sum = 0;
    var ctx = { base: 10 };
    await gen(4).forEach(function (x) { sum += x + this.base; }, ctx);
    return sum === 50 ? true : sum;
  });
  await test("AI9", "some() closes source on match", async function () {
    var closed = 0;
    var h = AsyncIterator.from(customAsync(5, function () { closed++; }));
    var got = await h.some(function (x) { return x === 2; });
    return got === true && closed === 1 ? true : { got: got, closed: closed };
  });
  await test("AI10", "break in for-await closes source", async function () {
    var closed = 0;
    var iter = customAsync(5, function () { closed++; });
    for await (var v of AsyncIterator.from(iter).map(function (x) { return x; })) {
      if (v === 2) break;
    }
    return closed === 1 ? true : { closed: closed };
  });
  await test("AI11", "mapper throw closes source", async function () {
    var closed = 0;
    var caught = "";
    try {
      await AsyncIterator.from(customAsync(5, function () { closed++; }))
        .map(function () { throw new Error("BOOM"); }).toArray();
    } catch (e) { caught = e.message; }
    return caught === "BOOM" && closed === 1 ? true :
      { caught: caught, closed: closed };
  });
  await test("AI12", "sync iterable wrap awaits values + closes", async function () {
    var closed = 0;
    var sync = {};
    sync[Symbol.iterator] = function () {
      var i = 0;
      return {
        next: function () {
          return { value: Promise.resolve(++i * 10), done: false };
        },
        return: function () {
          closed++;
          return { done: true };
        }
      };
    };
    var a = await AsyncIterator.from(sync).take(2).toArray();
    return a.join(",") === "10,20" && closed === 1 ? true :
      { a: a, closed: closed };
  });
  await test("AI13", "helper asyncIterable + return(value)", async function () {
    var h = gen(5).map(function (x) { return x; });
    if (h[Symbol.asyncIterator]() !== h) return "not iterable self";
    var first = await h.next();
    var ret = await h.return(99);
    var after = await h.next();
    return first.value === 1 && ret.done === true && ret.value === 99 &&
           after.done === true ? true : { first: first, ret: ret, after: after };
  });
  await test("AI14", "AsyncIterator.concat + early close", async function () {
    var cc = await AsyncIterator.concat(gen(2), [3, 4]).toArray();
    if (cc.join(",") !== "1,2,3,4") return cc;
    var closed = 0;
    var first = customAsync(1);
    var second = customAsync(5, function () { closed++; });
    for await (var v of AsyncIterator.concat(first, second)) {
      if (v === 3) break; // comes from second: closing it must call return()
    }
    return closed === 1 ? true : { closed: closed };
  });
  await test("AI15", "AsyncIterator abstract constructor", async function () {
    var t1 = null, t2 = null;
    try { new AsyncIterator(); } catch (e) { t1 = e.name; }
    try { AsyncIterator(); } catch (e) { t2 = e.name; }
    return t1 === "TypeError" && t2 === "TypeError" ? true :
      { t1: t1, t2: t2 };
  });
  await test("AI16", "invalid mapper throws TypeError synchronously", async function () {
    var th = null;
    try { gen(2).map(123); } catch (e) { th = e.name; }
    var th2 = null;
    try { gen(2).filter(null); } catch (e) { th2 = e.name; }
    return th === "TypeError" && th2 === "TypeError" ? true :
      { th: th, th2: th2 };
  });
  await test("AI17", "reduce empty without initial rejects", async function () {
    var rej = null;
    try { await AsyncIterator.from([]).reduce(function (a, b) { return a + b; }); }
    catch (e) { rej = e.name; }
    return rej === "TypeError" ? true : { rej: rej };
  });
  await test("AI18", "take(0) closes source on first next", async function () {
    var closed = 0;
    var tr = await AsyncIterator.prototype.take
      .call(customAsync(5, function () { closed++; }), 0).next();
    return tr.done === true && closed === 1 ? true :
      { tr: tr, closed: closed };
  });
  await test("AI19", "drop(Infinity) drains without yielding", async function () {
    var a = await gen(3).drop(Infinity).toArray();
    return a.length === 0 ? true : a;
  });
  await test("AI20", "AsyncIterator.from identity + sync validation", async function () {
    var g = gen(2);
    if (AsyncIterator.from(g) !== g) return "async generator not returned as-is";
    var th = null;
    try { AsyncIterator.from(123); } catch (e) { th = e.name; }
    return th === "TypeError" ? true : { th: th };
  });
  await test("AI21", "AsyncIterator.prototype is in generator chain", async function () {
    var ag = gen(1);
    var p = ag;
    var found = false;
    for (var i = 0; i < 8 && p; i++) {
      if (p === AsyncIterator.prototype) { found = true; break; }
      p = Object.getPrototypeOf(p);
    }
    return found ? true : "AsyncIterator.prototype not in chain";
  });
  await test("AI22", "Symbol.asyncDispose closes helper source", async function () {
    var closed = 0;
    var h = AsyncIterator.from(customAsync(5, function () { closed++; }));
    await h.next();
    if (typeof h[Symbol.asyncDispose] !== "function") return "no asyncDispose";
    await h[Symbol.asyncDispose]();
    return closed === 1 ? true : { closed: closed };
  });
  await test("AI23", "source return rejection propagates", async function () {
    var bad = {};
    bad[Symbol.asyncIterator] = function () {
      return {
        next: function () { return Promise.resolve({ value: 1, done: false }); },
        return: function () { return Promise.reject(new RangeError("ret")); }
      };
    };
    var rej = null;
    try { await AsyncIterator.from(bad).take(1).toArray(); }
    catch (e) { rej = e.name; }
    return rej === "RangeError" ? true : { rej: rej };
  });
  await test("AI24", "filter error propagates + closes source", async function () {
    var closed = 0;
    var msg = null;
    try {
      await AsyncIterator.from(customAsync(5, function () { closed++; }))
        .filter(function (x) {
          if (x === 2) throw new Error("FILTER_ERR");
          return true;
        }).toArray();
    } catch (e) { msg = e.message; }
    return msg === "FILTER_ERR" && closed === 1 ? true :
      { msg: msg, closed: closed };
  });
  await test("AI25", "lazy take pulls only needed source items", async function () {
    var nexts = 0;
    var src = {};
    src[Symbol.asyncIterator] = function () {
      return {
        next: function () {
          nexts++;
          return Promise.resolve({ value: nexts, done: false });
        },
        return: function () { return Promise.resolve({ done: true }); }
      };
    };
    var out = await AsyncIterator.from(src).map(function (x) { return x; })
      .take(3).toArray();
    return out.join(",") === "1,2,3" && nexts === 3 ? true :
      { out: out, nexts: nexts };
  });
  await test("AI26", "flatMap break closes inner and outer", async function () {
    var closedInner = 0, closedOuter = 0;
    var outer = customAsync(3, function () { closedOuter++; });
    var inner = customAsync(5, function () { closedInner++; });
    var helper = AsyncIterator.from(outer).flatMap(function () {
      return inner;
    });
    for await (var v of helper) { if (v === 2) break; }
    return closedInner >= 1 && closedOuter === 1 ? true :
      { closedInner: closedInner, closedOuter: closedOuter };
  });
  await test("AI27", "large async pipeline (2000 items)", async function () {
    var out = await gen(2000)
      .map(function (x) { return x * 2; })
      .filter(function (x) { return x % 3 === 0; })
      .drop(10)
      .take(100)
      .reduce(function (a, b) { return a + b; }, 0);
    return typeof out === "number" && out > 0 ? true : out;
  });
  await test("AI28", "helper stays done after completion", async function () {
    var h = gen(2).map(function (x) { return x; });
    await h.next(); await h.next();
    var d1 = await h.next();
    var d2 = await h.next();
    return d1.done === true && d2.done === true ? true :
      { d1: d1, d2: d2 };
  });
  await test("AI29", "helper toStringTag + no throw method", async function () {
    var h = gen(2).map(function (x) { return x; });
    var tag = Object.prototype.toString.call(h);
    return tag === "[object AsyncIterator Helper]" &&
           typeof h.throw === "undefined" ? true : { tag: tag };
  });

  for (var k = 0; k < results.length; k++) {
    var row = results[k];
    console.log(row[1] + " " + row[0] + " " + row[2] +
                (row[3] ? " :: " + row[3] : ""));
  }
  var p = 0, f = 0, s = 0;
  for (var j = 0; j < results.length; j++) {
    if (results[j][1] === "PASS") p++;
    else if (results[j][1] === "SKIP") s++;
    else f++;
  }
  console.log("SUMMARY " + p + " pass, " + f + " fail, " + s + " skip");
  if (f > 0) throw new Error("torture 13 failed: " + f);
})();
