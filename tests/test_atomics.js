/* Atomics namespace test (native C port).
   Runs unchanged under node and MochiBerry (mbjs); assertions only.
   waitAsync is not asserted: the native port implements the synchronous
   fast paths only and documents the async waiter queue as unsupported. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(String(a)) + " !== " + JSON.stringify(String(b)));
}
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name + ": " + threw.message : "no throw"));
}
const SAB = (n = 16) => new SharedArrayBuffer(n);

/* namespace shape */
eq(typeof Atomics, "object", "Atomics is an object");
eq(Object.prototype.toString.call(Atomics), "[object Atomics]", "toStringTag");
for (const m of ["add", "and", "compareExchange", "exchange", "isLockFree",
                 "load", "notify", "or", "pause", "store", "sub", "wait", "xor"])
    eq(typeof Atomics[m], "function", "Atomics." + m);
throwsName(() => new Atomics(), "TypeError", "Atomics is not a constructor");
{
    const d = Object.getOwnPropertyDescriptor(Atomics, "add");
    eq(d.writable, true, "add writable");
    eq(d.enumerable, false, "add not enumerable");
    eq(d.configurable, true, "add configurable");
}
eq(Atomics.add.length, 3, "add length");
eq(Atomics.load.length, 2, "load length");
eq(Atomics.store.length, 3, "store length");
eq(Atomics.compareExchange.length, 4, "compareExchange length");
eq(Atomics.wait.length, 4, "wait length");
eq(Atomics.notify.length, 3, "notify length");
eq(Atomics.isLockFree.length, 1, "isLockFree length");
eq(Atomics.pause.length, 0, "pause length");

/* every integer element type is supported */
const INTEGER_TAS = [Int8Array, Uint8Array, Int16Array, Uint16Array,
                     Int32Array, Uint32Array, BigInt64Array, BigUint64Array];
for (const T of INTEGER_TAS) {
    const name = T.name;
    const ta = new T(SAB(32));
    const isBig = T === BigInt64Array || T === BigUint64Array;
    const zero = isBig ? 0n : 0;
    const one = isBig ? 1n : 1;
    const b2 = isBig ? 2n : 2, b3 = isBig ? 3n : 3, b7 = isBig ? 7n : 7;
    eq(Atomics.load(ta, 0), zero, name + " load initial");
    eq(Atomics.store(ta, 0, one), one, name + " store returns value");
    eq(ta[0], one, name + " store writes");
    eq(Atomics.add(ta, 0, one), one, name + " add returns old");
    eq(ta[0], one + one, name + " add writes");
    eq(Atomics.sub(ta, 0, one), one + one, name + " sub returns old");
    eq(ta[0], one, name + " sub writes");
    eq(Atomics.or(ta, 0, b2), one, name + " or returns old");
    eq(ta[0], one | (b2), name + " or writes");
    eq(Atomics.and(ta, 0, one), one | (b2), name + " and returns old");
    eq(ta[0], (one | (b2)) & (one), name + " and writes");
    eq(Atomics.xor(ta, 0, b3), (one | (b2)) & (one), name + " xor returns old");
    eq(Atomics.exchange(ta, 0, b7), (((one | (b2)) & (one)) ^ (b3)), name + " exchange returns old");
    eq(ta[0], b7, name + " exchange writes");
    eq(Atomics.compareExchange(ta, 0, b7, one), b7, name + " compareExchange match returns old");
    eq(ta[0], one, name + " compareExchange match writes");
    eq(Atomics.compareExchange(ta, 0, b7, zero), one, name + " compareExchange miss returns current");
    eq(ta[0], one, name + " compareExchange miss keeps");
}

/* element conversion: store returns the value before element coercion */
{
    const ta = new Int8Array(SAB());
    eq(Atomics.store(ta, 0, 200), 200, "store i8 returns 200");
    eq(ta[0], -56, "store i8 wraps");
    eq(Atomics.add(ta, 0, 100), -56, "add i8 returns old element");
    eq(ta[0], 44, "add i8 wraps");
    const u = new Uint8Array(SAB());
    eq(Atomics.store(u, 0, -1), -1, "store u8 returns -1");
    eq(u[0], 255, "store u8 wraps");
}

