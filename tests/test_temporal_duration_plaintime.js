/* Temporal.Duration + Temporal.PlainTime differential test (native C port).
   Runs under node v26.4.0 and mbjs. Documented per-runtime differences:
   - node lacks Duration.prototype.negate and Duration.prototype.equals;
     mbjs implements them.
   - calendar-unit conversions that need relativeTo (e.g. P1M -> days):
     node computes them from relativeTo; mbjs throws RangeError until
     Temporal.PlainDate lands (phase 3). Without relativeTo both throw.
   node's Duration constructor rejects a single string argument (RangeError);
   mbjs matches node. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(String(a)) + " !== " + JSON.stringify(String(b)));
}
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name : "no throw"));
}
const IS_NODE = typeof process !== "undefined" && process.versions && process.versions.node;
const D = Temporal.Duration;
const T = Temporal.PlainTime;

/* ---- Duration: constructor / validation ---- */
eq(new D().toString(), "PT0S", "ctor default");
eq(new D(1, 2, 3, 4, 5, 6, 7, 8, 9, 10).toString(), "P1Y2M3W4DT5H6M7.00800901S", "ctor fields");
eq(new D(1, 2, 3, 4, 5, 6, 7, 8, 9, 10).nanoseconds, 10, "ctor ns");
eq(new D(undefined).seconds, 0, "ctor undefined field");
eq(new D(-0).sign, 0, "ctor negative zero sign");
eq(new D(-1, -2).sign, -1, "ctor sign");
throwsName(() => new D(1.5), "RangeError", "ctor fraction");
throwsName(() => new D(NaN), "RangeError", "ctor NaN");
throwsName(() => new D(Infinity), "RangeError", "ctor infinity");
throwsName(() => new D(1, -2), "RangeError", "ctor mixed sign");
throwsName(() => new D(4294967296), "RangeError", "ctor years 2^32");
eq(new D(4294967295).years, 4294967295, "ctor years 2^32-1");
throwsName(() => new D("PT1S"), "RangeError", "ctor string arg");

/* ---- Duration: fields / sign / blank ---- */
const full = D.from("P1Y2M3W4DT5H6M7.00800901S");
eq(full.years, 1, "years");
eq(full.months, 2, "months");
eq(full.weeks, 3, "weeks");
eq(full.days, 4, "days");
eq(full.hours, 5, "hours");
eq(full.minutes, 6, "minutes");
eq(full.seconds, 7, "seconds");
eq(full.milliseconds, 8, "milliseconds");
eq(full.microseconds, 9, "microseconds");
eq(full.nanoseconds, 10, "nanoseconds");
eq(new D().blank, true, "blank");
eq(D.from("PT1S").blank, false, "not blank");
eq(full.sign, 1, "sign positive");
eq(D.from("-PT1S").sign, -1, "sign negative");

/* ---- Duration: toString ---- */
eq(D.from("PT1S").toString(), "PT1S", "toString second");
eq(D.from("-PT1.5S").toString(), "-PT1.5S", "toString negative");
eq(D.from("PT1.5S").toString({ fractionalSecondDigits: 3 }), "PT1.500S", "toString fsd 3");
eq(D.from("PT1.5S").toString({ fractionalSecondDigits: 0 }), "PT1S", "toString fsd 0 trunc");
eq(D.from("PT1.5S").toString({ fractionalSecondDigits: 0, roundingMode: "halfExpand" }), "PT2S", "toString fsd 0 halfExpand");
eq(D.from("PT1.5S").toString({ smallestUnit: "millisecond" }), "PT1.500S", "toString smallest ms");
eq(D.from("PT1.5S").toString({ smallestUnit: "second" }).length, 4, "toString smallest second");
eq(D.from("PT1S").toString({ fractionalSecondDigits: "auto" }), "PT1S", "toString fsd auto");
throwsName(() => D.from("PT90M").toString({ smallestUnit: "hour" }), "RangeError", "toString hour");
throwsName(() => D.from("PT90M").toString({ smallestUnit: "minute" }), "RangeError", "toString minute");
throwsName(() => D.from("PT1S").toString({ fractionalSecondDigits: -1 }), "RangeError", "toString fsd -1");
eq(JSON.stringify(D.from("PT1S")), "\"PT1S\"", "toJSON");
eq(D.from("PT1S")[Symbol.toStringTag], "Temporal.Duration", "toStringTag");
throwsName(() => D.from("PT1S").valueOf(), "TypeError", "valueOf");

