/*
 * lib/util/json.js — JSON parsing and stable stringify for TGPM.
 */

export function parseJson(text, file) {
  try {
    const o = JSON.parse(text);
    if (!o || typeof o !== "object" || Array.isArray(o)) {
      throw new Error("must be a JSON object");
    }
    return o;
  } catch (e) {
    throw new Error("invalid JSON in " + (file || "file") + ": " + e.message);
  }
}

export function stableStringify(obj, indent) {
  if (indent === undefined) indent = 2;
  const pad = (n) => " ".repeat(n);
  function enc(v, depth) {
    if (v === null || v === undefined) return "null";
    if (typeof v === "number" || typeof v === "boolean") return String(v);
    if (typeof v === "string") return JSON.stringify(v);
    if (Array.isArray(v)) {
      if (v.length === 0) return "[]";
      const inner = v.map((x) => pad(depth + indent) + enc(x, depth + indent));
      return "[\n" + inner.join(",\n") + "\n" + pad(depth) + "]";
    }
    if (typeof v === "object") {
      const keys = Object.keys(v).sort();
      if (keys.length === 0) return "{}";
      const inner = keys.map((k) =>
        pad(depth + indent) + JSON.stringify(k) + ": " + enc(v[k], depth + indent)
      );
      return "{\n" + inner.join(",\n") + "\n" + pad(depth) + "}";
    }
    return "null";
  }
  return enc(obj, 0);
}
