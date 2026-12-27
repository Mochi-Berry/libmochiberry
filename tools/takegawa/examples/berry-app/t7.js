import { bump } from "./mochi_modules/memcore/native/windows-x86_64/memcore.dll";
import * as std from "mbjs:std";
std.printf("bump=%s\n", String(bump(41)));