/* ---- Duration: with ---- */
eq(D.from("PT1H").with({ minutes: 30 }).toString(), "PT1H30M", "with minutes");
eq(D.from("PT1H").with({ days: 1 }).toString(), "P1DT1H", "with days");
eq(D.from("P1Y").with({ years: 2 }).toString(), "P2Y", "with years");
eq(D.from("-PT1H").with({ minutes: -30 }).toString(), "-PT1H30M", "with same sign");
throwsName(() => D.from("PT1H").with({}), "TypeError", "with empty");
throwsName(() => D.from("PT1H").with({ minutes: 1.5 }), "RangeError", "with fraction");
throwsName(() => D.from("PT1H").with({ minutes: NaN }), "RangeError", "with NaN");
throwsName(() => D.from("PT1H").with({ minutes: -30 }), "RangeError", "with mixed sign");
throwsName(() => D.from("PT1H").with("PT2H"), "TypeError", "with string");
throwsName(() => D.from("PT1H").with(null), "TypeError", "with null");

/* ---- Duration: negate / abs / equals ---- */
eq(D.from("-P1DT1H").abs().toString(), "P1DT1H", "abs");
if (IS_NODE) {
    throwsName(() => D.from("PT1S").negate(), "TypeError", "node lacks negate");
    throwsName(() => D.from("PT1S").equals("PT1S"), "TypeError", "node lacks equals");
} else {
    eq(D.from("PT1S").negate().toString(), "-PT1S", "negate");
    eq(D.from("-P1DT1H").negate().toString(), "P1DT1H", "negate calendar");
    eq(D.from("PT1S").equals("PT1S"), true, "equals");
    eq(D.from("PT1S").equals("PT2S"), false, "equals false");
}

/* ---- Duration: add / subtract ---- */
eq(D.from("PT1H").add("PT30M").toString(), "PT1H30M", "add");
eq(D.from("PT1H").add("PT90M").toString(), "PT2H30M", "add balance");
eq(D.from("P1D").add("PT25H").toString(), "P2DT1H", "add day carry");
eq(D.from("PT1H").add("PT30M", { largestUnit: "minute" }).toString(), "PT1H30M", "add largest minute");
eq(D.from("P1D").add("PT1H", { largestUnit: "hour" }).toString(), "P1DT1H", "add largest hour");
eq(D.from("PT1H").add("PT30M", { largestUnit: "second" }).toString(), "PT1H30M", "add largest second");
eq(D.from("PT1H").add("-PT2H").toString(), "-PT1H", "add negative result");
eq(D.from("PT1H").subtract("PT2H").toString(), "-PT1H", "subtract negative result");
eq(D.from("PT1H").add(new D()).toString(), "PT1H", "add zero");
eq(D.from("PT1H").add("PT30S").toString(), "PT1H30S", "add gap");
eq(D.from("PT1H").add("PT30M", undefined).toString(), "PT1H30M", "add undefined options");
eq(D.from("PT1H").subtract({ minutes: 30 }).toString(), "PT30M", "subtract bag");
throwsName(() => D.from("P1M").add("P1D"), "RangeError", "add calendar+day");
throwsName(() => D.from("P1M").add("P1M"), "RangeError", "add calendar+calendar");

/* ---- Duration: round ---- */
eq(D.from("PT1.5S").round({ smallestUnit: "second" }).toString(), "PT2S", "round second");
eq(D.from("PT90.5S").round({ smallestUnit: "minute" }).toString(), "PT2M", "round minute");
eq(D.from("PT90.5S").round({ smallestUnit: "minute", roundingMode: "trunc" }).toString(), "PT1M", "round minute trunc");
eq(D.from("PT3.7S").round({ smallestUnit: "second", roundingIncrement: 2 }).toString(), "PT4S", "round increment");
eq(D.from("PT90S").round({ largestUnit: "minute" }).toString(), "PT1M30S", "round largest minute");
eq(D.from("PT90M").round({ largestUnit: "hour" }).toString(), "PT1H30M", "round largest hour");
eq(D.from("PT25H").round({ smallestUnit: "day" }).toString(), "P1D", "round day from hours");
eq(D.from("PT25H").round({ largestUnit: "day" }).toString(), "P1DT1H", "round largest day");
eq(D.from("P1DT1H").round({ smallestUnit: "hour" }).toString(), "P1DT1H", "round keeps day");
eq(D.from("P2D").round({ smallestUnit: "day", roundingIncrement: 2 }).toString(), "P2D", "round day increment");
eq(D.from("P3D").round({ smallestUnit: "day", roundingIncrement: 1.5 }).toString(), "P3D", "round day increment trunc");
eq(D.from("PT90S").round({ smallestUnit: "minute", largestUnit: "minute" }).toString(), "PT2M", "round both units");
eq(D.from("PT40M").round({ smallestUnit: "minute", roundingIncrement: 30 }).toString(), "PT30M", "round inc 30");
eq(D.from("-PT1.5S").round({ smallestUnit: "second" }).toString(), "-PT2S", "round halfExpand neg");
eq(D.from("-PT1.5S").round({ smallestUnit: "second", roundingMode: "ceil" }).toString(), "-PT1S", "round ceil neg");
eq(D.from("-PT1.5S").round({ smallestUnit: "second", roundingMode: "floor" }).toString(), "-PT2S", "round floor neg");
eq(D.from("-PT1.5S").round({ smallestUnit: "second", roundingMode: "expand" }).toString(), "-PT2S", "round expand neg");
throwsName(() => D.from("PT1.5S").round(), "TypeError", "round no options");
throwsName(() => D.from("PT1.5S").round({}), "RangeError", "round empty options");
throwsName(() => D.from("PT90S").round({ smallestUnit: "minute", largestUnit: "second" }), "RangeError", "round smallest > largest");
throwsName(() => D.from("PT25H").round({ smallestUnit: "hour", roundingIncrement: 24 }), "RangeError", "round hour inc 24");
throwsName(() => D.from("PT40M").round({ smallestUnit: "minute", roundingIncrement: 60 }), "RangeError", "round minute inc 60");
throwsName(() => D.from("PT40M").round({ smallestUnit: "minute", roundingIncrement: 7 }), "RangeError", "round minute inc 7");
throwsName(() => D.from("P1YT1H").round({ smallestUnit: "hour" }), "RangeError", "round calendar no relativeTo");

