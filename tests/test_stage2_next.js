/* Stage-2 extensions: pipeline '%' topic, this-preserving pipeline member
   target, do expressions and match expressions. Plus strict-mode `this`
   semantics for scripts / eval. */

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

/* ---- pipeline '%' topic ---- */
function double(n) { return n * 2; }
function add(a, b) { return a + b; }
ok((5 |> double(%)) === 10, "% as sole argument");
ok((5 |> double(%)) === (5 |> double), "% form equals implicit form");
ok((1 |> add(2, %)) === 3, "% as second argument");
ok((1 |> add(%, 2)) === 3, "% as first argument");
ok(("abc" |> %.length) === 3, "%.member");
ok(([1, 2, 3] |> %.map(function (x) { return x * 2; })).join(",") === "2,4,6",
   "%.method call keeps receiver");
ok((5 |> (% + 1)) === 6, "(% + 1)");
ok((5 |> (% * 2)) === 10, "(% * 2)");
ok((5 |> (% + 1) |> (% * 2)) === 12, "chained topic pipelines");
ok((2 |> (% ** 3)) === 8, "topic with exponentiation");
ok(("a,b" |> %.split(",").length) === 2, "topic postfix chain");
throwsSyntaxError("1 + %", "% outside pipeline");
throwsSyntaxError("1 |> f(% + 1)", "% must be a whole argument");
throwsSyntaxError("1 |> (function (f) { return f(%); })", "% nested in function");
throwsSyntaxError("1 |> add(1, 2, %)", "% as third argument");
throwsSyntaxError("1 |> add(%, %)", "% used twice");

/* ---- pipeline member target preserves 'this' ---- */
var recv = { factor: 3, mul: function (n) { return n * this.factor; } };
ok((5 |> recv.mul) === 15, "member target keeps receiver");
ok((5 |> recv.mul(%)) === 15, "member target with %");
var o2 = { k: 4, f: function (x) { return x + this.k; } };
var key = "f";
ok((1 |> o2[key]) === 5, "computed member target keeps receiver");

/* ---- do expressions ---- */
ok((do { 1 + 1 }) === 2, "do expression value");
ok((do { let a = 1; a + 1 }) === 2, "do expression with let");
ok((do { let a = 1; }) === undefined, "do expression without value");
ok((do {}) === undefined, "empty do expression");
ok((do { (do { 5 }) }) === 5, "nested do expression");
var outer = 1;
ok((do { let outer = 10; outer + 1 }) === 11, "do expression value with shadowing");
ok(outer === 1, "do expression creates a new scope");
function doInFunc() { return do { let x = 2; x * 3 }; }
ok(doInFunc() === 6, "do expression in return");
ok((do { if (true) { 7 } else { 8 } }) === 7, "do expression completion through if");
throwsSyntaxError("do 1", "do expression requires a block");

/* ---- match expressions ---- */
ok((match (2) { 1 => "one", 2 => "two", _ => "other" }) === "two", "match literal");
ok((match (5) { 1 => "one", _ => "other" }) === "other", "match wildcard");
ok((match ("a") { "a" => 1, _ => 0 }) === 1, "match string literal");
ok((match (true) { false => 1, true => 2, _ => 3 }) === 2, "match boolean literal");
ok((match (null) { null => 1, _ => 0 }) === 1, "match null literal");
ok((match ([1, 2]) { [a, b] => a + b, _ => 0 }) === 3, "array pattern");
ok((match ([1, 2, 3]) { [a] => "short", [a, b, c] => a + b + c, _ => 0 }) === 6,
   "array length discrimination");
ok((match ([1, 2, 3]) { [a, ...rest] => rest.join(""), _ => "no" }) === "23",
   "array rest pattern");
ok((match ([1]) { [a, ...rest] => rest.length, _ => -1 }) === 0, "array rest empty");
ok((match ({ x: 7 }) { { x } => x, _ => 0 }) === 7, "object shorthand pattern");
ok((match ({ a: 1, b: 2 }) { { a: p } => p, _ => 0 }) === 1, "object key pattern");
ok((match ({ a: 1, b: 2 }) { { a, ...r } => r.b, _ => 0 }) === 2, "object rest pattern");
ok((match ({ a: 1 }) { { a, ...r } => Object.keys(r).length, _ => -1 }) === 0,
   "object rest has no known keys");
ok((match ([[1, 2], [3]]) { [[a, b], [c]] => a + b + c, _ => 0 }) === 6,
   "nested patterns");
ok((match (1) { x => "any", _ => "never" }) === "any", "identifier binds and matches");
ok((match (3) { x when x > 2 => "big", _ => "small" }) === "big", "when guard true");
ok((match (1) { x when x > 2 => "big", _ => "small" }) === "small", "when guard false");
ok((match ([2]) { [a] when a % 2 === 0 => "even", _ => "odd" }) === "even",
   "guard sees bindings");
var noArmThrew = false;
try {
    match (9) { 1 => 1 };
} catch (e) {
    noArmThrew = true;
}
ok(noArmThrew, "no matching arm throws");
/* 'match' stays a normal identifier outside the expression form */
ok((function (match) { return match(2); })(function (x) { return x + 1; }) === 3,
   "match usable as identifier");
ok(typeof match === "undefined", "match not leaked as binding");
/* non-object subjects never match object patterns */
ok((match (5) { { x } => x, _ => "not-object" }) === "not-object",
   "object pattern requires object");
ok((match (null) { { x } => x, _ => "null" }) === "null",
   "object pattern rejects null");
throwsSyntaxError("match 1 { }", "match requires parens");
throwsSyntaxError("match (1) { 1 }", "match arm requires =>");
throwsSyntaxError("match (1) { 1 => }", "match arm requires body");
throwsSyntaxError("match (1) { [a, => 1 }", "invalid array pattern");
throwsSyntaxError("match (1) { 1 => 1 2 => 2 }", "arms need separators");

/* ---- 'this' in eval code ---- */
ok((0, eval)("this") === globalThis, "script this is globalThis");
ok((0, eval)('"use strict"; this') === globalThis,
   "strict indirect eval this is globalThis");
ok((0, eval)("(function () { return this; })()") === globalThis,
   "sloppy function this is globalThis");
ok((function () { "use strict"; return this; })() === undefined,
   "strict function this is undefined");

print("test_stage2_next: all assertions passed");
