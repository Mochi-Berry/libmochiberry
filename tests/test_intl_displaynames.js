/* Intl.DisplayNames differential test (native C port).
   The native implementation bundles no CLDR display strings (same as the
   boot-prelude shim it replaces): of() validates the code and then falls
   back to returning the code itself (fallback "code"), or undefined
   (fallback "none"). node has full ICU data, so rows where node returns a
   localized name are asserted per-runtime and documented as deviations. */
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
const IS_NODE = typeof process !== "undefined" && process.versions &&
    process.versions.node;

const dn = (type, opts, locales) =>
    new Intl.DisplayNames(locales || "en", Object.assign({ type }, opts));

/* of() rows where the native subset and node/ICU agree */
const COMMON_ROWS = [
    ["region", "XX", "XX"],
    ["region", "us", "us"],
    ["region", "zz", "zz"],
    ["language", "xx", "xx"],
    ["script", "latn", "latn"],
    ["calendar", "bogus", "bogus"],
    ["calendar", "Zzzz", "Zzzz"],
    ["currency", "XYZ", "XYZ"],
    ["dateTimeField", "era", "era"],
    ["dateTimeField", "year", "year"],
    ["dateTimeField", "quarter", "quarter"],
    ["dateTimeField", "month", "month"],
    ["dateTimeField", "hour", "hour"],
    ["dateTimeField", "minute", "minute"],
    ["dateTimeField", "second", "second"],
];
for (const row of COMMON_ROWS)
    eq(dn(row[0]).of(row[1]), row[2], "common of " + row[0] + " " + row[1]);

/* of() with fallback "none" and no display data: both runtimes give
   undefined for codes neither knows */
for (const row of [["region", "XX"], ["language", "xx"], ["script", "latn"]])
    eq(dn(row[0], { fallback: "none" }).of(row[1]), undefined,
       "fallback none " + row[0] + " " + row[1]);

/* known codes: node localizes, the native port returns the code */
const KNOWN_ROWS = [
    ["region", "US", "United States"],
    ["region", "ID", "Indonesia"],
    ["region", "GB", "United Kingdom"],
    ["region", "001", "world"],
    ["language", "en", "English"],
    ["language", "id", "Indonesian"],
    ["language", "ja", "Japanese"],
    ["language", "en-US", "American English"],
    ["script", "Latn", "Latin"],
    ["script", "Arab", "Arabic"],
    ["currency", "USD", "US Dollar"],
    ["currency", "IDR", "Indonesian Rupiah"],
    ["calendar", "gregory", "Gregorian Calendar"],
    ["dateTimeField", "weekOfYear", "week"],
    ["dateTimeField", "weekday", "day of the week"],
    ["dateTimeField", "dayPeriod", "AM/PM"],
    ["dateTimeField", "timeZoneName", "time zone"],
];
for (const row of KNOWN_ROWS) {
    if (IS_NODE)
        eq(dn(row[0]).of(row[1]), row[2], "node of " + row[0] + " " + row[1]);
    else
        eq(dn(row[0]).of(row[1]), row[1], "native of " + row[0] + " " + row[1]);
}

/* fallback "none" with a known code: node returns the name, the native
   port has no name to return */
if (IS_NODE)
    eq(dn("region", { fallback: "none" }).of("US"), "United States",
       "node fallback none US");
else
    eq(dn("region", { fallback: "none" }).of("US"), undefined,
       "native fallback none US");

/* structural: resolvedOptions */
const roRegion = dn("region", { style: "short", fallback: "none" }, "id-ID").resolvedOptions();
eq(roRegion.locale, "id-ID", "ro.locale");
eq(roRegion.style, "short", "ro.style");
eq(roRegion.type, "region", "ro.type");
eq(roRegion.fallback, "none", "ro.fallback");
eq("languageDisplay" in roRegion, false, "ro.languageDisplay absent for region");
const roLang = dn("language").resolvedOptions();
eq(roLang.languageDisplay, "dialect", "ro.languageDisplay language");
eq(roLang.style, "long", "ro.style default");
eq(roLang.fallback, "code", "ro.fallback default");
const roStd = dn("language", { languageDisplay: "standard" }).resolvedOptions();
eq(roStd.languageDisplay, "standard", "ro.languageDisplay standard");

/* locale negotiation: only en/id/de carry data natively */
if (!IS_NODE)
    eq(new Intl.DisplayNames("fr", { type: "region" }).resolvedOptions().locale, "en-US",
       "unsupported locale falls back en-US");

/* errors */
throwsName(() => new Intl.DisplayNames("en", {}), "TypeError", "type required");
throwsName(() => new Intl.DisplayNames("en"), "TypeError", "options missing");
throwsName(() => new Intl.DisplayNames("en", null), "TypeError", "options null");
throwsName(() => new Intl.DisplayNames("en", { type: "bogus" }), "RangeError", "type invalid");
throwsName(() => new Intl.DisplayNames("en", { type: "dateField" }), "RangeError", "type dateField invalid");
throwsName(() => dn("region", { style: "bogus" }), "RangeError", "style invalid");
throwsName(() => dn("region", { fallback: "bogus" }), "RangeError", "fallback invalid");
throwsName(() => dn("language", { languageDisplay: "dialogue" }), "RangeError", "languageDisplay invalid");
throwsName(() => Intl.DisplayNames("en", { type: "region" }), "TypeError", "requires new");
throwsName(() => Intl.DisplayNames.prototype.of.call({}), "TypeError", "bad receiver");
throwsName(() => Intl.DisplayNames.prototype.resolvedOptions.call({}), "TypeError", "bad receiver resolvedOptions");
throwsName(() => dn("region").of("usa"), "RangeError", "region 3 alpha invalid");
throwsName(() => dn("region").of("1"), "RangeError", "region short invalid");
throwsName(() => dn("script").of("X"), "RangeError", "script short invalid");
throwsName(() => dn("currency").of("US"), "RangeError", "currency short invalid");
throwsName(() => dn("calendar").of("1"), "RangeError", "calendar invalid");
throwsName(() => dn("dateTimeField").of("bogus"), "RangeError", "dateTimeField invalid");
throwsName(() => dn("language").of("bogus!"), "RangeError", "language invalid");
throwsName(() => dn("region").of(), "RangeError", "of() no arg invalid region");
throwsName(() => dn("region").of(Symbol("x")), "TypeError", "of symbol");

/* supportedLocalesOf */
const sup = Intl.DisplayNames.supportedLocalesOf(["EN", "id", "de", "zz"]);
eq(sup.indexOf("en") >= 0, true, "supported en");
eq(sup.indexOf("zz"), -1, "unsupported zz");
if (!IS_NODE)
    arrEq(sup, ["en", "id", "de"], "native supported list");
throwsName(() => Intl.DisplayNames.supportedLocalesOf(["en_US"]), "RangeError", "bad locales");

eq(typeof dn("region").of("US"), "string", "of returns string");
eq(Object.prototype.toString.call(dn("region")), "[object Intl.DisplayNames]", "toStringTag");

console.log("test_intl_displaynames OK");
