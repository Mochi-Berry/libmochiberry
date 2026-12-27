// double[] specialization: NaN, -0 and Infinity are plain IEEE doubles, so an
// f64 array keeps them exactly as dynamic storage did.
var d = [1.5, 2.5];
var s = 0.5;
for (var i = 0; i < d.length; i++) s = s + d[i];
console.log("s", s);

var e = [0.1, 0.2, 0.3];
var t = 0.5;
for (var v of e) t += v;
console.log("t", t);
console.log("e", e[0], e[1], e[2]);

var z = [1.5, 0.0];
var q = 1 / z[1];
console.log("negzero", q);
