Promise.reject("tidak tertangani");
queueMicrotask(() => console.log("micro jalan"));
console.log("sync");
