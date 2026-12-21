/* Intl.NumberFormat / Intl.PluralRules / Intl.Collator differential test
   (native C port). Assertions are limited to the CLDR subset the native
   implementation carries (en/id/de); where node has richer data (full
   collation, plural rules for other languages, compact notation) the
   native side is a documented approximation and is not asserted here. */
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
const NF = (l, o) => new Intl.NumberFormat(l, o);
const PR = (l, o) => new Intl.PluralRules(l, o);
const C = (l, o) => new Intl.Collator(l, o);

/* NumberFormat: decimal */
for (const l of ["en", "id", "de"]) {
    const exp = {
        en: ["1,234.5", "-1,234.5", "0.5", "1,234,567.891", "0"],
        id: ["1.234,5", "-1.234,5", "0,5", "1.234.567,891", "0"],
        de: ["1.234,5", "-1.234,5", "0,5", "1.234.567,891", "0"],
    }[l];
    eq(NF(l).format(1234.5), exp[0], l + " dec 1234.5");
    eq(NF(l).format(-1234.5), exp[1], l + " dec -1234.5");
    eq(NF(l).format(0.5), exp[2], l + " dec 0.5");
    eq(NF(l).format(1234567.891), exp[3], l + " dec 1234567.891");
    eq(NF(l).format(0), exp[4], l + " dec 0");
}
eq(NF("en").format(-0), "-0", "-0");
eq(NF("en").format(NaN), "NaN", "NaN");
eq(NF("en").format(Infinity), "\u221E", "Infinity");
eq(NF("en").format(-Infinity), "-\u221E", "-Infinity");
eq(NF("de").format(-Infinity), "-\u221E", "de -Infinity");
eq(NF("en", { useGrouping: false }).format(1234567), "1234567", "useGrouping false");

/* NumberFormat: percent */
eq(NF("en", { style: "percent" }).format(0.5), "50%", "en pct 0.5");
eq(NF("en", { style: "percent" }).format(-0.25), "-25%", "en pct -0.25");
eq(NF("id", { style: "percent" }).format(0.5), "50%", "id pct 0.5");
eq(NF("de", { style: "percent" }).format(0.5), "50\u00A0%", "de pct 0.5");

/* NumberFormat: fraction digits */
eq(NF("en", { minimumFractionDigits: 2, maximumFractionDigits: 4 }).format(1.5), "1.50", "en minF2 maxF4");
eq(NF("de", { minimumFractionDigits: 2, maximumFractionDigits: 4 }).format(1.5), "1,50", "de minF2 maxF4");

/* NumberFormat: currency */
eq(NF("en-US", { style: "currency", currency: "USD" }).format(1234.5), "$1,234.50", "en USD 1234.5");
eq(NF("en-US", { style: "currency", currency: "USD" }).format(1234), "$1,234.00", "en USD 1234");
eq(NF("en-US", { style: "currency", currency: "EUR" }).format(1234.5), "\u20AC1,234.50", "en EUR");
eq(NF("en-US", { style: "currency", currency: "IDR" }).format(1234), "IDR\u00A01,234", "en IDR");
eq(NF("id-ID", { style: "currency", currency: "IDR" }).format(1234), "Rp\u00A01.234", "id IDR");
eq(NF("id-ID", { style: "currency", currency: "USD" }).format(1234.5), "US$1.234,50", "id USD");
eq(NF("de-DE", { style: "currency", currency: "EUR" }).format(1234.5), "1.234,50\u00A0\u20AC", "de EUR");
eq(NF("de-DE", { style: "currency", currency: "USD" }).format(1234.5), "1.234,50\u00A0$", "de USD");
eq(NF("en-US", { style: "currency", currency: "USD", currencyDisplay: "code" }).format(1234.5),
   "USD\u00A01,234.50", "en USD code display");

