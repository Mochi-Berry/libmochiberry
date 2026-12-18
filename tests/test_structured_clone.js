/* structuredClone: native C implementation parity tests.
   Runs under MochiBerry (native C) and node (reference). */
function ok(cond, msg) {
    if (!cond)
        throw new Error("FAIL: " + msg);
}
var isNode = typeof process !== "undefined" && process.versions && process.versions.node;

function clone(v) { return structuredClone(v); }

/* primitives */
ok(clone(1) === 1, "number");
ok(clone("s") === "s", "string");
ok(clone(true) === true, "boolean");
ok(clone(null) === null, "null");
ok(clone(undefined) === undefined, "undefined");
ok(clone(10n) === 10n, "bigint");

/* nested array / object */
var a = [1, [2, { x: 3 }]];
var ac = clone(a);
ok(ac !== a && ac[1] !== a[1] && ac[1][1].x === 3, "nested array");

var o = { a: 1, b: { c: [2] } };
var oc = clone(o);
ok(oc !== o && oc.b !== o.b && oc.b.c[0] === 2, "nested object");

/* cycles and shared references */
var cyc = { name: "c" };
cyc.self = cyc;
var cc = clone(cyc);
ok(cc !== cyc && cc.self === cc && cc.name === "c", "cycle");

var shared = { s: 1 };
var pair = { a: shared, b: shared };
var pc = clone(pair);
ok(pc.a === pc.b && pc.a !== shared, "shared reference");

/* Date / RegExp */
var d = new Date(123456789);
var dc = clone(d);
ok(dc instanceof Date && dc !== d && dc.getTime() === 123456789, "date");

var r = /ab+c/gi;
var rc = clone(r);
ok(rc instanceof RegExp && rc !== r && rc.source === "ab+c" && rc.flags === "gi", "regexp");

/* Map / Set */
var key = { k: 1 };
var m = new Map();
m.set(key, { v: 2 });
m.set("self", m);
var mc = clone(m);
ok(mc instanceof Map && mc !== m && mc.size === 2, "map size");
var ent = mc.entries().next().value;
ok(ent[0] !== key && ent[0].k === 1 && ent[1].v === 2, "map key/value cloned");
ok(mc.get("self") === mc, "map cycle");

var st = new Set([1, "x"]);
var stc = clone(st);
ok(stc instanceof Set && stc !== st && stc.size === 2 && stc.has(1) && stc.has("x"), "set");

/* ArrayBuffer / typed arrays */
var ab = new ArrayBuffer(8);
new Uint8Array(ab)[0] = 42;
var abc = clone(ab);
ok(abc instanceof ArrayBuffer && abc !== ab && abc.byteLength === 8 &&
   new Uint8Array(abc)[0] === 42, "arraybuffer");

var u8 = new Uint8Array([1, 2, 3]);
var u8c = clone(u8);
ok(u8c instanceof Uint8Array && u8c !== u8 && u8c.length === 3 && u8c[2] === 3, "uint8array");

var dv = new DataView(new ArrayBuffer(4), 1, 2);
var dvc = clone(dv);
ok(dvc instanceof DataView && dvc.byteOffset === 1 && dvc.byteLength === 2, "dataview");

/* boxed primitives: mbjs polyfill semantics unwrap to the primitive;
   node follows HTML structured clone and returns a new wrapper object */
if (!isNode) {
    ok(clone(Object(3)) === 3, "boxed number unwraps");
    ok(clone(Object("x")) === "x", "boxed string unwraps");
    ok(clone(Object(10n)) === 10n, "boxed bigint unwraps");
}

console.log("test_structured_clone: all assertions passed");
