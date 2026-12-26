const assert = require("assert");
const p = require("../mochi_modules/@mochi/platform");
assert.strictEqual(p.nativeFilename("mochinode_net.dll", "linux", "x64"), "mochinode_net_x86_64.so");
assert.strictEqual(p.nativeFilename("mochinode_net.dll", "darwin", "arm64"), "mochinode_net_arm64.dylib");
assert.strictEqual(p.nativeFilename("lib/mochitls_x86_64.dll", "win32", "x64"), "mochitls_x86_64.dll");
assert.deepStrictEqual(p.nativeCandidates("mochiws.dll", "linux", "x64"),
  ["mochiws_x86_64.so", "lib/mochiws_x86_64.so", "mochi_modules/lib/mochiws_x86_64.so"]);
console.log("PASS @mochi/platform resolver");
