/* Temporal.Instant differential test (native C port, phase 1).
   Documented deviation, asserted per-runtime:
   - strings with more than 9 fractional-second digits: node silently
     drops the whole fraction (returns whole seconds); the native parser
     and the boot-prelude polyfill reject them with RangeError. */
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
const I = Temporal.Instant;
const ns = s => I.from(s).epochNanoseconds;

eq(new I(0n).toString(), "1970-01-01T00:00:00Z", "epoch");
eq(new I(1n).toString(), "1970-01-01T00:00:00.000000001Z", "1ns");
eq(new I(1000n).toString(), "1970-01-01T00:00:00.000001Z", "1us");
eq(new I(1000000n).toString(), "1970-01-01T00:00:00.001Z", "1ms");
eq(new I(-1n).toString(), "1969-12-31T23:59:59.999999999Z", "1ns before epoch");
eq(new I(8640000000000000000000n).toString(), "+275760-09-13T00:00:00Z", "max");
eq(new I(-8640000000000000000000n).toString(), "-271821-04-20T00:00:00Z", "min");
throwsName(() => new I(8640000000000000000001n), "RangeError", "max+1");
throwsName(() => new I(-8640000000000000000001n), "RangeError", "min-1");
throwsName(() => new I(0), "TypeError", "ctor number");
throwsName(() => new I(), "TypeError", "ctor undefined");
throwsName(() => I(0n), "TypeError", "ctor without new");

eq(new I(1n).epochMilliseconds, 0, "ms floor");
eq(new I(-1n).epochMilliseconds, -1, "ms floor neg");
eq(new I(-1000000001n).epochMilliseconds, -1001, "ms floor neg 2");
eq(new I(1999999n).epochMilliseconds, 1, "ms floor pos");
eq(typeof new I(1n).epochNanoseconds, "bigint", "epochNanoseconds type");
eq(new I(1n).epochNanoseconds, 1n, "epochNanoseconds value");
eq(new I(0n) instanceof I, true, "instanceof");
eq(Object.getPrototypeOf(new I(0n)), I.prototype, "proto");
eq(Object.prototype.toString.call(new I(0n)), "[object Temporal.Instant]", "toStringTag call");
eq(new I(0n)[Symbol.toStringTag], "Temporal.Instant", "toStringTag");
throwsName(() => Object.getOwnPropertyDescriptor(I.prototype, "epochNanoseconds").get.call({}), "TypeError", "getter brand");

