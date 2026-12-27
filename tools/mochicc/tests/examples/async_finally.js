async function a() {
  try {
    await null;
    console.log("a try");
    return 1;
  } finally {
    console.log("a finally");
  }
}
async function b() {
  try {
    await Promise.reject("rusak");
  } catch (e) {
    console.log("b catch " + e);
    return 2;
  } finally {
    await null;
    console.log("b finally");
  }
}
async function c() {
  try {
    throw "lempar";
  } finally {
    console.log("c finally");
  }
}
async function d() {
  let s = "";
  for (let i = 0; i < 4; i++) {
    try {
      await null;
      if (i === 1) continue;
      if (i === 3) break;
      s = s + i;
    } finally {
      console.log("d finally", i);
    }
  }
  return s;
}
async function e() {
  try {
    return 5;
  } finally {
    await null;
    console.log("e finally");
  }
}
a().then(v => console.log("a hasil", v));
b().then(v => console.log("b hasil", v));
c().catch(err => console.log("c catch " + err));
d().then(v => console.log("d hasil " + v));
e().then(v => console.log("e hasil", v));
console.log("mulai");
