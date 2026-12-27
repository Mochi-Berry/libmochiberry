import * as std from "mbjs:std";
import * as m from "./mochi_modules/memcore/native/windows-x86_64/memcore.dll";
std.printf("bump=%s version=%s\n", String(m.bump(41)), String(m.version));