/* rejected element types */
for (const bad of [new Float64Array(SAB()), new Float32Array(SAB()),
                   new Uint8ClampedArray(SAB()), new DataView(SAB()),
                   [], {}, "x", null, undefined]) {
    const label = bad && bad.constructor ? bad.constructor.name : String(bad);
    throwsName(() => Atomics.load(bad, 0), "TypeError", "load on " + label);
    throwsName(() => Atomics.add(bad, 0, 1), "TypeError", "add on " + label);
}

/* non-shared ArrayBuffers are allowed for every non-wait operation */
{
    const ta = new Int32Array(new ArrayBuffer(8));
    eq(Atomics.store(ta, 0, 5), 5, "non-shared store");
    eq(Atomics.add(ta, 0, 1), 5, "non-shared add");
    eq(ta[0], 6, "non-shared add writes");
    eq(Atomics.load(ta, 0), 6, "non-shared load");
    eq(Atomics.exchange(ta, 1, 9), 0, "non-shared exchange");
    eq(Atomics.compareExchange(ta, 1, 9, 4), 9, "non-shared compareExchange");
    eq(ta[1], 4, "non-shared compareExchange writes");
}

/* index validation */
{
    const ta = new Int32Array(SAB(8));
    ta[0] = 7; ta[1] = 3;
    throwsName(() => Atomics.load(ta, 2), "RangeError", "index == length");
    throwsName(() => Atomics.load(ta, -1), "RangeError", "negative index");
    throwsName(() => Atomics.load(ta, 2 ** 53), "RangeError", "index too large");
    throwsName(() => Atomics.load(ta, Symbol("x")), "TypeError", "symbol index");
    eq(Atomics.load(ta, "1"), 3, "string index");
    eq(Atomics.load(ta, 1.9), 3, "fractional index truncates");
    eq(Atomics.load(ta, NaN), 7, "NaN index is 0");
    eq(Atomics.load(ta), 7, "missing index is 0");
}

/* BigInt/number mixing is rejected */
{
    const b = new BigInt64Array(SAB());
    const i = new Int32Array(SAB(4));
    throwsName(() => Atomics.add(b, 0, 1), "TypeError", "bigint array, number value");
    throwsName(() => Atomics.add(i, 0, 1n), "TypeError", "number array, bigint value");
    throwsName(() => Atomics.store(b, 0, 1), "TypeError", "bigint store number");
    eq(Atomics.store(b, 0, 5n), 5n, "bigint store returns value");
    eq(b[0], 5n, "bigint store writes");
}

/* compareExchange return values */
{
    const ta = new Int32Array(SAB(4));
    ta[0] = 5;
    eq(Atomics.compareExchange(ta, 0, 5, 9), 5, "compareExchange hit returns old");
    eq(ta[0], 9, "compareExchange hit stores");
    eq(Atomics.compareExchange(ta, 0, 5, 7), 9, "compareExchange miss returns current");
    eq(ta[0], 9, "compareExchange miss does not store");
}

/* isLockFree */
for (const s of [1, 2, 4, 8])
    eq(Atomics.isLockFree(s), true, "isLockFree(" + s + ")");
for (const s of [0, 3, 16, -4, 4.5, NaN])
    eq(Atomics.isLockFree(s), false, "isLockFree(" + s + ") false");
eq(Atomics.isLockFree("4"), true, "isLockFree string");

/* pause */
eq(Atomics.pause(), undefined, "pause()");
eq(Atomics.pause(0), undefined, "pause(0)");
eq(Atomics.pause(1), undefined, "pause(1)");
eq(Atomics.pause(-1), undefined, "pause(-1)");
throwsName(() => Atomics.pause(1.5), "TypeError", "pause fractional");
throwsName(() => Atomics.pause("x"), "TypeError", "pause string");

/* detached buffers are rejected */
{
    const ab = new ArrayBuffer(8);
    const ta = new Int32Array(ab);
    ab.transfer();
    throwsName(() => Atomics.load(ta, 0), "TypeError", "detached load");
    throwsName(() => Atomics.add(ta, 0, 1), "TypeError", "detached add");
    throwsName(() => Atomics.store(ta, 0, 1), "TypeError", "detached store");
    throwsName(() => Atomics.exchange(ta, 0, 1), "TypeError", "detached exchange");
    throwsName(() => Atomics.compareExchange(ta, 0, 0, 1), "TypeError", "detached compareExchange");
    throwsName(() => Atomics.wait(ta, 0, 0, 0), "TypeError", "detached wait");
    throwsName(() => Atomics.notify(ta, 0), "TypeError", "detached notify");
}

