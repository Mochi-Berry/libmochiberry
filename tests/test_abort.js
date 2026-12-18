/* AbortController / AbortSignal differential test (mbjs native C vs node) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function ok(v, msg) { eq(!!v, true, msg); }

/* default abort reason */
var c1 = new AbortController();
eq(c1.signal.aborted, false, "initially not aborted");
c1.abort();
eq(c1.signal.aborted, true, "aborted flag");
ok(c1.signal.reason !== undefined, "default reason defined");
ok(c1.signal.reason instanceof Error, "default reason is an Error");

/* custom reason */
var c2 = new AbortController();
c2.abort("x");
eq(c2.signal.reason, "x", "custom reason");

/* listener called exactly once */
var calls1 = 0;
var c3 = new AbortController();
c3.signal.addEventListener("abort", function () { calls1++; });
c3.abort();
c3.abort();
eq(calls1, 1, "listener once");

/* removeEventListener */
var calls2 = 0;
var c4 = new AbortController();
var fn4 = function () { calls2++; };
c4.signal.addEventListener("abort", fn4);
c4.signal.removeEventListener("abort", fn4);
c4.abort();
eq(calls2, 0, "removeEventListener");

/* onabort handler */
var calls3 = 0;
var c5 = new AbortController();
c5.signal.onabort = function () { calls3++; };
c5.abort();
eq(calls3, 1, "onabort");

/* throwIfAborted */
var c6 = new AbortController();
c6.signal.throwIfAborted();
var threw = false;
c6.abort("stop");
try {
    c6.signal.throwIfAborted();
} catch (e) {
    threw = (e === "stop");
}
ok(threw, "throwIfAborted throws reason");

/* AbortSignal.abort() */
eq(AbortSignal.abort().aborted, true, "AbortSignal.abort");
eq(AbortSignal.abort("r").reason, "r", "AbortSignal.abort reason");

/* AbortSignal.any([...]) */
var ca = new AbortController();
var cb = new AbortController();
var anySig = AbortSignal.any([ca.signal, cb.signal]);
eq(anySig.aborted, false, "any not aborted");
ca.abort("boom");
eq(anySig.aborted, true, "any aborted");
eq(anySig.reason, "boom", "any reason");

/* AbortSignal.any with an already-aborted input */
var anySig2 = AbortSignal.any([AbortSignal.abort("pre"), new AbortController().signal]);
ok(anySig2.aborted, "any with aborted input");

function finish() {
    (typeof print === "function" ? print : console.log)(
        "test_abort: all assertions passed");
}

/* AbortSignal.timeout (needs a global setTimeout, absent in plain mbjs scripts) */
var ts = AbortSignal.timeout(10);
eq(ts.aborted, false, "timeout not yet aborted");
if (typeof setTimeout === "function") {
    setTimeout(function () {
        eq(ts.aborted, true, "timeout fires");
        finish();
    }, 60);
} else {
    finish();
}
