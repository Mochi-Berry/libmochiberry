//! Numeric edge cases: trapping vs saturating truncation, division overflow,
//! bit-count ops, sign extension, reinterpret, min/max/NaN, multi-value results.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const WasmyValue = common.WasmyValue;
const i32v = common.i32v;
const i64v = common.i64v;
const f32v = common.f32v;
const f64v = common.f64v;
const asI32 = common.asI32;
const asI64 = common.asI64;
const Ctx = common.Ctx;
const callI32 = common.callI32;
const callI64 = common.callI64;
const callF32 = common.callF32;
const callF64 = common.callF64;

fn buildNumericModule() ![]u8 {
    var b = try B.init(testing.allocator);
    errdefer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t0
        .{ .params = &.{ .i64, .i64 }, .results = &.{.i64} }, // t1
        .{ .params = &.{.f32}, .results = &.{.i32} }, // t2
        .{ .params = &.{.f64}, .results = &.{.i32} }, // t3
        .{ .params = &.{.f64}, .results = &.{.f64} }, // t4
        .{ .params = &.{.f32}, .results = &.{.f32} }, // t5
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t6
        .{ .params = &.{.i64}, .results = &.{.i64} }, // t7
        .{ .results = &.{ .i32, .i32 } }, // t8 multi-value
        .{ .params = &.{ .i32, .i32, .i32 }, .results = &.{.i32} }, // t9
        .{ .params = &.{ .f64, .f64 }, .results = &.{.f64} }, // t10
        .{ .params = &.{.i32}, .results = &.{.i64} }, // t11
        .{ .params = &.{.f64}, .results = &.{.i64} }, // t12
        .{ .params = &.{.i64}, .results = &.{.i32} }, // t13
    });
    try b.addFunctions(&.{
        0, 0, 0, 0, 0, // 0..4 i32 binops
        1, 1, // 5..6 i64 binops
        2, 3, // 7..8 trapping trunc
        2, 3, // 9..10 sat trunc
        5, 4, 5, // 11..13 f32 sqrt, f64 sqrt, f32 nearest
        10, // 14 f64 min
        6, 6, 6, 6, 6, // 15..19 popcnt,clz,ctz,extend8,extend16
        7, 11, // 20..21 i64 extend32_s, extend_i32_u
        8, // 22 pair
        9, // 23 select
        10, // 24 copysign
        2, 12, 13, // 25 f32 reinterpret, 26 f64 reinterpret, 27 wrap
        4, // 28 ceil
        0, // 29 div_u
    });
    try b.addExports(&.{
        .{ .name = "i32_div_s", .kind = 0, .index = 0 },
        .{ .name = "i32_rem_s", .kind = 0, .index = 1 },
        .{ .name = "i32_rotl", .kind = 0, .index = 2 },
        .{ .name = "i32_shl", .kind = 0, .index = 3 },
        .{ .name = "i32_shr_s", .kind = 0, .index = 4 },
        .{ .name = "i64_div_s", .kind = 0, .index = 5 },
        .{ .name = "i64_rem_s", .kind = 0, .index = 6 },
        .{ .name = "i32_trunc_f32_s", .kind = 0, .index = 7 },
        .{ .name = "i32_trunc_f64_s", .kind = 0, .index = 8 },
        .{ .name = "trunc_sat_f32_s", .kind = 0, .index = 9 },
        .{ .name = "trunc_sat_f64_s", .kind = 0, .index = 10 },
        .{ .name = "f32_sqrt", .kind = 0, .index = 11 },
        .{ .name = "f64_sqrt", .kind = 0, .index = 12 },
        .{ .name = "f32_nearest", .kind = 0, .index = 13 },
        .{ .name = "f64_min", .kind = 0, .index = 14 },
        .{ .name = "i32_popcnt", .kind = 0, .index = 15 },
        .{ .name = "i32_clz", .kind = 0, .index = 16 },
        .{ .name = "i32_ctz", .kind = 0, .index = 17 },
        .{ .name = "i32_extend8_s", .kind = 0, .index = 18 },
        .{ .name = "i32_extend16_s", .kind = 0, .index = 19 },
        .{ .name = "i64_extend32_s", .kind = 0, .index = 20 },
        .{ .name = "i64_extend_i32_u", .kind = 0, .index = 21 },
        .{ .name = "pair", .kind = 0, .index = 22 },
        .{ .name = "select32", .kind = 0, .index = 23 },
        .{ .name = "f64_copysign", .kind = 0, .index = 24 },
        .{ .name = "f32_reinterpret", .kind = 0, .index = 25 },
        .{ .name = "f64_reinterpret", .kind = 0, .index = 26 },
        .{ .name = "i32_wrap_i64", .kind = 0, .index = 27 },
        .{ .name = "f64_ceil", .kind = 0, .index = 28 },
        .{ .name = "i32_div_u", .kind = 0, .index = 29 },
    });
    try b.addCode(&.{
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x6D } }, // 0 i32.div_s
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x6F } }, // 1 i32.rem_s
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x77 } }, // 2 i32.rotl
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x74 } }, // 3 i32.shl
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x75 } }, // 4 i32.shr_s
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x7F } }, // 5 i64.div_s
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x81 } }, // 6 i64.rem_s
        .{ .code = &.{ 0x20, 0, 0xA8 } }, // 7 i32.trunc_f32_s
        .{ .code = &.{ 0x20, 0, 0xAA } }, // 8 i32.trunc_f64_s
        .{ .code = &.{ 0x20, 0, 0xFC, 0 } }, // 9 i32.trunc_sat_f32_s
        .{ .code = &.{ 0x20, 0, 0xFC, 2 } }, // 10 i32.trunc_sat_f64_s
        .{ .code = &.{ 0x20, 0, 0x91 } }, // 11 f32.sqrt
        .{ .code = &.{ 0x20, 0, 0x9F } }, // 12 f64.sqrt
        .{ .code = &.{ 0x20, 0, 0x90 } }, // 13 f32.nearest
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0xA4 } }, // 14 f64.min
        .{ .code = &.{ 0x20, 0, 0x69 } }, // 15 i32.popcnt
        .{ .code = &.{ 0x20, 0, 0x67 } }, // 16 i32.clz
        .{ .code = &.{ 0x20, 0, 0x68 } }, // 17 i32.ctz
        .{ .code = &.{ 0x20, 0, 0xC0 } }, // 18 i32.extend8_s
        .{ .code = &.{ 0x20, 0, 0xC1 } }, // 19 i32.extend16_s
        .{ .code = &.{ 0x20, 0, 0xC4 } }, // 20 i64.extend32_s
        .{ .code = &.{ 0x20, 0, 0xAD } }, // 21 i64.extend_i32_u
        .{ .code = &.{ 0x41, 7, 0x41, 9 } }, // 22 pair: (7,9)
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0x1B } }, // 23 select
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0xA6 } }, // 24 f64.copysign
        .{ .code = &.{ 0x20, 0, 0xBC } }, // 25 i32.reinterpret_f32
        .{ .code = &.{ 0x20, 0, 0xBD } }, // 26 i64.reinterpret_f64
        .{ .code = &.{ 0x20, 0, 0xA7 } }, // 27 i32.wrap_i64
        .{ .code = &.{ 0x20, 0, 0x9B } }, // 28 f64.ceil
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x6E } }, // 29 i32.div_u
    });
    return try b.toOwned();
}

