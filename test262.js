/*
 * test262.js — MochiBerry ECMAScript 1 .. 2027+ conformance sweep.
 *
 * Covers every ECMAScript edition (ES1/ES3/ES5/ES2015..ES2027) plus the
 * TC39 Stage 1-3 proposals implemented by the engine / patch layer.
 *
 *   build/mbjs -m test262.js
 *   node test262.js              (same assertions run on V8/Node where supported)
 */
import textModule from "./tests/fixtures_262/text.txt" with { type: "text" };
import bytesModule from "./tests/fixtures_262/bytes.bin" with { type: "bytes" };
import source sourceModule from "./tests/fixtures_262/mod_source_dep.js";
import defer * as deferredNs from "./tests/fixtures_262/mod_defer_dep.js";
import * as reexportNs from "./tests/fixtures_262/mod_reexport.js";
const out = typeof print === "function" ? print : console.log;

let passed = 0;
const failures = [];

function ok(cond, name) {
    if (cond) passed++;
    else failures.push(name);
}
function eq(actual, expected, name) {
    const a = typeof actual === "object" && actual !== null ? JSON.stringify(actual) : String(actual);
    const b = typeof expected === "object" && expected !== null ? JSON.stringify(expected) : String(expected);
    if (actual === expected || a === b) passed++;
    else failures.push(name + " (got " + a + ", want " + b + ")");
}
function throws(fn, ctor, name) {
    try {
        fn();
        failures.push(name + " (did not throw)");
    } catch (e) {
        if (!ctor || e instanceof ctor) passed++;
        else failures.push(name + " (threw " + (e && e.name) + ")");
    }
}
function section(name) {
    out("\n── " + name + " ──");
}

/* ------------------------------------------------------------------ */
section("ECMAScript 1-3 (ES1 / ES2 / ES3)");
/* ------------------------------------------------------------------ */
ok(typeof undefined === "undefined", "undefined primitive");
ok(typeof null === "object" && !null, "null primitive");
eq(typeof 42, "number", "number type");
eq(typeof "abc", "string", "string type");
eq(typeof true, "boolean", "boolean type");
eq(typeof {}, "object", "object type");
eq(typeof function () {}, "function", "function type");
eq(typeof NaN, "number", "NaN is number");
ok(NaN !== NaN, "NaN !== NaN");
ok(isNaN(NaN) && isFinite(1) && !isFinite(Infinity), "isNaN/isFinite");
eq(parseInt("42px", 10), 42, "parseInt radix");
eq(parseFloat("3.5x"), 3.5, "parseFloat");
eq(String(123), "123", "String coercion");
eq(Number("0x10"), 16, "Number hex");
var hoisted = 1;
function closureCounter() { var n = 0; return function () { return ++n; }; }
var cc = closureCounter();
eq(cc(), 1, "closure 1");
eq(cc(), 2, "closure 2");
var proto = { greet: function () { return "hi " + this.name; } };
var objProto = Object.create(proto);
objProto.name = "mochi";
eq(objProto.greet(), "hi mochi", "prototype inheritance");
var re = /(\w+)-(\d+)/;
var mRe = re.exec("abc-42");
eq(mRe[1] + ":" + mRe[2], "abc:42", "RegExp capture groups");
eq("a,b,c".split(",").join("|"), "a|b|c", "String split/join");
eq([3, 1, 2].sort().join(","), "1,2,3", "Array sort default");
eq([1, 2, 3].join("-"), "1-2-3", "Array join");
var ev = 0;
try { throw new RangeError("boom"); } catch (e) { ev = e instanceof RangeError && e.message === "boom" ? 1 : 2; }
eq(ev, 1, "try/catch");
eq((0, eval)("var withObj = { a: 5 }; var withVal = 0; with (withObj) { withVal = a; } withVal"), 5, "with statement (sloppy ES3)");
eq(typeof JSON, "object", "JSON global object");
eq(eval("1 + 2 * 3"), 7, "eval expression");