eq(ns("1970-01-01T00:00:00Z"), 0n, "from Z");
eq(ns("2020-02-29T23:59:59.123456789+05:30"), 1583000999123456789n, "from offset");
eq(ns("2020-02-29t23:59:59z"), 1583020799000000000n, "from lowercase");
eq(ns("2020-02-29 23:59:59Z"), 1583020799000000000n, "from space sep");
eq(ns("20200229T235959Z"), 1583020799000000000n, "from basic");
eq(ns("+002020-02-29T23:59:59Z"), 1583020799000000000n, "from expanded year");
eq(ns("-000001-01-01T00:00:00Z"), -62198755200000000000n, "from expanded neg year");
eq(ns("0000-01-01T00:00:00Z"), -62167219200000000000n, "from year 0");
eq(ns("2016-12-31T23:59:60Z"), 1483228799000000000n, "leap second clamps");
eq(ns("2020-02-29T23:59:59+0530"), 1583000999000000000n, "offset basic");
eq(ns("2020-02-29T23:59:59+05"), 1583002799000000000n, "offset hour only");
eq(ns("2020-02-29T23:59:59+05:30:15"), 1583000984000000000n, "offset seconds");
eq(ns("2020-02-29T23:59:59-00:00"), 1583020799000000000n, "offset -00:00 is UTC");
eq(ns("2020-02-29T23:59:59,5Z"), 1583020799500000000n, "comma fraction");
eq(ns("2020-01-01T00:00:00Z[UTC]"), 1577836800000000000n, "tz annotation ignored");
eq(ns("2020-01-01T00:00:00Z[u-ca=iso8601]"), 1577836800000000000n, "calendar annotation ignored");
throwsName(() => I.from("2020-02-29T23:59:59"), "RangeError", "from no offset");
throwsName(() => I.from("2020-02-29"), "RangeError", "from date only");
throwsName(() => I.from("2020-01-01T00"), "RangeError", "from time no offset");
throwsName(() => I.from("2020-01-01Z"), "RangeError", "from date Z");
throwsName(() => I.from("2020-13-01T00:00:00Z"), "RangeError", "month 13");
throwsName(() => I.from("2020-01-32T00:00:00Z"), "RangeError", "day 32");
throwsName(() => I.from("2020-02-30T00:00:00Z"), "RangeError", "feb 30");
throwsName(() => I.from("2020-01-01T24:00:00Z"), "RangeError", "hour 24");
throwsName(() => I.from("2020-01-01T00:60:00Z"), "RangeError", "minute 60");
throwsName(() => I.from("2020-01-01T00:00:61Z"), "RangeError", "second 61");
throwsName(() => I.from("2020-01-01T00:00:00+24:00"), "RangeError", "offset 24");
throwsName(() => I.from("2020-01-01T00:00:00+00:61"), "RangeError", "offset minute 61");
throwsName(() => I.from("100-01-01T00:00:00Z"), "RangeError", "3 digit year");
throwsName(() => I.from("002020-02-29T23:59:59Z"), "RangeError", "unsigned 6 digit year");
throwsName(() => I.from("+02020-01-01T00:00:00Z"), "RangeError", "signed 5 digit year");
throwsName(() => I.from(" 2020-01-01T00:00:00Z"), "RangeError", "leading space");
throwsName(() => I.from("2020-01-01T00:00:00Z "), "RangeError", "trailing space");
throwsName(() => I.from("2020-01-01T00:00:00Z+01:00"), "RangeError", "Z plus offset");
throwsName(() => I.from("2020-0101T00:00:00Z"), "RangeError", "mixed date sep");
throwsName(() => I.from("2020-01-01T05:3015Z"), "RangeError", "mixed time sep");
throwsName(() => I.from("2020-01-01T00:00:00.Z"), "RangeError", "empty fraction");
if (IS_NODE) {
    eq(ns("2020-01-01T00:00:00.1234567891Z"), 1577836800000000000n, "node drops >9 digit fraction");
} else {
    throwsName(() => I.from("2020-01-01T00:00:00.1234567891Z"), "RangeError", "native rejects >9 digit fraction");
}
eq(I.from(new I(5n)).epochNanoseconds, 5n, "from instant");
eq(I.from(new String("1970-01-01T00:00:00Z")).epochNanoseconds, 0n, "from String object");
throwsName(() => I.from(5), "TypeError", "from number");
throwsName(() => I.from(null), "TypeError", "from null");
throwsName(() => I.from(undefined), "TypeError", "from undefined");
throwsName(() => I.from({}), "RangeError", "from plain object");
throwsName(() => I.from("P0D"), "RangeError", "from duration string");

eq(I.fromEpochMilliseconds(1500).epochNanoseconds, 1500000000n, "fromEpochMilliseconds");
eq(I.fromEpochMilliseconds("1500").epochNanoseconds, 1500000000n, "fromEpochMilliseconds string");
eq(I.fromEpochMilliseconds(-1500).epochNanoseconds, -1500000000n, "fromEpochMilliseconds neg");
eq(I.fromEpochMilliseconds(8640000000000000).epochNanoseconds, 8640000000000000000000n, "fromEpochMilliseconds max");
throwsName(() => I.fromEpochMilliseconds(8640000000000001), "RangeError", "fromEpochMilliseconds over");
throwsName(() => I.fromEpochMilliseconds(1.5), "RangeError", "fromEpochMilliseconds fraction");
throwsName(() => I.fromEpochMilliseconds(-1500.5), "RangeError", "fromEpochMilliseconds neg fraction");
eq(I.fromEpochNanoseconds(5n).epochNanoseconds, 5n, "fromEpochNanoseconds");
throwsName(() => I.fromEpochNanoseconds(5), "TypeError", "fromEpochNanoseconds number");
throwsName(() => I.fromEpochNanoseconds(8640000000000000000001n), "RangeError", "fromEpochNanoseconds over");

