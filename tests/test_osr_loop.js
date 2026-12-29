/* OSR loop tier-up: top-level global loops and array-of-object field
 * loops tier up from the interpreter backedge with shape-guarded
 * read-only field reads; guard failures deopt to the loop head with
 * identical state. Must pass in auto/full/off and with MBJS_OSR=0. */
function assertEq(got, want, what) {
    if (got !== want)
        throw new Error(what + ": got " + got + " want " + want);
}

/* top-level-style global cells (script scope) */
var gs = 0;
for (var gi = 0; gi < 100000; gi++) gs += gi;
assertEq(gs, 4999950000, "global sum");
assertEq(gi, 100000, "global counter after loop");

var gm = 0;
for (var gj = 0; gj < 10000; gj++) gm += (-gj) % 97;
assertEq(gm, -479604, "global modulo negative");

/* array-of-objects field accumulation */
function arrobj() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1000; i++) a.push({ x: i, y: i + 1 });
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(arrobj(), 200000000, "arrobj");

/* shape change mid-loop: element gains a property, guard re-resolves */
function shapeChange() {
    var a = [], s = 0, i;
    for (i = 0; i < 500; i++) a.push({ x: i, y: 1 });
    for (i = 0; i < a.length; i++) {
        if (i === 250) a[300].z = 9;
        s += a[i].x + a[i].y;
    }
    return s;
}
assertEq(shapeChange(), 125250, "shape change");

/* getter element: OSR must deopt and the getter must run exactly */
function getterElem() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 2 });
    Object.defineProperty(a[50], "x", {
        get: function () { calls++; return 1000; }
    });
    for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s * 10 + calls;
}
assertEq(getterElem(), (4950 - 50 + 1000 + 200) * 10 + 1, "getter deopt");

/* float field: deopt, exact float result */
function floatField() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push({ x: i + 0.5, y: 1 });
    for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(floatField(), 5100, "float field deopt");

/* -0 production deopts: (-i) % 97 at exact multiples, observed via 1/x */
function negZero() {
    var s = 0, i, last = 1;
    for (i = 0; i < 1000; i++) { last = (-i) % 97; s += last; }
    return s;
}
assertEq(negZero(), -46995, "neg zero modulo sum");
var mz = 0;
for (var mi = 0; mi < 200; mi++) mz = (-mi) % 97;
assertEq(1 / mz, 1 / ((-199) % 97), "neg zero tail value");

/* overflow past int32 into float, exact */
function bigSum() {
    var s = 0, i;
    for (i = 0; i < 100000; i++) s += i * 1000;
    return s;
}
assertEq(bigSum(), 4999950000000, "big sum float");

/* closure var_ref cells */
function closureLoop() {
    var s = 0;
    function inner() {
        for (var i = 0; i < 10000; i++) s += i;
        return s;
    }
    return inner();
}
assertEq(closureLoop(), 49995000, "closure var_ref");

/* nested loops, break/continue */
function nested() {
    var s = 0, i, j;
    for (i = 0; i < 200; i++) {
        if (i % 3 === 0) continue;
        for (j = 0; j < 200; j++) {
            if (j === 150) break;
            s += i + j;
        }
    }
    return s;
}
assertEq(nested(), 3476325, "nested break continue");

/* const global compound assignment must still throw */
const OSR_CONST = 1;
var threw = false;
try {
    for (var ci = 0; ci < 100; ci++) OSR_CONST += 1;
} catch (e) {
    threw = e instanceof TypeError;
}
assertEq(threw, true, "const global throws");
assertEq(OSR_CONST, 1, "const global unchanged");

/* string accumulator: outside subset, interpreter owns it */
function strLoop() {
    var s = "", i;
    for (i = 0; i < 100; i++) s += "x";
    return s.length;
}
assertEq(strLoop(), 100, "string loop");