/* ------------------------------------------------------------------ */
section("ECMAScript 5 (ES5)");
/* ------------------------------------------------------------------ */
(function () { "use strict"; ok(this === undefined, "strict function this"); })();
eq([1, 2, 3].map(function (x) { return x * 2; }).join(","), "2,4,6", "Array.map");
eq([1, 2, 3, 4].filter(function (x) { return x % 2 === 0; }).join(","), "2,4", "Array.filter");
eq([1, 2, 3, 4].reduce(function (a, b) { return a + b; }, 0), 10, "Array.reduce");
eq([1, 2, 3].some(function (x) { return x === 2; }), true, "Array.some");
eq([1, 2, 3].every(function (x) { return x > 0; }), true, "Array.every");
eq([1, 2, 3].indexOf(2), 1, "Array.indexOf");
eq([1, 2, 3].reduceRight(function (a, b) { return a + b; }, ""), "321", "Array.reduceRight");
eq(Object.keys({ a: 1, b: 2 }).join(","), "a,b", "Object.keys");
eq(JSON.stringify({ a: [1, true, null] }), '{"a":[1,true,null]}', "JSON.stringify");
eq(JSON.parse('{"a":1}').a, 1, "JSON.parse");
var acc = { _v: 1, get v() { return this._v; }, set v(x) { this._v = x * 2; } };
acc.v = 5;
eq(acc.v, 10, "getter/setter");
var bound = (function (a, b) { return this.x + a + b; }).bind({ x: 1 }, 2);
eq(bound(3), 6, "Function.prototype.bind");
eq("  x ".trim(), "x", "String.prototype.trim");
eq([1, [2, [3]]].toString(), "1,2,3", "Array.toString flatten");
var descObj = {};
Object.defineProperty(descObj, "ro", { value: 7, writable: false, enumerable: false });
eq(descObj.ro, 7, "defineProperty value");
ok(Object.getOwnPropertyDescriptor(descObj, "ro").writable === false, "defineProperty descriptor");
eq(Object.getOwnPropertyNames(descObj).indexOf("ro") >= 0, true, "getOwnPropertyNames");
throws(function () { "use strict"; descObj.ro = 8; }, TypeError, "non-writable throws in strict");
eq([1, 2, 3].lastIndexOf(3), 2, "Array.lastIndexOf");
eq(Date.UTC(2027, 0, 1) > 0, true, "Date.UTC");
eq((function (a, b) { return arguments.length; })(1, 2, 3), 3, "arguments.length");
eq(Boolean(""), false, "Boolean empty string");
eq(!![], true, "truthy array");

/* ------------------------------------------------------------------ */
section("ECMAScript 2015 (ES6)");
/* ------------------------------------------------------------------ */
{
    let x = 1;
    const y = 2;
    x += y;
    eq(x, 3, "let/const");
}
eq(((a) => a * 2)(4), 8, "arrow function");
eq(((a, b = 10) => a + b)(1), 11, "default parameter");
eq(((a, ...rest) => rest.join(","))(1, 2, 3), "2,3", "rest parameter");
eq(`hi ${1 + 1}`, "hi 2", "template literal");
var [da, , db = 9] = [1, 2];
eq(da + db, 10, "array destructuring defaults");
var { p: pp, q: qq = 4 } = { p: 3 };
eq(pp + qq, 7, "object destructuring defaults");
eq(Math.max(...[1, 5, 2]), 5, "spread call");
var spreadObj = { a: 1, ...{ b: 2 }, c: 3 };
eq(spreadObj.a + spreadObj.b + spreadObj.c, 6, "object spread");
class Animal {
    constructor(name) { this.name = name; }
    speak() { return this.name + "!"; }
    static kind() { return "animal"; }
    get upper() { return this.name.toUpperCase(); }
}
class Dog extends Animal {
    constructor(name) { super(name); this.legs = 4; }
    speak() { return super.speak() + " woof"; }
}
eq(new Dog("rex").speak(), "rex! woof", "class extends + super");
eq(Animal.kind(), "animal", "static method");
eq(new Animal("cat").upper, "CAT", "class getter");
function* gen() { yield 1; yield 2; return 3; }
var g = gen();
eq(g.next().value + "," + g.next().value + "," + g.next().value, "1,2,3", "generator");
var forOf = [];
for (const v of [1, 2, 3]) forOf.push(v);
eq(forOf.join(","), "1,2,3", "for-of");
var sym = Symbol("s");
var symObj = { [sym]: 5, [1 + 1]: "two" };
eq(symObj[sym] + symObj[2], "5two", "symbol + computed property");
var map = new Map([["a", 1], ["b", 2]]);
var set = new Set([1, 2, 2, 3]);
eq(map.get("b") + set.size, 5, "Map/Set");
var target = { a: 1 };
var proxy = new Proxy(target, { get: function (t, k) { return k === "a" ? 42 : t[k]; } });
eq(proxy.a, 42, "Proxy get trap");
eq(Reflect.get(target, "a"), 1, "Reflect.get");
var u8 = new Uint8Array([1, 2, 255]);
eq(u8[2] + u8.length, 258, "TypedArray");
eq(Array.from("abc").join(""), "abc", "Array.from");
eq(Array.of(1, 2).join(","), "1,2", "Array.of");
eq(Number.isInteger(3) && !Number.isInteger(3.5), true, "Number.isInteger");
eq(Object.assign({}, { a: 1 }, { b: 2 }).b, 2, "Object.assign");
ok((function () { return new.target === undefined; })(), "new.target parsed");
eq(new Promise(function (resolve) { resolve(5); }) instanceof Promise, true, "Promise instance");
function tag(strings, ...vals) { return strings.raw[0] + vals[0]; }
eq(tag`a\n${7}`, "a\\n7", "tagged template raw");

