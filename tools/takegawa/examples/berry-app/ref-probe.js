import * as std from "mbjs:std";
std.printf("step1\n");
import * as c from "./mochicrypto_x86_64.dll";
std.printf("keys=%s\n", Object.keys(c).join(","));
std.printf("sha256=%s\n", String(c.sha256Hex("abc")));
