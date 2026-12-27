console.log("sebelum");
Promise.reject("boom").then(v => console.log("tidak " + v));
queueMicrotask(() => console.log("micro"));