/* ------------------------------------------------------------------ */
section("ECMAScript 2016");
/* ------------------------------------------------------------------ */
eq(2 ** 10, 1024, "exponentiation operator");
eq((2 ** 3) ** 2, 64, "exponentiation right assoc");
eq([1, 2, 3].includes(2), true, "Array.includes");
eq("abc".includes("b"), true, "String.includes");

/* ------------------------------------------------------------------ */
section("ECMAScript 2017");
/* ------------------------------------------------------------------ */
eq(Object.entries({ a: 1, b: 2 }).map(function (e) { return e[0] + e[1]; }).join(","), "a1,b2", "Object.entries");
eq(Object.values({ a: 1, b: 2 }).join(","), "1,2", "Object.values");
eq("x".padStart(3, "0"), "00x", "String.padStart");
eq("x".padEnd(3, "0"), "x00", "String.padEnd");
eq(Object.getOwnPropertyDescriptors({ a: 1 }).a.value, 1, "getOwnPropertyDescriptors");
var asyncValue = 0;
await (async function () { return await Promise.resolve(7); })().then(function (v) { asyncValue = v; });
eq(asyncValue, 7, "async/await");
var sharedMem = new ArrayBuffer(4);
eq(sharedMem.byteLength, 4, "ArrayBuffer");

/* ------------------------------------------------------------------ */
section("ECMAScript 2018");
/* ------------------------------------------------------------------ */
var restObj = { a: 1, b: 2, c: 3 };
var { a: oa, ...orest } = restObj;
eq(oa + orest.b + orest.c, 6, "object rest");
eq(Object.values({ ...{ x: 1 } }).join(""), "1", "object spread");
async function* agen() { yield 1; yield 2; }
var agot = [];
for await (const v of agen()) agot.push(v);
eq(agot.join(","), "1,2", "async generator + for-await");
var finallyRan = false;
await Promise.resolve(1).finally(function () { finallyRan = true; });
eq(finallyRan, true, "Promise.prototype.finally");
eq(/(?<word>abc)/.exec("abc").groups.word, "abc", "regexp named groups");
eq(/a.b/s.test("a\nb"), true, "regexp dotAll flag");
eq(/(?<=a)b/.test("ab"), true, "regexp lookbehind");

/* ------------------------------------------------------------------ */
section("ECMAScript 2019");
/* ------------------------------------------------------------------ */
eq([[1], [2, 3]].flat().join(","), "1,2,3", "Array.flat");
eq([1, 2].flatMap(function (x) { return [x, x * 10]; }).join(","), "1,10,2,20", "Array.flatMap");
eq(Object.fromEntries([["a", 1]]).a, 1, "Object.fromEntries");
eq(" x ".trimStart(), "x ", "String.trimStart");
eq(" x ".trimEnd(), " x", "String.trimEnd");
var catchBinding = (function () { try { throw 1; } catch { return "ok"; } })();
eq(catchBinding, "ok", "optional catch binding");
eq(Symbol("s").description, "s", "Symbol.description");

/* ------------------------------------------------------------------ */
section("ECMAScript 2020");
/* ------------------------------------------------------------------ */
var maybe = null;
eq(maybe?.x, undefined, "optional chaining");
eq(maybe ?? "fallback", "fallback", "nullish coalescing");
eq((123n + 456n).toString(), "579", "BigInt arithmetic");
eq(typeof 10n, "bigint", "BigInt type");
var settled = await Promise.allSettled([Promise.resolve(1), Promise.reject(2)]);
eq(settled[0].status + ":" + settled[1].status, "fulfilled:rejected", "Promise.allSettled");
eq("a1b2".matchAll(/\d/g).next().value[0], "1", "String.matchAll");
eq(globalThis === globalThis, true, "globalThis");

/* ------------------------------------------------------------------ */
section("ECMAScript 2021");
/* ------------------------------------------------------------------ */
var la = 0;
la ||= 5;
var lb = null;
lb &&= 9;
var lc = null;
lc ??= 7;
eq(la + lc, 12, "logical assignment");
eq(1_000_000, 1000000, "numeric separators");
eq("a-b-c".replaceAll("-", "+"), "a+b+c", "String.replaceAll");
eq(await Promise.any([Promise.reject(1), Promise.resolve(2)]), 2, "Promise.any");
var agg = null;
try { await Promise.any([Promise.reject(1)]); } catch (e) { agg = e; }
eq(agg instanceof AggregateError && agg.errors.length, 1, "AggregateError");
ok(typeof WeakRef === "function" && typeof FinalizationRegistry === "function", "WeakRef/FinalizationRegistry");