eq(I.compare(new I(2n), new I(1n)), 1, "compare gt");
eq(I.compare(new I(1n), new I(1n)), 0, "compare eq");
eq(I.compare(new I(1n), new I(2n)), -1, "compare lt");
eq(I.compare("1970-01-01T00:00:02Z", "1970-01-01T00:00:01Z"), 1, "compare strings");
throwsName(() => I.compare(new I(1n)), "TypeError", "compare missing");
throwsName(() => I.compare(1, new I(1n)), "TypeError", "compare number");
eq(new I(1n).equals(new I(1n)), true, "equals same");
eq(new I(1n).equals(new I(2n)), false, "equals diff");
eq(new I(1n).equals("1970-01-01T00:00:00.000000001Z"), true, "equals string");
throwsName(() => new I(0n).equals(5), "TypeError", "equals number");
throwsName(() => +new I(0n), "TypeError", "valueOf");

eq(new I(0n).add("PT1H30M").toString(), "1970-01-01T01:30:00Z", "add string");
eq(new I(0n).add({ hours: 1, minutes: 30 }).toString(), "1970-01-01T01:30:00Z", "add object");
eq(new I(0n).add(new Temporal.Duration(0, 0, 0, 0, 1, 30)).toString(), "1970-01-01T01:30:00Z", "add duration");
eq(new I(0n).add("-PT1S").toString(), "1969-12-31T23:59:59Z", "add negative string");
eq(new I(0n).add("PT1.5S").toString(), "1970-01-01T00:00:01.5Z", "add fraction string");
eq(new I(0n).add("PT0.000000001S").toString(), "1970-01-01T00:00:00.000000001Z", "add ns string");
eq(new I(0n).add({ hours: -1, minutes: -30 }).toString(), "1969-12-31T22:30:00Z", "add negative fields");
eq(new I(0n).add({ hours: 0, minutes: -30 }).toString(), "1969-12-31T23:30:00Z", "add zero plus negative");
eq(new I(0n).add({ years: 0, days: 0, hours: 1 }).toString(), "1970-01-01T01:00:00Z", "add zero date fields");
eq(new I(0n).add("P0D").toString(), "1970-01-01T00:00:00Z", "add P0D");
eq(new I(1000000000n).subtract("PT1S").toString(), "1970-01-01T00:00:00Z", "subtract");
eq(new I(8640000000000000000000n).add("PT0S").toString(), "+275760-09-13T00:00:00Z", "add zero at max");
throwsName(() => new I(8640000000000000000000n).add("PT1S"), "RangeError", "add overflow");
throwsName(() => new I(-8640000000000000000000n).subtract("PT1S"), "RangeError", "subtract underflow");
throwsName(() => new I(0n).add("P1D"), "RangeError", "add day");
throwsName(() => new I(0n).add("P1W"), "RangeError", "add week");
throwsName(() => new I(0n).add({ days: 1 }), "RangeError", "add days object");
throwsName(() => new I(0n).add({ seconds: 1.5 }), "RangeError", "add fractional field");
throwsName(() => new I(0n).add({ hour: 1 }), "TypeError", "add singular field");
throwsName(() => new I(0n).add({ hours: 1, minutes: -90 }), "RangeError", "add mixed signs");
throwsName(() => new I(0n).add({ hours: 1e10 }), "RangeError", "add out of range");
throwsName(() => new I(0n).add(5), "TypeError", "add number");
throwsName(() => new I(0n).add(undefined), "TypeError", "add undefined");
throwsName(() => new I(0n).add(null), "TypeError", "add null");
eq(new I(0n).add({ hours: 1e9 }).toString(), "+116049-06-16T16:00:00Z", "add 1e9 hours");

