async function f(x) {
  switch (x) {
    case 1: console.log("satu"); await 0; console.log("satu2"); break;
    case 2: await 0; console.log("dua");
    default: console.log("def");
  }
  console.log("akhir");
}
f(1); f(2); f(9); console.log("sync");