/* native-tier arithmetic: mul/mod/bitwise/shift guards and deopt */
function nativeArith() {
    var s = 0, i;
    for (i = 1; i < 10000; i++)
        s += (i * 3) % 97 + ((i << 1) & 15) - (i >> 2);
    return s;
}
assertEq(nativeArith(), (() => { var s=0; for (var i=1;i<10000;i++) s += (i*3)%97 + ((i<<1)&15) - (i>>2); return s; })(), "native arith");

/* native-tier field loop with shape-stable elements, many iterations */
function nativeField() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 2 * i });
    for (r = 0; r < 500; r++)
        for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(nativeField(), 500 * 3 * 4950, "native field");

/* guarded field writes: a[i].x += a[i].y accumulation */
function writeLoop() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1000; i++) a.push({ x: i, y: 1 });
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) { a[i].x += a[i].y; s += a[i].x; }
    return s + a[999].x;
}
assertEq(writeLoop(), 200 * 499500 + 1000 * 200 * 201 / 2 + 1199,
         "field write loop");

/* local object field write + assign */
function objWrite() {
    var o = { x: 0, y: 3 }, s = 0, i;
    for (i = 0; i < 10000; i++) { o.x += o.y; s += o.x; }
    for (i = 0; i < 10000; i++) { o.x = i; s += o.x; }
    return s;
}
assertEq(objWrite(), 3 * (10000 * 10001 / 2) + 9999 * 10000 / 2,
         "object field write");

/* frozen element: write must deopt, sloppy no-op, value unchanged */
function frozenWrite() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(Object.freeze({ x: i, y: 1 }));
    for (i = 0; i < a.length; i++) { a[i].x += a[i].y; s += a[i].x; }
    return s;
}
assertEq(frozenWrite(), 4950, "frozen write deopt");

/* setter element: OSR must deopt and the setter must run exactly */
function setterElem() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 1 });
    Object.defineProperty(a[50], "x", {
        get: function () { return this._x || 0; },
        set: function (v) { calls++; this._x = v; }
    });
    a[50]._x = 50;
    for (i = 0; i < a.length; i++) { a[i].x += a[i].y; s += a[i].x; }
    return s * 10 + calls;
}
assertEq(setterElem(), (5050) * 10 + 1, "setter deopt");

/* write then deopt in same iteration: rollback, no double increment */
function writeRollback() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 1, z: i === 60 ? 0.5 : 2 });
    for (i = 0; i < a.length; i++) { a[i].x += a[i].y; s += a[i].x + a[i].z; }
    return s + a[60].x * 1000;
}
assertEq(writeRollback(), 5050 + 99 * 2 + 0.5 + 61 * 1000,
         "write rollback on deopt");

/* field write past int32: deopt to float, exact */
function writeBig() {
    var o = { x: 2147483640, y: 10 }, i;
    for (i = 0; i < 100; i++) o.x += o.y;
    return o.x;
}
assertEq(writeBig(), 2147483640 + 1000, "field write past int32");

/* array length write in loop: truncation semantics stay exact */
function lengthWrite() {
    var a = [1, 2, 3, 4, 5], s = 0, i;
    for (i = 0; i < 100; i++) { a.length = 3; s += a.length; a.push(i); }
    return s * 1000 + a.length;
}
assertEq(lengthWrite(), 300 * 1000 + 4, "array length write deopt");

/* int element read accumulation: s += a[i] */
function elemRead() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1000; i++) a.push(i);
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) s += a[i];
    return s;
}
assertEq(elemRead(), 200 * 499500, "elem read");

