// int32_t[] specialization: every element written over the array's live range is
// an integer literal, an integer push, or an in-range ordered write.
var a = [10, 20, 30];
var sum = 0;
for (var i = 0; i < a.length; i++) sum = sum + a[i];
console.log("sum", sum);

var b = [];
for (var i = 0; i < 1000; i++) b.push(i * 2);
var total = 0;
for (var v of b) total += v;
console.log("len", b.length, "total", total);
console.log("b3", b[3], "b_last", b[999], "oob", b[5000]);

// ordered write into a proven int array
var c = [1, 2, 3, 4];
c[1] = 42;
console.log("c", c[0], c[1], c[2], c[3]);
