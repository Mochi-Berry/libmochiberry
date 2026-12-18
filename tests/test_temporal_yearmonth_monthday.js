/* Temporal.PlainYearMonth + Temporal.PlainMonthDay differential test (native C port).
   Runs under node v26.4.0 and mbjs. Documented per-runtime differences:
   - ISO calendar only: a non-"iso8601" calendar argument is accepted by node
     but throws RangeError in mbjs until multi-calendar support (phase 6). */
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
const PYM = Temporal.PlainYearMonth;
const PMD = Temporal.PlainMonthDay;
const PD = Temporal.PlainDate;
const PDT = Temporal.PlainDateTime;
const S = (x) => x.toString({ calendarName: "always" });

/* ---- PlainYearMonth: constructor ---- */
eq(new PYM(2020, 1).toString(), "2020-01", "ym ctor");
eq(new PYM(0, 1).toString(), "0000-01", "ym ctor year 0");
eq(new PYM(-1, 2).toString(), "-000001-02", "ym ctor negative year");
eq(new PYM(12020, 1).toString(), "+012020-01", "ym ctor 5-digit year");
eq(new PYM(2020, 1.7).toString(), "2020-01", "ym ctor fraction truncates");
eq(new PYM(2020, 1, "iso8601", 5).toString(), "2020-01", "ym ctor refday");
eq(S(new PYM(2020, 1, "iso8601", 5)), "2020-01-05[u-ca=iso8601]", "ym ctor refday always");
if (IS_NODE) {
    eq(new PYM(2020, 1, "gregory").toString(), "2020-01-01[u-ca=gregory]", "node ctor gregory");
} else {
    throwsName(() => new PYM(2020, 1, "gregory"), "RangeError", "mbjs ctor gregory");
}
throwsName(() => PYM(2020, 1), "TypeError", "ym ctor no new");
throwsName(() => new PYM(2020, 0), "RangeError", "ym ctor month 0");
throwsName(() => new PYM(2020, 13), "RangeError", "ym ctor month 13");
throwsName(() => new PYM(2020, 1, "iso8601", 32), "RangeError", "ym ctor refday 32");

/* ---- PlainYearMonth: from ---- */
eq(PYM.from("2020-05").toString(), "2020-05", "ym from string");
eq(PYM.from("2020-05-06").toString(), "2020-05", "ym from date string");
eq(PYM.from("2020-05-06T01:02").toString(), "2020-05", "ym from datetime string");
eq(PYM.from("2020-05-06T01:02+05:00").toString(), "2020-05", "ym from offset");
throwsName(() => PYM.from("2020-05-06T01:02Z"), "RangeError", "ym from Z");
throwsName(() => PYM.from("2020-13"), "RangeError", "ym from bad month");
eq(PYM.from({ year: 2020, month: 5 }).toString(), "2020-05", "ym from bag");
eq(PYM.from({ year: 2020, monthCode: "M05" }).toString(), "2020-05", "ym from monthCode");
eq(PYM.from({ year: 2020, month: 5, day: 6 }).toString(), "2020-05", "ym from bag day ignored");
throwsName(() => PYM.from({ year: 2020 }), "TypeError", "ym from missing month");
throwsName(() => PYM.from({}), "TypeError", "ym from empty bag");
eq(S(PYM.from(new PYM(2020, 1, "iso8601", 5))), "2020-01-05[u-ca=iso8601]", "ym from copy keeps refday");
eq(PYM.from(new PD(2020, 5, 6)).toString(), "2020-05", "ym from PlainDate");
eq(PYM.from(new PDT(2020, 5, 6, 7)).toString(), "2020-05", "ym from PlainDateTime");
eq(PYM.from({ year: 2020, month: 13 }).toString(), "2020-12", "ym from default constrain");
throwsName(() => PYM.from({ year: 2020, month: 13 }, { overflow: "reject" }), "RangeError", "ym from reject");

