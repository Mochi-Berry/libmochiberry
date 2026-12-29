import { assert } from "./assert.js";

/* Proper tail calls reuse one frame; the stack trace summarises the
   elided frames instead of retaining them. MBJS_TAIL_DEBUG=1 expands
   the summary (checked manually, env is not visible to this test). */

function blow(n) {
    if (n === 0)
        throw new Error("boom");
    return blow(n - 1);
}
try {
    blow(100000);
    assert(false, true, "blow should throw");
} catch (e) {
    assert(e.stack.includes("at blow"), true, e.stack);
    assert(e.stack.includes("[tail x100000]"), true, e.stack);
    // one reused frame + caller, not 100000 frames
    assert(e.stack.trim().split("\n").length, 2, e.stack);
}

/* mutual tail recursion: no same-function run, total is reported */
function even(n) {
    if (n === 0)
        throw new Error("even");
    return odd(n - 1);
}
function odd(n) { return even(n - 1); }
try {
    even(10000);
    assert(false, true, "even should throw");
} catch (e) {
    assert(e.stack.includes("[after 10000 tail calls]"), true, e.stack);
}

/* a normal call below a reused frame keeps its own unannotated frame */
function leaf() { throw new Error("leaf"); }
function spin(n) {
    if (n === 0) { leaf(); return; }
    return spin(n - 1);
}
try {
    spin(3000);
    assert(false, true, "spin should throw");
} catch (e) {
    const lines = e.stack.trim().split("\n");
    assert(lines[0].includes("at leaf"), true, e.stack);
    assert(lines[0].includes("[tail"), false, e.stack);
    assert(lines[1].includes("[tail x3000]"), true, e.stack);
}

/* prepareStackTrace CallSite extension getters */
let frames;
Error.prepareStackTrace = (_, f) => { frames = f; return f; };
try { blow(5000); } catch (e) { /* frames captured */ }
Error.prepareStackTrace = undefined;
assert(frames[0].getFunctionName(), "blow");
assert(frames[0].getTailCallCount(), 5000);
assert(frames[0].getTailRepeatCount(), 5000);
assert(frames[1].getTailCallCount(), 0);

/* non-tail recursion still raises RangeError with a normal trace */
function nt(n) { return n === 0 ? 0 : nt(n - 1) + 1; }
try {
    nt(1000000);
    assert(false, true, "nt should throw");
} catch (e) {
    assert(e instanceof RangeError, true, String(e));
    assert(e.stack.includes("[tail"), false, e.stack);
}

/* large tail counter still completes (frame stays reused) */
function cnt(n) { return n === 0 ? 12345 : cnt(n - 1); }
assert(cnt(1000000), 12345);
