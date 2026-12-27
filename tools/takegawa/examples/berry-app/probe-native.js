import * as std from "mbjs:std";
import * as memcore from "./mochi_modules/memcore/native/windows-x86_64/memcore.dll";
std.printf("bump(41)   -> %s\n", String(memcore.bump(41)));
std.printf("version    -> %s\n", String(memcore.version));