test "numeric edge cases: traps, saturation, bit ops, reinterpret, multi-value" {
    const wasm = try buildNumericModule();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // signed division truncates toward zero and traps on overflow/zero
    try testing.expectEqual(@as(i32, 3), try callI32(&c, "i32_div_s", &.{ i32v(7), i32v(2) }));
    try testing.expectEqual(@as(i32, -3), try callI32(&c, "i32_div_s", &.{ i32v(-7), i32v(2) }));
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_div_s", &.{ i32v(std.math.minInt(i32)), i32v(-1) }, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_div_s", &.{ i32v(1), i32v(0) }, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    // rem_s: INT_MIN % -1 == 0 (not a trap), rem by zero traps
    try testing.expectEqual(@as(i32, -1), try callI32(&c, "i32_rem_s", &.{ i32v(-7), i32v(2) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "i32_rem_s", &.{ i32v(std.math.minInt(i32)), i32v(-1) }));
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_rem_s", &.{ i32v(1), i32v(0) }, &.{}));
    // unsigned division interprets negative bit patterns as large unsigned
    try testing.expectEqual(@as(i32, 0x7FFFFFFF), try callI32(&c, "i32_div_u", &.{ i32v(-1), i32v(2) }));

    // rotations/shifts
    try testing.expectEqual(@as(i32, 0x34567812), try callI32(&c, "i32_rotl", &.{ i32v(0x12345678), i32v(8) }));
    try testing.expectEqual(@as(i32, std.math.minInt(i32)), try callI32(&c, "i32_shl", &.{ i32v(1), i32v(31) }));
    try testing.expectEqual(@as(i32, -4), try callI32(&c, "i32_shr_s", &.{ i32v(-8), i32v(1) }));

    // i64 division traps
    try testing.expectEqual(@as(i64, -4), try callI64(&c, "i64_div_s", &.{ i64v(-9), i64v(2) }));
    try testing.expectEqual(@as(i64, -1), try callI64(&c, "i64_rem_s", &.{ i64v(-9), i64v(2) }));
    try testing.expectEqual(@as(i32, -1), c.callCode("i64_div_s", &.{ i64v(std.math.minInt(i64)), i64v(-1) }, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    try testing.expectEqual(@as(i64, 0), try callI64(&c, "i64_rem_s", &.{ i64v(std.math.minInt(i64)), i64v(-1) }));
    // f64 argument tag is coerced to i64 parameter by the C ABI
    try testing.expectEqual(@as(i64, -4), try callI64(&c, "i64_div_s", &.{ f64v(-9.0), i64v(2) }));

    // trapping float -> int conversions
    try testing.expectEqual(@as(i32, 3), try callI32(&c, "i32_trunc_f32_s", &.{f32v(3.9)}));
    try testing.expectEqual(@as(i32, -3), try callI32(&c, "i32_trunc_f32_s", &.{f32v(-3.9)}));
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_trunc_f32_s", &.{f32v(std.math.nan(f32))}, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_trunc_f32_s", &.{f32v(2147483648.0)}, &.{}));
    try testing.expectEqualStrings("Trap", c.lastError());
    try testing.expectEqual(@as(i32, -2), try callI32(&c, "i32_trunc_f64_s", &.{f64v(-2.5)}));
    try testing.expectEqual(@as(i32, -1), c.callCode("i32_trunc_f64_s", &.{f64v(1e20)}, &.{}));

    // saturating truncation never traps
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "trunc_sat_f32_s", &.{f32v(std.math.nan(f32))}));
    try testing.expectEqual(@as(i32, std.math.maxInt(i32)), try callI32(&c, "trunc_sat_f32_s", &.{f32v(std.math.inf(f32))}));
    try testing.expectEqual(@as(i32, std.math.minInt(i32)), try callI32(&c, "trunc_sat_f32_s", &.{f32v(-std.math.inf(f32))}));
    try testing.expectEqual(@as(i32, -3), try callI32(&c, "trunc_sat_f32_s", &.{f32v(-3.9)}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "trunc_sat_f64_s", &.{f64v(std.math.nan(f64))}));
    try testing.expectEqual(@as(i32, std.math.maxInt(i32)), try callI32(&c, "trunc_sat_f64_s", &.{f64v(1e20)}));
    try testing.expectEqual(@as(i32, std.math.minInt(i32)), try callI32(&c, "trunc_sat_f64_s", &.{f64v(-1e20)}));

    // floats
    try testing.expectEqual(@as(f32, 3.0), try callF32(&c, "f32_sqrt", &.{f32v(9.0)}));
    try testing.expectApproxEqAbs(@as(f64, 1.4142135623730951), try callF64(&c, "f64_sqrt", &.{f64v(2.0)}), 1e-12);
    try testing.expectEqual(@as(f32, 2.0), try callF32(&c, "f32_nearest", &.{f32v(2.5)}));
    try testing.expectEqual(@as(f32, 4.0), try callF32(&c, "f32_nearest", &.{f32v(3.5)}));
    try testing.expect(std.math.isNan(try callF64(&c, "f64_min", &.{ f64v(std.math.nan(f64)), f64v(1.0) })));
    const min_zero = try callF64(&c, "f64_min", &.{ f64v(-0.0), f64v(0.0) });
    try testing.expect(std.math.signbit(min_zero));
    try testing.expectEqual(@as(f64, -3.0), try callF64(&c, "f64_copysign", &.{ f64v(3.0), f64v(-1.0) }));
    try testing.expectEqual(@as(f64, -1.0), try callF64(&c, "f64_ceil", &.{f64v(-1.2)}));

    // bit-count and sign-extension ops
    try testing.expectEqual(@as(i32, 16), try callI32(&c, "i32_popcnt", &.{i32v(@bitCast(@as(u32, 0xF0F0F0F0)))})); // 0xF0F0F0F0
    try testing.expectEqual(@as(i32, 31), try callI32(&c, "i32_clz", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 3), try callI32(&c, "i32_ctz", &.{i32v(8)}));
    try testing.expectEqual(@as(i32, -1), try callI32(&c, "i32_extend8_s", &.{i32v(0xFF)}));
    try testing.expectEqual(@as(i32, 127), try callI32(&c, "i32_extend8_s", &.{i32v(0x7F)}));
    try testing.expectEqual(@as(i32, -32768), try callI32(&c, "i32_extend16_s", &.{i32v(0x8000)}));
    try testing.expectEqual(@as(i64, -1), try callI64(&c, "i64_extend32_s", &.{i64v(0xFFFFFFFF)}));
    try testing.expectEqual(@as(i64, 4294967295), try callI64(&c, "i64_extend_i32_u", &.{i32v(-1)}));

    // reinterpret / wrap
    try testing.expectEqual(@as(i32, 0x3F800000), try callI32(&c, "f32_reinterpret", &.{f32v(1.0)}));
    try testing.expectEqual(@as(i64, 0x3FF0000000000000), try callI64(&c, "f64_reinterpret", &.{f64v(1.0)}));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "i32_wrap_i64", &.{i64v(0x100000002)}));

    // select
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "select32", &.{ i32v(10), i32v(20), i32v(1) }));
    try testing.expectEqual(@as(i32, 20), try callI32(&c, "select32", &.{ i32v(10), i32v(20), i32v(0) }));

    // multi-value results
    var out: [2]WasmyValue = undefined;
    const n = try c.invoke("pair", &.{}, &out);
    try testing.expectEqual(@as(usize, 2), n);
    try testing.expectEqual(@as(i32, 7), asI32(out[0]));
    try testing.expectEqual(@as(i32, 9), asI32(out[1]));
}
