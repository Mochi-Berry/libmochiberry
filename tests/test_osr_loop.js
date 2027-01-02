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


/* ---- get_length bases: argument and global arrays tier up ---- */
function argArrobj(a) {
    var s = 0, r, i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(argArrobj((function () {
    var a = [], i;
    for (i = 0; i < 1000; i++) a.push({ x: i, y: i + 1 });
    return a;
})()), 200000000, "arg arrobj length");

var gArr = [], gSum = 0, gR, gI;
for (gI = 0; gI < 1000; gI++) gArr.push({ x: gI, y: gI + 1 });
for (gR = 0; gR < 200; gR++)
    for (gI = 0; gI < gArr.length; gI++) gSum += gArr[gI].x + gArr[gI].y;
assertEq(gSum, 200000000, "global arrobj length");

/* global accumulator through a reference, nested in a function */
var gElem = [], gElemSum = 0, gER, gEI;
for (gEI = 0; gEI < 1000; gEI++) gElem.push(gEI);
function globalElemLoop() {
    for (gER = 0; gER < 200; gER++)
        for (gEI = 0; gEI < gElem.length; gEI++) gElemSum += gElem[gEI];
    return gElemSum;
}
assertEq(globalElemLoop(), 200 * 499500, "global elem ref loop");

/* own length shadow and getter length stay exact */
function lengthShadow() {
    var a = new Int32Array(100), s = 0, i;
    for (i = 0; i < 100; i++) a[i] = i;
    Object.defineProperty(a, "length", { value: 10 });
    for (i = 0; i < a.length; i++) s += a[i];
    return s * 1000 + a.length;
}
assertEq(lengthShadow(), 45000 + 10, "typed own length shadow");

function lengthGetter() {
    var o = { x: 3 }, s = 0, i, calls = 0;
    Object.defineProperty(o, "length", {
        get: function () { calls++; return 100; }
    });
    for (i = 0; i < o.length; i++) s += o.x;
    return s * 1000 + (calls > 0 ? 1 : 0);
}
assertEq(lengthGetter(), 300000 + 1, "length getter deopt");

/* ---- constant index offsets: a[i+1], a[i-1], a[1+i], stencils ---- */
function elemOffset() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1001; i++) a.push(i);
    for (r = 0; r < 200; r++)
        for (i = 0; i < 1000; i++) s += a[i + 1];
    return s;
}
assertEq(elemOffset(), 200 * 500500, "elem i+1");

function elemOffsetRev() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1001; i++) a.push(i);
    for (r = 0; r < 200; r++)
        for (i = 0; i < 1000; i++) s += a[1 + i];
    for (r = 0; r < 200; r++)
        for (i = 1; i < 1001; i++) s += a[i - 1];
    return s;
}
assertEq(elemOffsetRev(), 200 * 500500 + 200 * 499500, "elem 1+i and i-1");

function elemStencil() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1001; i++) a.push(i);
    for (r = 0; r < 200; r++)
        for (i = 0; i + 1 < a.length; i++) s += a[i] + a[i + 1];
    return s;
}
assertEq(elemStencil(), 200 * (499500 + 500500), "elem stencil");

function fieldStencil() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1001; i++) a.push({ x: i });
    for (r = 0; r < 200; r++)
        for (i = 0; i + 1 < a.length; i++) s += a[i].x + a[i + 1].x;
    return s;
}
assertEq(fieldStencil(), 200 * (499500 + 500500), "field stencil");

function elemOffsetWrite() {
    var a = new Array(1001), s = 0, r, i;
    for (i = 0; i < 1001; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < 1000; i++) { a[i + 1] += 1; s += a[i + 1]; }
    return s + a[0];
}
assertEq(elemOffsetWrite(),
         200 * 500500 + 1000 * 200 * 201 / 2, "elem i+1 write");

function elemOffsetSet() {
    var a = new Array(1001), s = 0, r, i;
    for (i = 0; i < 1001; i++) a[i] = 0;
    for (r = 0; r < 200; r++)
        for (i = 0; i < 1000; i++) { a[i + 1] = i + r; s += a[i + 1]; }
    return s;
}
assertEq(elemOffsetSet(), 200 * 499500 + 1000 * 199 * 200 / 2,
         "elem i+1 set");

/* offset read past the end deopts: undefined stays undefined */
function elemOffsetOob() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i);
    for (i = 0; i < 100; i++) {
        var v = a[i + 1];
        if (v !== undefined) s += v;
    }
    return s;
}
assertEq(elemOffsetOob(), 4950, "elem i+1 oob deopt");

/* ---- integer typed arrays ---- */
function typedRead() {
    var a = new Int32Array(1000), s = 0, r, i;
    for (i = 0; i < 1000; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) s += a[i];
    return s;
}
assertEq(typedRead(), 200 * 499500, "typed i32 read");

function typedStencil() {
    var a = new Int32Array(1001), s = 0, r, i;
    for (i = 0; i < 1001; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i + 1 < a.length; i++) s += a[i] + a[i + 1];
    return s;
}
assertEq(typedStencil(), 200 * (499500 + 500500), "typed stencil");

function typedWrite() {
    var a = new Int32Array(1000), s = 0, r, i;
    for (i = 0; i < 1000; i++) a[i] = i;
    for (r = 0; r < 200; r++)
        for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s + a[999];
}
assertEq(typedWrite(), 200 * 499500 + 1000 * 200 * 201 / 2 + 1199,
         "typed i32 write");

/* Int32 wrap is exact conversion, not a deopt-and-double */
function typedWrap() {
    var a = new Int32Array(100), s = 0, i;
    for (i = 0; i < 100; i++) a[i] = i;
    a[50] = 2147483647;
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i] > 0 ? 1 : 0; }
    return a[50] + s;
}
assertEq(typedWrap(), -2147483648 + 99, "typed i32 wrap");

function typedNarrow() {
    var u8 = new Uint8Array(100), i8 = new Int8Array(100);
    var u8c = new Uint8ClampedArray(100);
    var u16 = new Uint16Array(100), i16 = new Int16Array(100);
    var u32 = new Uint32Array(100);
    var s = 0, r, i;
    for (i = 0; i < 100; i++) {
        u8[i] = 250; i8[i] = 120; u8c[i] = 250;
        u16[i] = 65530; i16[i] = 32760; u32[i] = 4294967290;
    }
    for (r = 0; r < 20; r++)
        for (i = 0; i < 100; i++) {
            u8[i] += 1; i8[i] += 1; u8c[i] += 1;
            u16[i] += 1; i16[i] += 1; u32[i] += 1;
            s += u8[i] + i8[i] + u8c[i];
        }
    return s * 1000000 + u16[0] * 10000 + (i16[0] + 32768) +
           (u32[0] > 4000000000 ? 1 : 0);
}
assertEq(typedNarrow(), (function () {
    /* independent oracle in plain JS numbers */
    var s = 0, r, u = 250, v = 120, c = 250;
    for (r = 0; r < 20; r++) {
        u = (u + 1) & 255;
        v = ((v + 1 + 128) & 255) - 128;
        c = c + 1 > 255 ? 255 : c + 1;
        s += 100 * (u + v + c); /* 100 identical elements */
    }
    return s * 1000000 + ((65530 + 20) & 65535) * 10000 +
           ((((32760 + 20 + 32768) & 65535) - 32768) + 32768);
    /* u32[0] wraps 4294967290 + 20 -> 14, so its term is 0 */
})(), "typed narrow wrap/clamp");

/* typed write from a plain expression converts exactly */
function typedSetConvert() {
    var a = new Uint8Array(100), s = 0, i;
    for (i = 0; i < 100; i++) { a[i] = i * 3 - 50; s += a[i]; }
    return s;
}
assertEq(typedSetConvert(), (function () {
    var s = 0, i;
    for (i = 0; i < 100; i++) s += (i * 3 - 50) & 255;
    return s;
})(), "typed set convert");

/* detached typed array: length 0, element undefined, exact */
function typedDetached() {
    var a = new Int32Array(100), s = 0, i;
    for (i = 0; i < 100; i++) a[i] = i;
    a.buffer.transfer();
    for (i = 0; i < a.length; i++) s += a[i];
    for (i = 0; i < 100; i++) {
        var v = a[i];
        if (v !== undefined) s += v;
    }
    return s * 10 + a.length;
}
assertEq(typedDetached(), 0, "typed detached deopt");

/* immutable buffer write deopts: sloppy no-op, value unchanged */
function typedImmutable() {
    var buf = new ArrayBuffer(400).transferToImmutable();
    var a = new Int32Array(buf), s = 0, i;
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i]; }
    return s + a[0];
}
assertEq(typedImmutable(), 0, "typed immutable write deopt");

