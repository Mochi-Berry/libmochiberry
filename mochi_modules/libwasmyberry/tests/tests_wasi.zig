//! Enriched WASI shim: args/env, clocks, fd metadata, random, proc_exit,
//! EBADF/ENOSYS/ESPIPE handling.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const Ctx = common.Ctx;
const callI32 = common.callI32;
const readMem = common.readMem;

fn buildWasiModule() ![]u8 {
    var b = try B.init(testing.allocator);
    errdefer b.deinit();
    try b.addTypes(&.{
        .{ .params = &.{ .i32, .i32 }, .results = &.{.i32} }, // t0
        .{ .params = &.{ .i32, .i64, .i32 }, .results = &.{.i32} }, // t1
        .{ .params = &.{ .i32, .i64, .i32, .i32 }, .results = &.{.i32} }, // t2
        .{ .params = &.{.i32}, .results = &.{.i32} }, // t3
        .{ .params = &.{ .i32, .i32, .i32, .i32 }, .results = &.{.i32} }, // t4
        .{ .params = &.{.i32} }, // t5
        .{ .results = &.{.i32} }, // t6
        .{}, // t7
    });
    try b.addImports(&.{
        .{ .module = "wasi_snapshot_preview1", .name = "args_sizes_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "args_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "environ_sizes_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "environ_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "clock_res_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "clock_time_get", .kind = .{ .func = 1 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_fdstat_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_filestat_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "random_get", .kind = .{ .func = 0 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_seek", .kind = .{ .func = 2 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_sync", .kind = .{ .func = 3 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_read", .kind = .{ .func = 4 } },
        .{ .module = "wasi_snapshot_preview1", .name = "proc_exit", .kind = .{ .func = 5 } },
        .{ .module = "wasi_snapshot_preview1", .name = "poll_oneoff", .kind = .{ .func = 4 } },
        .{ .module = "wasi_snapshot_preview1", .name = "fd_prestat_get", .kind = .{ .func = 0 } },
    });
    try b.addFunctions(&.{
        6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 7, 6, 6, // f0..f14 (idx 15..29)
    });
    try b.addMemories(&.{.{ .min = 1 }});
    try b.addExports(&.{
        .{ .name = "args_sizes_probe", .kind = 0, .index = 15 },
        .{ .name = "args_get_probe", .kind = 0, .index = 16 },
        .{ .name = "env_sizes_probe", .kind = 0, .index = 17 },
        .{ .name = "env_get_probe", .kind = 0, .index = 18 },
        .{ .name = "clock_res_probe", .kind = 0, .index = 19 },
        .{ .name = "clock_time_probe", .kind = 0, .index = 20 },
        .{ .name = "fdstat_probe", .kind = 0, .index = 21 },
        .{ .name = "filestat_probe", .kind = 0, .index = 22 },
        .{ .name = "random_probe", .kind = 0, .index = 23 },
        .{ .name = "seek_probe", .kind = 0, .index = 24 },
        .{ .name = "sync_probe", .kind = 0, .index = 25 },
        .{ .name = "read_probe", .kind = 0, .index = 26 },
        .{ .name = "exit_probe", .kind = 0, .index = 27 },
        .{ .name = "enosys_probe", .kind = 0, .index = 28 },
        .{ .name = "prestat_probe", .kind = 0, .index = 29 },
        .{ .name = "mem", .kind = 2, .index = 0 },
    });
    try b.addCode(&.{
        .{ .code = &.{ 0x41, 0, 0x41, 4, 0x10, 0 } }, // f0 args_sizes_get(0,4)
        .{ .code = &.{ 0x41, 8, 0x41, 0xC0, 0x00, 0x10, 1 } }, // f1 args_get(8,64)
        .{ .code = &.{ 0x41, 0, 0x41, 4, 0x10, 2 } }, // f2 environ_sizes_get(0,4)
        .{ .code = &.{ 0x41, 8, 0x41, 0xC0, 0x00, 0x10, 3 } }, // f3 environ_get(8,64)
        .{ .code = &.{ 0x41, 0, 0x41, 16, 0x10, 4 } }, // f4 clock_res_get(0,16)
        .{ .code = &.{ 0x41, 0, 0x42, 0, 0x41, 24, 0x10, 5 } }, // f5 clock_time_get(0,0,24)
        .{ .code = &.{ 0x41, 1, 0x41, 32, 0x10, 6 } }, // f6 fd_fdstat_get(1,32)
        .{ .code = &.{ 0x41, 1, 0x41, 40, 0x10, 7 } }, // f7 fd_filestat_get(1,40)
        .{ .code = &.{ 0x41, 0xC8, 1, 0x41, 16, 0x10, 8 } }, // f8 random_get(200,16)
        .{ .code = &.{ 0x41, 1, 0x42, 0, 0x41, 0, 0x41, 48, 0x10, 9 } }, // f9 fd_seek(1,0,0,48)
        .{ .code = &.{ 0x41, 1, 0x10, 10 } }, // f10 fd_sync(1)
        .{ .code = &.{ 0x41, 1, 0x41, 0, 0x41, 1, 0x41, 4, 0x10, 11 } }, // f11 fd_read(1,0,1,4)
        .{ .code = &.{ 0x41, 7, 0x10, 12 } }, // f12 proc_exit(7)
        .{ .code = &.{ 0x41, 0, 0x41, 0, 0x41, 0, 0x41, 0, 0x10, 13 } }, // f13 poll_oneoff(0,0,0,0)
        .{ .code = &.{ 0x41, 3, 0x41, 0, 0x10, 14 } }, // f14 fd_prestat_get(3,0)
    });
    return try b.toOwned();
}

test "WASI shim: args/env sizes+get, clocks, fdstat/filestat, random, seek/sync/read/exit/enosys" {
    const wasm = try buildWasiModule();
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // default args/env are empty (C ABI embedder didn't set them)
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "args_sizes_probe", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "env_sizes_probe", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "args_get_probe", &.{}));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "env_get_probe", &.{}));

    // set args and env via C API
    var argv = [_][*:0]const u8{ "prog", "-x", "hello" };
    try testing.expectEqual(@as(i32, 0), w.wasmy_set_args(c.rt, argv.len, argv[0..].ptr));
    var envp = [_][*:0]const u8{ "A=1", "PATH=/bin" };
    try testing.expectEqual(@as(i32, 0), w.wasmy_set_env(c.rt, envp.len, envp[0..].ptr));

    // args sizes: count=3, bytes = 5 + 3 + 6 = 14
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "args_sizes_probe", &.{}));
    var sized: [8]u8 = undefined;
    try readMem(&c, 0, &sized);
    try testing.expectEqual(@as(u32, 3), std.mem.readInt(u32, sized[0..4], .little));
    try testing.expectEqual(@as(u32, 14), std.mem.readInt(u32, sized[4..8], .little));

    // args_get: pointers at 8,12,16; strings at 64,69,72
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "args_get_probe", &.{}));
    var ptrs: [12]u8 = undefined;
    try readMem(&c, 8, &ptrs);
    try testing.expectEqual(@as(u32, 64), std.mem.readInt(u32, ptrs[0..4], .little));
    try testing.expectEqual(@as(u32, 69), std.mem.readInt(u32, ptrs[4..8], .little));
    try testing.expectEqual(@as(u32, 72), std.mem.readInt(u32, ptrs[8..12], .little));
    var abuf: [15]u8 = undefined;
    try readMem(&c, 64, &abuf);
    try testing.expectEqualStrings("prog", abuf[0..4]);
    try testing.expectEqual(@as(u8, 0), abuf[4]);
    try testing.expectEqualStrings("-x", abuf[5..7]);
    try testing.expectEqual(@as(u8, 0), abuf[7]);
    try testing.expectEqualStrings("hello", abuf[8..13]);
    try testing.expectEqual(@as(u8, 0), abuf[13]);

    // environ sizes: count=2, bytes = 4 + 10 = 14
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "env_sizes_probe", &.{}));
    try readMem(&c, 0, &sized);
    try testing.expectEqual(@as(u32, 2), std.mem.readInt(u32, sized[0..4], .little));
    try testing.expectEqual(@as(u32, 14), std.mem.readInt(u32, sized[4..8], .little));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "env_get_probe", &.{}));
    try readMem(&c, 64, &abuf);
    try testing.expectEqualStrings("A=1", abuf[0..3]);
    try testing.expectEqual(@as(u8, 0), abuf[3]);
    try testing.expectEqualStrings("PATH=/bin", abuf[4..13]);
    try testing.expectEqual(@as(u8, 0), abuf[13]);
    var eptrs: [8]u8 = undefined;
    try readMem(&c, 8, &eptrs);
    try testing.expectEqual(@as(u32, 64), std.mem.readInt(u32, eptrs[0..4], .little));
    try testing.expectEqual(@as(u32, 68), std.mem.readInt(u32, eptrs[4..8], .little));

    // clocks
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "clock_res_probe", &.{}));
    var u64buf: [8]u8 = undefined;
    try readMem(&c, 16, &u64buf);
    try testing.expectEqual(@as(u64, 1000), std.mem.readInt(u64, &u64buf, .little));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "clock_time_probe", &.{}));
    try readMem(&c, 24, &u64buf);
    try testing.expect(std.mem.readInt(u64, &u64buf, .little) > 0);

    // fd metadata
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fdstat_probe", &.{}));
    var statbuf: [24]u8 = undefined;
    try readMem(&c, 32, &statbuf);
    try testing.expectEqual(@as(u8, 2), statbuf[0]); // character device
    try testing.expectEqual(@as(u64, 0xffffffffffffffff), std.mem.readInt(u64, statbuf[8..16], .little));
    try testing.expectEqual(@as(u64, 0xffffffffffffffff), std.mem.readInt(u64, statbuf[16..24], .little));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "filestat_probe", &.{}));
    var fstatbuf: [64]u8 = undefined;
    try readMem(&c, 40, &fstatbuf);
    try testing.expectEqual(@as(u8, 2), fstatbuf[16]); // filetype byte

    // random_get fills with non-zero random bytes
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "random_probe", &.{}));
    var rnd: [16]u8 = undefined;
    try readMem(&c, 200, &rnd);
    var any_nonzero = false;
    for (rnd) |byte| {
        if (byte != 0) any_nonzero = true;
    }
    try testing.expect(any_nonzero);

    // fd_seek on stdout -> ESPIPE (70)
    try testing.expectEqual(@as(i32, 70), try callI32(&c, "seek_probe", &.{}));
    // fd_sync -> success
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "sync_probe", &.{}));
    // fd_read on fd 1 -> EBADF (8)
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "read_probe", &.{}));
    // known-but-unimplemented poll_oneoff -> ENOSYS (52)
    try testing.expectEqual(@as(i32, 52), try callI32(&c, "enosys_probe", &.{}));
    // fd_prestat_get -> EBADF (8)
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "prestat_probe", &.{}));

    // proc_exit(7): graceful exit via wasmy_call (rc 0), recorded status
    try testing.expectEqual(@as(i32, 0), c.callCode("exit_probe", &.{}, &.{}));
    try testing.expectEqual(@as(i32, 1), w.wasmy_exited(c.rt));
    try testing.expectEqual(@as(i32, 7), w.wasmy_exit_code(c.rt));
}
