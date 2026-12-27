//! libwasmyberry test suite — pure Zig (`zig build test`).
//!
//! Covers the existing test.wasm module, the large wrb_main.wasm module, and
//! wasm modules assembled on the fly with tests/wasm_builder.zig for features
//! added in the v0.1.0 enrichment: start section, elem segment forms 0..7,
//! bulk table/memory ops, imported globals/memory/table, WASI args/env/clock/
//! random/proc_exit, extended C ABI and numeric edge traps.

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
const asF32 = common.asF32;
const asF64 = common.asF64;
const Ctx = common.Ctx;
const callI32 = common.callI32;
const callI64 = common.callI64;
const callF32 = common.callF32;
const callF64 = common.callF64;
const readMem = common.readMem;

test {
    _ = @import("tests_bulk.zig");
    _ = @import("tests_imports.zig");
    _ = @import("tests_cabi.zig");
    _ = @import("tests_wasi.zig");
    _ = @import("tests_wasi_fs.zig");
    _ = @import("tests_numeric.zig");
    _ = @import("tests_validation.zig");
    _ = @import("tests_simd.zig");
    _ = @import("tests_c_header.zig");
}

// ---------------------------------------------------------------------------
// 1. Existing binaries
// ---------------------------------------------------------------------------

test "test.wasm: arithmetic, recursion, globals, memory and multi-type values" {
    const wasm = @embedFile("test.wasm");
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 3), try callI32(&c, "add", &.{ i32v(1), i32v(2) }));
    try testing.expectEqual(@as(i32, -7), try callI32(&c, "sub", &.{ i32v(3), i32v(10) }));
    try testing.expectEqual(@as(i32, 42), try callI32(&c, "mul", &.{ i32v(6), i32v(7) }));
    try testing.expectEqual(@as(i32, 3628800), try callI32(&c, "fact", &.{i32v(10)}));
    try testing.expectEqual(@as(i32, 55), try callI32(&c, "fib", &.{i32v(10)}));
    try testing.expectEqual(@as(i32, 42), try callI32(&c, "abs", &.{i32v(-42)}));
    try testing.expectEqual(@as(i32, 17), try callI32(&c, "maxi", &.{ i32v(17), i32v(4) }));
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "sel", &.{ i32v(1), i32v(10), i32v(20) }));
    try testing.expectEqual(@as(i32, 20), try callI32(&c, "sel", &.{ i32v(0), i32v(10), i32v(20) }));
    try testing.expectEqual(@as(i32, 30), try callI32(&c, "brtab", &.{i32v(2)}));
    try testing.expectEqual(@as(i32, 30), try callI32(&c, "brtab", &.{i32v(99)}));
    try testing.expectEqual(@as(i32, 55), try callI32(&c, "sum", &.{i32v(10)}));
    try testing.expectEqual(@as(i32, 3628800), try callI32(&c, "fact_rec", &.{i32v(10)}));

    try testing.expectEqual(@as(i64, 123), try callI64(&c, "i64_add", &.{}));
    try testing.expectEqual(@as(f32, 3.75), try callF32(&c, "f32_add", &.{}));
    try testing.expectEqual(@as(f64, 2.5), try callF64(&c, "f64_div", &.{}));
    try testing.expectEqual(@as(i64, 1234605616436508552), try callI64(&c, "i64_roundtrip", &.{}));
    try testing.expectApproxEqAbs(@as(f64, 3.14159), try callF64(&c, "f64_roundtrip", &.{}), 1e-9);

    // Mutable global counter persists across calls inside one runtime.
    const g0 = try callI32(&c, "bump", &.{});
    const g1 = try callI32(&c, "bump", &.{});
    try testing.expectEqual(g0 + 1, g1);
    var gout: WasmyValue = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_get(c.rt, 0, &gout));
    try testing.expectEqual(g1, asI32(gout));

}

test "wrb_main.wasm: large real module parses, instantiates and exposes metadata" {
    const wasm = @embedFile("wrb_main.wasm");
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // 987 funcs, 99 imports, 1 table, 1 memory, 1 global in this artifact
    var name_buf: [128]u8 = undefined;
    var kind: u8 = 0;
    var index: u32 = 0;
    var found_memory_export = false;
    var count: usize = 0;
    while (true) : (count += 1) {
        const n = w.wasmy_module_export_info(c.mod, @intCast(count), &kind, &index, &name_buf, name_buf.len);
        if (n < 0) break;
        const nm = name_buf[0..@intCast(n)];
        if (std.mem.eql(u8, nm, "memory") and kind == 2 and index == 0) found_memory_export = true;
    }
    try testing.expect(count > 100);
    try testing.expect(found_memory_export);
    try testing.expect(w.wasmy_memory_len(c.rt) >= 65536);
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_count(c.rt));
    try testing.expect(w.wasmy_table_size(c.rt, 0) > 0);
    try testing.expect(w.wasmy_global_count(c.rt) >= 1);
    const fi = w.wasmy_export_func_index(c.rt, "__wbg_lthashstate_free");
    try testing.expect(fi >= 0);
}

// ---------------------------------------------------------------------------
// 2. Start section
// ---------------------------------------------------------------------------

