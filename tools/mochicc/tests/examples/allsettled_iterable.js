Promise.allSettled(new Set([Promise.resolve(1), 2, 2])).then(rs => console.log(rs.length, rs[0].value, rs[1].value));
Promise.allSettled("ab").then(rs => console.log(rs.length, rs[0].value, rs[1].value));
function* g() { yield Promise.resolve(7); yield 8; }
Promise.allSettled(g()).then(rs => console.log(rs.length, rs[0].value, rs[1].value));
Promise.allSettled(42).then(() => console.log("salah"), e => console.log("reject", e.name));