/* NumberFormat: formatToParts */
arrEq(NF("en").formatToParts(1234.5), [
    { type: "integer", value: "1" },
    { type: "group", value: "," },
    { type: "integer", value: "234" },
    { type: "decimal", value: "." },
    { type: "fraction", value: "5" },
], "en parts 1234.5");
arrEq(NF("en-US", { style: "currency", currency: "USD" }).formatToParts(1234.5), [
    { type: "currency", value: "$" },
    { type: "integer", value: "1" },
    { type: "group", value: "," },
    { type: "integer", value: "234" },
    { type: "decimal", value: "." },
    { type: "fraction", value: "50" },
], "en USD parts");
arrEq(NF("de-DE", { style: "currency", currency: "EUR" }).formatToParts(1234.5), [
    { type: "integer", value: "1" },
    { type: "group", value: "." },
    { type: "integer", value: "234" },
    { type: "decimal", value: "," },
    { type: "fraction", value: "50" },
    { type: "literal", value: "\u00A0" },
    { type: "currency", value: "\u20AC" },
], "de EUR parts");
arrEq(NF("de", { style: "percent" }).formatToParts(0.5), [
    { type: "integer", value: "50" },
    { type: "literal", value: "\u00A0" },
    { type: "percentSign", value: "%" },
], "de pct parts");
arrEq(NF("en").formatToParts(-1234.5), [
    { type: "minusSign", value: "-" },
    { type: "integer", value: "1" },
    { type: "group", value: "," },
    { type: "integer", value: "234" },
    { type: "decimal", value: "." },
    { type: "fraction", value: "5" },
], "en negative parts");
arrEq(NF("en").formatToParts(NaN), [{ type: "nan", value: "NaN" }], "NaN parts");

/* NumberFormat: formatRange / formatRangeToParts */
eq(NF("en").formatRange(3, 5), "3\u20135", "en range 3-5");
eq(NF("en", { style: "percent" }).formatRange(0.03, 0.05), "3% \u2013 5%", "en pct range");
eq(NF("en-US", { style: "currency", currency: "USD" }).formatRange(3, 5), "$3.00 \u2013 $5.00", "en USD range");
eq(NF("de", { style: "percent" }).formatRange(0.03, 0.05), "3\u20135\u00A0%", "de pct range");
arrEq(NF("en").formatRangeToParts(3, 5), [
    { type: "integer", value: "3", source: "startRange" },
    { type: "literal", value: "\u2013", source: "shared" },
    { type: "integer", value: "5", source: "endRange" },
], "en range parts 3-5");

/* NumberFormat: resolvedOptions (selected fields) */
{
    const r = NF("en").resolvedOptions();
    eq(r.locale, "en", "NF locale");
    eq(r.style, "decimal", "NF style");
    eq(r.minimumFractionDigits, 0, "NF minF");
    eq(r.maximumFractionDigits, 3, "NF maxF");
    const rc = NF("en-US", { style: "currency", currency: "USD" }).resolvedOptions();
    eq(rc.locale, "en-US", "NF ccy locale");
    eq(rc.style, "currency", "NF ccy style");
    eq(rc.currency, "USD", "NF ccy code");
    eq(rc.currencyDisplay, "symbol", "NF ccy display");
    eq(rc.minimumFractionDigits, 2, "NF ccy minF");
    eq(rc.maximumFractionDigits, 2, "NF ccy maxF");
}

/* NumberFormat: validation */
throwsName(() => NF("en", { style: "bogus" }), "RangeError", "invalid style");
throwsName(() => NF("en", { style: "currency", currency: "USD", currencyDisplay: "bogus" }), "RangeError", "invalid currencyDisplay");
throwsName(() => NF("en", { minimumFractionDigits: 3, maximumFractionDigits: 1 }), "RangeError", "minF > maxF");
throwsName(() => NF("en", { style: "currency", currency: "US" }), "RangeError", "invalid currency");
throwsName(() => NF("en", { style: "currency" }), "TypeError", "missing currency");

/* PluralRules */
const enCard = PR("en"), enOrd = PR("en", { type: "ordinal" }), idPr = PR("id");
arrEq([0, 1, 2, 1.5, 0.5, -1].map(n => n + ":" + enCard.select(n)),
      ["0:other", "1:one", "2:other", "1.5:other", "0.5:other", "-1:one"], "en cardinal");
arrEq([1, 2, 3, 4, 11, 12, 13, 21, 22, 23, 101].map(n => n + ":" + enOrd.select(n)),
      ["1:one", "2:two", "3:few", "4:other", "11:other", "12:other", "13:other",
       "21:one", "22:two", "23:few", "101:one"], "en ordinal");
arrEq([0, 1, 2, 1.5, 0.5, -1].map(n => n + ":" + idPr.select(n)),
      ["0:other", "1:other", "2:other", "1.5:other", "0.5:other", "-1:other"], "id cardinal");
