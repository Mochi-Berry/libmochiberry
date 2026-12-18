/* ES2025/2026 leftovers: JSON.parse source access, String.dedent,
 * Iterator.fromAsync. Differential against node. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function ok(v, msg) { eq(!!v, true, msg); }

var pendingAsync = false;
function finish() {
    if (!pendingAsync)
        (typeof print === "function" ? print : console.log)(
            "test_es2026_leftovers: all assertions passed");
}

/* JSON.parse source-text access (ES2025): reviver context.source */
var seen = {};
var res = JSON.parse('{"n": 3.5, "s": "hi", "a": [true, null]}', function (k, v, ctx) {
    if (k !== "" && ctx && ctx.source !== undefined)
        seen[k] = ctx.source;
    return v;
}, { source: true });
eq(seen.n, "3.5", "source of number keeps lexeme");
eq(seen.s, '"hi"', "source of string keeps quotes");
eq(seen["0"], "true", "source of array element");
eq(seen["1"], "null", "source of null element");
eq(seen.a, undefined, "containers have no source");
eq(res.n, 3.5, "reviver still returns values");

/* duplicate keys: reviver sees the last occurrence, like node */
var dup = JSON.parse('{"a": 1, "a": 2}', function (k, v, ctx) {
    return k === "a" ? ctx.source : v;
}, { source: true });
eq(dup.a, "2", "duplicate key source");

/* no source option: node still provides source to the reviver context for
 * primitives (V8 behavior); mbjs matches node */
eq(JSON.parse("1", function (k, v, ctx) { return k === "" ? ctx.source : v; }), "1",
   "primitive root source without option");
eq(JSON.parse("  1  ", function (k, v, ctx) { return k === "" ? ctx.source : v; }), "1",
   "root source excludes surrounding whitespace");
eq(JSON.parse('{"a": 1}', function (k, v, ctx) {
    return k === "" ? typeof ctx.source : v;
}), "undefined", "object root has no source");

/* no reviver: engine-specific root boxing, values stay equal when stringified */
eq(String(JSON.parse("42", undefined, { source: true })), "42", "root primitive value");
eq(JSON.stringify(JSON.parse('{"n": 3.5, "a": [1, "x", null]}', undefined, { source: true })),
   '{"n":3.5,"a":[1,"x",null]}', "nested values unchanged");
eq(JSON.parse("{\"z\": 9}").z, 9, "plain parse");

/* String.dedent (ES2026) - node 26 does not ship it yet */
if (typeof String.dedent === "function") {
    eq(String.dedent`
  a
    b`, "a\n  b", "dedent tagged template");
    eq(String.dedent`  x`, "x", "dedent single line");
    eq(String.dedent("  a\n  b"), "a\nb", "dedent plain string");
    eq(String.dedent`
  one ${"sub"}
  two`, "one sub\ntwo", "dedent interpolation");
    eq(String.dedent("\n\n  x\n"), "x", "dedent trims blank lines");
} else {
    /* node has no String.dedent - nothing to compare there */
}

/* String.prototype.dedent (ES2026) */
if (typeof "".dedent === "function") {
    eq("  a\n  b".dedent(), "a\nb", "prototype dedent");
    eq("\n\n  x\n".dedent(), "x", "prototype dedent trims");
} else {
    /* node has no String.prototype.dedent - nothing to compare there */
}

/* Iterator.fromAsync (ES2026) - node 26 does not ship it yet */
if (typeof Iterator !== "undefined" && typeof Iterator.fromAsync === "function") {
    var threwNull = false;
    try { Iterator.fromAsync(null); } catch (e) { threwNull = e instanceof TypeError; }
    ok(threwNull, "fromAsync(null) throws TypeError");
    var threwBad = false;
    try { Iterator.fromAsync({}); } catch (e) { threwBad = e instanceof TypeError; }
    ok(threwBad, "fromAsync(non-async-iterable) throws TypeError");

    var src = {
        [Symbol.asyncIterator]: function () {
            var i = 0;
            return {
                next: function () {
                    i++;
                    return Promise.resolve(i <= 2 ? { value: i, done: false }
                                                 : { value: undefined, done: true });
                },
                return: function (v) { return Promise.resolve({ value: v, done: true }); },
            };
        },
    };
    var it = Iterator.fromAsync(src);
    eq(typeof it.next, "function", "fromAsync has next");
    eq(it[Symbol.asyncIterator](), it, "asyncIterator returns itself");
    pendingAsync = true;
    it.next().then(function (r) {
        eq(r.value, 1, "fromAsync first value");
        return it.return(7);
    }).then(function (r) {
        eq(r.value, 7, "fromAsync return value");
        eq(r.done, true, "fromAsync return done");
        pendingAsync = false;
        finish();
    }, function (e) {
        pendingAsync = false;
        throw e;
    });
} else {
    /* node has no Iterator.fromAsync - nothing to compare there */
}
finish();