/* ---- PlainYearMonth: with ---- */
eq(new PYM(2020, 1).with({ year: 2021 }).toString(), "2021-01", "ym with year");
eq(new PYM(2020, 1).with({ month: 2 }).toString(), "2020-02", "ym with month");
eq(new PYM(2020, 1).with({ monthCode: "M03" }).toString(), "2020-03", "ym with monthCode");
eq(S(new PYM(2020, 1, "iso8601", 31).with({ month: 2 })), "2020-02-01[u-ca=iso8601]", "ym with resets refday");
throwsName(() => new PYM(2020, 2).with({ day: 5 }), "TypeError", "ym with day");
throwsName(() => new PYM(2020, 1).with({}), "TypeError", "ym with empty");

/* ---- PlainYearMonth: getters ---- */
eq(new PYM(2020, 2).year, 2020, "ym year");
eq(new PYM(2020, 2).month, 2, "ym month");
eq(new PYM(2020, 2).monthCode, "M02", "ym monthCode");
eq(new PYM(2020, 2).daysInMonth, 29, "ym daysInMonth");
eq(new PYM(2021, 2).daysInMonth, 28, "ym daysInMonth non-leap");
eq(new PYM(2024, 2).daysInYear, 366, "ym daysInYear");
eq(new PYM(2021, 2).daysInYear, 365, "ym daysInYear non-leap");
eq(new PYM(2024, 2).monthsInYear, 12, "ym monthsInYear");
eq(new PYM(2024, 2).inLeapYear, true, "ym inLeapYear");
eq(new PYM(2021, 2).inLeapYear, false, "ym inLeapYear non-leap");
eq(new PYM(2024, 2).era, undefined, "ym era");
eq(new PYM(2024, 2).calendarId, "iso8601", "ym calendarId");

/* ---- PlainYearMonth: add / subtract ---- */
eq(new PYM(2020, 1).add({ months: 1 }).toString(), "2020-02", "ym add month");
eq(new PYM(2020, 1).subtract({ months: 1 }).toString(), "2019-12", "ym subtract month");
eq(new PYM(2020, 1, "iso8601", 31).add({ days: 1 }).toString(), "2020-01", "ym add day from ref31");
eq(new PYM(2020, 1, "iso8601", 31).add({ days: 31 }).toString(), "2020-02", "ym add 31 days");
eq(new PYM(2020, 3, "iso8601", 31).subtract({ days: 31 }).toString(), "2020-02", "ym subtract 31 days");
eq(new PYM(2020, 1).add({ weeks: 5 }).toString(), "2020-02", "ym add weeks");
eq(new PYM(2020, 1).add({ months: 1, days: 1 }).toString(), "2020-02", "ym add months and days");
eq(new PYM(2020, 1).add({ hours: 24 }).toString(), "2020-01", "ym add 24h stays month");
eq(new PYM(2020, 1).add({ hours: 24 * 31 }).toString(), "2020-02", "ym add 31 days via hours");
throwsName(() => new PYM(2020, 3, "iso8601", 31).subtract({ months: 1 }, { overflow: "reject" }),
    "RangeError", "ym subtract reject ref31");
eq(new PYM(2020, 3, "iso8601", 31).subtract({ months: 1 }).toString(), "2020-02", "ym subtract ref31 constrain");

/* ---- PlainYearMonth: until / since ---- */
eq(new PYM(2020, 1).until(new PYM(2021, 3)).toString(), "P1Y2M", "ym until year");
eq(new PYM(2020, 1).until(new PYM(2021, 3), { largestUnit: "month" }).toString(), "P14M", "ym until month");
eq(new PYM(2021, 3).until(new PYM(2020, 1)).toString(), "-P1Y2M", "ym until negative");
eq(new PYM(2021, 3).since(new PYM(2020, 1)).toString(), "P1Y2M", "ym since");
eq(new PYM(2020, 7).until(new PYM(2021, 9), { smallestUnit: "year" }).toString(), "P1Y", "ym until round year");
eq(new PYM(2020, 7).until(new PYM(2021, 9), { smallestUnit: "year", roundingMode: "halfExpand" }).toString(),
    "P1Y", "ym until round year halfExpand");
eq(new PYM(2020, 1).until(new PYM(2022, 5), { smallestUnit: "month", roundingIncrement: 3 }).toString(),
    "P2Y3M", "ym until increment month");
eq(new PYM(2020, 1).until(new PYM(2021, 2), { smallestUnit: "year", roundingIncrement: 2 }).toString(),
    "PT0S", "ym until increment year");
