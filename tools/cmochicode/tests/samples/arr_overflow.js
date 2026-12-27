// An integer that does not fit int32_t must be stored as a double (exact up to
// 2^53), never truncated.
var big = [3000000000, 5000000000];
console.log("big", big[0], big[1], big[0] + big[1]);

var w = [];
w.push(2147483647);
w.push(2147483648);
console.log("w", w[0], w[1]);
