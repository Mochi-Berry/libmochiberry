//! Extended C embedding API: version, error text, exports, globals, memory,
//! tables and exit status helpers.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const WasmyValue = common.WasmyValue;
const i32v = common.i32v;
const f64v = common.f64v;
const asI32 = common.asI32;
const Ctx = common.Ctx;
const callI32 = common.callI32;

test "extended C ABI: version, export_info, globals, memory read/write/grow, tables, last_error" {
    try testing.expectEqualStrings("0.1.0", std.mem.span(w.wasmy_version()));

    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .results = &.{.i32} }, // t0 () -> i32
        .{ .params = &.{.i32} }, // t1 (i32) -> ()
    });
    try b.addFunctions(&.{ 0, 1, 0 }); // f0 getg, f1 sink, f2 trap
    try b.addMemories(&.{.{ .min = 1, .max = 2 }});
    try b.addGlobals(&.{
        .{ .valtype = .i32, .mutable = true, .init_i32 = 5 },
        .{ .valtype = .i32, .mutable = false, .init_i32 = 9 },
    });
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 2, .max = 3 } }});
    try b.addExports(&.{
        .{ .name = "getg", .kind = 0, .index = 0 },
        .{ .name = "sink", .kind = 0, .index = 1 },
        .{ .name = "trap", .kind = 0, .index = 2 },
        .{ .name = "gmut", .kind = 3, .index = 0 },
        .{ .name = "gimm", .kind = 3, .index = 1 },
        .{ .name = "mem", .kind = 2, .index = 0 },
        .{ .name = "tbl", .kind = 1, .index = 0 },
    });
    try b.addElemFuncs(0, 0, 0, &.{0});
    try b.addCode(&.{
        .{ .code = &.{ 0x23, 0 } }, // f0: global.get 0
        .{ .code = &.{ 0x20, 0, 0x1A } }, // f1: local.get 0; drop
        .{ .code = &.{0x00} }, // f2: unreachable
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // module export metadata
    try testing.expectEqual(@as(i32, 7), w.wasmy_module_export_count(c.mod));
    var name_buf: [32]u8 = undefined;
    var kind: u8 = 0;
    var index: u32 = 0;
    var i: u32 = 0;
    while (i < 7) : (i += 1) {
        const n = w.wasmy_module_export_info(c.mod, i, &kind, &index, &name_buf, name_buf.len);
        try testing.expect(n > 0);
        const nm = name_buf[0..@intCast(n)];
        if (std.mem.eql(u8, nm, "gmut")) {
            try testing.expectEqual(@as(u8, 3), kind);
            try testing.expectEqual(@as(u32, 0), index);
        }
    }
    // truncated name buffer returns the number of copied bytes
    try testing.expectEqual(@as(i32, 3), w.wasmy_module_export_info(c.mod, 0, &kind, &index, &name_buf, 3));
    try testing.expectEqualStrings("get", name_buf[0..3]);
    try testing.expectEqual(@as(i32, -1), w.wasmy_module_export_info(c.mod, 99, &kind, &index, &name_buf, name_buf.len));

    // global lookup and access
    try testing.expectEqual(@as(i32, 0), w.wasmy_export_global_index(c.rt, "gmut"));
    try testing.expectEqual(@as(i32, 1), w.wasmy_export_global_index(c.rt, "gimm"));
    try testing.expectEqual(@as(i32, -1), w.wasmy_export_global_index(c.rt, "nope"));
    try testing.expectEqual(@as(i32, 2), w.wasmy_global_count(c.rt));
    var gv: WasmyValue = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_get(c.rt, 0, &gv));
    try testing.expectEqual(@as(i32, 5), asI32(gv));
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_get(c.rt, 1, &gv));
    try testing.expectEqual(@as(i32, 9), asI32(gv));
    try testing.expectEqual(@as(i32, -1), w.wasmy_global_get(c.rt, 5, &gv));
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_set(c.rt, 0, i32v(77)));
    try testing.expectEqual(@as(i32, 77), try callI32(&c, "getg", &.{}));
    // immutable global rejected
    try testing.expectEqual(@as(i32, -2), w.wasmy_global_set(c.rt, 1, i32v(1)));
    // f64 value coerced to i32 global type
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_set(c.rt, 0, f64v(42.9)));
    try testing.expectEqual(@as(i32, 42), try callI32(&c, "getg", &.{}));

    // memory read/write + bounds + grow
    try testing.expectEqual(@as(usize, 65536), w.wasmy_memory_len(c.rt));
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(c.rt, 100, "WASMY", 5));
    var mb: [5]u8 = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_read(c.rt, 100, &mb, 5));
    try testing.expectEqualStrings("WASMY", &mb);
    try testing.expectEqual(@as(i32, -2), w.wasmy_memory_read(c.rt, 65534, &mb, 5));
    try testing.expectEqual(@as(i32, -2), w.wasmy_memory_write(c.rt, 70000, "x", 1));
    try testing.expectEqual(@as(i32, 1), w.wasmy_memory_grow(c.rt, 1));
    try testing.expectEqual(@as(usize, 131072), w.wasmy_memory_len(c.rt));
    var zbuf: [4]u8 = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_read(c.rt, 70000, &zbuf, 4));
    try testing.expectEqualSlices(u8, &.{ 0, 0, 0, 0 }, &zbuf);
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(c.rt, 70000, "ok", 2));
    try testing.expectEqual(@as(i32, -1), w.wasmy_memory_grow(c.rt, 1)); // max 2 pages

    // tables via C API
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_count(c.rt));
    try testing.expectEqual(@as(i32, 2), w.wasmy_table_size(c.rt, 0));
    try testing.expectEqual(@as(i32, -1), w.wasmy_table_size(c.rt, 3));
    var fi: u32 = 0;
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 0, &fi));
    try testing.expectEqual(@as(u32, 0), fi);
    try testing.expectEqual(@as(i32, 0), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
    try testing.expectEqual(@as(i32, -1), w.wasmy_table_get_func(c.rt, 0, 9, &fi));

    // trap sets last_error; void export returns zero results
    try testing.expectEqual(@as(i32, -1), c.callCode("trap", &.{}, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    try testing.expectEqual(@as(usize, 0), try c.invoke("sink", &.{i32v(1)}, &.{}));
    // version/exit helpers
    try testing.expectEqual(@as(i32, 0), w.wasmy_exited(c.rt));
    try testing.expectEqual(@as(i32, 0), w.wasmy_exit_code(c.rt));
}