/* resizable buffer: length follows the buffer between loops */
function typedResizable() {
    var buf = new ArrayBuffer(400, { maxByteLength: 800 });
    var a = new Int32Array(buf), s = 0, i;
    for (i = 0; i < a.length; i++) a[i] = i;
    for (i = 0; i < a.length; i++) s += a[i];
    buf.resize(800);
    for (i = 0; i < a.length; i++) s += a[i];
    buf.resize(40);
    for (i = 0; i < a.length; i++) s += a[i];
    return s;
}
assertEq(typedResizable(), 4950 + 4950 + 45, "typed resizable length");

/* typed writes then deopt in the same iteration roll back once */
function typedRollback() {
    var a = new Uint8Array(1000), b = [], s = 0, i;
    for (i = 0; i < 1000; i++) { a[i] = 1; b.push(i === 900 ? 0.5 : 2); }
    for (i = 0; i < a.length; i++) { a[i] += 1; s += a[i] + b[i]; }
    return s * 10 + a[0] * 100 + a[899] + a[901];
}
assertEq(typedRollback(), (999 * 4 + 2.5) * 10 + 200 + 2 + 2,
         "typed checkpoint rollback");

/* float typed array stays exact through the interpreter */
function typedFloat() {
    var a = new Float64Array(100), s = 0, i;
    for (i = 0; i < 100; i++) a[i] = i + 0.5;
    for (i = 0; i < a.length; i++) s += a[i];
    return s;
}
assertEq(typedFloat(), 5000, "typed f64 exact");

/* float subset: typed/plain/field accumulation and writes */
function floatTypedWrite() {
    var a = new Float64Array(100), b = new Float32Array(100), s = 0, i;
    for (i = 0; i < 100; i++) { a[i] = i * 0.5; b[i] = i * 0.25; }
    for (i = 0; i < a.length; i++) { a[i] += b[i]; s += a[i]; }
    return s + a[99];
}
assertEq(floatTypedWrite(), 3712.5 + 74.25, "float typed write");
function floatPlain() {
    var a = [], s = 0.5, i;
    for (i = 0; i < 100; i++) a.push(i + 0.5);
    for (i = 0; i < a.length; i++) s += a[i] / 2;
    return s;
}
assertEq(floatPlain(), 2500.5, "float plain div");
function floatFields() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push({ x: i + 0.5, y: 1.5 });
    for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(floatFields(), 5150, "float fields");
function floatSpecial() {
    var a = [1.5, -0, 2.5], s = 0, i, neg = 0;
    for (i = 0; i < 100; i++) s += a[i % 3];
    for (i = 0; i < 100; i++) neg = -0;
    return s * 10 + (1 / neg < 0 ? 1 : 0);
}
assertEq(floatSpecial(), 1336, "float -0");
function floatNaNInf() {
    var s = 0, i;
    for (i = 1; i < 100; i++) s += i / 0;
    return s;
}
assertEq(floatNaNInf(), Infinity, "float inf");
function floatMod() {
    var s = 0, i;
    for (i = 0; i < 100; i++) s += (i + 0.5) % 3;
    return s;
}
assertEq(floatMod(), 149, "float mod");
function floatTypedConv() {
    var a = new Uint8ClampedArray(100), b = new Int32Array(100), s = 0, i;
    for (i = 0; i < 100; i++) { a[i] = i * 3.5; b[i] = i * 1.5; }
    for (i = 0; i < 100; i++) s += a[i] + b[i];
    return s;
}
assertEq(floatTypedConv(), 23483, "typed float conversion");
function floatRollback() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 100; i++) a.push({ x: i + 0.5, y: 1.5 });
    Object.defineProperty(a[60], "y", {
        get: function () { calls++; return 1.5; }
    });
    for (i = 0; i < a.length; i++) { a[i].x += 1; s += a[i].x + a[i].y; }
    return s + a[60].x * 1000 + calls;
}
assertEq(floatRollback(), 5250 + 61.5 * 1000 + 1,
         "float write rollback");

/* safe call inlining: pure numeric callees only */
function add2(x, y) { return x + y; }
function callLoop() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push({ x: i, y: 1 });
    for (i = 0; i < a.length; i++) s += add2(a[i].x, a[i].y);
    return s;
}
assertEq(callLoop(), 5050, "call inline add");
function clampPos(x) { var t = x * 2; if (t < 10) return t + 0.5; return t; }
function callCond() {
    var s = 0, i;
    for (i = 0; i < 100; i++) s += clampPos(i);
    return s;
}
assertEq(callCond(), 9902.5, "call inline cond float");
function callMissing() {
    var s = 0, i;
    for (i = 0; i < 100; i++) s += add2(i);
    return s;
}
assertEq(isNaN(callMissing()), true, "call inline missing arg");
var calleeVar = add2;
function callReassigned() {
    var s = 0, i;
    for (i = 0; i < 100; i++) {
        if (i === 60) calleeVar = function (x, y) { return x * y; };
        s += calleeVar(i, 2);
    }
    return s;
}
assertEq(callReassigned(), 8250, "call inline reassigned");
function callClosure() {
    var k = 3, s = 0, i;
    function mulK(x) { return x * k; }
    for (i = 0; i < 100; i++) s += mulK(i);
    return s;
}
assertEq(callClosure(), 14850, "call closure exact");
function callNested(x) { return add2(x, 1); }
function callNestedLoop() {
    var s = 0, i;
    for (i = 0; i < 100; i++) s += callNested(i);
    return s;
}
assertEq(callNestedLoop(), 5050, "call nested exact");


/* ---- int variant -> general transition + SSE fused accumulate ---- */
/* float field enters mid-loop after int iterations: exact, no
 * double-count from the transition re-executing the fused op */
function intToFloatField() {
    var a = [], s = 0, i;
    for (i = 0; i < 1000; i++) a.push({ x: i, y: i === 500 ? 0.5 : 1 });
    for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s;
}
assertEq(intToFloatField(), 499500 + 999 + 0.5, "int->float field transition");
/* float element enters mid-loop (plain array), accumulator turns
 * float and stays exact for the remaining int elements */
function intToFloatElem() {
    var a = [], s = 0, i;
    for (i = 0; i < 1000; i++) a.push(i === 500 ? 0.25 : i);
    for (i = 0; i < a.length; i++) s += a[i];
    return s;
}
assertEq(intToFloatElem(), 499500 - 500 + 0.25, "int->float elem transition");
/* write in the same iteration before the float read: the field
 * write must happen exactly once across the transition */
function intToFloatWrite() {
    var a = [], s = 0, i;
    for (i = 0; i < 200; i++)
        a.push({ x: i, y: i === 100 ? 0.5 : 2 });
    for (i = 0; i < a.length; i++) { a[i].x += 1; s += a[i].x + a[i].y; }
    return s * 10 + a[100].x;
}
assertEq(intToFloatWrite(), (20100 + 199 * 2 + 0.5) * 10 + 101,
         "int->float write once");
/* SSE fused: Float64/Float32/plain/field2 with float accumulator */
function sseTyped() {
    var a = new Float64Array(1000), b = new Float32Array(1000);
    var s = 0.5, r, i;
    for (i = 0; i < 1000; i++) { a[i] = i * 0.5; b[i] = 0.25; }
    for (r = 0; r < 20; r++)
        for (i = 0; i < a.length; i++) s += a[i] + b[i];
    return s;
}
assertEq(sseTyped(), 0.5 + 20 * (249750 + 250), "sse typed f64+f32");
function ssePlainStencil() {
    var a = [], s = 0, r, i;
    for (i = 0; i < 1001; i++) a.push(i + 0.5);
    for (r = 0; r < 20; r++)
        for (i = 0; i < 1000; i++) s += a[i] + a[i + 1];
    return s;
}
assertEq(ssePlainStencil(), 20 * 1001000, "sse plain stencil");
/* addition order is left-to-right: (1e16 + 1) - 1e16 === 0, while
 * reassociated 1e16 + (1 - 1e16) === 1 */
