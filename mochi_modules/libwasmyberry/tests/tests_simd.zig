//! WebAssembly SIMD (v128) tests: all standard 0xFD opcode families.
//! C ABI test functions take/return scalar values and exercise v128 internally.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const i32v = common.i32v;
const i64v = common.i64v;
const asF32 = common.asF32;
const asF64 = common.asF64;
const asI32 = common.asI32;
const asI64 = common.asI64;
const Ctx = common.Ctx;
const callI32 = common.callI32;
const callI64 = common.callI64;
const callF32 = common.callF32;
const callF64 = common.callF64;

fn bytesI32(vals: [4]i32) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u32 = @bitCast(v);
        b[i * 4] = @truncate(u);
        b[i * 4 + 1] = @truncate(u >> 8);
        b[i * 4 + 2] = @truncate(u >> 16);
        b[i * 4 + 3] = @truncate(u >> 24);
    }
    return b;
}
fn bytesI64(vals: [2]i64) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u64 = @bitCast(v);
        var k: usize = 0;
        while (k < 8) : (k += 1) b[i * 8 + k] = @truncate(u >> @intCast(8 * k));
    }
    return b;
}
fn bytesI16(vals: [8]i16) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u16 = @bitCast(v);
        b[i * 2] = @truncate(u);
        b[i * 2 + 1] = @truncate(u >> 8);
    }
    return b;
}
fn bytesF32(vals: [4]f32) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u32 = @bitCast(v);
        b[i * 4] = @truncate(u);
        b[i * 4 + 1] = @truncate(u >> 8);
        b[i * 4 + 2] = @truncate(u >> 16);
        b[i * 4 + 3] = @truncate(u >> 24);
    }
    return b;
}
fn bytesF64(vals: [2]f64) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u64 = @bitCast(v);
        var k: usize = 0;
        while (k < 8) : (k += 1) b[i * 8 + k] = @truncate(u >> @intCast(8 * k));
    }
    return b;
}
fn bytesI8(vals: [16]i8) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| b[i] = @bitCast(v);
    return b;
}
fn bytesBf16(vals: [8]f32) [16]u8 {
    var b: [16]u8 = undefined;
    for (vals, 0..) |v, i| {
        const u: u32 = @bitCast(v);
        const bits: u16 = @truncate(u >> 16);
        b[i * 2] = @truncate(bits);
        b[i * 2 + 1] = @truncate(bits >> 8);
    }
    return b;
}

const CW = struct {
    a: std.ArrayList(u8),

    fn init(allocator: std.mem.Allocator) CW {
        return .{ .a = std.ArrayList(u8).init(allocator) };
    }
    fn deinit(self: *CW) void {
        self.a.deinit();
    }
    fn take(self: *CW) ![]u8 {
        return try self.a.toOwnedSlice();
    }
    fn u8v(self: *CW, v: u8) !void {
        try self.a.append(v);
    }
    fn uleb(self: *CW, v0: u64) !void {
        var v = v0;
        while (true) {
            var b: u8 = @truncate(v & 0x7f);
            v >>= 7;
            if (v != 0) b |= 0x80;
            try self.a.append(b);
            if (v == 0) break;
        }
    }
    fn sleb(self: *CW, v0: i64) !void {
        var v = v0;
        while (true) {
            const b: u8 = @truncate(@as(u64, @bitCast(v)) & 0x7f);
            v >>= 7;
            const done = (v == 0 and (b & 0x40) == 0) or (v == -1 and (b & 0x40) != 0);
            try self.a.append(if (done) b else (b | 0x80));
            if (done) break;
        }
    }
    fn op(self: *CW, code: u8) !void {
        try self.u8v(code);
    }
    fn i32c(self: *CW, v: i32) !void {
        try self.op(0x41);
        try self.sleb(v);
    }
    fn i64c(self: *CW, v: i64) !void {
        try self.op(0x42);
        try self.sleb(v);
    }
    fn localGet(self: *CW, idx: u32) !void {
        try self.op(0x20);
        try self.uleb(idx);
    }
    fn simd(self: *CW, code: u32) !void {
        try self.op(0xFD);
        try self.uleb(code);
    }
    fn simdMem(self: *CW, code: u32, align_log2: u32, offset: u32) !void {
        try self.simd(code);
        try self.uleb(align_log2);
        try self.uleb(offset);
    }
    fn simdLane(self: *CW, code: u32, lane: u8) !void {
        try self.simd(code);
        try self.u8v(lane);
    }
    fn simdMemLane(self: *CW, code: u32, align_log2: u32, offset: u32, lane: u8) !void {
        try self.simd(code);
        try self.uleb(align_log2);
        try self.uleb(offset);
        try self.u8v(lane);
    }
    fn vconst(self: *CW, bytes: [16]u8) !void {
        try self.simd(0x0C);
        try self.a.appendSlice(&bytes);
    }
    fn shuffle(self: *CW, lanes: [16]u8) !void {
        try self.simd(0x0D);
        try self.a.appendSlice(&lanes);
    }
};

