import { assert } from "./assert.js";

/* Lane fusions: compound-add over field terms (s += a[i].x + a[i].y ->
 * field loads + add_loc, uncaptured dst only), array-length fast path,
 * and global reads through the shape+atom inline cache. Semantics must
 * match the unfused forms exactly, including getter side effects. */

var a = [{ x: 1, y: 2 }, { x: 3, y: 4 }];
function f1() {
    var s = 0;
    for (let i = 0; i < a.length; i++)
        s += a[i].x + a[i].y;
    return s;
}
assert(f1(), 10, "arrobj global compound add");

function f2(arr) {
    var s = 0;
    for (let i = 0; i < arr.length; i++)
        s += arr[i].x;
    return s;
}
assert(f2(a), 4, "single field term");

function f3(o) {
    var s = 1;
    s += o.x + o.y;
    return s;
}
assert(f3({ x: 2, y: 3 }), 6, "loc field two terms");

/* A getter that reassigns a captured dst: the unfused form snapshots
 * dst before the RHS, so the result is old + rhs, not new + rhs. The
 * fusion must not apply here. */
function f4() {
    var s = 1;
    var o = { get x() { s = 100; return 2; } };
    s += o.x;
    return s;
}
assert(f4(), 3, "captured getter snapshot");

function f5() {
    var s = 1;
    var o = { get x() { s = 100; return 2; }, y: 3 };
    s += o.x + o.y;
    return s;
}
assert(f5(), 6, "captured two-term getter snapshot");

function f6() {
    var s = "a";
    var o = { x: "b", y: "c" };
    s += o.x + o.y;
    return s;
}
assert(f6(), "abc", "string compound add");

function f7() {
    var s = 1n;
    var o = { x: 2n, y: 3n };
    s += o.x + o.y;
    return s;
}
assert(f7(), 6n, "bigint compound add");

function f8() {
    var s = 2147483647;
    var o = { x: 1, y: 2 };
    s += o.x + o.y;
    return s;
}
assert(f8(), 2147483650, "overflow compound add");

/* Lexical dst in TDZ throws before the RHS runs. */
function f9() {
    try {
        s += a[0].x;
    } catch (e) {
        return e.constructor.name;
    }
    let s = 0;
    return "no-throw";
}
assert(f9(), "ReferenceError", "tdz compound add");

/* Direct eval can name dst, so no fusion with a var object present. */
function f10() {
    var s = 1;
    var o = { get x() { eval("s = 100"); return 2; } };
    s += o.x;
    return s;
}
assert(f10(), 3, "eval getter snapshot");

/* Array length: plain data property prop[0], all shapes of it. */
var b = [1, 2, 3];
b.length = 5;
assert(b.length, 5, "length extend");
b.length = 1;
assert(b.length, 1, "length shrink");
assert(b[0], 1, "length shrink keeps element");
Object.defineProperty(b, "length", { writable: false });
try { b.length = 3; } catch (e) {}
assert(b.length, 1, "length readonly");
assert(Object.freeze([7, 8]).length, 2, "frozen length");
class Sub extends Array {}
assert(new Sub(1, 2, 3).length, 3, "subclass length");
assert(Array.prototype.length, 0, "Array.prototype length");

/* Global reads: lexical (global_var_obj) and var (global_obj) paths. */
let ga = [9, 9];
function f11() {
    let s = 0;
    for (let i = 0; i < ga.length; i++)
        s += ga[i];
    return s;
}
assert(f11(), 18, "lexical global");
var gb = [5];
gb = [6, 7];
assert(gb.length, 2, "global reassign length");

/* Non-array length stays on the generic path. */
var px = new Proxy([1, 2], {
    get(t, p, r) {
        if (p === "length")
            return 42;
        return Reflect.get(t, p, r);
    }
});
assert(px.length, 42, "proxy length");
assert({ get length() { return 7; } }.length, 7, "getter length");

/* TurboJet self-recursion: register-frame fib and the stack guard. */
function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
assert(fib(28), 317811, "fib");
function deep(n) { return n === 0 ? 0 : deep(n - 1) + 1; }
assert(deep(500), 500, "deep recursion");

console.log("test_lane_fusion: all assertions passed");
