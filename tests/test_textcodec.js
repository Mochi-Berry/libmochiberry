/* TextEncoder / TextDecoder differential test (mbjs native C vs node) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}

const enc = new TextEncoder();
const dec = new TextDecoder();

eq(enc.encoding, "utf-8", "encoder encoding");
eq(dec.encoding, "utf-8", "decoder encoding");
eq(dec.fatal, false, "decoder fatal default");
eq(dec.ignoreBOM, false, "decoder ignoreBOM default");

/* roundtrips */
eq(dec.decode(enc.encode("hello")), "hello", "ascii roundtrip");
eq(dec.decode(enc.encode("hé𝄞")), "hé𝄞", "unicode roundtrip");
eq(enc.encode().length, 0, "encode() empty");
eq(enc.encode("").length, 0, "encode('') empty");
eq(dec.decode().length, 0, "decode() empty");

/* exact bytes */
const e = enc.encode("é");
eq(e.length, 2, "é byte length");
eq(e[0], 0xc3, "é byte 0");
eq(e[1], 0xa9, "é byte 1");

/* malformed input -> U+FFFD */
eq(dec.decode(new Uint8Array([0xff])), "\uFFFD", "invalid lead");
eq(dec.decode(new Uint8Array([0xc3])), "\uFFFD", "truncated sequence");
eq(dec.decode(new Uint8Array([0xc0, 0xaf])), "\uFFFD\uFFFD", "overlong");

/* embedded NUL */
const nul = dec.decode(new Uint8Array([0x61, 0x00, 0x62]));
eq(nul, "a\u0000b", "embedded NUL");
eq(nul.length, 3, "embedded NUL length");

/* ArrayBuffer input */
eq(dec.decode(new Uint8Array([0x68, 0x69]).buffer), "hi", "ArrayBuffer input");

/* encodeInto */
const dest = new Uint8Array(4);
const r = enc.encodeInto("abc", dest);
eq(r.read, 3, "encodeInto read");
eq(r.written, 3, "encodeInto written");
eq(dest[0], 0x61, "encodeInto byte 0");
eq(dest[3], 0, "encodeInto untouched tail");

const d2 = new Uint8Array(2);
const r2 = enc.encodeInto("abc", d2);
eq(r2.written, 2, "encodeInto truncated written");

(typeof print === "function" ? print : console.log)("test_textcodec: all assertions passed");