arrEq([1, 2, 3, 11, 21].map(n => n + ":" + PR("id", { type: "ordinal" }).select(n)),
      ["1:other", "2:other", "3:other", "11:other", "21:other"], "id ordinal");
eq(enCard.selectRange(1, 2), "other", "en range 1-2");
eq(enCard.selectRange(2, 4), "other", "en range 2-4");
eq(idPr.selectRange(1, 1), "other", "id range 1-1");
eq(PR().resolvedOptions().locale, "en-US", "PR default locale");
{
    const r = PR("en").resolvedOptions();
    eq(r.locale, "en", "PR locale");
    eq(r.type, "cardinal", "PR type");
    eq(r.minimumIntegerDigits, 1, "PR minInt");
    eq(r.minimumFractionDigits, 0, "PR minF");
    eq(r.maximumFractionDigits, 3, "PR maxF");
    arrEq(r.pluralCategories, ["one", "other"], "PR categories");
    arrEq(enOrd.resolvedOptions().pluralCategories, ["one", "two", "few", "other"], "PR ordinal categories");
    arrEq(idPr.resolvedOptions().pluralCategories, ["other"], "PR id categories");
}
throwsName(() => Intl.PluralRules("en"), "TypeError", "PluralRules requires new");

/* Collator */
eq(C("en").compare("a", "b"), -1, "cmp a,b");
eq(C("en").compare("b", "a"), 1, "cmp b,a");
eq(C("en").compare("a", "a"), 0, "cmp a,a");
eq(C("en").compare("A", "a"), 1, "cmp A,a variant");
eq(C("en").compare("apple", "Banana"), -1, "cmp apple,Banana");
eq(C("en", { sensitivity: "base" }).compare("A", "a"), 0, "base A,a");
eq(C("en", { sensitivity: "accent" }).compare("A", "a"), 0, "accent A,a");
eq(C("en", { sensitivity: "case" }).compare("A", "a"), 1, "case A,a");
eq(C("en", { numeric: true }).compare("10", "2"), 1, "numeric 10,2");
eq(C("en", { numeric: true }).compare("2", "10"), -1, "numeric 2,10");
arrEq(["banana", "apple", "cherry"].sort(C("en").compare), ["apple", "banana", "cherry"], "sort");
arrEq(["10", "2", "1"].sort(C("en", { numeric: true }).compare), ["1", "2", "10"], "sort numeric");
arrEq(["b", "a"].sort(C("en").compare), ["a", "b"], "sort detached default");
{
    const r = C("en", { numeric: true }).resolvedOptions();
    eq(r.locale, "en", "C locale");
    eq(r.usage, "sort", "C usage");
    eq(r.sensitivity, "variant", "C sensitivity");
    eq(r.numeric, true, "C numeric");
    const r2 = C("id", { sensitivity: "base" }).resolvedOptions();
    eq(r2.locale, "id", "C id locale");
    eq(r2.sensitivity, "base", "C id sensitivity");
    eq(r2.numeric, false, "C id numeric");
    eq(C("en-US").resolvedOptions().locale, "en-US", "C en-US locale");
}

/* legacy ECMA-402 constructors are callable without new (node parity) */
{
    const viaCall = Intl.NumberFormat();
    eq(viaCall instanceof Intl.NumberFormat, true, "NumberFormat() instanceof");
    eq(viaCall.resolvedOptions().locale !== undefined, true, "NumberFormat() usable");
}

/* legacy ECMA-402 constructors are callable without new (node parity) */
{
    const viaCall = Intl.Collator();
    eq(viaCall instanceof Intl.Collator, true, "Collator() instanceof");
    eq(viaCall.compare("a", "b") < 0, true, "Collator() usable");
}
/* notation: compact / scientific / engineering */
eq(NF("en", { notation: "compact" }).format(999), "999", "compact 999");
eq(NF("en", { notation: "compact" }).format(1234), "1.2K", "compact en 1234");
eq(NF("en", { notation: "compact" }).format(123456), "123K", "compact en 123456");
eq(NF("en", { notation: "compact" }).format(1500000), "1.5M", "compact en 1.5M");
eq(NF("en", { notation: "compact", compactDisplay: "long" }).format(1234),
   "1.2 thousand", "compact long en");
eq(NF("id", { notation: "compact" }).format(1234), "1,2\u00A0rb", "compact id");
eq(NF("id", { notation: "compact", compactDisplay: "long" }).format(1500000),
   "1,5 juta", "compact long id");
