/* Host semantics: fetch without a network layer must fail like Node's fetch
 * (TypeError "fetch failed" with a cause), never resolve to a Response whose
 * status is 0. No host is reachable: the engine core has no network layer.
 *
 * Run:   build/mbjs -m patchess/patch_loader.js tests/host_fetch_stub.js
 * Check: tests/run_host_semantics.sh
 */
fetch("https://jsonplaceholder.typicode.com/users/1").then((r) => {
    console.log("UNEXPECTED response, status =", r.status);
}).catch((e) => {
    console.log("fetch rejected:", e.name, "|", e.message);
    console.log("cause:", e.cause && e.cause.message);
    console.log("isTypeError:", e instanceof TypeError);
});