/* ------------------------------------------------------------------ */
section("ECMAScript 2022");
/* ------------------------------------------------------------------ */
class Fields {
    x = 10;
    #p = 5;
    static s = 3;
    static { this.block = 9; }
    getP() { return this.#p; }
    hasP(o) { return #p in o; }
}
var fld = new Fields();
eq(fld.x + fld.getP() + Fields.s + Fields.block, 27, "class fields/private/static block");
eq(fld.hasP(fld) && !fld.hasP({}), true, "ergonomic brand check");
eq([1, 2, 3].at(-1), 3, "Array.prototype.at");
eq("abc".at(1), "b", "String.prototype.at");
eq(Object.hasOwn({ a: 1 }, "a"), true, "Object.hasOwn");
var causeErr = new Error("top", { cause: "root" });
eq(causeErr.cause, "root", "Error cause");
eq(/a/d.exec("a").indices[0][0], 0, "regexp d flag indices");

/* ------------------------------------------------------------------ */
section("ECMAScript 2023");
/* ------------------------------------------------------------------ */
var origArr = [1, 2, 3];
eq(origArr.toReversed().join(","), "3,2,1", "Array.toReversed");
eq(origArr.with(1, 9).join(","), "1,9,3", "Array.with");
eq([3, 1, 2].toSorted().join(","), "1,2,3", "Array.toSorted");
eq([1, 2, 3].toSpliced(1, 1, 8).join(","), "1,8,3", "Array.toSpliced");
eq([1, 2, 3].findLast(function (x) { return x < 3; }), 2, "Array.findLast");
eq([1, 2, 3].findLastIndex(function (x) { return x < 3; }), 1, "Array.findLastIndex");

/* ------------------------------------------------------------------ */
section("ECMAScript 2024");
/* ------------------------------------------------------------------ */
eq(Object.groupBy([1, 2, 3, 4], function (x) { return x % 2 ? "odd" : "even"; }).even.join(","), "2,4", "Object.groupBy");
eq(Map.groupBy([1, 2, 3], function (x) { return x > 1 ? "big" : "small"; }).get("big").join(","), "2,3", "Map.groupBy");
var wr = Promise.withResolvers();
eq(typeof wr.promise.then + typeof wr.resolve + typeof wr.reject, "functionfunctionfunction", "Promise.withResolvers");
var tbuf = new ArrayBuffer(4);
new Uint8Array(tbuf)[0] = 9;
var tbuf2 = tbuf.transfer();
eq(new Uint8Array(tbuf2)[0] + ":" + tbuf.byteLength, "9:0", "ArrayBuffer.transfer");
ok(RegExp.escape("a.b") === "\\x61\\.b", "RegExp.escape spec output");

/* ------------------------------------------------------------------ */
section("ECMAScript 2025");
/* ------------------------------------------------------------------ */
var sA = new Set([1, 2, 3]), sB = new Set([3, 4]);
eq(sA.union(sB).size, 4, "Set.union");
eq(sA.intersection(sB).has(3), true, "Set.intersection");
eq(sA.difference(sB).has(1) && !sA.difference(sB).has(3), true, "Set.difference");
eq(sA.symmetricDifference(sB).size, 3, "Set.symmetricDifference");
eq(sA.isSubsetOf(new Set([1, 2, 3, 4])), true, "Set.isSubsetOf");
eq(sA.isSupersetOf(new Set([1])), true, "Set.isSupersetOf");
eq(sA.isDisjointFrom(new Set([9])), true, "Set.isDisjointFrom");
function* nums() { let i = 1; while (true) yield i++; }
eq(nums().filter(function (x) { return x % 2 === 0; }).map(function (x) { return x * 10; }).take(3).toArray().join(","), "20,40,60", "Iterator lazy filter/map/take");
eq(nums().drop(2).take(2).toArray().join(","), "3,4", "Iterator.drop");
eq(nums().take(4).reduce(function (a, b) { return a + b; }, 0), 10, "Iterator.reduce");
eq(nums().take(3).find(function (x) { return x === 2; }), 2, "Iterator.find");
eq(nums().take(3).some(function (x) { return x === 3; }), true, "Iterator.some");
eq(nums().take(3).every(function (x) { return x > 0; }), true, "Iterator.every");
ok(typeof [].flatMap === "function", "Array.flatMap present");
eq(await Promise.try(function () { return 21 + 21; }), 42, "Promise.try");
eq(Math.f16round(1.5), 1.5, "Math.f16round");
eq(typeof Float16Array, "function", "Float16Array");
eq(JSON.isRawJSON(JSON.rawJSON("123")), true, "JSON.rawJSON/isRawJSON");
eq(JSON.stringify({ n: JSON.rawJSON("123") }), '{"n":123}', "JSON.rawJSON stringify");

/* ------------------------------------------------------------------ */
section("ECMAScript 2026");
/* ------------------------------------------------------------------ */
eq(Math.sumPrecise([0.1, 0.2, 0.3]), 0.6, "Math.sumPrecise");
eq(Math.sumPrecise([1e20, 1, -1e20]), 1, "Math.sumPrecise compensated");
var hex = new Uint8Array([0, 15, 255]);
eq(hex.toHex(), "000fff", "Uint8Array.toHex");
eq(Array.from(Uint8Array.fromHex("000fff")).join(","), "0,15,255", "Uint8Array.fromHex");
eq(new Uint8Array([1, 2, 171]).toBase64(), "AQKr", "Uint8Array.toBase64");
eq(Array.from(Uint8Array.fromBase64("AQKr")).join(","), "1,2,171", "Uint8Array.fromBase64");
eq(Error.isError(new TypeError("x")), true, "Error.isError true");
eq(Error.isError({ message: "x" }), false, "Error.isError false");
eq(Iterator.concat([1, 2], new Set([3])).toArray().join(","), "1,2,3", "Iterator.concat");
var um = new Map();
eq(um.getOrInsert("a", 5), 5, "Map.getOrInsert");
eq(um.getOrInsert("a", 9), 5, "Map.getOrInsert existing");
eq(um.getOrInsertComputed("b", function (k) { return k + "!"; }), "b!", "Map.getOrInsertComputed");
var wm = new WeakMap(); var wk = {};
eq(wm.getOrInsert(wk, 7), 7, "WeakMap.getOrInsert");
eq((await Array.fromAsync([Promise.resolve(1), 2])).join(","), "1,2", "Array.fromAsync");
var srcSeen = {};
JSON.parse('{"n":3.5}', function (k, v, ctx2) { if (k === "n") srcSeen.n = ctx2.source; return v; }, { source: true });
eq(srcSeen.n, "3.5", "JSON.parse source access");

/* ------------------------------------------------------------------ */
section("ECMAScript 2027 (Stage 4)");
/* ------------------------------------------------------------------ */
var disposedOrder = [];
function useRes() {
    using a = { [Symbol.dispose]() { disposedOrder.push("a"); } };
    using b = { [Symbol.dispose]() { disposedOrder.push("b"); } };
    return disposedOrder.length;
}
eq(useRes(), 0, "using live body");
eq(disposedOrder.join(","), "b,a", "using LIFO dispose");
var asyncDisposed = false;
await (async function () {
    await using r = { [Symbol.asyncDispose]() { asyncDisposed = true; } };
    return 1;
})();
eq(asyncDisposed, true, "await using dispose");
eq(typeof DisposableStack + typeof AsyncDisposableStack + typeof SuppressedError, "functionfunctionfunction", "disposable runtime constructors");
var se = new SuppressedError(new Error("new"), new Error("old"), "both");
eq(se.name + ":" + se.message, "SuppressedError:both", "SuppressedError");
eq(Symbol.dispose === Symbol.dispose && typeof Symbol.asyncDispose === "symbol", true, "Symbol.dispose/asyncDispose");
eq(Iterator.zip([["A", "B"], [1, 2]]).toArray().map(function (p) { return p.join(""); }).join(","), "A1,B2", "Iterator.zip");
eq(Iterator.zipKeyed({ a: [1, 2], b: [3, 4] }).toArray().map(function (o) { return o.a + o.b; }).join(","), "4,6", "Iterator.zipKeyed");
eq(nums().chunks(2).take(2).toArray().map(function (c) { return c.join(""); }).join("|"), "12|34", "Iterator.chunks");
eq(nums().windows(3).take(2).toArray().map(function (w) { return w.join(""); }).join("|"), "123|234", "Iterator.windows");
eq(nums().take(5).includes(3), true, "Iterator.includes");
eq(nums().take(4).join("-"), "1-2-3-4", "Iterator.join");
var asyncIter = { [Symbol.asyncIterator]() { let i = 0; return { next() { return Promise.resolve(i < 2 ? { value: ++i, done: false } : { value: undefined, done: true }); }, return(v) { return Promise.resolve({ value: v, done: true }); } }; } };
var fromAsyncIt = Iterator.fromAsync(asyncIter);
eq((await fromAsyncIt.next()).value, 1, "Iterator.fromAsync");
eq(typeof Atomics.pause, "function", "Atomics.pause");
ok(typeof Temporal === "object" && typeof Temporal.Instant === "function" && typeof Temporal.PlainDate === "function", "Temporal namespace");
eq(Temporal.PlainDate.from("2027-01-02").toString(), "2027-01-02", "Temporal.PlainDate");
eq(Temporal.Instant.fromEpochMilliseconds(0).epochMilliseconds, 0, "Temporal.Instant");
eq(/\Aabc/.test("abc") && !/\Aabc/.test("xabc"), true, "RegExp buffer start \\A");
eq(/abc\z/.test("abc") && !/abc\z/.test("abc\n"), true, "RegExp buffer end \\z");
eq(/abc\Z/.test("abc\n") && !/abc\Z/.test("abc\n\n"), true, "RegExp buffer end-or-final-newline \\Z");
eq(/\Aabc\z/m.test("abc\n") === false, true, "buffer anchors ignore multiline");
/(a)(b)/.exec("ab");
eq(RegExp.$1 + RegExp.$2 + RegExp.lastMatch, "abab", "Legacy RegExp statics");
var estackDesc = Object.getOwnPropertyDescriptor(Error.prototype, "stack");
var eown = Object.getOwnPropertyDescriptor(new Error("s"), "stack");
ok((estackDesc && typeof estackDesc.get === "function") || (eown && typeof eown.get === "function") || typeof new Error("s").stack === "string", "Error stack accessor/string");
var brandObj = { [Symbol.toStringTag]: "X" };
throws(function () { new Function(brandObj); }, SyntaxError, "Dynamic code brand checks");
eq(eval(brandObj), brandObj, "eval non-string identity");
var keyed = await Promise.allKeyed({ a: Promise.resolve(1), b: 2 });
eq(keyed.a + keyed.b, 3, "Promise.allKeyed");
var keyedSettled = await Promise.allSettledKeyed({ a: Promise.resolve(1), b: Promise.reject(2) });
eq(keyedSettled.a.status + ":" + keyedSettled.b.status, "fulfilled:rejected", "Promise.allSettledKeyed");
eq(textModule, "hello mochiberry 2027\n", "import text");
eq(bytesModule instanceof Uint8Array && Array.from(bytesModule).join(","), "0,1,2,127,128,254,255", "import bytes");
eq(deferredNs.deferredValue, 99, "import defer namespace");
eq(Object.prototype.toString.call(sourceModule), "[object ModuleSource]", "import source JS module");
eq(reexportNs.default + "|" + reexportNs.value, "dep-default|7", "export * includes default");
class NonExtBase { constructor() { Object.preventExtensions(this); } }
class NonExtSub extends NonExtBase { #secret = 1; }
throws(function () { new NonExtSub(); }, TypeError, "non-extensible applies to private");
var decLog = [];
function dec(value, ctx) { decLog.push(ctx.kind + ":" + ctx.name); return value; }
eq(eval("(function(){ function dec(v,c){ return v; } @dec class C { @dec m(){} } return new C() instanceof C; })()"), true, "decorators class+method");

/* ------------------------------------------------------------------ */
section("TC39 Stage 3 / 2.7");
/* ------------------------------------------------------------------ */
eq(new ShadowRealm().evaluate("1 + 2"), 3, "ShadowRealm.evaluate");
eq(new ShadowRealm().evaluateScript("var q = 4; q * 2"), 8, "ShadowRealm.evaluateScript");

/* ------------------------------------------------------------------ */
section("TC39 Stage 2");
/* ------------------------------------------------------------------ */
var SharedPoint = new SharedStructType(["x", "y"]);
var sharedPt = new SharedPoint({ x: 1, y: 2 });
eq(sharedPt.x + sharedPt.y + SharedStructType.isSharedStruct(sharedPt), 4, "SharedStructType");
ok(SharedArray.isSharedArray(new SharedArray(3)) && Reflect.canBeShared(sharedPt) && Reflect.canBeShared(5), "SharedArray/Reflect.canBeShared");
var mutex = new Atomics.Mutex();
var mutexRan = 0;
Atomics.Mutex.lock(mutex, function () { mutexRan++; });
eq(mutexRan, 1, "Atomics.Mutex.lock callback");
using lockTok = Atomics.Mutex.lock(new Atomics.Mutex());
ok(typeof Atomics.Condition === "function" && lockTok && typeof lockTok.unlock === "function", "Atomics.Mutex token/Condition");
var cond = new Atomics.Condition();
var waitP = Atomics.Condition.waitAsync(cond);
Atomics.Condition.notify(cond);
eq(await waitP, true, "Atomics.Condition waitAsync/notify");
eq(5 |> (function (x) { return x * 2; }), 10, "pipeline operator");
eq(5 |> (function (x) { return x * 2; })(%), 10, "pipeline topic %");
eq((module { export const a = 1; export default 2; }).a, 1, "module expression");
module modDecl { export const b = 7; }
eq(modDecl.b, 7, "module declaration");
struct PointS { x = 1; y = 2; sum() { return this.x + this.y; } }
eq(new PointS().sum(), 3, "struct declaration");
shared struct SharedBoxS { value = 9; }
eq(new SharedBoxS().value, 9, "shared struct declaration");
eq(#{ a: 1, b: 2 }.a + #[1, 2, 3][2], 4, "records & tuples");
eq((true ? 1 : throw new Error("x")), 1, "throw expression branch");
try { null ?? throw new Error("ok"); } catch (e) { eq(e.message, "ok", "throw expression runtime"); }
eq((do { let t = 3; t * 4 }), 12, "do expression");
eq(match (2) { 1 => "one", 2 => "two", _ => "other" }, "two", "pattern matching");
eq(match (5) { x when x > 3 => "big", _ => "small" }, "big", "pattern matching guard");
eq(match (1) { when (1): true; default: false }, true, "pattern matching when/default syntax");
eq(String.dedent`
        a
          b`, "a\n  b", "String.dedent");
var hidden = eval("(function f(){ 'hide implementation'; return 42; })");
eq(hidden(), 42, "function implementation hiding executes");
eq(hidden.toString().indexOf("return 42") < 0 && hidden.toString().indexOf("[native code]") >= 0, true, "function implementation hiding toString");
class PrivDestr {
    #x = 5;
    #y = 7;
    read(o) { const { #x: a, #y: b } = o; return a + b; }
}
eq(new PrivDestr().read(new PrivDestr()), 12, "destructuring private fields");
eq(Math.popcount32(0xff) + Math.ctz32(8), 11, "bitwise counting Math.popcount32/ctz32");
var normMap = new Map(undefined, { coerceKey: function (k) { return String(k).toLowerCase(); } });
normMap.set("A", 1);
eq(normMap.get("a"), 1, "collection normalization Map coerceKey");
var normSet = new Set(undefined, { coerceValue: function (v) { return String(v).trim(); } });
normSet.add("  hi  ");
eq(normSet.has("hi"), true, "collection normalization Set coerceValue");

/* ------------------------------------------------------------------ */
section("TC39 Stage 1");
/* ------------------------------------------------------------------ */
var sig = new Signal.State(1);
var doub = new Signal.Computed(function () { return sig.get() * 2; });
var plus = new Signal.Computed(function () { return doub.get() + 1; });
eq(plus.get(), 3, "Signal.Computed");
sig.set(10);
eq(plus.get(), 21, "Signal invalidation chain");
eq(Signal.subtle.untrack(function () { return sig.get(); }), 10, "Signal.subtle.untrack");
var cmp = new Compartments({ base: 40 });
eq(cmp.evaluate("base + 2"), 42, "Compartments.evaluate");
eq(cmp.globalThis.base, 40, "Compartments globalThis");
var cmp2 = new Compartment({ v: 7 });
eq(cmp2.evaluate("v * 6"), 42, "Compartment alias");
eq(typeof Decimal, "function", "Decimal exists");
eq(new Decimal("1.1").add(new Decimal("2.2")).toString(), "3.3", "Decimal add");
eq(new Decimal("10").div(new Decimal("4")).toNumber(), 2.5, "Decimal div");
eq(new Decimal("0.2").mul(new Decimal("0.3")).toString(), "0.06", "Decimal exact mul");
ok(typeof Decimal128 === "function" && BigDecimal === Decimal, "Decimal128/BigDecimal aliases");
var obsOut = [];
Observable.of(1, 2, 3).map(function (x) { return x * 2; }).filter(function (x) { return x > 2; }).subscribe(function (v) { obsOut.push(v); });
eq(obsOut.join(","), "4,6", "Observable.of/map/filter/subscribe");
eq(eval("const typed: number = 41; typed + 1"), 42, "type annotations as comments (eval)");
eq(eval("enum Color { Red, Green }; Color.Red + Color.Green"), 1, "enum syntax (eval)");
eq(eval("interface Box { v: number }\nconst box: Box = { v: 9 };\nbox.v"), 9, "interface erasure (eval)");
eq(eval("class TypedField { n: number = 6 }; new TypedField().n"), 6, "class field type annotation (eval)");
eq(Object.prototype.toString.call(new ShadowRealm()), "[object ShadowRealm]", "ShadowRealm brand");

/* ------------------------------------------------------------------ */
section("Deep checks: ES2027 + Stage 1-3 runtime");
/* ------------------------------------------------------------------ */
eq(typeof Symbol.customMatcher, "symbol", "Symbol.customMatcher");
eq(typeof Symbol.metadata, "symbol", "Symbol.metadata");
var watchLog = [];
var watchSrc = new Signal.State(0);
var watchComp = new Signal.Computed(function () { return watchSrc.get() + 1; });
var watcher = new Signal.subtle.Watcher(function () { watchLog.push(watcher.getPending().length); });
watcher.watch(watchComp);
watchSrc.set(1);
watchComp.get();
eq(watchLog.join(","), "1", "Signal.subtle.Watcher pending");
eq(Signal.subtle.hasSources(watchComp) && Signal.subtle.hasSinks(watchComp), true, "Signal.subtle introspection");
eq(new Decimal("1.5").neg().toString(), "-1.5", "Decimal.neg");
eq(new Decimal("-2.5").abs().toString(), "2.5", "Decimal.abs");
eq(new Decimal("1.0").equals(new Decimal("1")), true, "Decimal.equals");
eq(Decimal.isDecimal(Decimal.from("2")), true, "Decimal.from/isDecimal");
eq(new Decimal("7").mod(new Decimal("4")).toString(), "3", "Decimal.mod");
var obsFast = [];
Observable.from([1, 2, 3]).take(2).subscribe(function (v) { obsFast.push(v); });
eq(obsFast.join(","), "1,2", "Observable.from/take");
eq(new Compartments({}).evaluate("Math.max(1, 2)"), 2, "Compartments builtin lookup");
eq(typeof new Compartment({}).globalThis, "object", "Compartment globalThis");
var sharedArr = new SharedArray(3);
eq(sharedArr.length + ":" + SharedArray.isSharedArray(sharedArr), "3:true", "SharedArray");
eq(Reflect.canBeShared(sharedArr) && !Reflect.canBeShared({}), true, "Reflect.canBeShared shared vs plain");
var mtx = new Atomics.Mutex();
var tok = Atomics.Mutex.lock(mtx);
eq(Atomics.Mutex.tryLock(mtx) === false, true, "Atomics.Mutex.tryLock busy");
tok.unlock();
eq(Atomics.Mutex.tryLock(mtx) !== false, true, "Atomics.Mutex.tryLock free");
eq(JSON.stringify(Iterator.zip([["a"], [1, 2]], { mode: "longest", padding: ["x", "y"] }).toArray()), '[["a",1],["x",2]]', "Iterator.zip longest/padding");
throws(function () { Iterator.zip([["a"], [1, 2]], { mode: "strict" }).toArray(); }, TypeError, "Iterator.zip strict length mismatch");
eq(Iterator.from([1, 2]).flatMap(function (x) { return [x, x * 10]; }).toArray().join(","), "1,10,2,20", "Iterator.flatMap");
eq(Iterator.from([1, 2, 3]).drop(1).join("+"), "2+3", "Iterator.drop/join");
eq(JSON.stringify(new Uint8Array(3).setFromBase64("AQKr")), '{"read":4,"written":3}', "Uint8Array.setFromBase64");
eq(JSON.stringify(new Uint8Array(3).setFromHex("000fff")), '{"read":6,"written":3}', "Uint8Array.setFromHex");
var pAllOrder = await Promise.allKeyed({ b: Promise.resolve(2), a: Promise.resolve(1) });
eq(Object.getPrototypeOf(pAllOrder) === null && Object.keys(pAllOrder).join(","), "b,a", "Promise.allKeyed null-proto key order");
eq(JSON.stringify(new Intl.DurationFormat("en", { style: "long" }).format({ hours: 1, minutes: 2 })), '"1 hour, 2 minutes"', "Intl.DurationFormat");
eq(new Temporal.Duration(1, 2).toString(), "P1Y2M", "Temporal.Duration");
eq(new Temporal.PlainTime(3, 4, 5).toString(), "03:04:05", "Temporal.PlainTime");
var supDisp = [];
try {
    (function () {
        using a = { [Symbol.dispose]() { supDisp.push("a"); throw new Error("inner"); } };
        using b = { [Symbol.dispose]() { supDisp.push("b"); } };
        throw new Error("body");
    })();
} catch (e) {
    supDisp.push(e instanceof SuppressedError ? e.name : "wrong-error");
    supDisp.push(e.error && e.error.message);
    supDisp.push(e.suppressed && e.suppressed.message);
}
eq(supDisp.join(","), "b,a,SuppressedError,inner,body", "using disposal order + SuppressedError on throw");
var hidden2 = eval("(function () { 'hide implementation'; return 7; })");
eq(hidden2() + (hidden2.toString().indexOf("return 7") < 0 ? 1 : 0), 8, "function hiding directive");
eq(/\Aab\z/.source.length, 6, "regexp buffer anchor source");
var negCount = 0;
for (const bad of ["let x = ;", "1 + + ;", "a b"]) {
    try { eval(bad); } catch (e) { if (e instanceof SyntaxError) negCount++; }
}
eq(negCount, 3, "syntax error diagnostics");

/* ------------------------------------------------------------------ */
out("\n══════════════════════════════════════");
out("test262 sweep: " + passed + " passed, " + failures.length + " failed");
if (failures.length) {
    for (const f of failures) out("  FAIL: " + f);
    throw new Error("test262 sweep failed: " + failures.length + " assertion(s)");
}
out("test262: ALL " + passed + " ASSERTIONS PASSED");
