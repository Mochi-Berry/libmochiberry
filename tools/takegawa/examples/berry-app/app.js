/* berry-app — imports a JS package and a native module.
 *
 *   node_modules/left-pad  — ordinary ESM, conditional exports
 *   mochi_modules/memcore  — native, ABI-tagged
 *
 * Run with:  mbjs -m app.js   (or `takegawa run start`)
 */

import * as std from "mbjs:std";
import leftpad from "left-pad";
import * as memcore from "./mochi_modules/memcore/mbjs.js";

std.printf("leftpad.pad(\"berry\", 4) -> %s\n", String(leftpad.pad("berry", 4)));
std.printf("memcore.bump(41)       -> %s\n", String(memcore.bump(41)));
std.printf("memcore.version        -> %s\n", String(memcore.version));
std.printf("memcore.abi            -> %s\n", String(memcore.abi));