eq(new I(0n).until(new I(1500000000n)).toString(), "PT1.5S", "until default");
eq(new I(0n).until(new I(61000000000n)).toString(), "PT61S", "until default 61s");
eq(new I(0n).until(new I(61000000000n), { largestUnit: "minute" }).toString(), "PT1M1S", "until largest minute");
eq(new I(0n).until(new I(3661500000000n), { largestUnit: "hour" }).toString(), "PT1H1M1.5S", "until largest hour");
eq(new I(61000000000n).until(new I(0n)).toString(), "-PT61S", "until negative");
eq(new I(0n).until("1970-01-01T00:00:01.5Z").toString(), "PT1.5S", "until string");
eq(new I(1500000000n).since(new I(0n)).toString(), "PT1.5S", "since");
eq(new I(0n).since(new I(1500000000n)).toString(), "-PT1.5S", "since negative");
eq(new I(0n).since(new I(-1500000000n)).toString(), "PT1.5S", "since negative other");
eq(new I(0n).until(new I(1n), {}).toString(), "PT0.000000001S", "until empty options");
throwsName(() => new I(0n).until(new I(1n), null), "TypeError", "until null options");
throwsName(() => new I(0n).until(new I(86400000000000n), { largestUnit: "day" }), "RangeError", "until day");
throwsName(() => new I(0n).until(new I(1n), { smallestUnit: "year" }), "RangeError", "until year");
throwsName(() => new I(0n).until(new I(1n), { smallestUnit: "auto" }), "RangeError", "until auto");
eq(new I(0n).until(new I(3700000000n), { smallestUnit: "minutes" }).toString(), "PT0S", "until plural unit");
throwsName(() => new I(0n).until(new I(3700000000n), { largestUnit: "minute", smallestUnit: "hour" }), "RangeError", "until smallest > largest");
eq(new I(0n).until(new I(90n), { smallestUnit: "minute" }).toString(), "PT0S", "until trunc minute");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "halfExpand" }).toString(), "PT2M", "until halfExpand");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "halfEven" }).toString(), "PT2M", "until halfEven");
eq(new I(0n).until(new I(1500000000n), { smallestUnit: "minute", roundingMode: "halfEven" }).toString(), "PT0S", "until halfEven down");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "halfTrunc" }).toString(), "PT1M", "until halfTrunc");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "ceil" }).toString(), "PT2M", "until ceil");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "floor" }).toString(), "PT1M", "until floor");
eq(new I(0n).until(new I(90000000000n), { smallestUnit: "minute", roundingMode: "expand" }).toString(), "PT2M", "until expand");
eq(new I(0n).until(new I(-90000000000n), { smallestUnit: "minute", roundingMode: "halfExpand" }).toString(), "-PT2M", "until neg halfExpand");
eq(new I(0n).until(new I(3700000000n), { smallestUnit: "second", roundingIncrement: 2 }).toString(), "PT2S", "until increment 2s");
eq(new I(0n).until(new I(130000000000n), { smallestUnit: "minute", roundingIncrement: 2 }).toString(), "PT2M", "until increment 2min");
eq(new I(0n).until(new I(3600000000000n), { smallestUnit: "minute", roundingIncrement: 30 }).toString(), "PT60M", "until increment 30min");
throwsName(() => new I(0n).until(new I(1n), { smallestUnit: "hour", roundingIncrement: 24 }), "RangeError", "until hour inc 24");
throwsName(() => new I(0n).until(new I(1n), { smallestUnit: "second", roundingIncrement: 24 }), "RangeError", "until second inc non-divisor");
eq(new I(0n).until(new I(1500000n), { largestUnit: "millisecond" }).toString(), "PT0.0015S", "until largest ms");
eq(new I(0n).until(new I(1500n), { largestUnit: "nanosecond" }).toString(), "PT0.0000015S", "until largest ns");
eq(new I(0n).until(new I(1500000n), { smallestUnit: "millisecond" }).toString(), "PT0.001S", "until smallest ms");
eq(new I(0n).until(new I(3661500000000n), { smallestUnit: "hour" }).toString(), "PT1H", "until smallest hour");

