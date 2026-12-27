// Every escape route must keep the dynamic path (and the same answers).
function consume(arr) { return arr[0] + arr[1]; }
var a = [1, 2];
console.log("passed", consume(a));

var b = [3, 4];
var alias = b;
alias.push("mixed");
console.log("alias", b.length, b[2]);

var c = [5, 6];
c.push(7);
console.log("join", c.join("-"));
console.log("sorted", c.concat([9]).length);
