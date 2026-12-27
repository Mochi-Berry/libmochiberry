/* Intl.ListFormat differential test (native C port) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function arrEq(a, b, msg) { eq(JSON.stringify(a), JSON.stringify(b), msg); }
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name : "no throw"));
}
const L = (...args) => new Intl.ListFormat(...args);
const fmt = (args, list) => L(...args).format(list);

eq(fmt(["en"], ["a", "b"]), "a and b", "en conjunction long 2");
eq(fmt(["en"], ["a", "b", "c"]), "a, b, and c", "en conjunction long 3");
eq(fmt(["en"], ["a", "b", "c", "d"]), "a, b, c, and d", "en conjunction long 4");
eq(fmt(["en", { style: "short" }], ["a", "b"]), "a & b", "en conjunction short 2");
eq(fmt(["en", { style: "short" }], ["a", "b", "c"]), "a, b, & c", "en conjunction short 3");
eq(fmt(["en", { style: "narrow" }], ["a", "b"]), "a, b", "en conjunction narrow 2");
eq(fmt(["en", { type: "disjunction" }], ["a", "b"]), "a or b", "en disjunction 2");
eq(fmt(["en", { type: "disjunction" }], ["a", "b", "c"]), "a, b, or c", "en disjunction 3");
eq(fmt(["en", { type: "unit" }], ["a", "b"]), "a, b", "en unit long 2");
eq(fmt(["en", { type: "unit", style: "narrow" }], ["a", "b"]), "a b", "en unit narrow 2");
eq(fmt(["en"], []), "", "empty list");
eq(fmt(["en"], ["x"]), "x", "single element");
eq(fmt(["en"], new Set(["a", "b"])), "a and b", "set iterable");

eq(fmt(["es"], ["a", "b"]), "a y b", "es conjunction 2");
eq(fmt(["es"], ["a", "b", "c"]), "a, b y c", "es conjunction 3");
eq(fmt(["es", { type: "disjunction" }], ["a", "b"]), "a o b", "es disjunction 2");
eq(fmt(["es", { type: "unit", style: "short" }], ["a", "b"]), "a y b", "es unit short 2");
eq(fmt(["es", { type: "unit", style: "narrow" }], ["a", "b"]), "a b", "es unit narrow 2");

eq(fmt(["id"], ["a", "b"]), "a dan b", "id conjunction 2");
eq(fmt(["id", { type: "disjunction" }], ["a", "b"]), "a atau b", "id disjunction 2");

/* every type/style combination keeps its own separators */
eq(fmt(["fr", { type: "disjunction", style: "narrow" }], ["a", "b"]), "a ou b", "fr disjunction narrow 2");
eq(fmt(["fr", { type: "disjunction", style: "narrow" }], ["a", "b", "c"]), "a, b ou c", "fr disjunction narrow 3");
eq(fmt(["de", { type: "unit", style: "narrow" }], ["a", "b"]), "a, b", "de unit narrow 2");
eq(fmt(["de", { type: "unit", style: "narrow" }], ["a", "b", "c"]), "a, b und c", "de unit narrow 3");
eq(fmt(["es", { type: "unit" }], ["a", "b", "c"]), "a, b y c", "es unit long 3");
eq(fmt(["id", { type: "unit", style: "short" }], ["a", "b"]), "a, b", "id unit short 2");

/* any iterable of strings, not just arrays */
eq(fmt(["en"], "ab"), "a and b", "string iterable");
eq(fmt(["en"], (function* () { yield "a"; yield "b"; })()), "a and b", "generator iterable");
throwsName(() => L("en").format(null), "TypeError", "null list");
throwsName(() => { const g = L("en").format; return g(["a"]); }, "TypeError", "detached format");

eq(fmt(["fr"], ["a", "b"]), "a et b", "fr conjunction 2");
eq(fmt(["de"], ["a", "b"]), "a und b", "de conjunction 2");

eq(L("en").resolvedOptions().locale, "en", "resolvedOptions locale");
eq(L("en").resolvedOptions().type, "conjunction", "resolvedOptions type default");
eq(L("en").resolvedOptions().style, "long", "resolvedOptions style default");
eq(L("es", { type: "unit", style: "narrow" }).resolvedOptions().type, "unit", "resolvedOptions type");
eq(L("es", { type: "unit", style: "narrow" }).resolvedOptions().style, "narrow", "resolvedOptions style");
eq(L("en-US").resolvedOptions().locale, "en-US", "resolvedOptions region locale");

arrEq(L("en").formatToParts(["a", "b", "c"]), [
    { type: "element", value: "a" },
    { type: "literal", value: ", " },
    { type: "element", value: "b" },
    { type: "literal", value: ", and " },
    { type: "element", value: "c" },
], "formatToParts 3");
arrEq(L("en", { type: "disjunction" }).formatToParts(["a", "b"]), [
    { type: "element", value: "a" },
    { type: "literal", value: " or " },
    { type: "element", value: "b" },
], "formatToParts 2");
arrEq(L("en").formatToParts([]), [], "formatToParts empty");
arrEq(L("en").formatToParts(["x"]), [{ type: "element", value: "x" }], "formatToParts one");

throwsName(() => L("en", { type: "bogus" }), "RangeError", "invalid type");
throwsName(() => L("en", { style: "bogus" }), "RangeError", "invalid style");
throwsName(() => L("en", { localeMatcher: "bogus" }), "RangeError", "invalid localeMatcher");
throwsName(() => L("en").format([1, 2]), "TypeError", "non-string element");
throwsName(() => L("en").format(5), "TypeError", "non-iterable argument");
eq(L("en").format(), "", "undefined argument is empty list");

arrEq(Intl.ListFormat.supportedLocalesOf(["es-MX", "xx", "en-US", "es"]), ["es-MX", "en-US", "es"], "supportedLocalesOf");
arrEq(Intl.ListFormat.supportedLocalesOf([]), [], "supportedLocalesOf empty");
arrEq(Intl.ListFormat.supportedLocalesOf("de-AT"), ["de-AT"], "supportedLocalesOf string");

/* primitive options are rejected (GetOptionsObject) */
for (const o of ["x", 5, true])
    throwsName(() => new Intl.listformat("en", o), "TypeError", "primitive options");

console.log("test_intl_listformat OK");