/* ---- Duration: total ---- */
eq(D.from("PT90M").total({ unit: "hour" }), 1.5, "total hour");
eq(D.from("PT1H30M").total({ unit: "hour" }), 1.5, "total hour 2");
eq(D.from("P1DT1H").total({ unit: "hour" }), 25, "total day as 24h");
eq(D.from("PT25H").total({ unit: "day" }), 25 / 24, "total day from hours");
eq(D.from("PT1.5S").total({ unit: "millisecond" }), 1500, "total ms");
eq(D.from("PT0.000000001S").total({ unit: "nanosecond" }), 1, "total ns");
eq(D.from("-PT90M").total({ unit: "hour" }), -1.5, "total negative");
eq(D.from("-PT90M").total({ unit: "minute" }), -90, "total negative minute");
throwsName(() => D.from("PT1H").total(), "TypeError", "total no unit");
throwsName(() => D.from("PT1H").total({ unit: "auto" }), "RangeError", "total auto");
throwsName(() => D.from("P1M").total({ unit: "day" }), "RangeError", "total month to day");
throwsName(() => D.from("P1Y").total({ unit: "hour" }), "RangeError", "total year to hour");
throwsName(() => D.from("P1Y").total({ unit: "year" }), "RangeError", "total year to year");
throwsName(() => D.from("P2W").total({ unit: "week" }), "RangeError", "total week to week");

/* ---- Duration: relativeTo ---- */
eq(D.from("P1M").total({ unit: "day", relativeTo: "2020-01-01" }), 31, "total month rel");
eq(D.from("P1Y7M").round({ smallestUnit: "year", relativeTo: "2020-01-01" }).toString(), "P2Y", "round year rel");
eq(D.from("P14M").round({ largestUnit: "year", relativeTo: "2020-01-01" }).toString(), "P1Y2M", "round largest year rel");
eq(D.from("PT25H").round({ smallestUnit: "day", relativeTo: "2020-01-01" }).toString(), "P1D", "round day rel ignored");
eq(D.compare({ years: 1 }, { months: 12 }, { relativeTo: "2020-01-01" }), 0, "compare rel years months");
eq(D.compare({ months: 1 }, { days: 30 }, { relativeTo: "2020-01-01" }), 1, "compare rel month vs days");
eq(D.from("P40D").round({ smallestUnit: "month", relativeTo: "2020-01-01" }).toString(), "P1M", "round month rel");
eq(D.from("P15D").round({ smallestUnit: "month", relativeTo: "2020-01-01" }).toString(), "PT0S", "round month rel down");
eq(D.from("-P1M").total({ unit: "day", relativeTo: "2020-01-01" }), -31, "total negative month rel");
eq(D.from("P1Y").total({ unit: "day", relativeTo: "2020-01-01" }), 366, "total year day rel leap");

/* ---- Duration: compare / from ---- */
eq(D.compare("PT1S", "PT2S"), -1, "compare less");
eq(D.compare("PT2S", "PT1S"), 1, "compare greater");
eq(D.compare("PT1S", "PT1S"), 0, "compare equal");
eq(D.from("PT1S").toString(), "PT1S", "from string");
eq(D.from(D.from("PT2S")).seconds, 2, "from duration");
eq(D.from({ hours: 1, minutes: 30 }).toString(), "PT1H30M", "from bag");

