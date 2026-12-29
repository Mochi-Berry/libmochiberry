"use strict";
/* Strict self tail calls compile to a native loop in TurboJet
 * (proper tail call): constant stack, fresh locals each iteration,
 * arguments evaluated before parameter slots are overwritten. */
function blow(n, acc) { if (n === 0) return acc; return blow(n - 1, acc + 1); }
function swap(a, b, n) { if (n === 0) return a * 1000 + b; return swap(b, a, n - 1); }
function withvar(n) { var x; if (n === 0) return x === undefined ? 7 : 9; x = 5; return withvar(n - 1); }
function many(n, a, b, c, d, e) { var y = 1, z = 2; if (n === 0) return a + b + c + d + e + y + z; return many(n - 1, a + 1, b, c, d, e); }
function plus(n) { if (n === 0) return 0; return plus(n - 1) + 1; }

function assertEq(got, want, what) {
    if (got !== want)
        throw new Error(what + ": got " + got + " want " + want);
}
assertEq(blow(5000000, 0), 5000000, "blow");
assertEq(swap(1, 2, 1000001), 2001, "swap");
assertEq(withvar(100000), 7, "withvar fresh local");
assertEq(many(100000, 1, 2, 3, 4, 5), 100018, "many locals");
assertEq(plus(1000), 1000, "non-tail return still calls");

/* a.length loop-condition fusion + global var access */
var a = [1, 2, 3], s = 0;
for (var i = 0; i < a.length; i++) s += a[i];
assertEq(s, 6, "a.length loop");
function len(o) { return o.length; }
assertEq(len([9, 9]), 2, "len array");
assertEq(len("abcd"), 4, "len string");
assertEq(len({ length: 5 }), 5, "len object");
print("test_tail_loop_jit OK");
