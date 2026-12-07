/* Host semantics: an unhandled rejection must warn on stderr and make the
 * process exit non-zero, like Node. Expected: stderr contains
 * "Possibly unhandled promise rejection: Error: x" and exit status is 1.
 *
 * Run:   build/mbjs tests/host_unhandled_rejection.js ; echo $?
 * Check: tests/run_host_semantics.sh
 */
Promise.reject(new Error("x"));