/* ---- PlainTime: constructor ---- */
eq(new T().toString(), "00:00:00", "time ctor default");
eq(new T(12, 34, 56, 789, 123, 456).toString(), "12:34:56.789123456", "time ctor fields");
eq(new T(1.5).hour, 1, "time ctor truncates");
throwsName(() => new T(NaN), "RangeError", "time ctor NaN");
throwsName(() => new T(-1), "RangeError", "time ctor negative");
throwsName(() => new T(24), "RangeError", "time ctor hour 24");

/* ---- PlainTime: from ---- */
eq(T.from("12:34:56.123456789").toString(), "12:34:56.123456789", "time from string");
eq(T.from("2020-01-01T12:34").toString(), "12:34:00", "time from datetime");
eq(T.from("T12:34").toString(), "12:34:00", "time from T prefix");
eq(T.from("12:34:56,5").toString(), "12:34:56.5", "time from comma");
eq(T.from("23:59:60").toString(), "23:59:59", "time from leap second");
eq(T.from(new T(1, 2, 3)).toString(), "01:02:03", "time from time");
eq(T.from({ hour: 5, minute: 30 }).toString(), "05:30:00", "time from bag");
eq(T.from({ hour: 25 }).toString(), "23:00:00", "time from bag constrain default");
eq(T.from({ hour: 25 }, { overflow: "constrain" }).toString(), "23:00:00", "time from bag constrain");
throwsName(() => T.from({}), "TypeError", "time from empty bag");
throwsName(() => T.from("25:00"), "RangeError", "time from string hour 25");
throwsName(() => T.from("2020-01-01T12:34Z"), "RangeError", "time from datetime Z");

/* ---- PlainTime: with ---- */
eq(new T(1, 2, 3).with({ hour: 5 }).toString(), "05:02:03", "time with hour");
eq(new T(1, 2, 3).with({ hour: 99 }).toString(), "23:02:03", "time with constrain default");
eq(new T(1, 2, 3).with({ hour: 99 }, { overflow: "constrain" }).toString(), "23:02:03", "time with constrain");
throwsName(() => new T(1, 2, 3).with({}), "TypeError", "time with empty");

/* ---- PlainTime: arithmetic ---- */
eq(new T(23, 0, 0).add("PT2H").toString(), "01:00:00", "time add wraps");
eq(new T(1, 0, 0).add("-PT2H").toString(), "23:00:00", "time add negative wraps");
eq(new T(1, 0, 0).add("P1D").toString(), "01:00:00", "time add ignores date");
eq(new T(1, 0, 0).subtract({ minutes: 30 }).toString(), "00:30:00", "time subtract bag");

/* ---- PlainTime: until / since ---- */
eq(new T(1, 0, 0).until(new T(2, 30)).toString(), "PT1H30M", "time until");
eq(new T(1, 0, 0).until(new T(2, 30), { largestUnit: "minute" }).toString(), "PT90M", "time until largest minute");
eq(new T(2, 30).until(new T(1, 0)).toString(), "-PT1H30M", "time until negative");
eq(new T(0, 0, 0).until(new T(0, 0, 30), { smallestUnit: "minute" }).toString(), "PT0S", "time until smallest minute");
throwsName(() => new T(1, 0, 0).until(new T(2, 30), { largestUnit: "day" }), "RangeError", "time until largest day");

/* ---- PlainTime: round ---- */
eq(new T(12, 34, 56, 789, 123, 456).round({ smallestUnit: "second" }).toString(), "12:34:57", "time round second");
eq(new T(12, 34, 56).round({ smallestUnit: "minute", roundingIncrement: 15 }).toString(), "12:30:00", "time round inc 15");
eq(new T(12, 34, 30).round({ smallestUnit: "minute", roundingMode: "ceil" }).toString(), "12:35:00", "time round ceil");
throwsName(() => new T().round(), "TypeError", "time round no options");

/* ---- PlainTime: misc ---- */
eq(T.compare("12:00", "13:00"), -1, "time compare");
eq(new T(1, 2, 3).equals("01:02:03"), true, "time equals");
eq(new T(1, 2, 3, 4, 5, 6).toString({ smallestUnit: "millisecond" }), "01:02:03.004", "time toString smallest ms");
eq(new T(1, 2, 3, 400).toString({ fractionalSecondDigits: 2 }), "01:02:03.40", "time toString fsd 2");
eq(new T(1, 2, 3, 4, 5, 6).toString({ fractionalSecondDigits: 9 }), "01:02:03.004005006", "time toString fsd 9");
eq(JSON.stringify(new T(1, 2, 3)), "\"01:02:03\"", "time toJSON");
eq(new T()[Symbol.toStringTag], "Temporal.PlainTime", "time toStringTag");
throwsName(() => new T().valueOf(), "TypeError", "time valueOf");
