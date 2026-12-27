/*
 * bench.js — shared JS workload for the MochiBerry showdown.
 * ES5 syntax (var/function) so every engine (mbjs, qjs-ng, lumen, node, bun)
 * and every MochiBerry tier (interpreter, MochiLLI, TurboJet) can parse it.
 * Prints: BENCH <name> <best_ms> <checksum>
 */
var _now = (typeof performance !== 'undefined' && performance && performance.now)
  ? function () { return performance.now(); }
  : function () { return Date.now(); };

var N = 1000000;

function benchIntAcc(iters) {
  var s = 0;
  for (var i = 0; i < iters; i++) s = (s * 31 + i) % 1000003;
  return s;
}

function benchArrDense(iters) {
  var arr = new Int32Array(iters);
  for (var i = 0; i < iters; i++) arr[i] = (i ^ (i >>> 3)) & 0xffff;
  var sum = 0;
  for (var i = 0; i < iters; i++) sum = (sum + arr[i]) % 1000003;
  return sum;
}

function stepHash(acc, x) {
  return ((acc << 5) - acc + x) | 0;
}

function benchCallRet(iters) {
  var h = 17;
  for (var i = 0; i < iters; i++) h = stepHash(h, i);
  return h;
}

function fib(n) {
  return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

function sumTo(n) {
  var s = 0;
  for (var i = 1; i <= n; i++) s += i;
  return s;
}

function run(name, fn, arg, reps) {
  var r = fn(arg);                       /* warmup + checksum */
  var best = 1e9;
  for (var k = 0; k < reps; k++) {
    var t0 = _now();
    var v = fn(arg);
    var dt = _now() - t0;
    if (v !== r) { console.log("BENCH " + name + " MISMATCH " + v + " != " + r); return; }
    if (dt < best) best = dt;
  }
  console.log("BENCH " + name + " " + best.toFixed(3) + " " + r);
}

run("w1_int_acc_1m", benchIntAcc, N, 5);
run("w2_arr_dense_1m", benchArrDense, N, 5);
run("w3_call_ret_1m", benchCallRet, N, 5);
run("w4_fib28", fib, 28, 3);
run("w5_sumto_10m", sumTo, 10000000, 3);
