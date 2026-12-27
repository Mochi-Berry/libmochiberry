/* Temporal.TimeZone native C port test + Instant.toString({timeZone}).
   Runs under node v26.4.0 and mbjs. Documented differences:
   - node v26 removed Temporal.TimeZone from the proposal: node asserts its
     absence; mbjs keeps it (extension) with exact documented expectations.
   - Supported zone ids are the embedded table (Asia/Jakarta, UTC,
     America/New_York, ...); unknown ids throw RangeError in mbjs.
   - DST rules are modern (post-2007 US, current EU): only years >= 2007 are
     asserted for transitions. */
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
const inst = I.from("2020-01-02T03:04:05.006007008Z");

/* ---- Instant.toString({ timeZone }): both runtimes ---- */
eq(inst.toString(), "2020-01-02T03:04:05.006007008Z", "instant str");
eq(inst.toString({ timeZone: "Asia/Jakarta" }),
    "2020-01-02T10:04:05.006007008+07:00", "instant tz jakarta");
eq(I.from("2020-07-01T12:00:00Z").toString({ timeZone: "America/New_York" }),
    "2020-07-01T08:00:00-04:00", "instant tz ny summer");
eq(I.from("2020-01-01T12:00:00Z").toString({ timeZone: "America/New_York" }),
    "2020-01-01T07:00:00-05:00", "instant tz ny winter");
eq(inst.toString({ timeZone: "+05:30" }),
    "2020-01-02T08:34:05.006007008+05:30", "instant tz offset");
eq(inst.toString({ timeZone: "UTC" }),
    "2020-01-02T03:04:05.006007008+00:00", "instant tz utc");
eq(inst.toString({ timeZone: "Asia/Jakarta", smallestUnit: "minute" }),
    "2020-01-02T10:04+07:00", "instant tz minute");
eq(inst.toString({ timeZone: "Asia/Jakarta", fractionalSecondDigits: 3 }),
    "2020-01-02T10:04:05.006+07:00", "instant tz fsd");
throwsName(() => inst.toString({ timeZone: "Mars/Base" }), "RangeError", "instant tz bad");

