import * as std from "mbjs:std";
std.printf("A\n");
const m = await import("./mochi_modules/memcore/native/windows-x86_64/memcore.dll");
std.printf("B keys=%s\n", Object.keys(m).join(","));
