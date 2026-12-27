import * as std from "mbjs:std";
import * as m from "./native/windows-x86_64/memcore.dll";
std.printf("bump -> %s\n", String(m.bump(41)));
std.printf("version -> %s\n", String(m.version));
