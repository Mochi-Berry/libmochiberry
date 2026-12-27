/* Timer handle (Node Timeout) + malloc arena RSS regression test.
 *
 * Run: build/mbjs tests/test_timer_unref.js
 * The process must exit on its own: the last pending timer is unrefed,
 * so if unref does not work this script hangs for 60 s (CI timeout).
 */
import * as os from "mbjs:os";
import { assert } from "./assert.js";

const order = [];

/* handle shape: object with ref/unref/hasRef/refresh, numeric coercion */
const t0 = os.setTimeout(() => order.push("t0"), 10);
assert(typeof t0, "object");
assert(typeof t0.unref, "function");
assert(typeof t0.ref, "function");
assert(typeof t0.hasRef, "function");
assert(typeof t0.refresh, "function");
assert(t0.hasRef(), true);
assert(+t0 > 0, true);
assert(String(t0), String(+t0));
assert(t0.toString(), String(+t0));
assert(t0.unref(), t0);
assert(t0.hasRef(), false);
assert(t0.ref(), t0);
assert(t0.hasRef(), true);

/* unrefed timer still fires while a refed timer keeps the loop alive */
const t1 = os.setTimeout(() => order.push("unrefed"), 20);
t1.unref();
os.setTimeout(() => {
    order.push("refed");
    assert(order.join(","), "t0,unrefed,refed");
}, 60);

/* clearTimeout accepts the handle, a legacy numeric id, and junk */
const t2 = os.setTimeout(() => order.push("never2"), 30);
os.clearTimeout(t2);
assert(t2.hasRef(), true); /* Node: refed flag survives clear */
t2.unref();
assert(t2.hasRef(), false);
const t3 = os.setTimeout(() => order.push("never3"), 30);
os.clearTimeout(+t3);
os.clearTimeout(undefined);
os.clearTimeout(null);
os.clearTimeout("junk");
os.clearTimeout();

/* interval unref/ref */
let ticks = 0;
const iv = os.setInterval(() => {
    if (++ticks === 2) {
        iv.unref();
        assert(iv.hasRef(), false);
        iv.ref();
        assert(iv.hasRef(), true);
        os.clearInterval(iv);
    }
}, 5);

/* refresh reschedules from now */
const t4 = os.setTimeout(() => order.push("refreshed"), 80);
os.setTimeout(() => t4.refresh(), 30);
os.setTimeout(() => {
    assert(order.includes("refreshed"), false,
           "refresh must push the deadline out");
}, 90);
os.setTimeout(() => {
    assert(order.includes("refreshed"), true);
    assert(order.includes("never2"), false);
    assert(order.includes("never3"), false);
    console.log("timer unref/ref: ok, order =", order.join(","));
}, 170);

/* malloc arena: RSS must come back after churn + explicit gc.
   Linux only (memoryInfo.rss is live VmRSS there); elsewhere just
   check heapSize accounting returns near baseline. */
os.setTimeout(() => {
    const base = os.memoryInfo();
    let keep = [];
    for (let i = 0; i < 100000; i++)
        keep.push({ a: i, b: i + 1, c: "x" + (i % 1000), d: [i, i + 1] });
    let big = [];
    for (let i = 0; i < 32; i++) {
        const u = new Uint8Array(1024 * 1024);
        u.fill(7);
        big.push(u);
    }
    const peak = os.memoryInfo();
    keep = null;
    big = null;
    os.gc();
    os.gc();
    const after = os.memoryInfo();
    console.log("arena rss base/peak/after =",
                base.rss, peak.rss, after.rss,
                "heapSize base/peak/after =",
                base.heapSize, peak.heapSize, after.heapSize);
    assert(after.heapSize < base.heapSize + 4 * 1024 * 1024, true,
           "heapSize returns near baseline");
    if (os.platform === "linux") {
        assert(after.rss < base.rss + 16 * 1024 * 1024, true,
               "RSS returns near baseline after gc (malloc arena)");
        assert(after.peakRss >= after.rss, true);
    }
    console.log("arena RSS: ok");
}, 260);

/* If unref is broken the process hangs here for 60 s. */
os.setTimeout(() => {
    throw new Error("unrefed timer kept the process alive / fired late");
}, 60000).unref();
