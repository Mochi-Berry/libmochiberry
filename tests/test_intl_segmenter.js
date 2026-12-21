/* Intl.Segmenter differential test (native C port).
   Segmentation is a UAX #29 approximation without ICU data tables, so
   boundaries match node only for the rows below. Documented deviations,
   asserted per-runtime:
   - grapheme: Indic conjunct sequences (GB9c) split after the virama
     cluster; node/ICU keeps consonant+virama+consonant together.
   - word: no dictionary segmentation (Thai); node splits ภาษาไทย.
   - supportedLocalesOf: only en/id/de carry data natively; node/ICU
     supports fr as well.
   - resolvedOptions: only locale and granularity (node-compatible); the
     boot-prelude shim also reported usage/calendar/collation/etc.
   - word: a lone "_" is word-like here, node reports false. */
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
const seg = (g, s, l) => new Intl.Segmenter(l || "en", { granularity: g }).segment(s);
const pieces = (g, s, l) => [...seg(g, s, l)].map(p => [p.segment, p.index, p.isWordLike]);

/* rows where the native approximation and node/ICU agree exactly */
const COMMON_ROWS = [
    ["grapheme", "Hello world", "[[\"H\",0,null],[\"e\",1,null],[\"l\",2,null],[\"l\",3,null],[\"o\",4,null],[\" \",5,null],[\"w\",6,null],[\"o\",7,null],[\"r\",8,null],[\"l\",9,null],[\"d\",10,null]]"],
    ["grapheme", "e\u0301", "[[\"e\u0301\",0,null]]"],
    ["grapheme", "a\u0308\u0301", "[[\"a\u0308\u0301\",0,null]]"],
    ["grapheme", "\ud83d\udc4d\ud83c\udffd", "[[\"\ud83d\udc4d\ud83c\udffd\",0,null]]"],
    ["grapheme", "\ud83d\udc68\u200d\ud83d\udc69\u200d\ud83d\udc67\u200d\ud83d\udc66", "[[\"\ud83d\udc68\u200d\ud83d\udc69\u200d\ud83d\udc67\u200d\ud83d\udc66\",0,null]]"],
    ["grapheme", "\ud83c\udff3\ufe0f\u200d\ud83c\udf08", "[[\"\ud83c\udff3\ufe0f\u200d\ud83c\udf08\",0,null]]"],
    ["grapheme", "1\ufe0f\u20e3", "[[\"1\ufe0f\u20e3\",0,null]]"],
    ["grapheme", "\ud83c\uddee\ud83c\udde9\ud83c\uddfa\ud83c\uddf8", "[[\"\ud83c\uddee\ud83c\udde9\",0,null],[\"\ud83c\uddfa\ud83c\uddf8\",4,null]]"],
    ["grapheme", "\ud55c\uad6d\uc5b4", "[[\"\ud55c\",0,null],[\"\uad6d\",1,null],[\"\uc5b4\",2,null]]"],
    ["grapheme", "\u1112\u1161\u11ab", "[[\"\u1112\u1161\u11ab\",0,null]]"],
    ["grapheme", "a\r\nb", "[[\"a\",0,null],[\"\\r\\n\",1,null],[\"b\",3,null]]"],
    ["grapheme", "\u0915\u094d\u200d\u0937", "[[\"\u0915\u094d\u200d\u0937\",0,null]]"],
    ["word", "Hello world", "[[\"Hello\",0,true],[\" \",5,false],[\"world\",6,true]]"],
    ["word", "don\u2019t", "[[\"don\u2019t\",0,true]]"],
    ["word", "rock'n'roll", "[[\"rock'n'roll\",0,true]]"],
    ["word", "hello.world", "[[\"hello.world\",0,true]]"],
    ["word", "foo_bar", "[[\"foo_bar\",0,true]]"],
    ["word", "a1b2", "[[\"a1b2\",0,true]]"],
    ["word", "3.14, 1,000", "[[\"3.14\",0,true],[\",\",4,false],[\" \",5,false],[\"1,000\",6,true]]"],
    ["word", "\ud83d\udc4d", "[[\"\ud83d\udc4d\",0,false]]"],
    ["word", "\ud55c\uad6d\uc5b4", "[[\"\ud55c\uad6d\uc5b4\",0,true]]"],
    ["word", "\u65e5\u672c\u8a9e", "[[\"\u65e5\u672c\u8a9e\",0,true]]"],
    ["word", "Hi.", "[[\"Hi\",0,true],[\".\",2,false]]"],
    ["word", "  \t\n", "[[\"  \",0,false],[\"\\t\",2,false],[\"\\n\",3,false]]"],
    ["sentence", "One. Two! Three?", "[[\"One. \",0,null],[\"Two! \",5,null],[\"Three?\",10,null]]"],
    ["sentence", "Mr. Smith goes.", "[[\"Mr. \",0,null],[\"Smith goes.\",4,null]]"],
    ["sentence", "Wait... what?", "[[\"Wait... what?\",0,null]]"],
    ["sentence", "e.g. this", "[[\"e.g. this\",0,null]]"],
    ["sentence", "A.\nB.", "[[\"A.\\n\",0,null],[\"B.\",3,null]]"],
    ["sentence", "No terminal", "[[\"No terminal\",0,null]]"],
    ["sentence", "Hi! there", "[[\"Hi! \",0,null],[\"there\",4,null]]"],
    ["sentence", "3.14, 1,000", "[[\"3.14, 1,000\",0,null]]"],
];
for (const row of COMMON_ROWS)
    arrEq(pieces(row[0], row[1]), JSON.parse(row[2]),
          "common " + row[0] + " " + JSON.stringify(row[1]));