/* wait/notify */
{
    const ta = new Int32Array(SAB(8));
    eq(Atomics.wait(ta, 0, 1, 0), "not-equal", "wait mismatch");
    eq(Atomics.wait(ta, 0, 0, 0), "timed-out", "wait timeout 0");
    eq(Atomics.wait(ta, 0, 0, -5), "timed-out", "wait negative timeout");
    eq(Atomics.wait(ta, 0, 0, "5"), "timed-out", "wait string timeout");
    {
        const t0 = Date.now();
        eq(Atomics.wait(ta, 0, 0, 25), "timed-out", "wait timeout");
        eq(Date.now() - t0 >= 15, true, "wait actually waited");
    }
    const b = new BigInt64Array(SAB(8));
    eq(Atomics.wait(b, 0, 1n, 0), "not-equal", "wait bigint mismatch");
    eq(Atomics.wait(b, 0, 0n, 0), "timed-out", "wait bigint timeout 0");
    throwsName(() => Atomics.wait(new Int32Array(new ArrayBuffer(8)), 0, 0, 0), "TypeError", "wait non-shared");
    throwsName(() => Atomics.wait(new Float64Array(SAB()), 0, 0, 0), "TypeError", "wait float");
    throwsName(() => Atomics.wait(ta, 2, 0, 0), "RangeError", "wait index oob shared");
    throwsName(() => Atomics.wait(new Int32Array(new ArrayBuffer(8)), 9, 0, 0), "TypeError", "wait oob non-shared");
    throwsName(() => Atomics.wait(ta, 0, Symbol(), 0), "TypeError", "wait symbol value");
    throwsName(() => Atomics.wait(ta, 0, 0, Symbol()), "TypeError", "wait symbol timeout");

    eq(Atomics.notify(ta, 0), 0, "notify no waiters");
    eq(Atomics.notify(ta, 0, 0), 0, "notify count 0");
    eq(Atomics.notify(ta, 0, -5), 0, "notify negative count");
    eq(Atomics.notify(ta, 0, NaN), 0, "notify NaN count");
    eq(Atomics.notify(new Int32Array(new ArrayBuffer(8)), 0), 0, "notify non-shared");
    throwsName(() => Atomics.notify(new Float64Array(SAB()), 0), "TypeError", "notify float");
    throwsName(() => Atomics.notify(ta, 2), "RangeError", "notify index oob");
}

/* waitAsync: fast paths and shape.  The async waiter queue is not
   implemented natively; the promise only settles via a global
   setTimeout when one is available, so its resolution is not asserted. */
{
    const ta = new Int32Array(SAB(8));
    eq(Atomics.waitAsync.length, 4, "waitAsync length");
    const m = Atomics.waitAsync(ta, 0, 5);
    eq(m.async, false, "waitAsync mismatch async");
    eq(m.value, "not-equal", "waitAsync mismatch value");
    const z = Atomics.waitAsync(ta, 0, 0, 0);
    eq(z.async, false, "waitAsync timeout 0 async");
    eq(z.value, "timed-out", "waitAsync timeout 0 value");
    const w = Atomics.waitAsync(ta, 0, 0, 10);
    eq(w.async, true, "waitAsync pending async");
    eq(typeof w.value.then, "function", "waitAsync pending promise");
    const b = new BigInt64Array(SAB(8));
    eq(Atomics.waitAsync(b, 0, 1n).value, "not-equal", "waitAsync bigint mismatch");
    eq(Atomics.waitAsync(b, 0, 0n, 0).value, "timed-out", "waitAsync bigint timeout 0");
    throwsName(() => Atomics.waitAsync(new Int32Array(new ArrayBuffer(8)), 0, 0), "TypeError", "waitAsync non-shared");
    throwsName(() => Atomics.waitAsync(new Float64Array(SAB()), 0, 0), "TypeError", "waitAsync float");
    throwsName(() => Atomics.waitAsync(ta, 2, 0), "RangeError", "waitAsync index oob");
    throwsName(() => Atomics.waitAsync(ta, 0, Symbol()), "TypeError", "waitAsync symbol value");
}

console.log("test_atomics OK");
