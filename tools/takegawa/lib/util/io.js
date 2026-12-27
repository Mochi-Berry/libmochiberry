/*
 * lib/util/io.js — stdout/stderr helpers for TGPM.
 */
import * as std from "mbjs:std";

export function println(s) {
  std.printf("%s\n", s === undefined ? "" : String(s));
}

export function warn(s) {
  std.printf("tgpm: %s\n", String(s));
}

export function fail(msg) {
  throw new Error(msg);
}