/* documented Unicode deviations */
if (IS_NODE) {
    arrEq(pieces("grapheme", "\u0915\u094D\u0937"),
          [["\u0915\u094D\u0937", 0, undefined]], "node conjunct");
    arrEq(pieces("word", "\u0E20\u0E32\u0E29\u0E32\u0E44\u0E17\u0E22"),
          [["\u0E20\u0E32\u0E29\u0E32", 0, true], ["\u0E44\u0E17\u0E22", 4, true]],
          "node thai");
} else {
    arrEq(pieces("grapheme", "\u0915\u094D\u0937"),
          [["\u0915\u094D", 0, undefined], ["\u0937", 2, undefined]],
          "native conjunct");
    arrEq(pieces("word", "\u0E20\u0E32\u0E29\u0E32\u0E44\u0E17\u0E22"),
          [["\u0E20\u0E32\u0E29\u0E32\u0E44\u0E17\u0E22", 0, true]], "native thai");
    arrEq(pieces("word", "_"), [["_", 0, true]], "native lone underscore");
    eq(Intl.Segmenter.supportedLocalesOf(["fr"]).length, 0, "native fr");
}

/* iterator protocol */
{
    const it = seg("word", "hi there")[Symbol.iterator]();
    eq(it[Symbol.iterator](), it, "iterator self");
    eq(it.return, undefined, "no return method");
    let res = it.next();
    eq(res.done, false, "next done");
    arrEq([res.value.segment, res.value.index, res.value.isWordLike, res.value.input],
          ["hi", 0, true, "hi there"], "next first");
    it.next();
    it.next();
    eq(it.next().done, true, "iterator exhausted");
    eq(it.next().value, undefined, "exhausted value");
}

