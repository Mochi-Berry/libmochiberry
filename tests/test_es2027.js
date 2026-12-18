/* ES2027+ differential test (mbjs native C vs node) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function ok(v, msg) { eq(!!v, true, msg); }

/* Uint8Array hex codecs */
eq(new Uint8Array([0, 15, 255]).toHex(), "000fff", "toHex");
eq(JSON.stringify(Array.from(Uint8Array.fromHex("000fff"))), "[0,15,255]", "fromHex");
eq(Uint8Array.fromHex(new Uint8Array([1, 2, 171]).toHex()).join(","), "1,2,171", "hex roundtrip");
var hexErr = false;
try { Uint8Array.fromHex("zz"); } catch (e) { hexErr = e instanceof SyntaxError; }
ok(hexErr, "fromHex invalid throws SyntaxError");

/* Error stack accessor */
var err1 = new Error("x");
eq(typeof err1.stack, "string", "stack is a string");
ok(err1.stack.length > 0, "stack non-empty");
var protoDesc = Object.getOwnPropertyDescriptor(Error.prototype, "stack");
var ownDesc = Object.getOwnPropertyDescriptor(err1, "stack");
ok((protoDesc && typeof protoDesc.get === "function") ||
   (ownDesc && typeof ownDesc.get === "function"), "stack is an accessor");
err1.stack = "override";
eq(err1.stack, "override", "stack override");
ok(new Error("y").stack !== "override", "override not shared");

/* Dynamic code brand checks */
eq(eval(42), 42, "eval non-string unchanged");
var brandObj = {};
ok(eval(brandObj) === brandObj, "eval returns object identity");
var fnErr = false;
try { new Function({ [Symbol.toStringTag]: "X" }); } catch (e) { fnErr = e instanceof SyntaxError; }
ok(fnErr, "Function with tagged object throws SyntaxError");
eq(typeof new Function(42), "function", "Function with number arg");

/* Temporal availability */
eq(typeof Temporal, "object", "Temporal namespace");
eq(typeof Temporal.Now.instant, "function", "Temporal.Now.instant");
ok(Temporal.Now.instant() instanceof Temporal.Instant, "Temporal.Instant instance");

/* RegExp legacy statics (mutable global state, keep last) */
/(a)(b)/.exec("ab");
eq(RegExp.$1, "a", "RegExp.$1");
eq(RegExp.$2, "b", "RegExp.$2");
eq(RegExp.lastMatch, "ab", "RegExp.lastMatch");
eq(RegExp["$&"], "ab", "RegExp.$&");
eq(RegExp["$`"], "", "RegExp.$`");
eq(RegExp["$'"], "", "RegExp.$'");
eq(RegExp.input, "ab", "RegExp.input");
eq(RegExp.lastParen, "b", "RegExp.lastParen");
eq(RegExp["$+"], "b", "RegExp.$+");

(typeof print === "function" ? print : console.log)("test_es2027: all assertions passed");
