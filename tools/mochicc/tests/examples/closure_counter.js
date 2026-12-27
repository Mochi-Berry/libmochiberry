function make_counter() { let n = 0; return () => ++n; }
const a = make_counter(), b = make_counter();
console.log(a(), a(), b(), a());
function make_adder(k) { return (x) => x + k; }
console.log(make_adder(100)(12), make_adder(5)(1));
const fns = [];
for (let j = 0; j < 3; j++) fns.push(() => j);
console.log(fns[0](), fns[1](), fns[2]());