/* containing() */
{
    const s = seg("grapheme", "\u{1F1EE}\u{1F1E9}\u{1F1FA}\u{1F1F8}");
    arrEq([s.containing(0).segment, s.containing(3).segment, s.containing(4).segment],
          ["\u{1F1EE}\u{1F1E9}", "\u{1F1EE}\u{1F1E9}", "\u{1F1FA}\u{1F1F8}"],
          "containing astral");
    eq(s.containing(8), undefined, "containing end");
    eq(s.containing(-1), undefined, "containing negative");
    eq(s.containing(NaN).segment, s.containing(0).segment, "containing NaN");
    eq(s.containing(1.9).segment, s.containing(1).segment, "containing trunc");
    eq(s.containing(Infinity), undefined, "containing inf");
    eq(s.containing(-Infinity), undefined, "containing -inf");
    throwsName(() => s.containing(Symbol()), "TypeError", "containing symbol");
    throwsName(() => s.containing(1n), "TypeError", "containing bigint");
    arrEq(Object.keys(s.containing(0)), ["segment", "index", "input"], "containing keys");
    arrEq(Object.keys(seg("word", "ab").containing(0)),
          ["segment", "index", "input", "isWordLike"], "word containing keys");
    eq(s.containing(0).input, "\u{1F1EE}\u{1F1E9}\u{1F1FA}\u{1F1F8}", "containing input");
}

/* resolvedOptions */
arrEq(Object.entries(new Intl.Segmenter("id", { granularity: "word" }).resolvedOptions()),
      [["locale", "id"], ["granularity", "word"]], "resolvedOptions");

/* supportedLocalesOf */
{
    const got = Intl.Segmenter.supportedLocalesOf(["en", "id", "de", "fr"]);
    if (IS_NODE)
        arrEq(got, ["en", "id", "de", "fr"], "slo node");
    else
        arrEq(got, ["en", "id", "de"], "slo native");
    throwsName(() => Intl.Segmenter.supportedLocalesOf(null), "TypeError", "slo null");
    throwsName(() => Intl.Segmenter.supportedLocalesOf(["5!"]), "RangeError", "slo invalid");
}

/* constructor and method validation */
throwsName(() => Intl.Segmenter(), "TypeError", "requires new");
throwsName(() => new Intl.Segmenter("en", null), "TypeError", "null options");
throwsName(() => new Intl.Segmenter("en", { granularity: "bogus" }), "RangeError", "bad granularity");
throwsName(() => new Intl.Segmenter("en", { granularity: 5 }), "RangeError", "numeric granularity");
throwsName(() => new Intl.Segmenter("en", { localeMatcher: "bad" }), "RangeError", "bad matcher");
throwsName(() => new Intl.Segmenter(null), "TypeError", "null locales");
throwsName(() => Intl.Segmenter.prototype.segment.call({}, "abc"), "TypeError", "segment receiver");
throwsName(() => seg("word", "abc").containing.call({}, 0), "TypeError", "segments receiver");
throwsName(() => seg("word", "abc")[Symbol.iterator]().next.call({}), "TypeError", "iterator receiver");
throwsName(() => seg("word", Symbol("x")), "TypeError", "symbol input");
throwsName(() => Intl.Segmenter.prototype.resolvedOptions.call({}), "TypeError", "resolvedOptions receiver");

/* ToString input, empty input, invariants */
arrEq([...seg("grapheme", undefined)].map(p => p.segment),
      ["u", "n", "d", "e", "f", "i", "n", "e", "d"], "undefined input");
arrEq([...seg("grapheme", 123)].map(p => p.segment), ["1", "2", "3"], "numeric input");
eq([...seg("grapheme", "")].length, 0, "empty input");
eq(seg("grapheme", "").containing(0), undefined, "empty containing");
eq(new Intl.Segmenter().segment("abc").containing(0).isWordLike, undefined, "grapheme has no isWordLike");
eq(Object.getPrototypeOf(new Intl.Segmenter()), Intl.Segmenter.prototype, "prototype");
eq(Object.prototype.toString.call(new Intl.Segmenter()), "[object Intl.Segmenter]", "toStringTag");
eq(Intl.Segmenter.length, 0, "ctor length");
eq(Intl.Segmenter.prototype.segment.length, 1, "segment length");
eq(Intl.Segmenter.prototype.resolvedOptions.length, 0, "resolvedOptions length");
eq(Intl.Segmenter.supportedLocalesOf.length, 1, "supportedLocalesOf length");

/* primitive options are rejected (GetOptionsObject) */
for (const o of ["x", 5, true])
    throwsName(() => new Intl.segmenter("en", o), "TypeError", "primitive options");

console.log("test_intl_segmenter OK");
