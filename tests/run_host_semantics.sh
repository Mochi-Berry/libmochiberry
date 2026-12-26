#!/bin/sh
# Host-semantics checks: Error printing (console/print/REPL), event loop and
# unhandled rejection, and the network-less fetch stub.
#
# Run from the repository root:   sh tests/run_host_semantics.sh
# Or:                             make hosttest
set -u
MBJS=${MBJS:-build/mbjs}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0

noise() { grep -vE 'polyfill|tc39'; }
fail_msg() { echo "FAIL: $*"; fail=1; }
# --std exports mbjs:os so the event-loop fixture can back setTimeout on builds
# that ship timers only as the Node-compat patch. runpatch loads that patch for
# the fetch stub.
runmbjs() { "$MBJS" --std "$@"; }
runpatch() { "$MBJS" -I patchess/patch_v8compat.js "$@"; }

# ── 1. console.log / print of an Error: stack + cause, not "{}" ─────────
runmbjs tests/host_console_error.js 2>/dev/null | noise >"$tmp/err.txt"
grep -q '^Error: msg$'                    "$tmp/err.txt" || fail_msg "console.log(err) missing 'Error: msg'"
grep -q '^    at '                        "$tmp/err.txt" || fail_msg "console.log(err) missing stack frames"
grep -q '^x Error: msg$'                  "$tmp/err.txt" || fail_msg "console.log('x', err) spacing/message"
grep -q '^Error: msg Error msg string inner$' "$tmp/err.txt" || fail_msg "String/name/message/stack/cause accessors"
grep -q '^{}$'                            "$tmp/err.txt" || fail_msg "JSON.stringify(err) must stay {}"
grep -q '^TypeError: tm$'                 "$tmp/err.txt" || fail_msg "TypeError not rendered"
grep -q '^AggregateError: agg$'           "$tmp/err.txt" || fail_msg "AggregateError not rendered"
grep -q '\[cause\]: RangeError: inner'    "$tmp/err.txt" || fail_msg "err.cause not rendered"

# ── 1b. console.log / print of plain objects and arrays ─────────────────
runmbjs tests/host_object_print.js 2>/dev/null | noise >"$tmp/obj.txt"
grep -qxF "{ id: 1, name: 'Leanne Graham' }"                     "$tmp/obj.txt" || fail_msg "object with id/name not printed"
grep -qxF "{ ok: true, none: null, missing: undefined, 'key-dash': 'a b' }" "$tmp/obj.txt" || fail_msg "object keys/quoting"
grep -qxF "[ 1, 'two', true ]"                                  "$tmp/obj.txt" || fail_msg "array contents"
grep -qxF "{ nested: [Object], list: [Array] }"                 "$tmp/obj.txt" || fail_msg "one-level nesting marker"
grep -qxF "{}"                                                  "$tmp/obj.txt" || fail_msg "empty object"
grep -qxF "[]"                                                  "$tmp/obj.txt" || fail_msg "empty array"
grep -qxF "{ 'quote\\'key': 'it\\'s' }"                         "$tmp/obj.txt" || fail_msg "quoted key/value escaping"
# ── 2. REPL: a bare Error prints its stack, not "{}" ────────────────────
printf 'new Error("boom")\n' | runmbjs -i 2>/dev/null >"$tmp/repl.txt"
grep -q 'Error: boom'  "$tmp/repl.txt" || fail_msg "REPL did not print 'Error: boom'"
grep -q '^mbjs > {}$'  "$tmp/repl.txt" && fail_msg "REPL still prints {} for an Error"

# ── 3. Event loop / Promise ordering ────────────────────────────────────
runmbjs tests/host_eventloop.js 2>/dev/null | noise >"$tmp/loop.txt"
expected='START
A
END
sync
B 42
microtask
MochiBerry Test Error
timeout'
got=$(cat "$tmp/loop.txt")
if [ "$got" != "$expected" ]; then
    fail_msg "event loop order"
    echo "--- expected"
    printf '%s\n' "$expected"
    echo "--- got"
    printf '%s\n' "$got"
fi

# ── 4. Unhandled rejection: warn on stderr, exit 1 (like Node) ──────────
"$MBJS" tests/host_unhandled_rejection.js >"$tmp/uh.out" 2>"$tmp/uh.err"
status=$?
[ "$status" -eq 1 ] || fail_msg "unhandled rejection exit status $status (want 1)"
grep -q 'Possibly unhandled promise rejection: Error: x' "$tmp/uh.err" \
    || fail_msg "unhandled rejection did not warn on stderr"

# ── 5. fetch without a network layer: TypeError "fetch failed" + cause ──
runpatch tests/host_fetch_stub.js 2>/dev/null | noise >"$tmp/fetch.txt"
grep -q '^fetch rejected: TypeError | fetch failed$' "$tmp/fetch.txt" \
    || fail_msg "fetch did not reject with TypeError('fetch failed')"
grep -q '^cause: fetch: no network layer' "$tmp/fetch.txt" \
    || fail_msg "fetch rejection has no network-layer cause"
grep -q '^isTypeError: true$' "$tmp/fetch.txt" \
    || fail_msg "fetch rejection is not a TypeError"
grep -q '^UNEXPECTED' "$tmp/fetch.txt" \
    && fail_msg "fetch resolved to a Response (status 0 is by design impossible)"

if [ "$fail" -eq 0 ]; then
    echo "host semantics: all checks passed"
fi
exit "$fail"
