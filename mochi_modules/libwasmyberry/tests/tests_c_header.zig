//! Compiles and exercises the public C header (`include/wasmyberry.h`)
//! through Zig's @cImport, keeping the header and Zig C ABI in sync.

const std = @import("std");
const testing = std.testing;
const c = @cImport({
    @cInclude("wasmyberry.h");
});

fn cstr(p: [*c]const u8) [:0]const u8 {
    return std.mem.span(@as([*:0]const u8, @ptrCast(p)));
}

test "C header: version, value helpers, parse/instantiate/call and new APIs" {
    try testing.expectEqualStrings("0.1.0", cstr(c.wasmy_version()));

    const vi = c.wasmy_i32(-7);
    try testing.expectEqual(@as(i32, -7), c.wasmy_as_i32(vi));
    const vl = c.wasmy_i64(-1234567890123);
    try testing.expectEqual(@as(i64, -1234567890123), c.wasmy_as_i64(vl));
    try testing.expectEqual(@as(f32, 1.5), c.wasmy_as_f32(c.wasmy_f32(1.5)));
    try testing.expectEqual(@as(f64, 2.5), c.wasmy_as_f64(c.wasmy_f64(2.5)));

    const wasm = @embedFile("test.wasm");
    const mod = c.wasmy_module_parse(wasm.ptr, wasm.len);
    try testing.expect(mod != null);
    defer c.wasmy_module_free(mod);
    try testing.expect(c.wasmy_module_export_count(mod) > 10);

    var kind: u8 = 0;
    var index: u32 = 0;
    var name_buf: [32]u8 = undefined;
    const nlen = c.wasmy_module_export_info(mod, 0, &kind, &index, &name_buf, name_buf.len);
    try testing.expect(nlen > 0);
    try testing.expectEqual(@as(u8, 0), kind);

    const rt = c.wasmy_runtime_new(mod);
    try testing.expect(rt != null);
    defer c.wasmy_runtime_free(rt);
    try testing.expectEqual(@as(c_int, 0), c.wasmy_instantiate(rt));

    const fi = c.wasmy_export_func_index(rt, "add");
    try testing.expect(fi >= 0);
    var args = [_]c.WasmyValue{ c.wasmy_i32(1), c.wasmy_i32(2) };
    var out: [1]c.WasmyValue = undefined;
    var n: usize = 0;
    try testing.expectEqual(@as(c_int, 0), c.wasmy_call(rt, @intCast(fi), &args, args.len, &out, out.len, &n));
    try testing.expectEqual(@as(usize, 1), n);
    try testing.expectEqual(@as(i32, 3), c.wasmy_as_i32(out[0]));

    try testing.expect(c.wasmy_global_count(rt) >= 1);
    const gm = c.wasmy_export_global_index(rt, "counter");
    try testing.expect(gm >= 0);
    var gval: c.WasmyValue = undefined;
    try testing.expectEqual(@as(c_int, 0), c.wasmy_global_get(rt, @intCast(gm), &gval));

    try testing.expect(c.wasmy_memory_len(rt) >= 65536);
    var mbuf: [4]u8 = undefined;
    try testing.expectEqual(@as(c_int, 0), c.wasmy_memory_read(rt, 0, &mbuf, mbuf.len));
    try testing.expectEqual(@as(i32, 0), c.wasmy_table_count(rt));
    try testing.expectEqual(@as(c_int, 0), c.wasmy_exited(rt));
    try testing.expectEqualStrings("", cstr(c.wasmy_last_error(rt)));

    var argv = [_][*:0]const u8{"wasmyberry"};
    try testing.expectEqual(@as(c_int, 0), c.wasmy_set_args(rt, 1, @ptrCast(&argv)));
    var envp = [_][*:0]const u8{"K=V"};
    try testing.expectEqual(@as(c_int, 0), c.wasmy_set_env(rt, 1, @ptrCast(&envp)));
}
