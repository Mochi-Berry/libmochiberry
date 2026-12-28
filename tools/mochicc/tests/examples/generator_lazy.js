function* g() { console.log("start"); const sent = yield 1; console.log("sent", sent); yield 2; return 3; }
const it = g(); console.log("created");
console.log(it.next().value);
console.log(it.next(99).value);
const r = it.next(); console.log(r.value, r.done ? "done" : "open");
function* h() { yield* [10, 20]; yield* g2(); yield 30; }
function* g2() { yield 25; return 26; }
for (const v of h()) console.log(v);
console.log([...h()].join(","));
function* loop(n) { for (let i = 0; i < n; i++) yield i * i; }
console.log([...loop(4)].join(","));