/* int element compound write + read back: a[i] += 1; s += a[i] */
function elemWrite() {
    var a = new Array(1000), s = 0, r, i;
    for (i = 0; i < 1000; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s + a[999];
}
assertEq(elemWrite(), 200 * 499500 + 1000 * 200 * 201 / 2 + 1199,
         "elem write");

/* int element plain assignment: a[i] = i + r */
function elemSet() {
    var a = new Array(1000), s = 0, r, i;
    for (i = 0; i < 1000; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) { a[i] = i + r; s += a[i]; }
    return s;
}
assertEq(elemSet(), 200 * 499500 + 1000 * 199 * 200 / 2, "elem set");

/* element write from another element: a[i] = a[j] style rhs */
function elemCopy() {
    var a = [], b = [], s = 0, r, i;
    for (i = 0; i < 100; i++) { a.push(0); b.push(i * 2); }
    for (r = 0; r < 100; r++)
        for (i = 0; i < a.length; i++) { a[i] = b[i] + 1; s += a[i]; }
    return s;
}
assertEq(elemCopy(), 100 * (2 * 4950 + 100), "elem copy");

/* checkpoint + deopt: many element writes, then a float element
 * deopts; writes before the checkpoint stay, writes after it roll
 * back exactly once (no double increment). */
function elemCkptDeopt() {
    var a = [], s = 0, i;
    for (i = 0; i < 1000; i++) a.push(i === 900 ? 0.5 : 1);
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s * 10 + a[0] * 100 + a[899] + a[901];
}
assertEq(elemCkptDeopt(), (999 * 2 + 1.5) * 10 + 200 + 2 + 2,
         "elem checkpoint deopt");

/* hole element: deopt, undefined stays undefined, proto not read */
function elemHole() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i);
    delete a[50];
    for (i = 0; i < a.length; i++) { var v = a[i]; if (v !== undefined) s += v; }
    return s;
}
assertEq(elemHole(), 4950 - 50, "elem hole deopt");

/* getter element: deopt, getter runs */
function elemGetter() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 100; i++) a.push(i);
    Object.defineProperty(a, 50, {
        get: function () { calls++; return 1000; }
    });
    for (i = 0; i < a.length; i++) s += a[i];
    return s + (calls > 0 ? 1 : 0);
}
assertEq(elemGetter(), 4950 - 50 + 1000 + 1, "elem getter deopt");

/* setter element: deopt, setter runs, value unchanged */
function elemSetter() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 100; i++) a.push(i);
    Object.defineProperty(a, 50, {
        get: function () { return 7; },
        set: function (v) { calls++; }
    });
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s * 10 + (calls > 0 ? 1 : 0) + a[50];
}
assertEq(elemSetter(), (5050 - 51 + 7) * 10 + 1 + 7, "elem setter deopt");

/* frozen array element write: sloppy no-op, exact */
function elemFrozen() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i);
    Object.freeze(a);
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s + a[0];
}
assertEq(elemFrozen(), 4950, "elem frozen deopt");

/* strict frozen element write must throw */
function elemFrozenStrict() {
    "use strict";
    var a = [], i;
    for (i = 0; i < 100; i++) a.push(i);
    Object.freeze(a);
    for (i = 0; i < a.length; i++) a[i] += 1;
    return a[0];
}
var threwStrict = false;
try { elemFrozenStrict(); } catch (e) { threwStrict = e instanceof TypeError; }
assertEq(threwStrict, true, "elem frozen strict throws");

/* float element read/write: deopt, exact float */
function elemFloat() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i + 0.5);
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s;
}
assertEq(elemFloat(), 5100, "elem float deopt");

/* element write past int32: deopt to float, exact */
function elemBig() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i);
    a[50] = 2147483647;
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return a[50];
}
assertEq(elemBig(), 2147483648, "elem write past int32");

/* append write a[a.length] = i: deopt, array grows exactly */
function elemAppend() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) { a[a.length] = i; s += a[i]; }
    return s * 1000 + a.length;
}
assertEq(elemAppend(), 4950 * 1000 + 100, "elem append deopt");

/* object element field write still exact (a[i].x = v shape) */
function elemObjFieldSet() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 1 });
    for (r = 0; r < 100; r++)
        for (i = 0; i < a.length; i++) { a[i].x = i + r; s += a[i].x; }
    return s;
}
assertEq(elemObjFieldSet(), 100 * 4950 + 100 * 99 * 100 / 2,
         "elem object field set");

print("test_osr_loop OK");