function sseOrder() {
    var a = [], count = 0, i, s;
    for (i = 0; i < 1000; i++) a.push({ x: 1, y: -1e16 });
    for (i = 0; i < a.length; i++) {
        s = 1e16;
        s += a[i].x + a[i].y;
        if (s === 0) count++;
    }
    return count;
}
assertEq(sseOrder(), 1000, "sse left-to-right order");
/* NaN / Infinity / -0 through the SSE fused path */
function sseSpecial() {
    var a = new Float64Array(100), s = 0, i;
    for (i = 0; i < 100; i++) a[i] = 1.5;
    a[50] = NaN;
    for (i = 0; i < a.length; i++) s += a[i];
    return isNaN(s) ? 1 : 0;
}
assertEq(sseSpecial(), 1, "sse NaN propagation");
function sseInf() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(i === 50 ? Infinity : i === 60 ? -Infinity : 1);
    for (i = 0; i < a.length; i++) s += a[i];
    return isNaN(s) ? 1 : 0;
}
assertEq(sseInf(), 1, "sse Inf + -Inf is NaN");
function sseNegZero() {
    var a = [], s = -0, i;
    for (i = 0; i < 100; i++) a.push(-0);
    for (i = 0; i < a.length; i++) s += a[i];
    return 1 / s < 0 ? 1 : 0;
}
assertEq(sseNegZero(), 1, "sse -0 + -0 stays -0");
function ssePosZero() {
    var a = [], s = 0, i;
    for (i = 0; i < 100; i++) a.push(-0);
    for (i = 0; i < a.length; i++) s += a[i];
    return 1 / s > 0 ? 1 : 0;
}
assertEq(ssePosZero(), 1, "sse 0 + -0 is +0");
/* getter after float transition still runs exactly once */
function sseGetter() {
    var a = [], s = 0, i, calls = 0;
    for (i = 0; i < 200; i++) a.push({ x: i + 0.5, y: 1 });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000.5; }
    });
    for (i = 0; i < a.length; i++) s += a[i].x + a[i].y;
    return s * 10 + calls;
}
assertEq(sseGetter(), (19900 + 100 + 200 - 150.5 + 1000.5) * 10 + 1,
         "sse getter deopt once");

/* ---- native-inlined callee ---- */
function callIntArg() {
    var s = 0, i;
    for (i = 0; i < 10000; i++) s += add2(i, 1);
    return s;
}
assertEq(callIntArg(), 50005000, "call inline GET arg add(i,1)");
function callFloatArgs() {
    var a = [], s = 0, i;
    for (i = 0; i < 200; i++) a.push({ x: i + 0.5, y: 1.5 });
    for (i = 0; i < a.length; i++) s += add2(a[i].x, a[i].y);
    return s;
}
assertEq(callFloatArgs(), 20300, "call inline float args helper");
function mul2(x, y) { return x * y; }
function callMulNegZero() {
    var s = 0, i, last = 1;
    for (i = 0; i < 200; i++) { last = mul2(-i, 0); s += last; }
    return s * 10 + (1 / last < 0 ? 1 : 0);
}
assertEq(callMulNegZero(), 1, "call inline mul -0 exact");
function sumTo(n) { var t = 0, k; for (k = 0; k < n; k++) t += k; return t; }
function callLoopCallee() {
    var s = 0, i;
    for (i = 0; i < 200; i++) s += sumTo(i % 20);
    return s;
}
assertEq(callLoopCallee(), 10 * 1140, "call inline callee with loop");
var calleeSwap = add2;
function callSwapFloat() {
    var s = 0, i;
    for (i = 0; i < 200; i++) {
        if (i === 100) calleeSwap = function (x, y) { return x / y; };
        s += calleeSwap(i, 2);
    }
    return s;
}
assertEq(callSwapFloat(), 5150 + 7475, "call inline swapped callee float");
function callOverflow() {
    var s = 0, i;
    for (i = 0; i < 200; i++) s += add2(9007199254740992, i);
    return s;
}
assertEq(callOverflow() > 200 * 9007199254740992, true,
         "call inline overflow exact");

/* ---- local accumulator fusion + SSE non-fused float ---- */
/* let-accumulator form (get s, rhs, add, dup, put s, drop) */
function localAccField() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i * 0.5, y: 0.25 });
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x + a[i].y;
    return s;
}
assertEq(localAccField(), 20 * (249750 + 250), "local acc field2 float");
function localAccElem() {
    let a = new Float64Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) a[i] = i * 0.5;
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i];
    return s;
}
assertEq(localAccElem(), 20 * 249750, "local acc typed f64");
function localAccGetter() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i + 0.5, y: 1 });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000.5; }
    });
    for (let i = 0; i < 200; i += 1) s += a[i].x + a[i].y;
    return s * 10 + calls;
}
assertEq(localAccGetter(), (19900 + 100 + 200 - 150.5 + 1000.5) * 10 + 1,
         "local acc getter once");
function localAccCell() {
    let x = 0.5, s = 0;
    for (let i = 0; i < 10000; i += 1) { s += x; s -= 0.25; }
    return s;
}
assertEq(localAccCell(), 2500, "local acc cell float sub imm");
/* non-fused float: s += a[i] / 2, field read + div, fmod sign */
function floatDivElem() {
    let a = new Float64Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) a[i] = i * 0.5;
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i] / 2;
    return s;
}
assertEq(floatDivElem(), 20 * 124875, "float div elem non-fused");
function floatDivField() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i * 0.5 });
    Object.defineProperty(a[100], "x", {
        get: function () { calls++; return 50; }
    });
    for (let i = 0; i < 200; i += 1) s += a[i].x / 2;
    return s * 10 + calls;
}
assertEq(floatDivField(), 4975 * 10 + 1, "float div field getter once");
function floatDivSpecial() {
    let a = [1, -1, 0], s = 0, t = 0;
    for (let i = 0; i < 300; i += 1) s += a[i % 3] / 0;
    for (let i = 0; i < 100; i += 1) t += 0 / 0;
    return (isNaN(s) ? 1 : 0) + (isNaN(t) ? 2 : 0);
}
assertEq(floatDivSpecial(), 3, "float div0 Inf/NaN exact");
function floatModSign() {
    let s = 0;
    for (let i = 1; i <= 1000; i += 1) s += (-i) % 7.5;
    return s;
}
assertEq(floatModSign(), (() => { let s = 0;
    for (let i = 1; i <= 1000; i++) s += (-i) % 7.5; return s; })(),
    "float fmod sign");
function floatNegZero2() {
    let x = 0, last = 1;
    for (let i = 0; i < 1000; i += 1) last = -x;
    return 1 / last < 0 ? 1 : 0;
}
assertEq(floatNegZero2(), 1, "float neg -0 non-fused");
/* float branch / comparison operands, NaN included */
function floatBranch() {
    let x = 0.5, s = 0;
    for (let i = 0; i < 10000; i += 1) {
        if (x > 0.25) s += 1; else s += 2;
        if (x) s += 10;
    }
    return s;
}
assertEq(floatBranch(), 110000, "float branch operand");
function floatBranchNaN() {
    let x = NaN, s = 0;
    for (let i = 0; i < 1000; i += 1) {
        if (x) s += 1; else s += 2;
        if (x < 1) s += 100;
        if (x !== x) s += 10;
        s += !x ? 1000 : 0;
    }
    return s;
}
assertEq(floatBranchNaN(), 1000 * 1012, "float branch NaN");
function floatCmpKinds() {
    let x = 0.5, s = 0;
    for (let i = 0; i < 1000; i += 1)
        s += (x < 1) + (x <= 0.5) + (x > 0.25) + (x >= 0.5) +
             (x === 0.5) + (x !== 0.5);
    return s;
}
assertEq(floatCmpKinds(), 5000, "float cmp kinds");
function floatBranchEqNe() {
    let x = 0.5, y = NaN, s = 0;
    for (let i = 0; i < 1000; i += 1) {
        if (x === 0.5) s += 1;
        if (x !== 0.5) s += 100;
        if (x === 0.25) s += 100;
        if (x !== 0.25) s += 10;
        if (y === y) s += 100;
        if (y !== y) s += 1000;
        if (y === 0.5) s += 100;
        if (y !== 0.5) s += 10000;
    }
    return s;
}
assertEq(floatBranchEqNe(), 1000 * 11011, "float branch eq/ne NaN");
function floatCmpField() {
    let o = { x: 100.5 }, s = 0;
    for (let i = 0; i < o.x; i += 1) s += i;
    return s;
}
assertEq(floatCmpField(), 5050, "cmp cell float field");
/* ---- native-inlined callee, double variant ---- */
function mulAddF(x) { return x * 1.5 + 0.25; }
function callFloatCallee() {
    let s = 0;
    for (let i = 0; i < 10000; i += 1) s += mulAddF(i);
    return s;
}
assertEq(callFloatCallee(), 74995000, "call inline float callee");
function div3(x) { return x / 3; }
function callDivCallee() {
    var s = 0, i;
    for (i = 0; i < 3000; i += 1) s += div3(i);
    return s;
}
assertEq(callDivCallee(), 1499500, "call inline div callee");
function callFloatArgsInt() {
    let s = 0;
    for (let i = 0; i < 10000; i += 1) s += add2(i, 0.5);
    return s;
}
assertEq(callFloatArgsInt(), 50000000, "call inline float arg int callee");
function callDivZeroCallee() {
    var s = 0, t = 0, i;
    for (i = 0; i < 100; i += 1) s += div3(0) / 0;
    for (i = 0; i < 100; i += 1) t += div3(i) % 0;
    return (isNaN(s) ? 1 : 0) + (isNaN(t) ? 2 : 0);
}
assertEq(callDivZeroCallee(), 3, "call inline div/mod zero NaN");
function modF(x) { return x % 7.5; }
function callModCallee() {
    var s = 0, i;
    for (i = 1; i <= 1000; i += 1) s += modF(-i);
    return s;
}
assertEq(callModCallee(), floatModSign(), "call inline fmod callee");
function clampF(x) { if (x > 10.5) return 10.5; return x; }
function callCondFloat() {
    let s = 0;
    for (let i = 0; i < 1000; i += 1) s += clampF(i * 0.5);
    return s;
}
assertEq(callCondFloat(), (() => { let s = 0;
    for (let i = 0; i < 1000; i++) s += Math.min(i * 0.5, 10.5);
    return s; })(), "call inline cond float callee");