throwsName(() => new PYM(2020, 1).until(new PYM(2020, 5), { largestUnit: "day" }),
    "RangeError", "ym until largest day");

/* ---- PlainYearMonth: equals / compare / output ---- */
eq(new PYM(2020, 1).equals(new PYM(2020, 1, "iso8601", 5)), false, "ym equals refday");
eq(new PYM(2020, 1).equals(new PYM(2020, 1)), true, "ym equals same");
eq(new PYM(2020, 1).equals("2020-02"), false, "ym equals string");
eq(PYM.compare("2020-01", new PYM(2020, 2)), -1, "ym compare");
eq(PYM.compare(new PYM(2020, 1, "iso8601", 31), new PYM(2020, 1)), 1, "ym compare refday");
eq(PYM.compare(new PYM(2020, 1), "2020-01"), 0, "ym compare equal");
throwsName(() => PYM.compare("2020-01"), "TypeError", "ym compare 1 arg");
eq(new PYM(2020, 1).toString({ calendarName: "always" }), "2020-01-01[u-ca=iso8601]", "ym toString always");
eq(new PYM(2020, 1).toString({ calendarName: "never" }), "2020-01", "ym toString never");
eq(new PYM(2020, 1).toString({ calendarName: "critical" }), "2020-01-01[!u-ca=iso8601]", "ym toString critical");
eq(JSON.stringify(new PYM(2020, 1)), "\"2020-01\"", "ym toJSON");
eq(new PYM(2020, 5).toPlainDate({ day: 15 }).toString(), "2020-05-15", "ym toPlainDate");
eq(new PYM(2020, 5).toPlainDate({ day: 32 }).toString(), "2020-05-31", "ym toPlainDate clamp");
throwsName(() => new PYM(2020, 5).toPlainDate({ day: 0 }), "RangeError", "ym toPlainDate day 0");
throwsName(() => new PYM(2020, 5).toPlainDate({}), "TypeError", "ym toPlainDate no day");
throwsName(() => new PYM(2020, 5).valueOf(), "TypeError", "ym valueOf");
eq(new PYM(2020, 5)[Symbol.toStringTag], "Temporal.PlainYearMonth", "ym toStringTag");

/* ---- PlainMonthDay: constructor ---- */
eq(new PMD(1, 1).toString(), "01-01", "md ctor");
eq(new PMD(2, 29).toString(), "02-29", "md ctor feb 29 (1972 leap)");
throwsName(() => new PMD(2, 30), "RangeError", "md ctor feb 30");
eq(new PMD(2, 29, "iso8601", 2020).toString(), "02-29", "md ctor refyear 2020");
eq(S(new PMD(2, 29, "iso8601", 2020)), "2020-02-29[u-ca=iso8601]", "md ctor refyear always");
throwsName(() => new PMD(2, 29, "iso8601", 2021), "RangeError", "md ctor feb 29 in 2021");
eq(new PMD(1.9, 2.9).toString(), "01-02", "md ctor fraction truncates");
if (IS_NODE) {
    eq(new PMD(1, 1, "gregory").toString(), "1972-01-01[u-ca=gregory]", "node md ctor gregory");
} else {
    throwsName(() => new PMD(1, 1, "gregory"), "RangeError", "mbjs md ctor gregory");
}
throwsName(() => PMD(1, 1), "TypeError", "md ctor no new");

