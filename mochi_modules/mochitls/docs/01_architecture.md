# mochitls — architecture

Schannel TLS client over Winsock2: tlsConnect/tlsWrite/tlsRead/tlsClose/tlsShutdown/tlsLastError/tlsVersion with full certificate chain validation

```
JS face                    native core
node_modules/src/index.js  mochi_modules/src/mochitls.c
  | loadNative()             |  mbjs_init_module()
  v                         v
mochinode loader       lib/mochitls_x86_64.dll  (Schannel / Winsock2)
```

The JS face is a thin re-export of the C ABI — no wrapping layer, no state
duplicated between layers. All socket, TLS and certificate work happens in C;
JavaScript only marshals strings, integers and byte arrays.

## Call flow

1. `tlsConnect()` — open a Winsock2 socket + SSPI handshake; returns an opaque handle (or throws with the SSPI error)
1. `tlsWrite()` — encrypt and send a record; returns bytes accepted
1. `tlsRead()` — decrypt up to N bytes into a hex string; empty on clean shutdown
1. `tlsClose()` — close_notify + free the socket and credential handle
1. `tlsShutdown()` — send close_notify without freeing the handle
1. `tlsLastError()` — full last-error string: code, facility, message
1. `tlsVersion()` — negotiated protocol string (e.g. 'TLS 1.2')

## Why native-first

Schannel is a Win32 API surface (SSPI + Cert + Crypt). Calling it from C
keeps the credential- and certificate-handling code in one place, where the
OS contract is explicit; a JS shim would only add a translation layer.
