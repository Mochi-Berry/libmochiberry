/* Stage-2 proposal syntax: throw expressions, pipeline operator,
   records & tuples (frozen plain object/array desugaring). */

function ok(cond, msg) {
    if (!cond)
        throw new Error("FAIL: " + msg);
}

function throwsSyntaxError(src, msg) {
    var threw = false;
    try {
        eval(src);
    } catch (e) {
        threw = e instanceof SyntaxError;
    }
    ok(threw, msg + " (expected SyntaxError for: " + src + ")");
}

/* ---- throw expressions ---- */
ok((true ? 1 : throw new Error("no")) === 1, "ternary consequent");
ok((false ? throw new Error("no") : 2) === 2, "ternary alternate");
try {
    false ? 1 : throw new Error("boom");
    ok(false, "ternary throw must throw");
} catch (e) {
    ok(e.message === "boom", "ternary throw message");
}
ok((1 || throw new Error("no")) === 1, "|| keeps truthy lhs");
try {
    0 || throw new Error("lor");
    ok(false, "|| throw must throw");
} catch (e) {
    ok(e.message === "lor", "|| throw message");
}
ok(({a: 1}.a ?? throw new Error("no")) === 1, "?? keeps defined lhs");
try {
    null ?? throw new Error("qq");
    ok(false, "?? throw must throw");
} catch (e) {
    ok(e.message === "qq", "?? throw message");
}
ok((1 && true) === true, "&& untouched");
try {
    1 && throw new Error("land");
    ok(false, "&& throw must throw");
} catch (e) {
    ok(e.message === "land", "&& throw message");
}
var assignThrew = false;
try {
    var never = throw new Error("assign");
} catch (e) {
    assignThrew = e.message === "assign";
}
ok(assignThrew, "throw on assignment rhs");
throwsSyntaxError("x = throw;", "throw without operand");

/* ---- pipeline operator ---- */
function double(n) { return n * 2; }
function add(a, b) { return a + b; }
ok((1 |> (x => x + 1)) === 2, "pipe into arrow");
ok((5 |> double) === 10, "pipe into function");
ok((5 |> double |> (x => x + 1)) === 11, "pipe is left-associative");
ok((10 |> Math.max(3, 4)) === 10, "pipe inserts lhs as first arg");
ok((1 |> add(2)) === 3, "pipe with extra args");
var recv = { factor: 3, mul: function (n) { return n; } };
ok((5 |> recv.mul) === 5, "pipe into member");
var recv2 = { factor: 3, mul: function (n) { return n * this.factor; } };
ok((5 |> recv2.mul) === 15, "member target keeps receiver");
ok((2 | 1) === 3, "bitwise or untouched");
ok((0 || 3) === 3, "logical or untouched");
throwsSyntaxError("1 |>", "pipe without rhs");
throwsSyntaxError("1 |> ;", "pipe without rhs before ;");

/* ---- records & tuples ---- */
var r = #{ a: 1, b: 2 };
ok(r.a === 1 && r.b === 2, "record fields");
ok(Object.isFrozen(r), "record frozen");
ok(Object.getPrototypeOf(r) === Object.prototype, "record plain object");
var k = 3;
ok(#{ k }.k === 3, "record shorthand");
var t = #[1, 2, 3];
ok(t.length === 3 && t[0] === 1 && t[2] === 3, "tuple elements");
ok(Object.isFrozen(t), "tuple frozen");
ok(Array.isArray(t), "tuple is array-backed");
var nested = #{ xs: #[1, #[2]] };
ok(nested.xs[1][0] === 2 && Object.isFrozen(nested.xs), "nested tuple");
ok(Object.isFrozen(#{ a: 1 }), "empty-ish record frozen");
/* documented limitation: no deep equality, values are ordinary
   frozen object/array, not Record/Tuple primitives */
ok(!(#{ a: 1 } === #{ a: 1 }), "record equality is identity (limitation)");
/* private names in classes still lex as before */
class C { #p = 7; get() { return this.#p; } }
ok(new C().get() === 7, "private class fields still work");

print("test_stage2_proposals: all assertions passed");
