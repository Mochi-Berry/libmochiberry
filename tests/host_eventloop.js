/* Host semantics: event loop and Promise scheduling (no network involved).
 *
 * Run:   build/mbjs tests/host_eventloop.js
 * Check: tests/run_host_semantics.sh
 */
/* This tree installs timers as a Node-compat patch; when the binary has no
 * setTimeout but was started with --std, back it with mbjs:os so the same
 * script runs on every build. */
if (typeof setTimeout === "undefined" && typeof os !== "undefined" &&
    os && typeof os.setTimeout === "function") {
    globalThis.setTimeout = (fn, ms, ...args) => os.setTimeout(() => fn(...args), ms);
}

console.log("START");
async function t() {
    console.log("A");
    const r = await Promise.resolve(42);
    console.log("B", r);
}
t();
console.log("END");

setTimeout(() => console.log("timeout"), 0);
Promise.resolve().then(() => console.log("microtask"));
console.log("sync");

async function testError() {
    try {
        await Promise.reject(new Error("MochiBerry Test Error"));
    } catch (e) {
        console.log(e.message);
    }
}
testError();
