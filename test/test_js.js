const assert=require("assert");
const p=require("../mochi_modules/@mochi/platform");
const net=require("../mochi_modules/@mochi/net");
assert.deepStrictEqual(p.candidates("mochinode_net_x86_64.dll","linux","x64","lib"),["lib/mochinode_net_x86_64.so","lib/mochinode_net.so"]);
assert.deepStrictEqual(p.candidates("x.dll","darwin","arm64"),["x_arm64.dylib","x.dylib"]);
assert.strictEqual(p.canonicalSpecifier("@mochi:net"),"@mochi/net");
assert.strictEqual(net.strerror(10),"dns failure");
console.log("PASS @mochi/platform+net shim v2");
