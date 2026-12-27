//! Imported globals/memory/table and host function callbacks.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const WasmyValue = common.WasmyValue;
const i32v = common.i32v;
const i64v = common.i64v;
const f64v = common.f64v;
const asI32 = common.asI32;
const asI64 = common.asI64;
const Ctx = common.Ctx;
const callI32 = common.callI32;
const callI64 = common.callI64;
const readMem = common.readMem;

test "imported global, memory and table are usable and indexed correctly" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .results = &.{.i32} }, // t0 () -> i32
        .{ .params = &.{.i32} }, // t1 (i32) -> ()
    });
    try b.addImports(&.{
        .{ .module = "env", .name = "g", .kind = .{ .global = .{ .valtype = .i32, .mutable = false } } },
        .{ .module = "env", .name = "m", .kind = .{ .memory = .{ .min = 1, .max = 3 } } },
        .{ .module = "env", .name = "t", .kind = .{ .table = .{ .elem = .funcref, .limits = .{ .min = 2, .max = 4 } } } },
    });
    try b.addFunctions(&.{ 0, 1, 0, 0, 0 }); // f0..f4
    try b.addExports(&.{
        .{ .name = "get_g", .kind = 0, .index = 0 },
        .{ .name = "store0", .kind = 0, .index = 1 },
        .{ .name = "load0", .kind = 0, .index = 2 },
        .{ .name = "mem_size", .kind = 0, .index = 3 },
        .{ .name = "tsize", .kind = 0, .index = 4 },
    });
    // active elem on imported table 0 at offset 1 -> func 0
    try b.addElemFuncs(0, 0, 1, &.{0});
    try b.addCode(&.{
        .{ .code = &.{ 0x23, 0 } }, // f0: global.get 0
        .{ .code = &.{ 0x41, 0, 0x20, 0, 0x36, 2, 0 } }, // f1: store at 0
        .{ .code = &.{ 0x41, 0, 0x28, 2, 0 } }, // f2: load at 0
        .{ .code = &.{ 0x3F, 0 } }, // f3: memory.size
        .{ .code = &.{ 0xFC, 16, 0 } }, // f4: table.size 0
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // imported global defaults to zero for i32
    try testing.expectEqual(@as(i32, 1), w.wasmy_global_count(c.rt));
    var g: WasmyValue = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_get(c.rt, 0, &g));
    try testing.expectEqual(@as(i32, 0), asI32(g));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "get_g", &.{}));
    // immutable imported global rejects writes
    try testing.expectEqual(@as(i32, -2), w.wasmy_global_set(c.rt, 0, i32v(123)));

    // imported memory: initial size 1 page, store/load through wasm and C API
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "mem_size", &.{}));
    try testing.expectEqual(@as(i32, 0), c.callCode("store0", &.{i32v(0x12345678)}, &.{}));
    try testing.expectEqual(@as(i32, 0x12345678), try callI32(&c, "load0", &.{}));
    var mbuf: [4]u8 = undefined;
    try readMem(&c, 0, &mbuf);
    try testing.expectEqual(@as(u32, 0x12345678), std.mem.readInt(u32, &mbuf, .little));
    try testing.expectEqual(@as(i32, 1), w.wasmy_memory_grow(c.rt, 1));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "mem_size", &.{}));
    try testing.expectEqual(@as(i32, -1), w.wasmy_memory_grow(c.rt, 2)); // max 3 pages

    // imported table: size, elem applied at slot 1, slot 0 still null
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_count(c.rt));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "tsize", &.{}));
    var fi: u32 = 0;
    try testing.expectEqual(@as(i32, 0), w.wasmy_table_get_func(c.rt, 0, 0, &fi));
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
    try testing.expectEqual(@as(u32, 0), fi);
}

const HostCtx = struct {
    add_calls: i32 = 0,
    mul_calls: i32 = 0,
};

fn hostAdd2(ctx: ?*anyopaque, args: [*]const WasmyValue, nargs: usize, out: *WasmyValue) callconv(.C) i32 {
    const h: *HostCtx = @ptrCast(@alignCast(ctx orelse return 1));
    if (nargs != 2) return 2;
    h.add_calls += 1;
    out.* = i32v(asI32(args[0]) + asI32(args[1]));
    return 0;
}

fn hostMul64(ctx: ?*anyopaque, args: [*]const WasmyValue, nargs: usize, out: *WasmyValue) callconv(.C) i32 {
    const h: *HostCtx = @ptrCast(@alignCast(ctx orelse return 1));
    if (nargs != 2) return 2;
    h.mul_calls += 1;
    out.* = i64v(asI64(args[0]) * asI64(args[1]));
    return 0;
}

/// Returns a JS-style f64; the runtime must coerce it to the wasm result type.
fn hostNum(ctx: ?*anyopaque, args: [*]const WasmyValue, nargs: usize, out: *WasmyValue) callconv(.C) i32 {
    _ = ctx;
    _ = args;
    _ = nargs;
    out.* = f64v(7.9);
    return 0;
}

test "host imports: registration, argument passing, f64->i32 result coercion, missing host traps" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t0
        .{ .params = &.{ .i64, .i64 }, .results = &.{.i64} }, // t1
        .{ .results = &.{.i32} }, // t2
        .{ .results = &.{.i64} }, // t3
    });
    try b.addImports(&.{
        .{ .module = "env", .name = "add2", .kind = .{ .func = 0 } },
        .{ .module = "env", .name = "mul64", .kind = .{ .func = 1 } },
        .{ .module = "env", .name = "hostnum", .kind = .{ .func = 2 } },
        .{ .module = "env", .name = "missing", .kind = .{ .func = 2 } },
    });
    try b.addFunctions(&.{ 2, 3, 2, 2 });
    try b.addExports(&.{
        .{ .name = "use_add", .kind = 0, .index = 4 },
        .{ .name = "use_mul", .kind = 0, .index = 5 },
        .{ .name = "use_hostnum", .kind = 0, .index = 6 },
        .{ .name = "use_missing", .kind = 0, .index = 7 },
    });
    try b.addCode(&.{
        .{ .code = &.{ 0x41, 20, 0x41, 22, 0x10, 0 } }, // use_add: add2(20,22)
        .{ .code = &.{ 0x42, 6, 0x42, 7, 0x10, 1 } }, // use_mul: mul64(6,7)
        .{ .code = &.{ 0x10, 2 } }, // use_hostnum: hostnum()
        .{ .code = &.{ 0x10, 3 } }, // use_missing: missing()
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    var hctx = HostCtx{};
    try testing.expectEqual(@as(i32, 0), w.wasmy_register_host(c.rt, "env", "add2", &hostAdd2, &hctx));
    try testing.expectEqual(@as(i32, 0), w.wasmy_register_host(c.rt, "env", "mul64", &hostMul64, &hctx));
    try testing.expectEqual(@as(i32, 0), w.wasmy_register_host(c.rt, "env", "hostnum", &hostNum, null));
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 42), try callI32(&c, "use_add", &.{}));
    try testing.expectEqual(@as(i32, 1), hctx.add_calls);
    try testing.expectEqual(@as(i64, 42), try callI64(&c, "use_mul", &.{}));
    try testing.expectEqual(@as(i32, 1), hctx.mul_calls);
    // host returned f64 7.9, declared result is i32 -> coerced to 7
    try testing.expectEqual(@as(i32, 7), try callI32(&c, "use_hostnum", &.{}));
    // unregistered import traps with UnsupportedImport
    try testing.expectEqual(@as(i32, -1), c.callCode("use_missing", &.{}, &.{}));
    try testing.expectEqualStrings("UnsupportedImport", c.lastError());
}
