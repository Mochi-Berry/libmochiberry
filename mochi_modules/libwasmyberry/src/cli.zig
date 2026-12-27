//! wasmyberry command-line front end. Kept in a separate root file so the
//! library artifact (static/shared) does not export a main symbol.

const wasmyberry = @import("main.zig");

pub fn main() !void {
    try wasmyberry.cliMain();
}