function sumToF(n) { let t = 0; for (let k = 0; k < n; k += 1) t += k * 0.5; return t; }
function callLoopFloatCallee() {
    let s = 0;
    for (let i = 0; i < 200; i += 1) s += sumToF(i % 20);
    return s;
}
assertEq(callLoopFloatCallee(), 10 * 570, "call inline loop float callee");
var calleeSwapF = add2;
function callSwapToDiv() {
    let s = 0;
    for (let i = 0; i < 200; i += 1) {
        if (i === 100) calleeSwapF = function (x, y) { return x / y; };
        s += calleeSwapF(i, 2);
    }
    return s;
}
assertEq(callSwapToDiv(), 5150 + 7475, "call inline swapped to div callee");
function callMissingFloat() {
    let s = 0;
    for (let i = 0; i < 100; i += 1) s += mulAddF();
    return s;
}
assertEq(isNaN(callMissingFloat()), true, "call inline missing float arg");
function callOverflowFloat() {
    var s = 0, i;
    for (i = 0; i < 200; i += 1) s += add2(9007199254740992, i);
    return s;
}
assertEq(callOverflowFloat(), (() => { let s = 0;
    for (let i = 0; i < 200; i++) s += 9007199254740992 + i;
    return s; })(), "call inline overflow to float variant");

/* get_loc0_loc1 accumulator shape (s/i are locals 0/1): float and
 * bitwise rhs loops used to reject the OSR slice entirely and stay in
 * the interpreter. ToInt32 edges cover the SSE cvttsd2si fast path
 * and its exact helper fallback (boundary, >2^32, NaN, Infinity). */
function mulFloatAcc() {
    var s = 0;
    for (var i = 0; i < 200000; i++) s += i * 1.5;
    return s;
}
assertEq(mulFloatAcc(), 29999850000, "get_loc0_loc1 float mul accumulator");
function bitwiseFloatAcc() {
    var s = 0;
    for (var i = 0; i < 200000; i++) s += (i * 1.5) | 0;
    return s;
}
assertEq(bitwiseFloatAcc(), 29999800000, "get_loc0_loc1 bitwise float accumulator");
function notFloatAcc() {
    var s = 0;
    for (var i = 0; i < 200000; i++) s += ~(i * 1.5);
    return s;
}
assertEq(notFloatAcc(), -30000000000, "get_loc0_loc1 not float accumulator");
function toInt32Edges() {
    var vals = [1.5, -1.5, 2147483647.9, 2147483648.5, -2147483648.9,
                -2147483649.5, 4294967297.5, -4294967297.5, 1e15, -1e15,
                NaN, Infinity, -Infinity, 0.5, -0.5, 3000000000.7];
    var s = 0, r, i, v;
    for (r = 0; r < 2000; r++)
        for (i = 0; i < vals.length; i++) {
            v = vals[i];
            s += (v * 1.0) | 0;
            s += ~(v * 1.0);
            s += (v * 1.0) & 255;
            s += (v * 1.0) ^ 0x1234;
            s += (v * 1.0) << 3;
            s += (v * 1.0) >> 3;
            s += ((v * 1.0) >>> 3) % 100000;
        }
    return s;
}
assertEq(toInt32Edges(), (() => {
    var vals = [1.5, -1.5, 2147483647.9, 2147483648.5, -2147483648.9,
                -2147483649.5, 4294967297.5, -4294967297.5, 1e15, -1e15,
                NaN, Infinity, -Infinity, 0.5, -0.5, 3000000000.7];
    var s = 0;
    for (var r = 0; r < 2000; r++)
        for (var i = 0; i < vals.length; i++) {
            var v = vals[i];
            s += (v * 1.0) | 0;
            s += ~(v * 1.0);
            s += (v * 1.0) & 255;
            s += (v * 1.0) ^ 0x1234;
            s += (v * 1.0) << 3;
            s += (v * 1.0) >> 3;
            s += ((v * 1.0) >>> 3) % 100000;
        }
    return s;
})(), "toint32 sse/helper edges");


/* ---- scaled fused accumulate: s += a[i] / k, s -= a[i].x * k ---- */
function scaledElem() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i);
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) s += a[i] / 2;
    return s;
}
assertEq(scaledElem(), 20 * 249750, "scaled elem div");
function scaledElemMulSub() {
    let a = [], s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i);
    for (let i = 0; i < a.length; i += 1) { s += a[i] * 1.5; t -= a[i] / 4; }
    return s + t;
}
assertEq(scaledElemMulSub(), 499500 * 1.5 - 499500 / 4, "scaled mul/sub");
function scaledField() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i++) a.push({ x: i, y: i + 1 });
    for (let r = 0; r < 20; r++)
        for (let i = 0; i < a.length; i++) s += a[i].x / 2;
    return s;
}
assertEq(scaledField(), 20 * 249750, "scaled field div post-inc loop");
function scaledLocField() {
    let o = { x: 3 }, s = 0, t = 0;
    for (let i = 0; i < 10000; i += 1) { s += o.x / 2; t -= o.x * 0.25; }
    return s + t;
}
assertEq(scaledLocField(), 15000 - 7500, "scaled locfield");
function scaledOffset() {
    let a = [], s = 0;
    for (let i = 0; i < 1001; i += 1) a.push(i);
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i + 1] / 2;
    return s;
}
assertEq(scaledOffset(), 20 * 250250, "scaled elem offset");
function scaledTyped() {
    let a = new Float64Array(1000), b = new Int32Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) { a[i] = i * 0.5; b[i] = i; }
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i] / 2 + b[i] * 0.25;
    return s;
}
assertEq(scaledTyped(), 20 * (124875 + 124875), "scaled typed f64/i32");
var gsScaled = 0, gaScaled = [];
for (var gi2 = 0; gi2 < 1000; gi2 += 1) gaScaled.push(gi2);
for (var gr = 0; gr < 20; gr += 1)
    for (var gi2 = 0; gi2 < gaScaled.length; gi2 += 1)
        gsScaled += gaScaled[gi2] / 2;
assertEq(gsScaled, 20 * 249750, "scaled global ref form");
var gsScaledSub = 0;
for (var gr2 = 0; gr2 < 20; gr2 += 1)
    for (var gi3 = 0; gi3 < gaScaled.length; gi3 += 1)
        gsScaledSub -= gaScaled[gi3] * 0.5;
assertEq(gsScaledSub, -20 * 249750, "scaled global ref sub");
function scaledAssignValue() {
    let a = [], s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i);
    for (let i = 0; i < a.length; i += 1) t = (s += a[i] / 2);
    return t * 2 - s;
}
assertEq(scaledAssignValue(), 249750, "scaled assignment value");
function scaledGetter() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 200; i += 1) s += a[i].x / 2;
    return s * 10 + calls;
}
assertEq(scaledGetter(), ((19900 - 150 + 1000) / 2) * 10 + 1,
         "scaled field getter once");
function scaledElemGetter() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 200; i += 1) a.push(i);
    Object.defineProperty(a, "150", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 200; i += 1) s += a[i] / 2;
    return s * 10 + calls;
}
assertEq(scaledElemGetter(), ((19900 - 150 + 1000) / 2) * 10 + 1,
         "scaled elem getter once");
function scaledShapeChange() {
    let a = [], s = 0;
    for (let i = 0; i < 500; i += 1) a.push({ x: i });
    for (let i = 0; i < a.length; i += 1) {
        if (i === 250) a[300].z = 9;
        s += a[i].x / 2;
    }
    return s;
}
assertEq(scaledShapeChange(), 124750 / 2, "scaled shape change");
function scaledRollback() {
    /* heap write earlier in the iteration, then a getter deopt on
     * the scaled read: the write must land exactly once */
    let a = [], s = 0, calls = 0, ysum = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i, y: 0 });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 200; i += 1) { a[i].y += 1; s += a[i].x / 2; }
    for (let i = 0; i < 200; i += 1) ysum += a[i].y;
    return s * 10 + calls * 10000 + ysum;
}
assertEq(scaledRollback(), ((19900 - 150 + 1000) / 2) * 10 + 10000 + 200,
         "scaled rollback write once");