/* ---- PlainMonthDay: from ---- */
eq(PMD.from("12-25").toString(), "12-25", "md from MM-DD");
eq(S(PMD.from("12-25")), "1972-12-25[u-ca=iso8601]", "md from MM-DD refyear");
eq(PMD.from("2020-02-29").toString(), "02-29", "md from full date");
eq(S(PMD.from("2020-02-29")), "1972-02-29[u-ca=iso8601]", "md from full normalizes refyear");
eq(PMD.from("2020-02-29T12:00").toString(), "02-29", "md from datetime");
throwsName(() => PMD.from("2020-02-29T12:00Z"), "RangeError", "md from Z");
throwsName(() => PMD.from("2021-02-29"), "RangeError", "md from feb 29 non-leap");
throwsName(() => PMD.from("02-30"), "RangeError", "md from feb 30");
throwsName(() => PMD.from("02"), "RangeError", "md from month only");
throwsName(() => PMD.from("2020-02"), "RangeError", "md from year-month only");
eq(PMD.from({ month: 5, day: 6 }).toString(), "05-06", "md from bag");
eq(PMD.from({ monthCode: "M05", day: 6 }).toString(), "05-06", "md from bag monthCode");
eq(S(PMD.from({ year: 2020, month: 2, day: 29 })), "1972-02-29[u-ca=iso8601]", "md from bag year validates");
eq(PMD.from({ month: 2, day: 40 }).toString(), "02-29", "md from bag constrain");
throwsName(() => PMD.from({ month: 2, day: 40 }, { overflow: "reject" }), "RangeError", "md from reject");
throwsName(() => PMD.from({ year: 2020 }), "TypeError", "md from year only");
throwsName(() => PMD.from({ monthCode: "M02" }), "TypeError", "md from no day");
eq(S(PMD.from(new PMD(3, 4, "iso8601", 2000))), "2000-03-04[u-ca=iso8601]", "md from copy keeps refyear");
eq(S(PMD.from(new PD(2020, 2, 29))), "1972-02-29[u-ca=iso8601]", "md from PlainDate");

/* ---- PlainMonthDay: with ---- */
eq(new PMD(5, 6).with({ day: 7 }).toString(), "05-07", "md with day");
eq(new PMD(5, 6).with({ month: 7 }).toString(), "07-06", "md with month");
eq(new PMD(5, 6).with({ monthCode: "M08" }).toString(), "08-06", "md with monthCode");
eq(new PMD(5, 6).with({ year: 2020 }).toString(), "05-06", "md with year only");
eq(new PMD(1, 31).with({ monthCode: "M02" }).toString(), "02-29", "md with clamp feb 1972");
eq(new PMD(2, 29).with({ year: 2021 }).toString(), "02-28", "md with year validates");
eq(S(new PMD(2, 29, "iso8601", 2020).with({ year: 2020 })), "1972-02-29[u-ca=iso8601]",
    "md with normalizes refyear");
throwsName(() => new PMD(1, 31).with({ month: 2 }, { overflow: "reject" }), "RangeError", "md with reject");
throwsName(() => new PMD(5, 6).with({}), "TypeError", "md with empty");

/* ---- PlainMonthDay: getters / equals / output ---- */
eq(new PMD(5, 6).monthCode, "M05", "md monthCode");
eq(new PMD(5, 6).day, 6, "md day");
eq(new PMD(5, 6).calendarId, "iso8601", "md calendarId");
eq(new PMD(5, 6).era, undefined, "md era");
eq(new PMD(2, 29).equals(new PMD(2, 29)), true, "md equals");
eq(new PMD(2, 29).equals(PMD.from("2020-02-29")), true, "md equals same month-day");
eq(new PMD(5, 6, "iso8601", 2000).equals(new PMD(5, 6)), false, "md equals refyear");
eq(typeof Temporal.PlainMonthDay.compare, "undefined", "md has no compare");
eq(S(new PMD(5, 6)), "1972-05-06[u-ca=iso8601]", "md toString always");
eq(new PMD(5, 6).toString({ calendarName: "never" }), "05-06", "md toString never");
eq(JSON.stringify(new PMD(5, 6)), "\"05-06\"", "md toJSON");
eq(new PMD(5, 6).toPlainDate({ year: 2020 }).toString(), "2020-05-06", "md toPlainDate");
eq(new PMD(2, 29).toPlainDate({ year: 2020 }).toString(), "2020-02-29", "md toPlainDate feb 29");
eq(new PMD(2, 29).toPlainDate({ year: 2021 }).toString(), "2021-02-28", "md toPlainDate constrain");
throwsName(() => new PMD(5, 6).toPlainDate({}), "TypeError", "md toPlainDate no year");
throwsName(() => new PMD(5, 6).valueOf(), "TypeError", "md valueOf");
eq(new PMD(5, 6)[Symbol.toStringTag], "Temporal.PlainMonthDay", "md toStringTag");
