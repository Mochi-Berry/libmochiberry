/* Intl.PluralRules differential test (native C port).
   Expectations match node's ICU output for the CLDR subset the native
   implementation carries (en/id/de). Error message texts are not asserted. */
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
const P = (...args) => new Intl.PluralRules(...args);

/* select: cardinal */
arrEq([0, 1, 2, 3, 11, 21, 1.5].map((n) => P("en").select(n)),
      ["other", "one", "other", "other", "other", "other", "other"], "en cardinal");
arrEq([0, 1, 2, 21, 1.5].map((n) => P("id").select(n)),
      ["other", "other", "other", "other", "other"], "id cardinal");
arrEq([0, 1, 2, 21, 1.5].map((n) => P("de").select(n)),
      ["other", "one", "other", "other", "other"], "de cardinal");

/* select: ordinal (en only carries ordinal rules) */
arrEq([1, 2, 3, 4, 11, 12, 13, 21, 22].map((n) => P("en", { type: "ordinal" }).select(n)),
      ["one", "two", "few", "other", "other", "other", "other", "one", "two"], "en ordinal");
arrEq([1, 2, 3].map((n) => P("id", { type: "ordinal" }).select(n)),
      ["other", "other", "other"], "id ordinal");

/* fraction digits options feed the plural operands */
eq(P("en", { minimumFractionDigits: 1 }).select(1), "other", "en minFrac select 1");
eq(P("en").select(1), "one", "en select 1");

/* selectRange */
eq(P("de").selectRange(3, 1), "one", "de range 3-1");
eq(P("de").selectRange(1.5, 1), "one", "de range 1.5-1");
eq(P("de").selectRange(1, 1), "other", "de range 1-1");
eq(P("de").selectRange(1, 2), "other", "de range 1-2");
eq(P("de").selectRange("3", "1"), "one", "de range string args");
eq(P("de", { type: "ordinal" }).selectRange(3, 1), "other", "de ordinal range");
eq(P("en").selectRange(1, 2), "other", "en range");
eq(P("id").selectRange(3, 1), "other", "id range");
eq(P("de", { minimumFractionDigits: 1 }).selectRange(2, 1), "other", "de range minFrac");

/* errors */
throwsName(() => P("de").selectRange(3), "TypeError", "selectRange one arg");
throwsName(() => P("de").selectRange(undefined, 1), "TypeError", "selectRange undefined start");
throwsName(() => P("de").selectRange(NaN, 1), "RangeError", "selectRange NaN start");
throwsName(() => P("de").selectRange(1, NaN), "RangeError", "selectRange NaN end");
throwsName(() => Intl.PluralRules("en"), "TypeError", "call without new");
throwsName(() => Intl.PluralRules.prototype.select.call({}, 1), "TypeError", "select bad receiver");

/* resolvedOptions */
{
    const r = P("en").resolvedOptions();
    eq(r.locale, "en", "ro.locale");
    eq(r.type, "cardinal", "ro.type");
    arrEq(r.pluralCategories, ["one", "other"], "ro.en cardinal categories");
}
arrEq(P("en", { type: "ordinal" }).resolvedOptions().pluralCategories,
      ["one", "two", "few", "other"], "ro.en ordinal categories");
arrEq(P("id").resolvedOptions().pluralCategories, ["other"], "ro.id categories");
arrEq(P("de").resolvedOptions().pluralCategories, ["one", "other"], "ro.de categories");

console.log("test_intl_pluralrules OK");
