// Self-resolution reject TypeError; catch telat tetap tertangani
// (tidak dilaporkan unhandled). Capture cell top-level sebelum
// deklarasinya selesai dieksekusi harus melihat cell yang sama.
const p = Promise.resolve().then(() => p);
p.catch(e => console.log("self caught"));
const q = Promise.reject("telat");
queueMicrotask(() => { q.catch(e => console.log("late catch", e)); });
console.log("sync");
