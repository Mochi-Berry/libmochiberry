# Review SubQ shim v2 (ringkasan)
Prioritas: connect SO_ERROR + errno per-thread + DNS async; shutdown half-close;
strerror enum statis; path join/mkdir/sleep hati-hati separator+EINTR.
Semua kecuali DNS async diterapkan; resolve sinkron didokumentasikan worker-only.
