const mod = await import("./mochicrypto_x86_64.dll");
console.log("orig loads, exports:", Object.keys(mod).length, "sha256:", mod.sha256Hex("abc"));