const BodyFn = struct { name: []const u8, type_idx: u32, code: []const u8 };

fn buildSimdModule(allocator: std.mem.Allocator, funcs: []const BodyFn) ![]u8 {
    var b = try B.init(allocator);
    errdefer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t0
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t1
        .{ .results = &.{.i32} }, // t2
        .{ .results = &.{.i64} }, // t3
        .{ .results = &.{.f32} }, // t4
        .{ .results = &.{.f64} }, // t5
        .{ .params = &.{.i32}, .results = &.{.i64} }, // t6
    });
    var ft = try allocator.alloc(u32, funcs.len);
    defer allocator.free(ft);
    var exps = try allocator.alloc(W.ExportDef, funcs.len);
    defer allocator.free(exps);
    var codes = try allocator.alloc(W.CodeEntry, funcs.len);
    defer allocator.free(codes);
    for (funcs, 0..) |f, i| {
        ft[i] = f.type_idx;
        exps[i] = .{ .name = f.name, .kind = 0, .index = @intCast(i) };
        codes[i] = .{ .code = f.code };
    }
    try b.addFunctions(ft);
    try b.addMemories(&.{.{ .min = 1 }});
    try b.addGlobals(&.{.{ .valtype = .v128, .mutable = false, .init_v128 = bytesI32(.{ 5, 6, 7, 8 }) }});
    try b.addExports(exps);
    try b.addCode(codes);
    return try b.toOwned();
}

