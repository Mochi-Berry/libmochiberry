/* Host semantics: console.log/print of a plain object or array must show the
 * contents, not "[object Object]". One level deep; nested containers are
 * rendered as [Object]/[Array] on purpose (see mbjs_object_to_cstring).
 *
 * Run:   build_hostsem/mbjs.exe tests/host_object_print.js
 * Check: tests/run_host_semantics.sh
 */
console.log({ id: 1, name: "Leanne Graham" });
console.log({ ok: true, none: null, missing: undefined, "key-dash": "a b" });
console.log([1, "two", true]);
console.log({ nested: { a: 1 }, list: [1, 2] });
console.log({});
console.log([]);
console.log({ "quote'key": "it's" });
print({ id: 1, name: "Leanne Graham" });
