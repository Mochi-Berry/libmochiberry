import * as std from "mbjs:std";
std.printf("step1\n");
import * as m from "./mochi_modules/memcore/native/windows-x86_64/memcore.dll";
std.printf("step2 import ok\n");
std.printf("keys=%s\n", Object.keys(m).join(","));
std.printf("bump=%s\n", String(m.bump(41)));
std.printf("step3\n");