eq(NF("de", { notation: "compact" }).format(1234), "1234", "compact de 1234");
eq(NF("de", { notation: "compact" }).format(12345), "12.345", "compact de min2");
eq(NF("de", { notation: "compact" }).format(1234567), "1,2\u00A0Mio.", "compact de Mio");
eq(NF("de", { notation: "compact", compactDisplay: "long" }).format(1234),
   "1,2 Tausend", "compact long de");
eq(NF("de", { notation: "compact", compactDisplay: "long" }).format(1500000),
   "1,5 Millionen", "compact long de plural");
eq(NF("en", { notation: "scientific" }).format(1234), "1.234E3", "sci en");
eq(NF("en", { notation: "scientific" }).format(0.001234), "1.234E-3", "sci en neg exp");
eq(NF("en", { notation: "scientific" }).format(0), "0E0", "sci zero");
eq(NF("en", { notation: "engineering" }).format(123456), "123.456E3", "eng en");
eq(NF("de", { notation: "scientific" }).format(1234), "1,234E3", "sci de");
arrEq(NF("en", { notation: "compact" }).formatToParts(1234), [
    { type: "integer", value: "1" },
    { type: "decimal", value: "." },
    { type: "fraction", value: "2" },
    { type: "compact", value: "K" },
], "compact parts");
arrEq(NF("en", { notation: "scientific" }).formatToParts(0.001234), [
    { type: "integer", value: "1" },
    { type: "decimal", value: "." },
    { type: "fraction", value: "234" },
    { type: "exponentSeparator", value: "E" },
    { type: "exponentMinusSign", value: "-" },
    { type: "exponentInteger", value: "3" },
], "sci parts");

/* style: unit */
eq(NF("en", { style: "unit", unit: "kilometer" }).format(3), "3 km", "unit en short");
eq(NF("en", { style: "unit", unit: "kilometer", unitDisplay: "long" }).format(3),
   "3 kilometers", "unit en long");
eq(NF("en", { style: "unit", unit: "kilometer", unitDisplay: "long" }).format(1),
   "1 kilometer", "unit en long singular");
eq(NF("en", { style: "unit", unit: "kilometer", unitDisplay: "narrow" }).format(3),
   "3km", "unit en narrow");
eq(NF("id", { style: "unit", unit: "hour", unitDisplay: "long" }).format(2),
   "2 jam", "unit id long");
eq(NF("de", { style: "unit", unit: "hour" }).format(2), "2 Std.", "unit de short");
eq(NF("de", { style: "unit", unit: "hour", unitDisplay: "long" }).format(2),
   "2 Stunden", "unit de long");
eq(NF("en", { style: "unit", unit: "percent" }).format(3), "3%", "unit pct en");
eq(NF("de", { style: "unit", unit: "percent" }).format(3), "3\u00A0%", "unit pct de");
arrEq(NF("en", { style: "unit", unit: "meter" }).formatToParts(3), [
    { type: "integer", value: "3" },
    { type: "literal", value: " " },
    { type: "unit", value: "m" },
], "unit parts");

/* signDisplay */
eq(NF("en", { signDisplay: "always" }).format(5), "+5", "sign always +");
eq(NF("en", { signDisplay: "always" }).format(0), "+0", "sign always zero");
eq(NF("en", { signDisplay: "never" }).format(-5), "5", "sign never");
eq(NF("en", { signDisplay: "exceptZero" }).format(0), "0", "sign exceptZero 0");
eq(NF("en", { signDisplay: "exceptZero" }).format(-5), "-5", "sign exceptZero -5");
eq(NF("en", { signDisplay: "negative" }).format(-0), "0", "sign negative -0");
eq(NF("en").format(-0), "-0", "sign auto -0");
arrEq(NF("en", { signDisplay: "always" }).formatToParts(5), [
    { type: "plusSign", value: "+" },
    { type: "integer", value: "5" },
], "sign parts");

/* currencyDisplay: name / narrowSymbol */
eq(NF("en-US", { style: "currency", currency: "USD", currencyDisplay: "name" }).format(3),
   "3.00 US dollars", "ccy name en plural");
eq(NF("de-DE", { style: "currency", currency: "USD", currencyDisplay: "name" }).format(3),
   "3,00 US-Dollar", "ccy name de");
eq(NF("id-ID", { style: "currency", currency: "USD", currencyDisplay: "name" }).format(3),
   "3,00 Dolar Amerika Serikat", "ccy name id");
