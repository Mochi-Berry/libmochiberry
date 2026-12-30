/* TurboJet whole-function deopt from mid-expression: the deopt jump can
 * fire while operand slots are still pushed (the lhs of `s += i / 3`),
 * and the no-rbp epilogue (<= 4 locals) assumes rsp is at the frame
 * base. These shapes used to segfault (wild ret) in default/auto mode
 * while --mochilli=off/full and MBJS_OSR=0 disagreed. Must pass in
 * auto/full/off and with MBJS_OSR=0, with exact interpreter results. */
function assertEq(got, want, what) {
    if (got !== want)
        throw new Error(what + ": got " + got + " want " + want);
}

/* reported repro: let + division inside a loop accumulator */
function main() {
    let s = 0;
    for (let i = 1; i <= 1000000; i += 1) s += i / 3;
    return s;
}
assertEq(main(), 166666833333.33334, "let div accumulator loop");

/* minimal forms: deopt at expression depth 1 and 2 */
function f1() { let s = 0; s += 1 / 3; return s; }
assertEq(f1(), 1 / 3, "compound assign div deopt");
function f2() { let s = 0; s = s + 1 / 3; return s; }
assertEq(f2(), 1 / 3, "plain assign add div deopt");
function f3() { let s = 0; s += (1 + (2 / 3)); return s; }
assertEq(f3(), 1 + 2 / 3, "nested div deopt depth 2");
function f4(n) { return n + (1 / 3); }
assertEq(f4(1), 1 + 1 / 3, "return add div deopt");
function f5() { var s = 0; for (var i = 1; i <= 1000; i += 1) s += i / 2; return s; }
assertEq(f5(), 250250, "var div accumulator loop");

/* other deopt causes at depth > 0: div by zero, safe-range overflow,
 * -0 production, unary minus of zero */
function g1() { let s = 0; s += 1 % 0; return s; }
assertEq(Number.isNaN(g1()), true, "mod zero deopt");
function g2() { let s = 0; s += 9007199254740991 + 1; return s; }
assertEq(g2(), 9007199254740992, "safe range overflow deopt");
function g3() { let s = 0; s += 0 / -1; return s; }
assertEq(g3(), 0, "neg zero div deopt");
function g4() { let s = 1; s += -0; return s; }
assertEq(g4(), 1, "unary minus zero deopt");
function g5() { let s = 0; s -= 1 / 3; return s; }
assertEq(g5(), -1 / 3, "compound sub div deopt");
function g6() { let s = 2; s *= 1 / 3; return s; }
assertEq(g6(), 2 / 3, "compound mul div deopt");

/* inlined callee deopting under a pushed operand */
function helper(n) { let s = 0; s += n / 3; return s; }
function g7(n) { return 1 + helper(n); }
assertEq(g7(7), 1 + 7 / 3, "inline callee div deopt");

/* exact-integer divisions still run and stay exact */
function h1() { let s = 0; for (let i = 3; i <= 3000; i += 3) s += i / 3; return s; }
assertEq(h1(), 500500, "exact div accumulator");

console.log("test_turboj_deopt: OK");