function scaledSpecial() {
    let a = [1, -1, 0], s = 0, t = 0, u = 0;
    for (let i = 0; i < 300; i += 1) s += a[i % 3] / 0;
    for (let i = 0; i < 300; i += 1) t += a[i % 3] * 0;
    for (let i = 0; i < 100; i += 1) u += a[0] / -2;
    return (isNaN(s) ? 1 : 0) + t + u;
}
assertEq(scaledSpecial(), 1 - 50, "scaled div0 NaN / mul0 / neg const");
function scaledInf() {
    let a = [Infinity, 1], s = 0, t = 0;
    for (let i = 0; i < 200; i += 1) s += a[i % 2] / 2;
    for (let i = 0; i < 200; i += 1) t += a[i % 2] * 0;
    return (s === Infinity ? 1 : 0) + (isNaN(t) ? 2 : 0);
}
assertEq(scaledInf(), 3, "scaled Infinity");
function scaledNegZero() {
    let a = [-0], s = -0, t = -0, u = 0;
    for (let i = 0; i < 1000; i += 1) s += a[0] / 2;
    for (let i = 0; i < 1000; i += 1) t -= a[0] * 2;
    for (let i = 0; i < 1000; i += 1) u += a[0] / 2;
    return (1 / s < 0 ? 1 : 0) + (1 / t > 0 ? 2 : 0) +
           (1 / u > 0 ? 4 : 0);
}
assertEq(scaledNegZero(), 7, "scaled -0 add/sub");
function scaledIntToFloat() {
    /* int accumulator and int elements: the first scaled result
     * transitions int->float; no element may be counted twice */
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i % 2 ? i : i * 2);
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) s += a[i] / 2;
    return s;
}
assertEq(scaledIntToFloat(), 20 * (249500 + 125000),
         "scaled int->float no double count");
function scaledOverflow() {
    let a = [1e308], s = 0, t = 0;
    for (let i = 0; i < 100; i += 1) s += a[0] * 10;
    for (let i = 0; i < 100; i += 1) t += a[0] / 1e-308;
    return (s === Infinity ? 1 : 0) + (t === Infinity ? 2 : 0);
}
assertEq(scaledOverflow(), 3, "scaled overflow to Infinity");

/* ---- local post-inc/dec fusion (i++ / i-- statement form) ---- */
function postDecLoop() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i++) a.push(i);
    for (let r = 0; r < 20; r++)
        for (let i = a.length - 1; i >= 0; i--) s += a[i];
    return s;
}
assertEq(postDecLoop(), 20 * 499500, "post-dec loop");
function postIncFloat() {
    let s = 0, n = 0;
    for (let i = 0.5; i < 1000; i++) { s += i; n++; }
    return s + n;
}
assertEq(postIncFloat(), 500000 + 1000, "post-inc float counter");
function postIncNegZero() {
    let n = 0, first = 0;
    for (let i = -0; i < 3; i++) { if (n === 0) first = 1 / i; n++; }
    return n + (first < 0 ? 10 : 0);
}
assertEq(postIncNegZero(), 13, "post-inc -0 counter");
function postIncBig() {
    let n = 0;
    for (let i = 9007199254740990; ; i++) {
        n++;
        if (n >= 5) break;
    }
    return n;
}
assertEq(postIncBig(), 5, "post-inc near 2^53");

/* ---- plain subtract fused accumulate: s -= a[i] / a[i].x / o.x ---- */
function subElem() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i);
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) s -= a[i];
    return s;
}
assertEq(subElem(), -20 * 499500, "plain sub elem");
function subFieldLoc() {
    let a = [], o = { x: 3 }, s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) s -= a[i].x;
    for (let i = 0; i < 10000; i += 1) t -= o.x;
    return s + t;
}
assertEq(subFieldLoc(), -20 * 499500 - 30000, "plain sub field/locfield");
var gsSub = 0;
for (var gr3 = 0; gr3 < 20; gr3 += 1)
    for (var gi4 = 0; gi4 < gaScaled.length; gi4 += 1)
        gsSub -= gaScaled[gi4];
assertEq(gsSub, -20 * 499500, "plain sub global ref form");
function subAssignValue() {
    let a = [], s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i);
    for (let i = 0; i < a.length; i += 1) t = (s -= a[i]);
    return t - s;
}
assertEq(subAssignValue(), 0, "plain sub assignment value");
function subSpecial() {
    let a = [-0, 0, Infinity, 1.5], s = -0, t = 0, u = 0, v = 0;
    for (let i = 0; i < 1000; i += 1) s -= a[0]; /* -0 - -0 = +0 */
    for (let i = 0; i < 1000; i += 1) t -= a[1]; /* +0 stays +0 */
    for (let i = 0; i < 100; i += 1) u -= a[2];
    for (let i = 0; i < 100; i += 1) v -= a[3];
    return (1 / s > 0 ? 1 : 0) + (1 / t > 0 ? 2 : 0) +
           (u === -Infinity ? 4 : 0) + v;
}
assertEq(subSpecial(), 7 - 150, "plain sub -0/Infinity/float");
function subGetterRollback() {
    let a = [], s = 0, calls = 0, ysum = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i, y: 0 });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 200; i += 1) { a[i].y += 1; s -= a[i].x; }
    for (let i = 0; i < 200; i += 1) ysum += a[i].y;
    return s * 10 + calls * 10000 + ysum;
}
assertEq(subGetterRollback(), -(19900 - 150 + 1000) * 10 + 10000 + 200,
         "plain sub getter once + rollback write once");
function subOverflow() {
    let a = [2], s = -9007199254740991;
    for (let i = 0; i < 100; i += 1) s -= a[0];
    return s;
}
assertEq(subOverflow(), -9007199254741190, "plain sub past 2^53");

/* ---- modulo fused accumulate: s += a[i] % k, s -= a[i].x % k ---- */
function modElem() {
    let a = [], s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i - 500);
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) { s += a[i] % 7; t -= a[i] % 7; }
    return s * 100000 + t;
}
assertEq(modElem(), (function () {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push(i - 500);
    s = a.reduce(function (acc, v) { return acc + v % 7; }, 0);
    return 20 * s * 100000 - 20 * s;
})(), "mod elem add/sub negative dividends");
function modFieldLoc() {
    let a = [], o = { x: -10 }, s = 0, t = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < a.length; i += 1) s += a[i].x % 7;
    for (let i = 0; i < 10000; i += 1) t -= o.x % 7; /* -10 % 7 = -3 */
    return s + t;
}
assertEq(modFieldLoc(), 20 * 2997 + 30000, "mod field/locfield");
var gsMod = 0;
for (var gr4 = 0; gr4 < 20; gr4 += 1)
    for (var gi5 = 0; gi5 < gaScaled.length; gi5 += 1)
        gsMod += gaScaled[gi5] % 7;
assertEq(gsMod, 20 * 2997, "mod global ref form");
function modSpecial() {
    let a = [-14, 14, -0, Infinity, 5.5], s = 0, t = -0, u = 0, v = 0, w = 0;
    /* -14 % 7 is -0: an int accumulator is unchanged, exactly */
    for (let i = 0; i < 1000; i += 1) s += a[0] % 7;
    for (let i = 0; i < 1000; i += 1) t -= a[1] % 7; /* -0 - 0 = -0 */
    for (let i = 0; i < 100; i += 1) u += a[2] % 7;  /* -0 % 7 = -0 */
    for (let i = 0; i < 100; i += 1) v += a[3] % 7;  /* Infinity % 7 */
    for (let i = 0; i < 100; i += 1) w += a[4] % 2;  /* 5.5 % 2 = 1.5 */
    return s + (1 / t < 0 ? 1 : 0) + (1 / u > 0 ? 2 : 0) +
           (isNaN(v) ? 4 : 0) + w;
}
assertEq(modSpecial(), 7 + 150, "mod -0 remainder/Infinity/float elem");
function modZeroFrac() {
    let a = [10, -10], s = 0, t = 0, u = 0;
    for (let i = 0; i < 100; i += 1) s += a[0] % 0;
    for (let i = 0; i < 100; i += 1) t += a[1] % 3.5;
    for (let i = 0; i < 100; i += 1) u -= a[0] % -3;
    return (isNaN(s) ? 1 : 0) + t + u;
}
assertEq(modZeroFrac(), 1 - 300 - 100, "mod by zero/fractional/negative k");
function modGetterRollback() {
    let a = [], s = 0, calls = 0, ysum = 0;
    for (let i = 0; i < 200; i += 1) a.push({ x: i, y: 0 });
    Object.defineProperty(a[150], "x", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 200; i += 1) { a[i].y += 1; s += a[i].x % 7; }
    for (let i = 0; i < 200; i += 1) ysum += a[i].y;
    return s * 10 + calls * 10000 + ysum;
}
assertEq(modGetterRollback(), (function () {
    let s = 0;
    for (let i = 0; i < 200; i += 1) s += (i === 150 ? 1000 : i) % 7;
    return s * 10 + 10000 + 200;
})(), "mod getter once + rollback write once");
function modTyped() {
    let a = new Float64Array(1000), b = new Int32Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) { a[i] = i + 0.5; b[i] = i; }
    for (let r = 0; r < 20; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i] % 7 + b[i] % 7;
    return s;
}
assertEq(modTyped(), (function () {
    let s = 0;
    for (let i = 0; i < 1000; i += 1) s += (i + 0.5) % 7 + i % 7;
    return 20 * s;
})(), "mod typed f64/i32");
function modOverflow() {
    let a = [100], s = 9007199254740991;
    for (let i = 0; i < 100; i += 1) s += a[0] % 7;
    return s;
}
assertEq(modOverflow(), 9007199254741190, "mod acc past 2^53");

