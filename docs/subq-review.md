# Review SubQ 2026-12-26 (sb-q/subq-savant-latest, ai.takashii.cv, HTTP 200)
1 ABI ekspor stabil, addr flat, error via mochi_net_errno.
2 Error mapping internal -> JS, EAGAIN pending bukan throw.
3 Nonblocking selalu, connect EINPROGRESS, poll event loop.
4 @mochi:net builtin native, @mochi/net alias kanonik satu instance.
5 Tes loopback 127.0.0.1:0 ping, error ECONNREFUSED/EADDRINUSE menyusul.
