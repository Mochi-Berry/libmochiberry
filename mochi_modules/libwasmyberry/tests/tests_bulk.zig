//! Bulk memory/table ops, passive/declarative segments, limits.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const WasmyValue = common.WasmyValue;
const i32v = common.i32v;
const Ctx = common.Ctx;
const callI32 = common.callI32;
const readMem = common.readMem;

test "bulk memory: passive/active data segments, memory.init/data.drop, copy/fill, memory.grow max" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{}, // t0 () -> ()
        .{ .results = &.{.i32} }, // t1 () -> i32
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t2 (i32)->i32
        .{ .params = &.{ .i32, .i32 } }, // t3 (i32,i32)->()
        .{ .params = &.{ .i32, .i32, .i32 } }, // t4 (i32,i32,i32)->()
    });
    try b.addFunctions(&.{ 1, 2, 2, 3, 4, 0, 4, 4, 4, 0 }); // f0..f9
    try b.addMemories(&.{.{ .min = 1, .max = 2 }});
    try b.addExports(&.{
        .{ .name = "size", .kind = 0, .index = 0 },
        .{ .name = "grow", .kind = 0, .index = 1 },
        .{ .name = "load8", .kind = 0, .index = 2 },
        .{ .name = "store8", .kind = 0, .index = 3 },
        .{ .name = "init", .kind = 0, .index = 4 },
        .{ .name = "drop0", .kind = 0, .index = 5 },
        .{ .name = "copy", .kind = 0, .index = 6 },
        .{ .name = "fill", .kind = 0, .index = 7 },
        .{ .name = "init_act", .kind = 0, .index = 8 },
        .{ .name = "drop_act", .kind = 0, .index = 9 },
        .{ .name = "mem", .kind = 2, .index = 0 },
    });
    try b.addDataCount(2);
    try b.addCode(&.{
        .{ .code = &.{ 0x3F, 0 } }, // f0: memory.size
        .{ .code = &.{ 0x20, 0, 0x40, 0 } }, // f1: local.get0; memory.grow
        .{ .code = &.{ 0x20, 0, 0x2D, 0, 0 } }, // f2: i32.load8_u
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x3A, 0, 0 } }, // f3: i32.store8
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 8, 0, 0 } }, // f4: memory.init 0 0
        .{ .code = &.{ 0xFC, 9, 0 } }, // f5: data.drop 0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 10, 0, 0 } }, // f6: memory.copy
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 11, 0 } }, // f7: memory.fill
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 8, 1, 0 } }, // f8: memory.init 1 0 (active seg)
        .{ .code = &.{ 0xFC, 9, 1 } }, // f9: data.drop 1
    });
    try b.addDataSegments(&.{
        .{ .passive = "ABCDE" },
        .{ .active = .{ .offset = 16, .data = "xyz" } },
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 1), try callI32(&c, "size", &.{}));
    try testing.expectEqual(@as(i32, 'x'), try callI32(&c, "load8", &.{i32v(16)}));
    try testing.expectEqual(@as(i32, 'y'), try callI32(&c, "load8", &.{i32v(17)}));
    try testing.expectEqual(@as(i32, 'z'), try callI32(&c, "load8", &.{i32v(18)}));

    // memory.init from passive segment 0
    try testing.expectEqual(@as(i32, 0), c.callCode("init", &.{ i32v(0), i32v(0), i32v(5) }, &.{}));
    var buf: [5]u8 = undefined;
    try readMem(&c, 0, &buf);
    try testing.expectEqualStrings("ABCDE", &buf);
    // out-of-bounds source length traps
    try testing.expectEqual(@as(i32, -1), c.callCode("init", &.{ i32v(0), i32v(0), i32v(6) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // active data segment is dropped right after instantiation
    try testing.expectEqual(@as(i32, -1), c.callCode("init_act", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // data.drop 0 makes further non-empty inits trap
    try testing.expectEqual(@as(i32, 0), c.callCode("drop0", &.{}, &.{}));
    try testing.expectEqual(@as(i32, -1), c.callCode("init", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // empty init on a dropped segment is still allowed
    try testing.expectEqual(@as(i32, 0), c.callCode("init", &.{ i32v(0), i32v(0), i32v(0) }, &.{}));

    // memory.grow respects declared max (2)
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "grow", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "size", &.{}));
    try testing.expectEqual(@as(i32, -1), try callI32(&c, "grow", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "size", &.{}));
    try testing.expectEqual(@as(i32, 2), try callI32(&c, "grow", &.{i32v(0)}));
    // new pages are zero-filled and writable
    try testing.expectEqual(@as(i32, 0), c.callCode("store8", &.{ i32v(70000), i32v(0x41) }, &.{}));
    try testing.expectEqual(@as(i32, 0x41), try callI32(&c, "load8", &.{i32v(70000)}));

    // memory.fill
    try testing.expectEqual(@as(i32, 0), c.callCode("fill", &.{ i32v(100), i32v(0x5A), i32v(4) }, &.{}));
    var fbuf: [4]u8 = undefined;
    try readMem(&c, 100, &fbuf);
    try testing.expectEqualSlices(u8, &.{ 0x5A, 0x5A, 0x5A, 0x5A }, &fbuf);

    // memory.copy overlapping: dest > src must use backward copy (memmove)
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(c.rt, 600, "ABCDE", 5));
    try testing.expectEqual(@as(i32, 0), c.callCode("copy", &.{ i32v(601), i32v(600), i32v(4) }, &.{}));
    var cbuf: [6]u8 = undefined;
    try readMem(&c, 600, &cbuf);
    try testing.expectEqualStrings("AABCD", cbuf[0..5]);
    // dest < src overlapping also behaves like memmove
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(c.rt, 700, "WXYZ", 4));
    try testing.expectEqual(@as(i32, 0), c.callCode("copy", &.{ i32v(700), i32v(701), i32v(3) }, &.{}));
    var dbuf: [4]u8 = undefined;
    try readMem(&c, 700, &dbuf);
    try testing.expectEqualStrings("XYZ", dbuf[0..3]);
    // copy/fill out of bounds trap
    try testing.expectEqual(@as(i32, -1), c.callCode("copy", &.{ i32v(0), i32v(0), i32v(0x20001) }, &.{}));
    try testing.expectEqual(@as(i32, -1), c.callCode("fill", &.{ i32v(0x20000), i32v(1), i32v(1) }, &.{}));
    try testing.expectEqual(@as(usize, 2 * 65536), w.wasmy_memory_len(c.rt));
}

test "table ops: active/passive/declarative elem, table.init/elem.drop/copy/fill/grow/size" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .results = &.{.i32} }, // t0 () -> i32
        .{ .params = &.{.i32} }, // t1 (i32) -> ()
        .{ .params = &.{ .i32, .i32 } }, // t2 (i32,i32) -> ()
        .{ .params = &.{ .i32, .i32, .i32 } }, // t3 (d,s,n) -> ()
        .{}, // t4 () -> ()
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t5 (i32)->i32 dispatch/grow
    });
    try b.addFunctions(&.{ 0, 0, 0, 5, 3, 4, 3, 3, 3, 2, 5, 0 }); // f0..f11
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 3, .max = 5 } }});
    try b.addExports(&.{
        .{ .name = "dispatch", .kind = 0, .index = 3 },
        .{ .name = "init_passive", .kind = 0, .index = 4 },
        .{ .name = "drop_passive", .kind = 0, .index = 5 },
        .{ .name = "init_active", .kind = 0, .index = 6 },
        .{ .name = "init_decl", .kind = 0, .index = 7 },
        .{ .name = "copy", .kind = 0, .index = 8 },
        .{ .name = "fill_self", .kind = 0, .index = 9 },
        .{ .name = "grow_null", .kind = 0, .index = 10 },
        .{ .name = "size", .kind = 0, .index = 11 },
        .{ .name = "table", .kind = 1, .index = 0 },
    });
    try b.addElemFuncs(0, 0, 0, &.{0}); // seg0 active [f0]
    try b.addElemFuncs(1, 0, 0, &.{ 1, 2 }); // seg1 passive [f1,f2]
    try b.addElemFuncs(3, 0, 0, &.{0}); // seg2 declarative [f0]
    try b.addCode(&.{
        .{ .code = &.{ 0x41, 10 } }, // f0: 10
        .{ .code = &.{ 0x41, 20 } }, // f1: 20
        .{ .code = &.{ 0x41, 30 } }, // f2: 30
        .{ .code = &.{ 0x20, 0, 0x11, 0, 0 } }, // f3 dispatch(slot): call_indirect t0 table0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 12, 1, 0 } }, // f4 table.init seg1 table0
        .{ .code = &.{ 0xFC, 13, 1 } }, // f5 elem.drop 1
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 12, 0, 0 } }, // f6 table.init seg0 table0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 12, 2, 0 } }, // f7 table.init seg2 table0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 14, 0, 0 } }, // f8 table.copy 0 0
        .{ .code = &.{ 0x20, 0, 0xD2, 2, 0x20, 1, 0xFC, 17, 0 } }, // f9 table.fill 0 with ref.func 2
        .{ .code = &.{ 0xD0, 0x70, 0x20, 0, 0xFC, 15, 0 } }, // f10: ref.null func; local.get0; table.grow 0
        .{ .code = &.{ 0xFC, 16, 0 } }, // f11: table.size 0
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);

    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 3), try callI32(&c, "size", &.{}));
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "dispatch", &.{i32v(0)}));
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{i32v(1)}, &.{}));
    try testing.expectEqualStrings("UninitializedTable", c.lastError());

    // table.init from passive segment moves f1,f2 into slots 1,2
    try testing.expectEqual(@as(i32, 0), c.callCode("init_passive", &.{ i32v(1), i32v(0), i32v(2) }, &.{}));
    try testing.expectEqual(@as(i32, 20), try callI32(&c, "dispatch", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 30), try callI32(&c, "dispatch", &.{i32v(2)}));
    // active and declarative segments are dropped after instantiation
    try testing.expectEqual(@as(i32, -1), c.callCode("init_active", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    try testing.expectEqual(@as(i32, -1), c.callCode("init_decl", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
    // empty init on dropped segments is allowed
    try testing.expectEqual(@as(i32, 0), c.callCode("init_active", &.{ i32v(0), i32v(0), i32v(0) }, &.{}));

    // table.fill with ref.func 2 fills slots 1..2 with f2
    try testing.expectEqual(@as(i32, 0), c.callCode("fill_self", &.{ i32v(1), i32v(2) }, &.{}));
    var fi: u32 = 0;
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
    try testing.expectEqual(@as(u32, 2), fi);
    try testing.expectEqual(@as(i32, 30), try callI32(&c, "dispatch", &.{i32v(1)}));

    // table.copy overlapping dest > src: [f0,f2,f2] -> copy(1,0,2) => [f0,f0,f2]
    try testing.expectEqual(@as(i32, 0), c.callCode("copy", &.{ i32v(1), i32v(0), i32v(2) }, &.{}));
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 1, &fi));
    try testing.expectEqual(@as(u32, 0), fi);
    try testing.expectEqual(@as(i32, 1), w.wasmy_table_get_func(c.rt, 0, 2, &fi));
    try testing.expectEqual(@as(u32, 2), fi);
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "dispatch", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 30), try callI32(&c, "dispatch", &.{i32v(2)}));

    // table.grow with null ref: old size 3 -> 5, then fails (max 5)
    try testing.expectEqual(@as(i32, 3), try callI32(&c, "grow_null", &.{i32v(2)}));
    try testing.expectEqual(@as(i32, 5), try callI32(&c, "size", &.{}));
    try testing.expectEqual(@as(i32, -1), try callI32(&c, "grow_null", &.{i32v(1)}));
    try testing.expectEqual(@as(i32, 0), w.wasmy_table_get_func(c.rt, 0, 4, &fi));
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{i32v(4)}, &.{}));
    try testing.expectEqualStrings("UninitializedTable", c.lastError());

    // elem.drop on passive segment
    try testing.expectEqual(@as(i32, 0), c.callCode("drop_passive", &.{}, &.{}));
    try testing.expectEqual(@as(i32, -1), c.callCode("init_passive", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
}

test "elem expr passive/declarative forms + ref.func/ref.null/ref.is_null/ref.eq + table.get/set" {
    var b = try B.init(testing.allocator);
    defer b.deinit();
    try b.addTypes(&.{
        .{ .results = &.{.i32} }, // t0 () -> i32
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t1 dispatch
        .{ .params = &.{ .i32, .i32, .i32 } }, // t2 (d,s,n) -> ()
    });
    try b.addFunctions(&.{ 0, 0, 0, 0, 1, 2, 2 }); // f0 ret10, f1 ref_null, f2 ref.eq, f3 table get/set, f4 dispatch, f5/f6 table.init
    try b.addTables(&.{.{ .elem = .funcref, .limits = .{ .min = 2, .max = 4 } }});
    try b.addExports(&.{
        .{ .name = "ret10", .kind = 0, .index = 0 },
        .{ .name = "is_null", .kind = 0, .index = 1 },
        .{ .name = "eq_self", .kind = 0, .index = 2 },
        .{ .name = "tget_set", .kind = 0, .index = 3 },
        .{ .name = "dispatch", .kind = 0, .index = 4 },
        .{ .name = "init_passive", .kind = 0, .index = 5 },
        .{ .name = "init_decl", .kind = 0, .index = 6 },
    });
    // seg0: active table0 offset0 funcidx form [f1]
    try b.addElemFuncs(0, 0, 0, &.{1});
    // seg1: passive expr form (flag 5) items [ref.func 1, ref.null]
    try b.addElemExprs(5, 0, 0, &.{ @as(?u32, 1), null });
    // seg2: declarative expr form (flag 7) items [ref.func 1]
    try b.addElemExprs(7, 0, 0, &.{@as(?u32, 1)});
    try b.addCode(&.{
        .{ .code = &.{ 0x41, 10 } }, // f0: 10
        .{ .code = &.{ 0xD0, 0x70, 0xD1 } }, // f1: ref.null func; ref.is_null -> 1
        .{ .code = &.{ 0xD2, 0, 0xD2, 0, 0xD3 } }, // f2: ref.func 0; ref.func 0; ref.eq -> 1
        .{ .code = &.{
            0x41, 1, 0x25, 0, 0xD1, // table.get 0 at slot1 (null); ref.is_null -> 1
            0x41, 1, 0xD2, 0, 0x26, 0, // table.set 0: slot1 = ref.func 0
            0x41, 1, 0x25, 0, 0xD1, // table.get 0 slot1; ref.is_null -> 0
            0x6A, // i32.add -> 1
        } }, // f3
        .{ .code = &.{ 0x20, 0, 0x11, 0, 0 } }, // f4: dispatch(slot) call_indirect t0 table0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 12, 1, 0 } }, // f5: table.init seg1 table0
        .{ .code = &.{ 0x20, 0, 0x20, 1, 0x20, 2, 0xFC, 12, 2, 0 } }, // f6: table.init seg2 table0
    });
    const wasm = try b.toOwned();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    try testing.expectEqual(@as(i32, 1), try callI32(&c, "is_null", &.{}));
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "eq_self", &.{}));
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "tget_set", &.{}));
    // after tget_set, slot1 holds func 0 (ret10)
    try testing.expectEqual(@as(i32, 10), try callI32(&c, "dispatch", &.{i32v(1)}));

    // table.init from passive expr segment (flag 5): [f1, null] -> slots 0,1
    try testing.expectEqual(@as(i32, 0), c.callCode("init_passive", &.{ i32v(0), i32v(0), i32v(2) }, &.{}));
    try testing.expectEqual(@as(i32, 1), try callI32(&c, "dispatch", &.{i32v(0)}));
    try testing.expectEqual(@as(i32, -1), c.callCode("dispatch", &.{i32v(1)}, &.{}));
    try testing.expectEqualStrings("UninitializedTable", c.lastError());
    // declarative expr segment (flag 7) is dropped after instantiation
    try testing.expectEqual(@as(i32, -1), c.callCode("init_decl", &.{ i32v(0), i32v(0), i32v(1) }, &.{}));
    try testing.expectEqualStrings("OutOfBounds", c.lastError());
}
