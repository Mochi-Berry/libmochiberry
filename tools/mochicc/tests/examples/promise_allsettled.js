Promise.allSettled([Promise.resolve(1), Promise.reject("gagal"), 3]).then(rs => {
  console.log(rs[0].status + " " + rs[0].value);
  console.log(rs[1].status + " " + rs[1].reason);
  console.log(rs[2].status + " " + rs[2].value);
  console.log("panjang", rs.length);
});
Promise.allSettled([]).then(rs => console.log("kosong", rs.length));
console.log("mulai");