eq(new I(1500000000n).toString({ fractionalSecondDigits: 0 }), "1970-01-01T00:00:01Z", "fsd 0 trunc");
eq(new I(1500000000n).toString({ fractionalSecondDigits: 1 }), "1970-01-01T00:00:01.5Z", "fsd 1");
eq(new I(1555000000n).toString({ fractionalSecondDigits: 2 }), "1970-01-01T00:00:01.55Z", "fsd 2 trunc");
eq(new I(123456789n).toString({ fractionalSecondDigits: 4 }), "1970-01-01T00:00:00.1234Z", "fsd 4");
eq(new I(123456789n).toString({ fractionalSecondDigits: 7 }), "1970-01-01T00:00:00.1234567Z", "fsd 7");
eq(new I(123456789n).toString({ fractionalSecondDigits: 9 }), "1970-01-01T00:00:00.123456789Z", "fsd 9");
eq(new I(0n).toString({ fractionalSecondDigits: 9 }), "1970-01-01T00:00:00.000000000Z", "fsd 9 zero");
eq(new I(1500000000n).toString({ fractionalSecondDigits: "auto" }), "1970-01-01T00:00:01.5Z", "fsd auto");
eq(new I(61000000000n).toString({ smallestUnit: "minute" }), "1970-01-01T00:01Z", "smallest minute");
eq(new I(61000000000n).toString({ smallestUnit: "minute", roundingIncrement: 2 }), "1970-01-01T00:01Z", "toString ignores increment");
throwsName(() => new I(0n).toString({ smallestUnit: "hour" }), "RangeError", "toString hour");
throwsName(() => new I(0n).toString({ fractionalSecondDigits: 10 }), "RangeError", "fsd 10");
throwsName(() => new I(0n).toString({ fractionalSecondDigits: -1 }), "RangeError", "fsd -1");
throwsName(() => new I(0n).toString({ fractionalSecondDigits: "3" }), "RangeError", "fsd string");
throwsName(() => new I(0n).toString(null), "TypeError", "toString null");
for (const [m, p15, p25, pn15] of [
    ["ceil", "02", "03", "59"],
    ["floor", "01", "02", "58"],
    ["expand", "02", "03", "59"],
    ["trunc", "01", "02", "58"],
    ["halfCeil", "02", "03", "59"],
    ["halfFloor", "01", "02", "58"],
    ["halfExpand", "02", "03", "59"],
    ["halfTrunc", "01", "02", "58"],
    ["halfEven", "02", "02", "58"],
]) {
    eq(new I(1500000000n).toString({ smallestUnit: "second", roundingMode: m }),
       "1970-01-01T00:00:" + p15 + "Z", "toString 1.5s " + m);
    eq(new I(2500000000n).toString({ smallestUnit: "second", roundingMode: m }),
       "1970-01-01T00:00:" + p25 + "Z", "toString 2.5s " + m);
    eq(new I(-1500000000n).toString({ smallestUnit: "second", roundingMode: m }),
       "1969-12-31T23:59:" + pn15 + "Z", "toString -1.5s " + m);
}
eq(new I(0n).toJSON(), "1970-01-01T00:00:00Z", "toJSON");

const now = Temporal.Now.instant();
eq(now instanceof I, true, "now instanceof");
eq(typeof now.epochNanoseconds, "bigint", "now bigint");
eq(now.epochNanoseconds > I.from("2020-01-01T00:00:00Z").epochNanoseconds, true, "now after 2020");
eq(now.epochNanoseconds < I.from("2100-01-01T00:00:00Z").epochNanoseconds, true, "now before 2100");

if (!IS_NODE) console.log("test_temporal_instant: ok");