/* ---- top-level nested loops: completion undefined in outer slice ---- */
var gNest = 0, gNestA = [];
for (var gi6 = 0; gi6 < 100; gi6 += 1) gNestA.push(gi6);
for (var gr5 = 0; gr5 < 200; gr5 += 1)
    for (var gi6 = 0; gi6 < gNestA.length; gi6 += 1)
        gNest += gNestA[gi6] / 2;
assertEq(gNest, 200 * 2475, "top-level nested scaled (outer slice)");
var compS = 0;
assertEq(eval("for (var cr = 0; cr < 50; cr++) " +
              "for (var ci = 0; ci < 100; ci++) compS += ci;"),
         compS, "nested loop completion is last assignment value");
assertEq(compS, 50 * 4950, "nested loop completion sum");
assertEq(eval("for (var cr2 = 0; cr2 < 50; cr2++) " +
              "for (var ci2 = 0; ci2 < 0; ci2++) compS += ci2;"),
         undefined, "nested loop empty inner completion undefined");
assertEq(compS, 50 * 4950, "empty inner leaves accumulator");

/* ---- two-read fusion: scaled each/sum, inner/outer subtract ---- */
function twoScaled() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: i + 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1)
            s += a[i].x / 2 + a[i].y / 2;
    return s;
}
assertEq(twoScaled(), 25000000, "two-read each-scaled field");
function twoScaledSub() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1)
            s -= a[i].x / 2 + a[i].y * 3;
    return s;
}
assertEq(twoScaledSub(), -12637500, "two-read scaled outer sub");
function twoSub() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1) s -= a[i].x + a[i].y;
    return s;
}
assertEq(twoSub(), -25025000, "two-read plain sub");
function twoInnerSubScaled() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1)
            s += a[i].x / 2 - a[i].y / 4;
    return s;
}
assertEq(twoInnerSubScaled(), 6243750, "two-read scaled inner sub");
function sumScaledElem() {
    let a = new Float64Array(1001), s = 0;
    for (let i = 0; i < 1001; i += 1) a[i] = i;
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += (a[i] + a[i + 1]) / 2;
    return s;
}
assertEq(sumScaledElem(), 25000000, "two-read sum-scaled f64 stencil");
function twoMod() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: -i, y: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1)
            s += a[i].x % 7 + a[i].y % 5;
    return s;
}
assertEq(twoMod(), -49850, "two-read each-mod negative dividend");
function sumModSub() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1)
            s -= (a[i].x + a[i].y) % 7;
    return s;
}
assertEq(sumModSub(), -150150, "two-read sum-mod outer sub");
function locField2Scaled() {
    let o = { x: 3, y: 4 }, p = { y: 4 }, s = 0, t = 0;
    for (let i = 0; i < 100000; i += 1) s += o.x / 2 + o.y / 2;
    for (let i = 0; i < 100000; i += 1) t -= o.x + p.y;
    return s + t;
}
assertEq(locField2Scaled(), 350000 - 700000, "locfield2 scaled/sub");
/* JS order: s += x + y is s + (x + y), never (s + x) + y */
function twoRoundOrder() {
    let a = [{ x: 1, y: 1 }], s = 1e16;
    for (let i = 0; i < 1000; i += 1) s += a[0].x + a[0].y;
    return s;
}
assertEq(twoRoundOrder(), 10000000000002000, "two-read rounding order");
function twoGetter() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i, y: 2 });
    Object.defineProperty(a[50], "y", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < a.length; i += 1) s += a[i].x / 2 + a[i].y / 2;
    return s * 10 + calls;
}
assertEq(twoGetter(), 30741, "two-read scaled getter exactly once");
function twoNegZero() {
    let a = [], s = -0, t = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: 0, y: 0 });
    for (let i = 0; i < a.length; i += 1) s += a[i].x / -2 + a[i].y / -2;
    for (let i = 0; i < a.length; i += 1) t -= a[i].x + a[i].y;
    return 1 / s + "," + 1 / t;
}
assertEq(twoNegZero(), "-Infinity,Infinity", "two-read -0 accum/sub");
var gTwoA = [], gTwoS = 0;
for (var gi7 = 0; gi7 < 1000; gi7 += 1) gTwoA.push({ x: gi7, y: gi7 + 1 });
for (var gr6 = 0; gr6 < 50; gr6 += 1)
    for (var gi7 = 0; gi7 < gTwoA.length; gi7 += 1)
        gTwoS += gTwoA[gi7].x / 2 + gTwoA[gi7].y / 2;
assertEq(gTwoS, 25000000, "two-read scaled global ref form");
gTwoS = 0;
for (var gr6 = 0; gr6 < 50; gr6 += 1)
    for (var gi7 = 0; gi7 < gTwoA.length; gi7 += 1)
        gTwoS -= gTwoA[gi7].x + gTwoA[gi7].y;
assertEq(gTwoS, -50000000, "two-read sub global ref form");
/* Float64/32 integral element writes in a hot loop store the int
 * value, not a stale float mirror */
function f64WriteRead() {
    let a = new Float64Array(1000), b = new Float32Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) { a[i] = i; b[i] = i; }
    for (let i = 0; i < 1000; i += 1) s += a[i] + b[i];
    return s;
}
assertEq(f64WriteRead(), 999000, "f64/f32 integral write then read");


/* ---- mixed-kind two-read fusion: a[i].x + o.y, b[i] + o.y, ... ---- */
function mixFieldLoc() {
    let a = [], o = { y: 3 }, s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i, y: i + 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < a.length; i += 1) s += a[i].x + o.y;
    return s;
}
assertEq(mixFieldLoc(), 25125000, "mixed field+locfield");
function mixLocElemScaled() {
    let b = new Float64Array(1000), o = { x: 3.5 }, s = 0;
    for (let i = 0; i < 1000; i += 1) b[i] = i;
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += o.x / 2 + b[i] / 2;
    return s;
}
assertEq(mixLocElemScaled(), 12575000, "mixed locfield+elem each-scaled");
function mixElemFieldMod() {
    let a = [], b = [], s = 0;
    for (let i = 0; i < 1000; i += 1) { a.push({ x: i }); b.push(-i); }
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += b[i] % 7 + a[i].x % 5;
    return s;
}
assertEq(mixElemFieldMod(), -49850, "mixed elem+field each-mod");
function mixSumScaled() {
    let a = [], o = { y: 2 }, s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += (a[i].x + o.y) / 2;
    return s;
}
assertEq(mixSumScaled(), 12537500, "mixed sum-scaled");
function mixInnerOuterSub() {
    let b = [], o = { x: 10 }, s = 0;
    for (let i = 0; i < 1000; i += 1) b.push(i);
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s -= o.x - b[i];
    return s;
}
assertEq(mixInnerOuterSub(), 24475000, "mixed inner/outer sub");
function mixGetter() {
    let a = [], o = { y: 2 }, s = 0, calls = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i });
    Object.defineProperty(o, "y", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < a.length; i += 1) s += a[i].x / 2 + o.y / 2;
    return s * 10 + calls;
}
assertEq(mixGetter(), 524850, "mixed getter exactly once");
function mixNegZero() {
    let a = [], o = { y: 0 }, s = -0, t = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: 0 });
    for (let i = 0; i < a.length; i += 1) s += a[i].x / -2 + o.y / -2;
    for (let i = 0; i < a.length; i += 1) t -= a[i].x + o.y;
    return 1 / s + "," + 1 / t;
}
assertEq(mixNegZero(), "-Infinity,Infinity", "mixed -0 accum/sub");
function mixRoundOrder() {
    let a = [{ x: 1 }], o = { y: 1 }, s = 1e16;
    for (let i = 0; i < 1000; i += 1) s += a[0].x + o.y;
    return s;
}
assertEq(mixRoundOrder(), 10000000000002000, "mixed rounding order");
function mixShapeChange() {
    let a = [], o = { y: 1 }, s = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i });
    for (let i = 0; i < a.length; i += 1) {
        if (i === 50) { o = { y: 100, z: 1 }; a[60] = { x: 1000, w: 2 }; }
        s += a[i].x + o.y;
    }
    return s;
}
assertEq(mixShapeChange(), 10940, "mixed shape change deopt");
function mixLength() {
    let a = [], s = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i });
    for (let r = 0; r < 100; r += 1)
        for (let i = 0; i < a.length; i += 1) s += a[i].x + a.length;
    return s;
}
assertEq(mixLength(), 1495000, "mixed field+length");
function mixFloatField() {
    let a = [], b = new Float32Array(1000), s = 0;
    for (let i = 0; i < 1000; i += 1) { a.push({ x: i + 0.5 }); b[i] = i; }
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x + b[i];
    return s;
}
assertEq(mixFloatField(), 49975000, "mixed float field+f32 elem");
var gMixA = [], gMixO = { y: 3 }, gMixS = 0;
for (var gi8 = 0; gi8 < 1000; gi8 += 1) gMixA.push({ x: gi8 });
for (var gr7 = 0; gr7 < 50; gr7 += 1)
    for (var gi8 = 0; gi8 < gMixA.length; gi8 += 1)
        gMixS += gMixA[gi8].x + gMixO.y;
