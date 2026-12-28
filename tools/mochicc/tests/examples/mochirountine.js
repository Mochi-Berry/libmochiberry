// Intrinsic MochiRountine via emit MochiCC (versi-berry30).
// mr_* bukan fungsi JS: codegen lowering ke fiber stack native asli.
// Yield dari rekursi nested, local/frame utuh sesudah resume.
function deep(n) {
  if (n === 0) return 0;
  var sent = mr_yield(n * 10);
  return sent + deep(n - 1);
}
function worker(id) {
  var s = 0;
  for (var i = 0; i < 3; i++) {
    s = s + id;
    mr_yield(s);
    console.log("worker " + id + " s=" + s);
  }
  mr_sleep(1);
  return s;
}
var f = mr_fiber_create(deep, 3);
var send = 0;
while (mr_fiber_done(f) === 0) {
  var v = mr_resume(f, send);
  console.log("yield " + v + " done=" + mr_fiber_done(f));
  send = v + 1;
}
var a = mr_go(worker, 10);
var b = mr_go(worker, 100);
mr_run();
console.log("join a=" + mr_join(a) + " b=" + mr_join(b));