test "start section runs once at instantiate (global + memory init)" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{.{} }); // t0: () -> ()
    try b.addFunctions(&.{0});
    try b.addMemories(&.{.{ .min = 1, .max = 2 }});
    try b.addGlobals(&.{.{ .valtype = .i32, .mutable = true, .init_i32 = 0 }});
    try b.addExports(&.{
        .{ .name = "noop", .kind = 0, .index = 0 },
        .{ .name = "g", .kind = 3, .index = 0 },
        .{ .name = "mem", .kind = 2, .index = 0 },
    });
    try b.addStart(0);
    // func 0: g0 = 42; *(i32*)0 = 777
    try b.addCode(&.{.{ .code = &.{
        0x41, 42, // i32.const 42
        0x24, 0, // global.set 0
        0x41, 0, // i32.const 0
        0x41, 0x89, 0x06, // i32.const 777 (sleb: 777 = 0b1100001001 -> 0x89 0x06)
        0x36, 0x02, 0x00, // i32.store align=2 offset=0
    } }});

    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    var g: WasmyValue = undefined;
    try testing.expectEqual(@as(i32, 0), w.wasmy_global_get(c.rt, 0, &g));
    try testing.expectEqual(@as(i32, 42), asI32(g));
    var bytes: [4]u8 = undefined;
    try readMem(&c, 0, &bytes);
    try testing.expectEqual(@as(u32, 777), std.mem.readInt(u32, &bytes, .little));
}

test "start section rejects bad signature and out-of-range index" {
    // start func has type (i32) -> () => invalid
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{.{ .params = &.{.i32} }});
    try b.addFunctions(&.{0});
    try b.addStart(0);
    try b.addCode(&.{.{ .code = &.{ 0x41, 0 } }});
    const bad_sig = try b.toOwned();
    defer testing.allocator.free(bad_sig);
    try testing.expect(w.wasmy_module_parse(bad_sig.ptr, bad_sig.len) == null);

    // start index out of range
    var b2 = try B.init(testing.allocator);
    defer b2.deinit();
    try b2.addTypes(&.{.{}});
    try b2.addFunctions(&.{0});
    try b2.addStart(9);
    try b2.addCode(&.{.{ .code = &.{} }});
    const bad_idx = try b2.toOwned();
    defer testing.allocator.free(bad_idx);
    try testing.expect(w.wasmy_module_parse(bad_idx.ptr, bad_idx.len) == null);
}

// ---------------------------------------------------------------------------
// 3. call_indirect, elem segments (funcidx + expr forms)
// ---------------------------------------------------------------------------

test "call_indirect + active funcref table + elem funcidx form" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t0 target
        .{}, // t1 void
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t2 dispatch(index,arg)
    });
    try b.addFunctions(&.{ 2, 0, 0, 1 });
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 2, .max = 4 } }});
    try b.addExports(&.{
        .{ .name = "dispatch", .kind = 0, .index = 0 },
        .{ .name = "tbl", .kind = 1, .index = 0 },
    });
    try b.addElemFuncs(0, 0, 0, &.{ 1, 2 });
    try b.addCode(&.{
        .{ .code = &.{ 0x20, 1, 0x20, 0, 0x11, 0, 0 } },
        .{ .code = &.{ 0x20, 0, 0x41, 10, 0x6A } },
        .{ .code = &.{ 0x20, 0, 0x41, 2, 0x6C } },
        .{ .code = &.{} },
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());
    try testing.expectEqual(@as(i32, 15), try callI32(&c, "dispatch", &.{ i32v(0), i32v(5) }));
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "dispatch", &.{ i32v(1), i32v(5) }));
    // out-of-bounds table slot traps
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{ i32v(2), i32v(5) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // negative index bit-patterns as huge u32 -> out of bounds
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{ i32v(-1), i32v(5) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // C API table inspection
    var fi: u32 = 0;
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 0, &fi));
    try testing.expectEqual(@as(u32, 1), fi);
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
    try testing.expectEqual(@as(u32, 2), fi);
    try testing.expectEqual(@as(i32, 2), w.wasmy_table_size(c.rt, 0));
}

test "elem expr form (flag 4) with ref.func and ref.null entries" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t0 target
        .{}, // t1 void
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t2 dispatch(index,arg)
    });
    try b.addFunctions(&.{ 2, 0, 0, 1 });
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 3, .max = 5 } }});
    try b.addExports(&.{
        .{ .name = "dispatch", .kind = 0, .index = 0 },
        .{ .name = "tbl", .kind = 1, .index = 0 },
    });
    try b.addElemExprs(4, 0, 0, &.{ @as(?u32, 1), null, @as(?u32, 2) });
    try b.addCode(&.{
        .{ .code = &.{ 0x20, 1, 0x20, 0, 0x11, 0, 0 } },
        .{ .code = &.{ 0x20, 0, 0x41, 10, 0x6A } },
        .{ .code = &.{ 0x20, 0, 0x41, 2, 0x6C } },
        .{ .code = &.{} },
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());
    try testing.expectEqual(@as(i32, 13), try callI32(&c, "dispatch", &.{ i32v(0), i32v(3) }));
    try testing.expectEqual(@as(i32, 6), try callI32(&c, "dispatch", &.{ i32v(2), i32v(3) }));
    // null slot traps UninitializedTable
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{ i32v(1), i32v(3) }, &.{}));
    try testing.expectEqualStrings("UninitializedTable", c.lastError());
    // table inspection reports null at slot 1
    var fi: u32 = 0;
    try testing.expectEqual(@as(i32, 0), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
}

test "call_indirect traps on type mismatch" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t0
        .{}, // t1
    });
    try b.addFunctions(&.{ 0, 1 }); // f0 wrapper type t0, f1 void type t1
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 1 } }});
    try b.addExports(&.{.{ .name = "dispatch", .kind = 0, .index = 0 }});
    try b.addElemFuncs(0, 0, 0, &.{1}); // slot0 -> f1 (wrong type)
    try b.addCode(&.{
        .{ .code = &.{ 0x20, 0, 0x41, 0, 0x11, 0, 0 } }, // local.get0 (arg), i32.const0 (index), call_indirect t0 table0
        .{ .code = &.{} },
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{i32v(7)}, &.{}));
    try testing.expectEqualStrings("IndirectTypeMismatch", c.lastError());
}
