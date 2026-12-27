// Heterogeneous arrays stay dynamic: one write of another type is enough.
var m = [1, 2];
m.push("three");
console.log("m", m.length, m[2], m[0] + m[1]);

var n = [];
n.push(1);
n.push(true);
n.push(null);
console.log("n", n.length, n[0], n[1], n[2]);
