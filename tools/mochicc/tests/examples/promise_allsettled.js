Promise.allSettled([Promise.resolve(1), Promise.reject("x"), 3, , Promise.resolve(5)])
  .then(rs => {
    console.log("len " + rs.length);
    console.log(rs[0].status + " " + rs[0].value);
    console.log(rs[1].status + " " + rs[1].reason);
    console.log(rs[2].status + " " + rs[2].value);
    console.log(rs[3].status + " " + rs[3].value);
    console.log(rs[4].status + " " + rs[4].value);
  });
Promise.allSettled([]).then(rs => console.log("empty " + rs.length));
Promise.allSettled(42).then(
  () => console.log("tidak"),
  e => console.log("noniter " + (("" + e).startsWith("TypeError") ? "true" : "false")));
const p = Promise.reject("telat");
queueMicrotask(() => { p.catch(e => console.log("handled " + e)); });
console.log("akhir");