assertEq(gMixS, 25125000, "mixed global ref form");
gMixS = 0;
for (var gr7 = 0; gr7 < 50; gr7 += 1)
    for (var gi8 = 0; gi8 < gMixA.length; gi8 += 1)
        gMixS -= gMixO.y - gMixA[gi8].x;
assertEq(gMixS, 24825000, "mixed global ref sub form");


/* ---- plain-cell (kind 4) mixed two-read: a[i].x + i, i + j ---- */
function mixCell() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x + i;
    return s;
}
assertEq(mixCell(), 49950000, "mixed field+cell");
function cellMix() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += i + a[i].x;
    return s;
}
assertEq(cellMix(), 49950000, "mixed cell+field");
function cellCell() {
    let s = 0, j = 3;
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += i + j;
    return s;
}
assertEq(cellCell(), 25125000, "mixed cell+cell");
function mixCellScaled() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x / 2 + i / 2;
    return s;
}
assertEq(mixCellScaled(), 24975000, "mixed field+cell each-scaled");
function mixCellMod() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += i % 7 - a[i].x % 5;
    return s;
}
assertEq(mixCellMod(), 49850, "mixed cell mod inner-sub");
function mixCellSub() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s -= a[i].x - i;
    return s;
}
assertEq(mixCellSub(), 0, "mixed field-cell outer/inner sub");
function mixFloatCell() {
    let a = [], s = 0, k = 0.5;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x + k;
    return s;
}
assertEq(mixFloatCell(), 25000000, "mixed field+float cell");
function mixCellTransition() {
    let a = [], s = 0, k = 8;
    for (let i = 0; i < 1000; i += 1) a.push({ x: i });
    for (let i = 0; i < 1000; i += 1) {
        s += a[i].x + k;
        if (i === 500) k = 0.25;
    }
    return s;
}
assertEq(mixCellTransition(), 503632.75, "mixed cell int->float");
function mixObjCell() {
    let a = [], s = 0, o = {};
    for (let i = 0; i < 100; i += 1) a.push({ x: i });
    for (let i = 0; i < 100; i += 1) s += a[i].x + o;
    return typeof s + ":" + String(s).length;
}
assertEq(mixObjCell(), "string:1691", "mixed object cell deopt");
function mixUndefCell() {
    let a = [], s = 0, u;
    for (let i = 0; i < 100; i += 1) a.push({ x: i });
    for (let i = 0; i < 100; i += 1) s += a[i].x + u;
    return s;
}
assertEq(String(mixUndefCell()), "NaN", "mixed undefined cell deopt");
function mixCellNegZero() {
    let a = [{ x: 0 }], s = -0, k = 0;
    for (let i = 0; i < 100; i += 1) s += a[0].x / -2 + k / -2;
    return 1 / s;
}
assertEq(mixCellNegZero(), -Infinity, "mixed cell -0");
function mixCellDivModZero() {
    let a = [], s = 0, t = 0, k = 5;
    for (let i = 0; i < 10; i += 1) a.push({ x: i });
    for (let i = 0; i < 10; i += 1) s += a[i].x / 0 + k;
    for (let i = 0; i < 10; i += 1) t += a[i].x % 0 + k % 7;
    return s + "," + t;
}
assertEq(mixCellDivModZero(), "NaN,NaN", "mixed cell div/mod zero");
function mixCellRoundOrder() {
    let a = [{ x: 1 }], s = 1e16, k = 1;
    for (let i = 0; i < 1000; i += 1) s += a[0].x + k;
    return s;
}
assertEq(mixCellRoundOrder(), 10000000000002000,
         "mixed cell rounding order");

/* ---- three-read fused accumulate: ((x +/- y) +/- z) ---- */
function threeField() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1)
            s += a[i].x + a[i].y + a[i].z;
    return s;
}
assertEq(threeField(), 75075000, "three field dual-guard");
function threeMix() {
    let a = [], o = { y: 3 }, b = [], s = 0;
    for (let i = 0; i < 1000; i += 1) {
        a.push({ x: i }); b.push(i);
    }
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += a[i].x + o.y + b[i];
    return s;
}
assertEq(threeMix(), 50100000, "three mixed field+loc+elem");
function threeDual23() {
    let a = [], b = [], s = 0;
    for (let i = 0; i < 1000; i += 1) {
        a.push({ x: i, y: i + 1 }); b.push(i);
    }
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += b[i] + a[i].x + a[i].y;
    return s;
}
assertEq(threeDual23(), 74975000, "three dual-guard reads 2+3");
function threeLoc() {
    let o = { x: 1, y: 2, z: 3 }, s = 0;
    for (let i = 0; i < 50000; i += 1) s += o.x + o.y + o.z;
    return s;
}
assertEq(threeLoc(), 300000, "three loc-field dual-guard");
function threeLocDual23() {
    let o = { x: 1, y: 2, z: 3 }, s = 0, k = 10;
    for (let i = 0; i < 50000; i += 1) s += k + o.y + o.z;
    return s;
}
assertEq(threeLocDual23(), 750000, "three cell+loc dual-guard 2+3");
function threeCell() {
    let s = 0, j = 2, k = 3;
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1) s += i + j + k;
    return s;
}
assertEq(threeCell(), 25225000, "three plain cells");
function threeScaled() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1)
            s += a[i].x / 2 + a[i].y / 2 + a[i].z / 2;
    return s;
}
assertEq(threeScaled(), 37537500, "three each-scaled div");
function threeMod() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1)
            s += a[i].x % 7 - a[i].y % 5 + a[i].z % 3;
    return s;
}
assertEq(threeMod(), 99900, "three each-mod inner-sub");
function threeSub() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1)
            s -= a[i].x - a[i].y + a[i].z;
    return s;
}
assertEq(threeSub(), -25025000, "three inner/outer sub");
function threeMulDivCell() {
    let a = [], s = 0, k = 2;
    for (let i = 0; i < 100; i += 1) a.push({ x: i, y: i + 1 });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 100; i += 1)
            s += a[i].x * 2 - a[i].y / 4 + k * 3;
    return s;
}
assertEq(threeMulDivCell(), 461875, "three mul/div/cell scaled");
function threeFloatField() {
    let a = [], s = 0;
    for (let i = 0; i < 1000; i += 1)
        a.push({ x: i + 0.5, y: i, z: i });
    for (let r = 0; r < 50; r += 1)
        for (let i = 0; i < 1000; i += 1)
            s += a[i].x + a[i].y + a[i].z;
    return s;
}
assertEq(threeFloatField(), 74950000, "three float field SSE");
function threeGetter() {
    let a = [], s = 0, calls = 0;
    for (let i = 0; i < 100; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    Object.defineProperty(a[50], "y", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 100; i += 1)
        s += a[i].x + a[i].y + a[i].z;
    return s * 10 + calls;
}
assertEq(threeGetter(), 160991, "three getter exactly once");
function threeGetter3() {
    let a = [], o = { z: 1 }, s = 0, calls = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i, y: i + 1 });
    Object.defineProperty(o, "z", {
        get: function () { calls++; return 1000; }
    });
    for (let i = 0; i < 100; i += 1) s += a[i].x + a[i].y + o.z;
    return s * 10 + calls;
}
assertEq(threeGetter3(), 1100100, "three read3 getter once");
function threeShapeChange() {
    let a = [], s = 0;
    for (let i = 0; i < 100; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let i = 0; i < 100; i += 1) {
        if (i === 50) a[60] = { x: 1000, y: 2, z: 3, w: 4 };
        s += a[i].x + a[i].y + a[i].z;
    }
    return s;
}
assertEq(threeShapeChange(), 15972, "three shape change deopt");
function threeRoundOrder() {
    let a = [{ x: 1, y: 1, z: 1 }], s = 1e16;
    for (let i = 0; i < 1000; i += 1)
        s += a[0].x + a[0].y + a[0].z;
    return s;
}
assertEq(threeRoundOrder(), 10000000000004000,
         "three rounding order");
