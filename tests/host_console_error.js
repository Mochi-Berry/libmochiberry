/* Host semantics: console.log / print must render an Error the way Node does
 * (stack trace + cause), not "{}". Errors have no enumerable properties, so a
 * key/value serializer prints nothing.
 *
 * Run:   build/mbjs tests/host_console_error.js
 * Check: tests/run_host_semantics.sh
 */
const err = new Error("msg", { cause: new RangeError("inner") });

console.log(err);
console.log("x", err);
console.log(String(err), err.name, err.message, typeof err.stack,
            err.cause && err.cause.message);
console.log(JSON.stringify(err));
console.log(new TypeError("tm"));
console.log(new AggregateError([new Error("a")], "agg"));
print(err);
