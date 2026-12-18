/* Stage-3 decorators subset, native C implementation. */
function ok(cond, msg) {
    if (!cond)
        throw new Error("FAIL: " + msg);
}

var seen = [];
function dec1(value, ctx) { seen.push(ctx.kind + ":" + ctx.name); return value; }
@dec1 class A {}
ok(seen.length === 1 && seen[0] === "class:A", "class decorator context");

function wrap(value, ctx) {
    return class extends value { wrapped() { return 1; } };
}
@wrap class B {}
ok(new B().wrapped() === 1, "class decorator replacement");

function methodDec(value, ctx) {
    ok(ctx.kind === "method" && ctx.name === "m" && ctx.static === false, "method context");
    return function () { return value.apply(this, arguments) + 1; };
}
class C { @methodDec m() { return 1; } }
ok(new C().m() === 2, "method replacement");

function fieldDec(value, ctx) {
    ok(ctx.kind === "field" && ctx.name === "x", "field context");
    return function (initial) { return initial * 2; };
}
class D { @fieldDec x = 21; }
ok(new D().x === 42, "field initializer");

function staticDec(value, ctx) {
    ok(ctx.static === true, "static context");
    return value;
}
class E { @staticDec static s() { return 5; } }
ok(E.s() === 5, "static method");

var order = [];
function o1(value) { order.push(1); return value; }
function o2(value) { order.push(2); return value; }
class F { @o1 @o2 m() {} }
ok(order.join(",") === "2,1", "inner decorator applied first");

var ns = { d: function (value) { return value; } };
@ns.d class G {}
@ns.d() class H {}
ok(true, "decorator member/call expressions parse");

print("test_decorators: all assertions passed");
