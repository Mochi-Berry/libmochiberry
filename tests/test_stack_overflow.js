import { assert, assertThrows } from "./assert.js";

// Deep recursion must throw RangeError("Maximum call stack size exceeded")
// instead of crashing or hanging the engine.

function recurse(n) {
    return n === 0 ? 0 : recurse(n - 1) + 1;
}

// 1. moderate depth still works
assert(recurse(10000), 10000, "10k recursion should work");

// 2. direct recursion throws RangeError, not a crash
assertThrows(RangeError, () => recurse(1000000));

// 3. engine still works after overflow
assert(recurse(100), 100, "engine should keep working after RangeError");

// 4. mutual recursion
function even(n) { return n === 0 ? true : odd(n - 1); }
function odd(n) { return n === 0 ? false : even(n - 1); }
assertThrows(RangeError, () => even(1000000));
assert(even(100), true, "mutual recursion should work after RangeError");
assert(odd(101), true);

// 5. deep proxy chain
let o = { v: 42 };
for (let i = 0; i < 1000; i++)
    o = new Proxy(o, {});
assert(o.v, 42, "proxy chain of 1000 should work");

// 6. stack unwinds fully after RangeError
let deepest = 0;
function dive(n) {
    deepest = n;
    return dive(n + 1) + 1;
}
assertThrows(RangeError, () => dive(0));
assert(deepest > 100, true, "should recurse deeply before RangeError");
assert(recurse(100), 100, "stack should be unwound after catch");
