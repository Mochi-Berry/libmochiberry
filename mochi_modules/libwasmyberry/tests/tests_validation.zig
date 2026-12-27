//! Hardening/validation tests: structural call_indirect types, export/limits/
//! elem/type validation, and ref.null global initializers.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const i32v = common.i32v;
const Ctx = common.Ctx;
const callI32 = common.callI32;

fn expectParseFails(wasm: []const u8) !void {
    const mod = w.wasmy_module_parse(wasm.ptr, wasm.len);
    if (mod != null) w.wasmy_module_free(mod);
    try testing.expect(mod == null);
}

test "call_indirect compares function types structurally (duplicate type entries)" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    // t0 and t1 are structurally identical but distinct indices.
    try b.addTypes(&.{
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t0 wrapper
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t1 target (identical)
    });
    try b.addFunctions(&.{ 0, 1 }); // f0 wrapper type t0, f1 target type t1
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 1 } }});
    try b.addExports(&.{.{ .name = "dispatch", .kind = 0, .index = 0 }});
    try b.addElemFuncs(0, 0, 0, &.{1});
    try b.addCode(&.{
        .{ .code = &.{ 0x20, 0, 0x41, 0, 0x11, 0, 0 } }, // local.get0; i32.const 0; call_indirect t0 table0
        .{ .code = &.{ 0x20, 0, 0x41, 10, 0x6A } }, // f1: local.get0 + 10
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());
    try testing.expectEqual(@as(i32, 17), try callI32(&c, "dispatch", &.{i32v(7)}));
}

test "module validation rejects bad export, duplicate export, bad limits, bad elem/type index" {
    // Invalid export index
    {
        var b = try B.init(testing.allocator);
        defer b.deinit();
        try b.addTypes(&.{.{}});
        try b.addFunctions(&.{0});
        try b.addExports(&.{.{ .name = "ghost", .kind = 0, .index = 9 }});
        try b.addCode(&.{.{ .code = &.{} }});
        const wasm = try b.toOwned();
        defer testing.allocator.free(wasm);
        try expectParseFails(wasm);
    }
    // Duplicate export names
    {
        var b = try B.init(testing.allocator);
        defer b.deinit();
        try b.addTypes(&.{.{}});
        try b.addFunctions(&.{0});
        try b.addExports(&.{
            .{ .name = "dup", .kind = 0, .index = 0 },
            .{ .name = "dup", .kind = 0, .index = 0 },
        });
        try b.addCode(&.{.{ .code = &.{} }});
        const wasm = try b.toOwned();
        defer testing.allocator.free(wasm);
        try expectParseFails(wasm);
    }
    // Memory limits min > max
    {
        var b = try B.init(testing.allocator);
        defer b.deinit();
        try b.addMemories(&.{.{ .min = 2, .max = 1 }});
        const wasm = try b.toOwned();
        defer testing.allocator.free(wasm);
        try expectParseFails(wasm);
    }
    // Element segment references non-existent function
    {
        var b = try B.init(testing.allocator);
        defer b.deinit();
        try b.addTypes(&.{.{}});
        try b.addFunctions(&.{0});
        try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 1 } }});
        try b.addElemFuncs(0, 0, 0, &.{5});
        try b.addCode(&.{.{ .code = &.{} }});
        const wasm = try b.toOwned();
        defer testing.allocator.free(wasm);
        try expectParseFails(wasm);
    }
    // Function uses out-of-range type index
    {
        var b = try B.init(testing.allocator);
        defer b.deinit();
        try b.addTypes(&.{.{}});
        try b.addFunctions(&.{5});
        try b.addCode(&.{.{ .code = &.{} }});
        const wasm = try b.toOwned();
        defer testing.allocator.free(wasm);
        try expectParseFails(wasm);
    }
}

test "global initializer supports ref.null funcref" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{.{ .results = &.{.i32} }});
    try b.addFunctions(&.{0});
    try b.addGlobals(&.{.{ .valtype = .funcref, .mutable = false, .init_ref_null = true }});
    try b.addExports(&.{.{ .name = "is_null", .kind = 0, .index = 0 }});
    try b.addCode(&.{.{ .code = &.{ 0x23, 0, 0xD1 } }}); // global.get 0; ref.is_null
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "is_null", &.{}));
}