test "SIMD v128: full standard 0xFD opcode family coverage" {
    const allocator = testing.allocator;
    var code_store = std.ArrayList([]u8).init(allocator);
    defer {
        for (code_store.items) |cs| allocator.free(cs);
        code_store.deinit();
    }
    var funcs = std.ArrayList(BodyFn).init(allocator);
    defer funcs.deinit();

    // Helper to append a function built with CW.a
    const Add = struct {
        allocator_: std.mem.Allocator,
        store: *std.ArrayList([]u8),
        list: *std.ArrayList(BodyFn),
        fn add(self: *@This(), name: []const u8, ti: u32, bytes: []const u8) !void {
            const owned = try self.allocator_.dupe(u8, bytes);
            try self.store.append(owned);
            try self.list.append(.{ .name = name, .type_idx = ti, .code = owned });
        }
    };
    var adder = Add{ .allocator_ = allocator, .store = &code_store, .list = &funcs };

    // 1. i32_add_splat(a,b) = (a,b splatted i32x4 and added).lane1
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.simd(0x11); // i32x4.splat
        try c.localGet(1);
        try c.simd(0x11);
        try c.simd(0xAE); // i32x4.add
        try c.simdLane(0x1B, 1); // i32x4.extract_lane
        try adder.add("i32_add_splat", 0, c.a.items);
    }
    // 2. i8_add_sat: 100 + 100 saturating signed -> 127
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x6F); // i8x16.add_sat_s
        try c.simdLane(0x15, 0); // extract_lane_s
        try adder.add("i8_add_sat", 2, c.a.items);
    }
    // 3. i8_add_sat_neg: -100 + -100 -> -128
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ -100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x6F);
        try c.simdLane(0x15, 0);
        try adder.add("i8_add_sat_neg", 2, c.a.items);
    }
    // 4. i8_sub_sat_u: 5 - 10 -> 0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x73); // i8x16.sub_sat_u
        try c.simdLane(0x16, 0); // extract_lane_u
        try adder.add("i8_sub_sat_u", 2, c.a.items);
    }
    // 5. i16_q15mulr: 16384 * 16384 -> 8192
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI16(.{ 16384, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ 16384, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x82); // i16x8.q15mulr_sat_s
        try c.simdLane(0x18, 0); // i16x8.extract_lane_s
        try adder.add("i16_q15mulr", 2, c.a.items);
    }
    // 6. i16_extmul: low_i8x16_s lane1 = 3*5 = 15
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x9C); // i16x8.extmul_low_i8x16_s
        try c.simdLane(0x18, 1);
        try adder.add("i16_extmul", 2, c.a.items);
    }
    // 7. i32_dot: lane1 = 3*7 + 4*8 = 53
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI16(.{ 1, 2, 3, 4, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ 5, 6, 7, 8, 0, 0, 0, 0 }));
        try c.simd(0xBA); // i32x4.dot_i16x8_s
        try c.simdLane(0x1B, 1);
        try adder.add("i32_dot", 2, c.a.items);
    }
    // 8. i8_pairwise: lane0=3, lane1=-7
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 1, 2, -3, -4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x7C); // i16x8.extadd_pairwise_i8x16_s
        try c.simdLane(0x18, 1); // lane1 = -3 + -4 = -7
        try adder.add("i8_pairwise", 2, c.a.items);
    }
    // 9. i8_avgr: (255+0+1)/2 = 128
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x7B); // i8x16.avgr_u
        try c.simdLane(0x16, 0);
        try adder.add("i8_avgr", 2, c.a.items);
    }
    // 10. i8_popcnt: popcnt(0xF0) = 4
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x62);
        try c.simdLane(0x16, 0);
        try adder.add("i8_popcnt", 2, c.a.items);
    }
    // 11. bitmask: bytes with high bit at lanes 0,2,5 -> 1|4|32 = 37
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -128, 0, -128, 0, 0, -128, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x64); // i8x16.bitmask
        try adder.add("bitmask_test", 2, c.a.items);
    }
    // 12. all_true: all lanes non-zero -> 1
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }));
        try c.simd(0x63); // i8x16.all_true
        try adder.add("all_true_test", 2, c.a.items);
    }
    // 13. any_true on zero -> 0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x53); // v128.any_true
        try adder.add("any_true_test", 2, c.a.items);
    }
    // 14. narrow_s test: lane0=127, lane1=-128, lane8=-5 -> sum = -6
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI16(.{ 300, -300, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ -5, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x65); // i8x16.narrow_i16x8_s
        try c.simdLane(0x15, 0); // 127
        try c.vconst(bytesI16(.{ 300, -300, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ -5, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x65);
        try c.simdLane(0x15, 1); // -128
        try c.op(0x6A);
        try c.vconst(bytesI16(.{ 300, -300, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ -5, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x65);
        try c.simdLane(0x15, 8); // -5
        try c.op(0x6A);
        try adder.add("narrow_test", 2, c.a.items);
    }
    // 15. extend_high_i8x16_s: lane0(source 8)=0xFF -> -1, lane1=1 -> 1, sum 0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 0, 0, 0, 0, 0, 0, 0, 0, -1, 1, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x88); // i16x8.extend_high_i8x16_s
        try c.simdLane(0x18, 0); // -1
        try c.vconst(bytesI8(.{ 0, 0, 0, 0, 0, 0, 0, 0, -1, 1, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x88);
        try c.simdLane(0x18, 1); // 1
        try c.op(0x6A); // -1 + 1 = 0
        try adder.add("extend_high_test", 2, c.a.items);
    }
    // 16. shifts: (1 << 3) + (-8 >>s 1) = 8 + (-4) = 4
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI32(.{ 1, -8, 0, 0 }));
        try c.i32c(3);
        try c.simd(0xAB); // i32x4.shl
        try c.simdLane(0x1B, 0); // 8
        try c.vconst(bytesI32(.{ 1, -8, 0, 0 }));
        try c.i32c(1);
        try c.simd(0xAC); // i32x4.shr_s
        try c.simdLane(0x1B, 1); // -4
        try c.op(0x6A);
        try adder.add("shifts_test", 2, c.a.items);
    }
    // 17. abs/neg: abs(-5)=5, neg(3)=-3 -> sum 2
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -5, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x60); // i8x16.abs
        try c.simdLane(0x15, 0); // 5
        try c.vconst(bytesI8(.{ -5, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x61); // i8x16.neg
        try c.simdLane(0x15, 1); // -3
        try c.op(0x6A);
        try adder.add("abs_neg_test", 2, c.a.items);
    }
    // 18. v128 global init lane1 = 6
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.op(0x23);
        try c.uleb(0);
        try c.simdLane(0x1B, 1);
        try adder.add("global_v128_test", 2, c.a.items);
    }
    // 19. mem_store_load: store [7,8,9,10] at 128, load, lane2 = 9
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.i32c(128);
        try c.vconst(bytesI32(.{ 7, 8, 9, 10 }));
        try c.simdMem(0x0B, 4, 0); // v128.store
        try c.i32c(128);
        try c.simdMem(0x00, 4, 0); // v128.load
        try c.simdLane(0x1B, 2);
        try adder.add("mem_store_load", 2, c.a.items);
    }
    // 20. load8_splat(addr) -> lane0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.simdMem(0x07, 0, 0);
        try c.simdLane(0x1B, 0);
        try adder.add("mem_load8_splat", 1, c.a.items);
    }
    // 21. load32_zero(addr): lane0 + lane1 (lane1 must be 0)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.simdMem(0x5C, 2, 0);
        try c.simdLane(0x1B, 0);
        try c.localGet(0);
        try c.simdMem(0x5C, 2, 0);
        try c.simdLane(0x1B, 1);
        try c.op(0x6A);
        try adder.add("mem_load32_zero", 1, c.a.items);
    }
    // 22. load32_lane(addr): replace lane1 with memory value
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.vconst(bytesI32(.{ 100, 200, 300, 400 }));
        try c.simdMemLane(0x56, 2, 0, 1); // v128.load32_lane align=4? align is log2 -> 2 means 4 bytes
        try c.simdLane(0x1B, 1);
        try adder.add("mem_load_lane", 1, c.a.items);
    }
    // 23. store32_lane(addr): store lane2=33 then i32.load(addr)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.vconst(bytesI32(.{ 11, 22, 33, 44 }));
        try c.simdMemLane(0x5A, 2, 0, 2);
        try c.localGet(0);
        try c.op(0x28);
        try c.uleb(2);
        try c.uleb(0);
        try adder.add("mem_store_lane", 1, c.a.items);
    }
    // 24. simd_oob(addr): v128.load at addr (traps near memory end)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.simdMem(0x00, 4, 0);
        try c.simdLane(0x1B, 0);
        try adder.add("simd_oob", 1, c.a.items);
    }
    // 25. f32x4_sqrt([4,9,16,25]).lane2 = 4.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 4.0, 9.0, 16.0, 25.0 }));
        try c.simd(0xE3);
        try c.simdLane(0x1F, 2);
        try adder.add("f32x4_sqrt", 4, c.a.items);
    }
    // 26. f32x4_arith: (a + b).lane1 = 22.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 1.0, 2.0, 3.0, 4.0 }));
        try c.vconst(bytesF32(.{ 10.0, 20.0, 30.0, 40.0 }));
        try c.simd(0xE4); // f32x4.add
        try c.simdLane(0x1F, 1);
        try adder.add("f32x4_arith", 4, c.a.items);
    }
    // 27. f64x2_promote_low_f32x4 lane1 = 2.5
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 1.5, 2.5, 3.5, 4.5 }));
        try c.simd(0x5F);
        try c.simdLane(0x21, 1);
        try adder.add("f64x2_promote", 5, c.a.items);
    }
    // 28. f32x4_demote_f64x2_zero lane1 = 4.5
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 3.5, 4.5 }));
        try c.simd(0x5E);
        try c.simdLane(0x1F, 1);
        try adder.add("f32x4_demote", 4, c.a.items);
    }
    // 29. i32x4_trunc_sat_f32x4_s lane3 = -3 (and lanes 0..2: 0, max, min)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ std.math.nan(f32), 1e20, -1e20, -3.9 }));
        try c.simd(0xF8);
        try c.simdLane(0x1B, 3);
        try adder.add("i32x4_trunc_sat", 2, c.a.items);
    }
    // 30. same lane0 NaN -> 0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ std.math.nan(f32), 1e20, -1e20, -3.9 }));
        try c.simd(0xF8);
        try c.simdLane(0x1B, 0);
        try adder.add("i32x4_trunc_nan", 2, c.a.items);
    }
    // 31. lane1 overflow -> maxInt(i32)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ std.math.nan(f32), 1e20, -1e20, -3.9 }));
        try c.simd(0xF8);
        try c.simdLane(0x1B, 1);
        try adder.add("i32x4_trunc_max", 2, c.a.items);
    }
    // 32. f32x4_convert_i32x4_s lane1 = 3.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI32(.{ -2, 3, 0, 4 }));
        try c.simd(0xFA);
        try c.simdLane(0x1F, 1);
        try adder.add("f32x4_convert", 4, c.a.items);
    }
    // 33. f64x2_convert_low_i32x4_u lane0 = 4294967295.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI32(.{ -1, 5, 0, 0 }));
        try c.simd(0xFF);
        try c.simdLane(0x21, 0);
        try adder.add("f64x2_convert_u", 5, c.a.items);
    }
    // 34. i32x4.trunc_sat_f64x2_s_zero: lane0*100 + lane1 + lane2*10000 = 698
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 7.9, -2.9 }));
        try c.simd(0xFC);
        try c.simdLane(0x1B, 0);
        try c.i32c(100);
        try c.op(0x6C); // mul
        try c.vconst(bytesF64(.{ 7.9, -2.9 }));
        try c.simd(0xFC);
        try c.simdLane(0x1B, 1);
        try c.op(0x6A);
        try c.vconst(bytesF64(.{ 7.9, -2.9 }));
        try c.simd(0xFC);
        try c.simdLane(0x1B, 2);
        try c.i32c(10000);
        try c.op(0x6C);
        try c.op(0x6A);
        try adder.add("i32x4_trunc_f64_zero", 2, c.a.items);
    }
    // 35. shuffle_reverse: reverse 0..15 -> first byte 15
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }));
        try c.vconst(bytesI8(.{ 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 }));
        try c.shuffle(.{ 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 });
        try c.simdLane(0x16, 0);
        try adder.add("shuffle_reverse", 2, c.a.items);
    }
    // 36. swizzle: data[3]=40, idx lane4=255 -> 0 => 40 + 0*1000
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 10, 20, 30, 40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 3, 2, 1, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }));
        try c.simd(0x0E); // swizzle
        try c.simdLane(0x16, 0);
        try c.vconst(bytesI8(.{ 10, 20, 30, 40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 3, 2, 1, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }));
        try c.simd(0x0E);
        try c.simdLane(0x16, 4);
        try c.i32c(1000);
        try c.op(0x6C);
        try c.op(0x6A);
        try adder.add("swizzle_test", 2, c.a.items);
    }
    // 37. shuffle cross: lane1 = B[0] = 100
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 100, 101, 102, 103, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.shuffle(.{ 0, 16, 1, 17, 2, 18, 3, 19, 0, 0, 0, 0, 0, 0, 0, 0 });
        try c.simdLane(0x16, 1);
        try adder.add("shuffle_cross", 2, c.a.items);
    }
    // 38. replace_lane: [1,2,3,4], replace lane2=99 -> lane2*100 + lane1 = 9902
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI32(.{ 1, 2, 3, 4 }));
        try c.i32c(99);
        try c.simdLane(0x1C, 2); // i32x4.replace_lane
        try c.simdLane(0x1B, 2);
        try c.i32c(100);
        try c.op(0x6C);
        try c.vconst(bytesI32(.{ 1, 2, 3, 4 }));
        try c.i32c(99);
        try c.simdLane(0x1C, 2);
        try c.simdLane(0x1B, 1);
        try c.op(0x6A);
        try adder.add("lane_replace_test", 2, c.a.items);
    }
    // 39. bitselect: (0xAA & 0xF0) | (0x55 & ~0xF0) = 0xA5
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86 })); // 0xAA
        try c.vconst(bytesI8(.{ 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55 }));
        try c.vconst(bytesI8(.{ -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16 })); // 0xF0
        try c.simd(0x52); // bitselect
        try c.simdLane(0x16, 0);
        try adder.add("bitselect_test", 2, c.a.items);
    }
    // 40. andnot + not: (0xFF & ~0x0F) = 0xF0, not(0x0F)=0xF0 -> sum 0x1E0 = 480
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 0x0F, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x4F); // andnot
        try c.simdLane(0x16, 0);
        try c.vconst(bytesI8(.{ 0x0F, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x4D); // not
        try c.simdLane(0x16, 0);
        try c.op(0x6A);
        try adder.add("andnot_not_test", 2, c.a.items);
    }
    // 41. i64x2_add: [10^10, 2*10^10] + same -> lane0 = 2*10^10
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI64(.{ 10000000000, 20000000000 }));
        try c.vconst(bytesI64(.{ 10000000000, 20000000000 }));
        try c.simd(0xCE);
        try c.simdLane(0x1D, 0);
        try adder.add("i64x2_add", 3, c.a.items);
    }
    // 42. i64x2.eq: [5,10] == [5,20] -> lane0 all ones (-1)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI64(.{ 5, 10 }));
        try c.vconst(bytesI64(.{ 5, 20 }));
        try c.simd(0xD6);
        try c.simdLane(0x1D, 0);
        try adder.add("i64x2_cmp", 3, c.a.items);
    }
    // 43. i64x2.bitmask on [negative, positive] -> 1
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI64(.{ -5, 7 }));
        try c.simd(0xC4);
        try adder.add("i64x2_bitmask", 2, c.a.items);
    }
    // 44. f64x2_arith: div [1.5, 2.5] / [4.0, 8.0] lane0 = 0.375
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 1.5, 2.5 }));
        try c.vconst(bytesF64(.{ 4.0, 8.0 }));
        try c.simd(0xF3);
        try c.simdLane(0x21, 0);
        try adder.add("f64x2_arith", 5, c.a.items);
    }
    // 45. f64x2.min(NaN,1) -> NaN
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ std.math.nan(f64), -0.0 }));
        try c.vconst(bytesF64(.{ 1.0, 0.0 }));
        try c.simd(0xF4);
        try c.simdLane(0x21, 0);
        try adder.add("f64x2_min_nan", 5, c.a.items);
    }
    // 46. f64x2.min(-0.0, 0.0) -> -0.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ std.math.nan(f64), -0.0 }));
        try c.vconst(bytesF64(.{ 1.0, 0.0 }));
        try c.simd(0xF4);
        try c.simdLane(0x21, 1);
        try adder.add("f64x2_min_negzero", 5, c.a.items);
    }
    // 47. f64x2.pmin([1,2],[5,NaN]) lane1 = 2 (NaN compare false -> a)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 1.0, 2.0 }));
        try c.vconst(bytesF64(.{ 5.0, std.math.nan(f64) }));
        try c.simd(0xF6);
        try c.simdLane(0x21, 1);
        try adder.add("f64x2_pmin", 5, c.a.items);
    }
    // 48. f64x2.ceil([-1.2,2.1]) -> lane0=-1, lane1+... just lane1 - lane0? return lane1=3
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ -1.2, 2.1 }));
        try c.simd(0x74);
        try c.simdLane(0x21, 1);
        try adder.add("f64x2_ceil", 5, c.a.items);
    }
    // 49. f32x4.pmax([1,2],[3,NaN]) lane1 = 1 (a < b false -> a)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 1.0, 2.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 3.0, std.math.nan(f32), 0, 0 }));
        try c.simd(0xEB); // f32x4.pmax
        try c.simdLane(0x1F, 1);
        try adder.add("f32x4_pmax", 4, c.a.items);
    }
    // 50. load64_splat(addr) as i64 (type t6)
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.localGet(0);
        try c.simdMem(0x0A, 3, 0);
        try c.simdLane(0x1D, 0);
        try adder.add("mem_load64_splat", 6, c.a.items);
    }

    // ---- relaxed SIMD (0x100..0x114) ----
    // 51. relaxed_swizzle same as swizzle: lane0 = data[3] = 40
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 10, 20, 30, 40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 3, 2, 1, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }));
        try c.simd(0x100);
        try c.simdLane(0x16, 0);
        try adder.add("relaxed_swizzle", 2, c.a.items);
    }
    // 52. relaxed_trunc_f32x4_s lane0 3.9 -> 3
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 3.9, -2.9, 0.5, 1.25 }));
        try c.simd(0x101);
        try c.simdLane(0x1B, 0);
        try adder.add("relaxed_trunc", 2, c.a.items);
    }
    // 53. relaxed_trunc_f64x2_s_zero lane0 7.9 -> 7
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 7.9, -2.9 }));
        try c.simd(0x103);
        try c.simdLane(0x1B, 0);
        try adder.add("relaxed_trunc_f64", 2, c.a.items);
    }
    // 54. f32x4.relaxed_madd lane0 = 2*4+1 = 9
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 2.0, 3.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 4.0, 5.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 1.0, 1.0, 0, 0 }));
        try c.simd(0x105);
        try c.simdLane(0x1F, 0);
        try adder.add("relaxed_madd", 4, c.a.items);
    }
    // 55. f32x4.relaxed_nmadd lane0 = -(2*4)+1 = -7
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 2.0, 3.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 4.0, 5.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 1.0, 1.0, 0, 0 }));
        try c.simd(0x106);
        try c.simdLane(0x1F, 0);
        try adder.add("relaxed_nmadd", 4, c.a.items);
    }
    // 56. f64x2.relaxed_nmadd lane1 = -(2*3)+0.25 = -5.75
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF64(.{ 1.5, 2.0 }));
        try c.vconst(bytesF64(.{ 2.0, 3.0 }));
        try c.vconst(bytesF64(.{ 0.5, 0.25 }));
        try c.simd(0x108);
        try c.simdLane(0x21, 1);
        try adder.add("relaxed_nmadd_f64", 5, c.a.items);
    }
    // 57. relaxed_laneselect = bitselect -> 0xA5
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86, -86 }));
        try c.vconst(bytesI8(.{ 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55 }));
        try c.vconst(bytesI8(.{ -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16, -16 }));
        try c.simd(0x109);
        try c.simdLane(0x16, 0);
        try adder.add("relaxed_laneselect", 2, c.a.items);
    }
    // 58. relaxed min f32 lane1 = min(5, 2) = 2
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesF32(.{ 1.0, 5.0, 0, 0 }));
        try c.vconst(bytesF32(.{ 2.0, 2.0, 0, 0 }));
        try c.simd(0x10D);
        try c.simdLane(0x1F, 1);
        try adder.add("relaxed_min_f32", 4, c.a.items);
    }
    // 59. relaxed q15mulr 16384*16384 -> 8192
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI16(.{ 16384, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI16(.{ 16384, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x111);
        try c.simdLane(0x18, 0);
        try adder.add("relaxed_q15mulr", 2, c.a.items);
    }
    // 60. relaxed_dot_i8x16_i7x16_s lane0 = 2*4 + 3*5 = 23
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.simd(0x112);
        try c.simdLane(0x18, 0);
        try adder.add("relaxed_dot", 2, c.a.items);
    }
    // 61. relaxed_dot_add lane0 = (2*4+3*5) + (1*2+1*2) + 100 = 127
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesI8(.{ 2, 3, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI8(.{ 4, 5, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesI32(.{ 100, 0, 0, 0 }));
        try c.simd(0x113);
        try c.simdLane(0x1B, 0);
        try adder.add("relaxed_dot_add", 2, c.a.items);
    }
    // 62. relaxed_dot_bf16 lane0 = 2*4 + 3*5 + 10 = 33.0
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.vconst(bytesBf16(.{ 2.0, 3.0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesBf16(.{ 4.0, 5.0, 0, 0, 0, 0, 0, 0 }));
        try c.vconst(bytesF32(.{ 10.0, 0, 0, 0 }));
        try c.simd(0x114);
        try c.simdLane(0x1F, 0);
        try adder.add("relaxed_dot_bf16", 4, c.a.items);
    }
    // 63. invalid/unused SIMD opcode 0x9A traps UnsupportedSimd
    {
        var c = CW.init(allocator);
        defer c.deinit();
        try c.simd(0x9A);
        try c.i32c(0);
        try adder.add("invalid_simd", 2, c.a.items);
    }

    const wasm = try buildSimdModule(allocator, funcs.items);
    defer allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 42), try callI32(&c, "i32_add_splat", &.{ i32v(20), i32v(22) }));
    try testing.expectEqual(@as(i32, 127), try callI32(&c, "i8_add_sat", &.{}));
    try testing.expectEqual(@as(i32, -128), try callI32(&c, "i8_add_sat_neg", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "i8_sub_sat_u", &.{}));
    try testing.expectEqual(@as(i32, 8192), try callI32(&c, "i16_q15mulr", &.{}));
    try testing.expectEqual(@as(i32, 15), try callI32(&c, "i16_extmul", &.{}));
    try testing.expectEqual(@as(i32, 53), try callI32(&c, "i32_dot", &.{}));
    try testing.expectEqual(@as(i32, -7), try callI32(&c, "i8_pairwise", &.{}));
    try testing.expectEqual(@as(i32, 128), try callI32(&c, "i8_avgr", &.{}));
    try testing.expectEqual(@as(i32, 4), try callI32(&c, "i8_popcnt", &.{}));
    try testing.expectEqual(@as(i32, 37), try callI32(&c, "bitmask_test", &.{}));
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "all_true_test", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "any_true_test", &.{}));
    try testing.expectEqual(@as(i32, -6), try callI32(&c, "narrow_test", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "extend_high_test", &.{}));
    try testing.expectEqual(@as(i32, 4), try callI32(&c, "shifts_test", &.{}));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "abs_neg_test", &.{}));
    try testing.expectEqual(@as(i32, 6), try callI32(&c, "global_v128_test", &.{}));

    try testing.expectEqual(@as(i32, 9), try callI32(&c, "mem_store_load", &.{}));
    try memWrite(c.rt, 32, &.{0xAB});
    try testing.expectEqual(@as(i32, @bitCast(@as(u32, 0xABABABAB))), try callI32(&c, "mem_load8_splat", &.{i32v(32)}));
    try memWrite(c.rt, 40, &.{ 0x78, 0x56, 0x34, 0x12 });
    try testing.expectEqual(@as(i32, 0x12345678), try callI32(&c, "mem_load32_zero", &.{i32v(40)}));
    try testing.expectEqual(@as(i32, 0x12345678), try callI32(&c, "mem_load_lane", &.{i32v(40)}));
    try testing.expectEqual(@as(i32, 33), try callI32(&c, "mem_store_lane", &.{i32v(48)}));
    var got: [4]u8 = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_read(c.rt, 48, &got, 4));
    try testing.expectEqual(@as(u32, 33), std.mem.readInt(u32, &got, .little));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "simd_oob", &.{i32v(0)}));
    try testing.expectEqual(@as(i32, -1), c.callCode("simd_oob", &.{i32v(65530)}, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    try memWrite(c.rt, 64, &.{ 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11 });
    try testing.expectEqual(@as(i64, 0x1122334455667788), try callI64(&c, "mem_load64_splat", &.{i32v(64)}));

    try testing.expectEqual(@as(f32, 4.0), try callF32(&c, "f32x4_sqrt", &.{}));
    try testing.expectEqual(@as(f32, 22.0), try callF32(&c, "f32x4_arith", &.{}));
    try testing.expectEqual(@as(f64, 2.5), try callF64(&c, "f64x2_promote", &.{}));
    try testing.expectEqual(@as(f32, 4.5), try callF32(&c, "f32x4_demote", &.{}));
    try testing.expectEqual(@as(i32, -3), try callI32(&c, "i32x4_trunc_sat", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "i32x4_trunc_nan", &.{}));
    try testing.expectEqual(@as(i32, std.math.maxInt(i32)), try callI32(&c, "i32x4_trunc_max", &.{}));
    try testing.expectEqual(@as(f32, 3.0), try callF32(&c, "f32x4_convert", &.{}));
    try testing.expectEqual(@as(f64, 4294967295.0), try callF64(&c, "f64x2_convert_u", &.{}));
    try testing.expectEqual(@as(i32, 698), try callI32(&c, "i32x4_trunc_f64_zero", &.{}));

    try testing.expectEqual(@as(i32, 15), try callI32(&c, "shuffle_reverse", &.{}));
    try testing.expectEqual(@as(i32, 40), try callI32(&c, "swizzle_test", &.{}));
    try testing.expectEqual(@as(i32, 100), try callI32(&c, "shuffle_cross", &.{}));
    try testing.expectEqual(@as(i32, 9902), try callI32(&c, "lane_replace_test", &.{}));
    try testing.expectEqual(@as(i32, 0xA5), try callI32(&c, "bitselect_test", &.{}));
    try testing.expectEqual(@as(i32, 480), try callI32(&c, "andnot_not_test", &.{}));

    try testing.expectEqual(@as(i64, 20000000000), try callI64(&c, "i64x2_add", &.{}));
    try testing.expectEqual(@as(i64, -1), try callI64(&c, "i64x2_cmp", &.{}));
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "i64x2_bitmask", &.{}));
    try testing.expectEqual(@as(f64, 0.375), try callF64(&c, "f64x2_arith", &.{}));
    try testing.expect(std.math.isNan(try callF64(&c, "f64x2_min_nan", &.{})));
    try testing.expect(std.math.signbit(try callF64(&c, "f64x2_min_negzero", &.{})));
    try testing.expectEqual(@as(f64, 2.0), try callF64(&c, "f64x2_pmin", &.{}));
    try testing.expectEqual(@as(f64, 3.0), try callF64(&c, "f64x2_ceil", &.{}));
    try testing.expectEqual(@as(f32, 2.0), try callF32(&c, "f32x4_pmax", &.{}));
    try testing.expectEqual(@as(f64, 2.0), try callF64(&c, "f64x2_pmin", &.{}));

    try testing.expectEqual(@as(i32, 40), try callI32(&c, "relaxed_swizzle", &.{}));
    try testing.expectEqual(@as(i32, 3), try callI32(&c, "relaxed_trunc", &.{}));
    try testing.expectEqual(@as(i32, 7), try callI32(&c, "relaxed_trunc_f64", &.{}));
    try testing.expectEqual(@as(f32, 9.0), try callF32(&c, "relaxed_madd", &.{}));
    try testing.expectEqual(@as(f32, -7.0), try callF32(&c, "relaxed_nmadd", &.{}));
    try testing.expectEqual(@as(f64, -5.75), try callF64(&c, "relaxed_nmadd_f64", &.{}));
    try testing.expectEqual(@as(i32, 0xA5), try callI32(&c, "relaxed_laneselect", &.{}));
    try testing.expectEqual(@as(f32, 2.0), try callF32(&c, "relaxed_min_f32", &.{}));
    try testing.expectEqual(@as(i32, 8192), try callI32(&c, "relaxed_q15mulr", &.{}));
    try testing.expectEqual(@as(i32, 23), try callI32(&c, "relaxed_dot", &.{}));
    try testing.expectEqual(@as(i32, 127), try callI32(&c, "relaxed_dot_add", &.{}));
    try testing.expectEqual(@as(f32, 33.0), try callF32(&c, "relaxed_dot_bf16", &.{}));
    try testing.expectEqual(@as(i32, -1), c.callCode("invalid_simd", &.{}, &.{}));
    try testing.expectEqualStrings("UnsupportedSimd", c.lastError());
}

fn memWrite(rt: ?*anyopaque, off: usize, bytes: []const u8) !void {
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(rt, off, bytes.ptr, bytes.len));
}