function threeNegZero() {
    let a = [{ x: 0, y: 0, z: 0 }], s = -0;
    for (let i = 0; i < 100; i += 1)
        s += a[0].x / -2 + a[0].y / -2 + a[0].z / -2;
    return 1 / s;
}
assertEq(threeNegZero(), -Infinity, "three -0");
function threeDivModZero() {
    let a = [], s = 0, t = 0;
    for (let i = 0; i < 10; i += 1)
        a.push({ x: i, y: i + 1, z: i + 2 });
    for (let i = 0; i < 10; i += 1)
        s += a[i].x / 0 + a[i].y + a[i].z;
    for (let i = 0; i < 10; i += 1)
        t += a[i].x % 7 + a[i].y % 0 + a[i].z;
    return s + "," + t;
}
assertEq(threeDivModZero(), "NaN,NaN", "three div/mod zero");
function threeLength() {
    let a = [], s = 0;
    for (let i = 0; i < 100; i += 1) a.push({ x: i, y: i + 1 });
    for (let r = 0; r < 100; r += 1)
        for (let i = 0; i < 100; i += 1)
            s += a[i].x + a[i].y + a.length;
    return s;
}
assertEq(threeLength(), 2000000, "three field+field+length");
var gThreeA = [], gThreeO = { y: 3 }, gThreeS = 0;
for (var gi9 = 0; gi9 < 1000; gi9 += 1)
    gThreeA.push({ x: gi9, y: gi9 + 1, z: gi9 + 2 });
for (var gr8 = 0; gr8 < 50; gr8 += 1)
    for (var gi9 = 0; gi9 < 1000; gi9 += 1)
        gThreeS += gThreeA[gi9].x + gi9;
assertEq(gThreeS, 49950000, "mixed cell global ref form");
gThreeS = 0;
for (var gr8 = 0; gr8 < 50; gr8 += 1)
    for (var gi9 = 0; gi9 < 1000; gi9 += 1)
        gThreeS += gThreeA[gi9].x + gThreeA[gi9].y +
                   gThreeA[gi9].z;
assertEq(gThreeS, 75075000, "three global ref form");
gThreeS = 0;
for (var gr8 = 0; gr8 < 50; gr8 += 1)
    for (var gi9 = 0; gi9 < 1000; gi9 += 1)
        gThreeS -= gThreeA[gi9].x / 2 + gThreeO.y - gi9 % 7;
assertEq(gThreeS, -12487650, "three scaled global ref sub");

/* ---- element compound assign with guarded-read rhs ---- */
function elemOpI32() {
    var ei = new Int32Array(1000), fi = new Int32Array(1000), i, r;
    for (i = 0; i < 1000; i += 1) { ei[i] = i % 97; fi[i] = i % 89; }
    for (r = 0; r < 50; r += 1)
        for (i = 0; i < 1000; i += 1) ei[i] += fi[i];
    for (r = 0; r < 20; r += 1)
        for (i = 0; i < 1000; i += 1) ei[i] -= fi[i];
    return ei[10] * 10000 + ei[999];
}
assertEq(elemOpI32(), 3100629, "elem op read i32 add/sub");
function elemOpPlain() {
    var p = [], q = [], i, r;
    for (i = 0; i < 1000; i += 1) { p.push(i); q.push(2); }
    for (r = 0; r < 100; r += 1)
        for (i = 0; i < 1000; i += 1) p[i] += q[i];
    return p[500];
}
assertEq(elemOpPlain(), 700, "elem op read plain");
function elemOpF64Scaled() {
    var out = new Float64Array(1000), e = new Float64Array(1000);
    var i, r;
    for (i = 0; i < 1000; i += 1) { out[i] = 1; e[i] = 4; }
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) out[i] += e[i] / 2;
    for (r = 0; r < 5; r += 1)
        for (i = 0; i < 1000; i += 1) out[i] -= e[i] % 3;
    for (r = 0; r < 2; r += 1)
        for (i = 0; i < 1000; i += 1) out[i] += e[i] * 0.5;
    return out[7];
}
assertEq(elemOpF64Scaled(), 20, "elem op read f64 scaled div/mod/mul");
function elemOpKinds() {
    var d = [], a = [], o = { y: 4 }, k = 5, i, r;
    for (i = 0; i < 1000; i += 1) { d.push(0); a.push({ x: 3 }); }
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) d[i] += a[i].x;
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) d[i] += o.y;
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) d[i] += k;
    return d[42];
}
assertEq(elemOpKinds(), 120, "elem op read field/locfield/cell kinds");
function elemOpGetter() {
    var d = [], calls = 0, i;
    var o = { get x() { calls += 1; return 2; } };
    for (i = 0; i < 100; i += 1) d.push(0);
    for (i = 0; i < 100; i += 1) d[i] += o.x;
    return d[50] * 1000 + calls;
}
assertEq(elemOpGetter(), 2100, "elem op read getter exactly once");
function elemOpWrap() {
    var ei = new Int32Array(1000), fi = new Int32Array(1000), i, r;
    for (i = 0; i < 1000; i += 1) { ei[i] = 2147483647; fi[i] = 1; }
    for (r = 0; r < 50; r += 1)
        for (i = 0; i < 1000; i += 1) ei[i] += fi[i];
    return ei[3];
}
assertEq(elemOpWrap(), -2147483599, "elem op read i32 wrap");
function elemOpPlainOverflow() {
    var p = [], q = [], i, r;
    for (i = 0; i < 1000; i += 1) { p.push(2147483647); q.push(1); }
    for (r = 0; r < 3; r += 1)
        for (i = 0; i < 1000; i += 1) p[i] += q[i];
    return p[3];
}
assertEq(elemOpPlainOverflow(), 2147483650,
         "elem op read plain int32 overflow to float");
function elemOpClamp() {
    var d = new Uint8ClampedArray(1000), q = new Int32Array(1000);
    var i, r;
    for (i = 0; i < 1000; i += 1) { d[i] = 250; q[i] = 10; }
    for (r = 0; r < 3; r += 1)
        for (i = 0; i < 1000; i += 1) d[i] += q[i];
    return d[3];
}
assertEq(elemOpClamp(), 255, "elem op read uint8clamped conversion");
function elemOpSelfOffset() {
    var ei = new Int32Array(1001), q = new Int32Array(1000), i, r;
    for (i = 0; i < 1001; i += 1) ei[i] = 1;
    for (i = 0; i < 1000; i += 1) q[i] = 2;
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) ei[i] += ei[i];
    for (i = 0; i < 1000; i += 1) ei[i + 1] += q[i];
    return ei[500] * 10000 + ei[0];
}
assertEq(elemOpSelfOffset(), 10261024, "elem op read self + offset index");
function elemOpSpecial() {
    var d = [], q = [], i, r;
    for (i = 0; i < 1000; i += 1) { d.push(5); q.push(-4); }
    for (r = 0; r < 10; r += 1)
        for (i = 0; i < 1000; i += 1) d[i] += q[i] % 2;
    var a = d[3];
    for (i = 0; i < 1000; i += 1) { d[i] = -0; q[i] = 0; }
    for (i = 0; i < 1000; i += 1) d[i] += q[i];
    var b = 1 / d[3];
    for (i = 0; i < 1000; i += 1) { d[i] = 1; q[i] = i % 2; }
    for (i = 0; i < 1000; i += 1) d[i] += q[i] / 0;
    return a + "," + b + "," + d[2] + "," + d[3];
}
assertEq(elemOpSpecial(), "5,Infinity,NaN,Infinity",
         "elem op read -0 remainder / -0+0 / div zero");
function elemOpHole() {
    var d = [], q = [], i;
    for (i = 0; i < 1000; i += 1) { d.push(1); q.push(2); }
    delete d[500];
    for (i = 0; i < 1000; i += 1) d[i] += q[i];
    return d[499] + "," + d[500] + "," + d[501];
}
assertEq(elemOpHole(), "3,NaN,3", "elem op read hole deopt exact");
var gElemDst = [], gElemSrc = [];
for (var gei = 0; gei < 1000; gei += 1) {
    gElemDst.push(1); gElemSrc.push(2);
}
for (var ger = 0; ger < 50; ger += 1)
    for (var gei = 0; gei < 1000; gei += 1)
        gElemDst[gei] += gElemSrc[gei];
assertEq(gElemDst[9], 101, "elem op read global ref form");

print("test_osr_loop OK");