/* ---- Temporal.TimeZone ---- */
if (IS_NODE) {
    eq(typeof Temporal.TimeZone, "undefined", "node has no TimeZone");
} else {
    const TZ = Temporal.TimeZone;
    const ny = new TZ("America/New_York");
    const jak = new TZ("Asia/Jakarta");
    const utc = new TZ("UTC");

    /* constructor + id */
    eq(jak.id, "Asia/Jakarta", "tz id");
    eq(new TZ("asia/jakarta").id, "Asia/Jakarta", "tz id canonical");
    eq(new TZ("Etc/UTC").id, "UTC", "tz id etc/utc");
    eq(new TZ("+05:30").id, "+05:30", "tz id offset");
    eq(new TZ("-08:00").id, "-08:00", "tz id offset neg");
    throwsName(() => new TZ("Mars/Base"), "RangeError", "tz bad zone");
    throwsName(() => new TZ(5), "TypeError", "tz non-string");
    throwsName(() => TZ("UTC"), "TypeError", "tz no new");

    /* from */
    eq(TZ.from("Asia/Jakarta").id, "Asia/Jakarta", "tz from str");
    eq(TZ.from(jak).id, "Asia/Jakarta", "tz from tz");
    throwsName(() => TZ.from(5), "TypeError", "tz from non-string");

    /* offsets */
    eq(jak.getOffsetNanosecondsFor(inst), 25200e9, "tz offset ns jakarta");
    eq(utc.getOffsetNanosecondsFor(inst), 0, "tz offset ns utc");
    eq(ny.getOffsetNanosecondsFor(I.from("2020-07-01T12:00:00Z")), -14400e9, "tz offset ns ny dst");
    eq(ny.getOffsetNanosecondsFor(I.from("2020-01-01T12:00:00Z")), -18000e9, "tz offset ns ny std");
    eq(jak.getOffsetStringFor(inst), "+07:00", "tz offset str jakarta");
    eq(utc.getOffsetStringFor(inst), "+00:00", "tz offset str utc");
    eq(ny.getOffsetStringFor(I.from("2020-07-01T12:00:00Z")), "-04:00", "tz offset str ny dst");

    /* getPlainDateTimeFor */
    eq(jak.getPlainDateTimeFor(inst).toString(), "2020-01-02T10:04:05.006007008", "tz pdt jakarta");
    eq(ny.getPlainDateTimeFor(I.from("2020-07-01T12:00:00Z")).toString(),
        "2020-07-01T08:00:00", "tz pdt ny dst");

    /* getInstantFor / getPossibleInstantsFor: gap 2020-03-08T02:30 NY
       (documented from node ZonedDateTime disambiguation semantics) */
    const PDT = Temporal.PlainDateTime;
    const gap = PDT.from("2020-03-08T02:30");
    const ovl = PDT.from("2020-11-01T01:30");
    const norm = PDT.from("2020-01-15T12:00");
    eq(ny.getInstantFor(gap, { disambiguation: "earlier" }).toString(), "2020-03-08T06:30:00Z", "tz gap earlier");
    eq(ny.getInstantFor(gap, { disambiguation: "later" }).toString(), "2020-03-08T07:30:00Z", "tz gap later");
    eq(ny.getInstantFor(gap).toString(), "2020-03-08T07:30:00Z", "tz gap compatible");
    throwsName(() => ny.getInstantFor(gap, { disambiguation: "reject" }), "RangeError", "tz gap reject");
    eq(ny.getInstantFor(ovl, { disambiguation: "earlier" }).toString(), "2020-11-01T05:30:00Z", "tz ovl earlier");
    eq(ny.getInstantFor(ovl, { disambiguation: "later" }).toString(), "2020-11-01T06:30:00Z", "tz ovl later");
    eq(ny.getInstantFor(ovl).toString(), "2020-11-01T05:30:00Z", "tz ovl compatible");
    throwsName(() => ny.getInstantFor(ovl, { disambiguation: "reject" }), "RangeError", "tz ovl reject");
    eq(ny.getInstantFor(norm).toString(), "2020-01-15T17:00:00Z", "tz normal");
    eq(jak.getInstantFor(norm).toString(), "2020-01-15T05:00:00Z", "tz normal jakarta");
    eq(ny.getPossibleInstantsFor(gap).length, 0, "tz possible gap");
    eq(ny.getPossibleInstantsFor(ovl).length, 2, "tz possible ovl");
    eq(ny.getPossibleInstantsFor(ovl)[0].toString(), "2020-11-01T05:30:00Z", "tz possible ovl 0");
    eq(ny.getPossibleInstantsFor(ovl)[1].toString(), "2020-11-01T06:30:00Z", "tz possible ovl 1");
    eq(ny.getPossibleInstantsFor(norm).length, 1, "tz possible normal");

    /* transitions (modern rules, 2020) */
    const t0 = I.from("2020-01-01T00:00:00Z");
    eq(ny.getNextTransition(t0).toString(), "2020-03-08T07:00:00Z", "tz next");
    eq(ny.getPreviousTransition(t0).toString(), "2019-11-03T06:00:00Z", "tz prev");
    eq(jak.getNextTransition(t0), null, "tz next fixed");
    eq(jak.getPreviousTransition(t0), null, "tz prev fixed");

    /* misc */
    eq(jak.equals(new TZ("asia/JAKARTA")), true, "tz equals");
    eq(jak.equals(utc), false, "tz not equals");
    eq(jak.toString(), "Asia/Jakarta", "tz toString");
    eq(jak.toJSON(), "Asia/Jakarta", "tz toJSON");
    throwsName(() => jak.valueOf(), "TypeError", "tz valueOf");
    eq(Object.prototype.toString.call(jak), "[object Temporal.TimeZone]", "tz tag");
}
