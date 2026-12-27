/* URL differential test (mbjs native C vs node) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function ok(v, msg) { eq(!!v, true, msg); }

/* basic absolute URL */
var u = new URL("https://example.com/path/to?q=1&r=2#frag");
eq(u.href, "https://example.com/path/to?q=1&r=2#frag", "href");
eq(u.protocol, "https:", "protocol");
eq(u.hostname, "example.com", "hostname");
eq(u.host, "example.com", "host");
eq(u.port, "", "port empty");
eq(u.origin, "https://example.com", "origin");
eq(u.pathname, "/path/to", "pathname");
eq(u.search, "?q=1&r=2", "search");
eq(u.hash, "#frag", "hash");
eq(u.username, "", "username");
eq(u.password, "", "password");

/* port */
var up = new URL("http://example.com:8080/x");
eq(up.port, "8080", "port");
eq(up.host, "example.com:8080", "host with port");
eq(up.origin, "http://example.com:8080", "origin with port");
eq(up.href, "http://example.com:8080/x", "href with port");

/* userinfo */
var uu = new URL("https://user:pass@example.com/");
eq(uu.username, "user", "username");
eq(uu.password, "pass", "password");
eq(uu.host, "example.com", "host ignores userinfo");
eq(uu.origin, "https://example.com", "origin ignores userinfo");
eq(uu.href, "https://user:pass@example.com/", "href keeps userinfo");

/* empty path */
eq(new URL("https://example.com").pathname, "/", "empty path -> /");
eq(new URL("https://example.com").href, "https://example.com/", "href adds /");

/* case normalization */
var uc = new URL("HTTPS://EXAMPLE.COM/Path");
eq(uc.protocol, "https:", "scheme lowercased");
eq(uc.hostname, "example.com", "host lowercased");
eq(uc.pathname, "/Path", "path case preserved");
eq(uc.href, "https://example.com/Path", "href normalized");

/* relative resolution with base */
var ur = new URL("/x?y=1#z", "https://example.com/a/b");
eq(ur.href, "https://example.com/x?y=1#z", "relative absolute path");
eq(new URL("x", "https://example.com/").href, "https://example.com/x", "relative plain");
eq(new URL("/x", "http://example.com:8080/a").port, "8080", "base port kept");

/* setters */
var us = new URL("https://example.com/a?b=1#c");
us.pathname = "/new";
eq(us.href, "https://example.com/new?b=1#c", "set pathname");
us.search = "?d=2";
eq(us.href, "https://example.com/new?d=2#c", "set search");
us.hash = "#e";
eq(us.href, "https://example.com/new?d=2#e", "set hash");

/* searchParams integration */
var uq = new URL("https://example.com/?a=1&b=2");
eq(uq.searchParams.get("b"), "2", "searchParams get");
eq(uq.searchParams.has("a"), true, "searchParams has");
eq(uq.searchParams.toString(), "a=1&b=2", "searchParams toString");
eq(uq.searchParams.size, 2, "searchParams size");

/* percent-encoding behavior */
var ue = new URL("https://example.com/?q=h%C3%A9");
eq(ue.searchParams.get("q"), "hé", "searchParams decodes");
eq(new URL("https://example.com/a%20b").pathname, "/a%20b", "existing escapes preserved");

/* toString / toJSON */
eq(u.toString(), u.href, "toString");
eq(u.toJSON(), u.href, "toJSON");
eq(String(u), u.href, "String()");

/* canParse */
eq(URL.canParse("https://example.com/x"), true, "canParse valid");
eq(URL.canParse("not a url"), false, "canParse invalid");
eq(URL.canParse("/x", "https://example.com"), true, "canParse with base");
eq(URL.canParse("https://"), false, "canParse empty host");

/* invalid URL throws TypeError */
var threw = false;
try {
    new URL("not a url");
} catch (e) {
    threw = e instanceof TypeError;
}
ok(threw, "invalid URL throws TypeError");

(typeof print === "function" ? print : console.log)("test_url: all assertions passed");
