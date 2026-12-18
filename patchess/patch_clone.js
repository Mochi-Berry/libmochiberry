/* patch_clone.js — structuredClone for lean engine builds (no V8).
 * Pure JS, self-skipping: if the engine provides structuredClone natively
 * it is left untouched and recorded as "native".
 * Follows patches/README.md conventions: JS only, js_ prefix, guarded install,
 * self-reporting via js_record(). */
(function () {
    "use strict";

    const js_has = (obj, name) => typeof obj[name] !== "undefined";

    if (js_has(globalThis, "structuredClone")) {
        js_record("structuredClone", "native");
        return;
    }

    function js_clone_value(value, seen) {
        if (value === null || typeof value !== "object")
            return value;
        if (value instanceof Number) return Number(value.valueOf());
        if (value instanceof String) return String(value.valueOf());
        if (value instanceof Boolean) return Boolean(value.valueOf());
        if (value instanceof BigInt) return BigInt(value.valueOf());
        if (seen.has(value))
            return seen.get(value);
        let out;
        if (Array.isArray(value)) {
            out = [];
            seen.set(value, out);
            for (let i = 0; i < value.length; i++)
                out.push(js_clone_value(value[i], seen));
        } else if (value instanceof Date) {
            out = new Date(value.getTime());
            seen.set(value, out);
        } else if (value instanceof RegExp) {
            out = new RegExp(value.source, value.flags);
            seen.set(value, out);
        } else if (value instanceof Map) {
            out = new Map();
            seen.set(value, out);
            for (const [k, v] of value)
                out.set(js_clone_value(k, seen), js_clone_value(v, seen));
        } else if (value instanceof Set) {
            out = new Set();
            seen.set(value, out);
            for (const v of value) out.add(js_clone_value(v, seen));
        } else if (ArrayBuffer.isView(value)) {
            out = new value.constructor(value);
            seen.set(value, out);
        } else if (value instanceof ArrayBuffer) {
            out = value.slice(0);
            seen.set(value, out);
        } else {
            out = {};
            seen.set(value, out);
            for (const key of Object.keys(value))
                out[key] = js_clone_value(value[key], seen);
        }
        return out;
    }

    Object.defineProperty(globalThis, "structuredClone", {
        value: function (value) {
            return js_clone_value(value, new WeakMap());
        },
        writable: true,
        configurable: true,
    });
    js_record("structuredClone", "patched");
})();