async function ok() {
  try { await Promise.resolve(); return "ok"; }
  finally { console.log("fin ok"); }
}
async function bad() {
  try { await Promise.reject("no"); }
  catch (e) { console.log("catch " + e); return "caught"; }
  finally { console.log("fin bad"); }
}
async function rethrow() {
  try { throw "x"; } finally { console.log("fin throw"); }
}
ok().then(v => console.log("v " + v));
bad().then(v => console.log("v " + v));
rethrow().catch(e => console.log("re " + e));
