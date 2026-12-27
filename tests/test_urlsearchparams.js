/* URLSearchParams differential test (mbjs native C vs node) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function arrEq(a, b, msg) { eq(JSON.stringify(a), JSON.stringify(b), msg); }

const sp = new URLSearchParams("a=1&b=2&a=3");
eq(sp.get("a"), "1", "get first");
arrEq(sp.getAll("a"), ["1", "3"], "getAll");
eq(sp.has("b"), true, "has b");
eq(sp.has("c"), false, "has c");
eq(sp.size, 3, "size");
eq(sp.toString(), "a=1&b=2&a=3", "toString");

sp.append("c", "4");
eq(sp.toString(), "a=1&b=2&a=3&c=4", "after append");
sp.set("a", "9");
eq(sp.get("a"), "9", "after set");
arrEq(sp.getAll("a"), ["9"], "after set getAll");
sp.delete("b");
eq(sp.has("b"), false, "after delete");
eq(sp.size, 2, "size after delete");

const sp2 = new URLSearchParams("b=2&a=1&c=0");
sp2.sort();
eq(sp2.toString(), "a=1&b=2&c=0", "sort");

arrEq([...new URLSearchParams("x=1&y=2")], [["x", "1"], ["y", "2"]], "default iterator");
arrEq([...new URLSearchParams("x=1&y=2").keys()], ["x", "y"], "keys");
arrEq([...new URLSearchParams("x=1&y=2").values()], ["1", "2"], "values");
const seen = [];
new URLSearchParams("x=1&y=2").forEach((v, k) => seen.push(k + "=" + v));
arrEq(seen, ["x=1", "y=2"], "forEach order");

eq(new URLSearchParams({ a: "1", b: "2" }).toString(), "a=1&b=2", "object init");
eq(new URLSearchParams([["a", "1"], ["b", "2"]]).toString(), "a=1&b=2", "array init");
eq(new URLSearchParams(new URLSearchParams("a=1")).get("a"), "1", "copy init");

eq(new URLSearchParams("a=hello+world").get("a"), "hello world", "plus decode");
eq(new URLSearchParams("a=%C3%A9").get("a"), "é", "utf-8 decode");
eq(new URLSearchParams("?a=1").get("a"), "1", "leading ? stripped");
eq(new URLSearchParams("a=1&&b=2").size, 2, "empty parts skipped");
eq(new URLSearchParams("a").get("a"), "", "key without =" );

eq(new URLSearchParams({ q: "a&b=c" }).toString(), "q=a%26b%3Dc", "encode & and =");
eq(new URLSearchParams({ q: "hé" }).toString(), "q=h%C3%A9", "encode utf-8");

(typeof print === "function" ? print : console.log)("test_urlsearchparams: all assertions passed");
