# mochitls — ABI reference

Entry point: `mbjs_init_module(MBJSContext*, const char*)`.
All runtime `MBJS_*` symbols are resolved from the host engine at load time.

| export | behaviour |
|--------|-----------|
| `tlsConnect()` | open a Winsock2 socket + SSPI handshake; returns an opaque handle (or throws with the SSPI error) |
| `tlsWrite()` | encrypt and send a record; returns bytes accepted |
| `tlsRead()` | decrypt up to N bytes into a hex string; empty on clean shutdown |
| `tlsClose()` | close_notify + free the socket and credential handle |
| `tlsShutdown()` | send close_notify without freeing the handle |
| `tlsLastError()` | full last-error string: code, facility, message |
| `tlsVersion()` | negotiated protocol string (e.g. 'TLS 1.2') |

## Return convention

Functions that report failures return `MBJS_EXCEPTION` (never
`MBJS_UNDEFINED`) and set the last-error string, which `tlsLastError()`
returns in full — error code, facility and message. Success is `MBJS_UNDEFINED`
or the plain value.

Certificate chain validation is the OS default (revocation checking enabled
per Schannel policy); `tlsVersion()` reports the negotiated protocol so a
caller can refuse TLS < 1.2 explicitly.