eq(NF("en-US", { style: "currency", currency: "USD", currencyDisplay: "narrowSymbol" }).format(3),
   "$3.00", "ccy narrow USD");
eq(NF("en-US", { style: "currency", currency: "INR", currencyDisplay: "narrowSymbol" }).format(3),
   "\u20B93.00", "ccy narrow INR");

/* resolvedOptions for the new options */
{
    const rc = NF("en", { notation: "compact" }).resolvedOptions();
    eq(rc.notation, "compact", "resolved notation");
    eq(rc.compactDisplay, "short", "resolved compactDisplay");
    const rs = NF("en").resolvedOptions();
    eq(rs.notation, "standard", "resolved notation default");
    eq(rs.signDisplay, "auto", "resolved signDisplay");
    eq(rs.compactDisplay, undefined, "resolved no compactDisplay");
    const ru = NF("en", { style: "unit", unit: "kilometer", unitDisplay: "long" }).resolvedOptions();
    eq(ru.style, "unit", "resolved unit style");
    eq(ru.unit, "kilometer", "resolved unit");
    eq(ru.unitDisplay, "long", "resolved unitDisplay");
}

/* roundingIncrement */
{
    eq(NF("en", { roundingIncrement: 5, maximumFractionDigits: 0 }).format(13), "15", "roundingIncrement 5");
    eq(NF("en", { roundingIncrement: 5, style: "currency", currency: "USD" }).format(1.23), "$1.25", "roundingIncrement currency");
    eq(NF("en", { roundingIncrement: 5, style: "percent" }).format(0.13), "15%", "roundingIncrement percent");
    eq(NF("en", { roundingIncrement: 200, minimumFractionDigits: 2, maximumFractionDigits: 2 }).format(1.234), "2.00", "roundingIncrement 200");
    throwsName(() => NF("en", { roundingIncrement: 3 }), "RangeError", "roundingIncrement invalid");
    throwsName(() => NF("en", { roundingIncrement: 5 }), "RangeError", "roundingIncrement unequal digits");
    throwsName(() => NF("en", { roundingIncrement: 5, maximumFractionDigits: 1 }), "RangeError", "roundingIncrement bad digits");
    eq(NF("en", { roundingIncrement: 5, maximumFractionDigits: 0 }).resolvedOptions().roundingIncrement, 5, "resolved roundingIncrement");
    eq(NF("en").resolvedOptions().roundingIncrement, 1, "resolved roundingIncrement default");
    eq(NF("en").resolvedOptions().roundingMode, "halfExpand", "resolved roundingMode");
    eq(NF("en").resolvedOptions().numberingSystem, "latn", "resolved numberingSystem");
}

/* formatToParts joins back to format for every formatter */
function joinParts(parts) { return parts.map(p => p.value).join(""); }
for (const [l, o, x] of [
    ["en", { notation: "compact" }, 1234567],
    ["en", { notation: "scientific" }, 0.001234],
    ["en", { notation: "engineering" }, 98765],
    ["id", { notation: "compact", compactDisplay: "long" }, 1500000],
    ["de", { style: "unit", unit: "kilometer", unitDisplay: "long" }, 1.5],
    ["en", { style: "unit", unit: "percent" }, 0.25],
    ["en-US", { style: "currency", currency: "USD", currencyDisplay: "name" }, 1234.5],
    ["en", { signDisplay: "always" }, 42],
    ["de", { notation: "compact" }, 123456],
]) {
    const f = NF(l, o);
    eq(joinParts(f.formatToParts(x)), f.format(x),
       "parts join " + l + " " + JSON.stringify(o));
}

/* validation for the new options */
throwsName(() => NF("en", { notation: "bogus" }), "RangeError", "invalid notation");
throwsName(() => NF("en", { signDisplay: "bogus" }), "RangeError", "invalid signDisplay");
throwsName(() => NF("en", { compactDisplay: "bogus" }), "RangeError", "invalid compactDisplay");
throwsName(() => NF("en", { style: "unit", unit: "bogus" }), "RangeError", "invalid unit");
throwsName(() => NF("en", { style: "unit" }), "TypeError", "missing unit");
throwsName(() => NF("en", { style: "unit", unit: "meter", unitDisplay: "bogus" }), "RangeError", "invalid unitDisplay");

console.log("test_intl_numberformat OK");
