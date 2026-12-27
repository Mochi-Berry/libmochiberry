//! WASI filesystem support: preopens, path_open sandbox, file read/write/seek,
//! metadata, dirents, directory/file management.

const std = @import("std");
const testing = std.testing;
const w = @import("wasmyberry");
const W = @import("wasm_builder.zig");
const B = W.Builder;
const common = @import("common.zig");
const WasmyValue = common.WasmyValue;
const i32v = common.i32v;
const i64v = common.i64v;
const asI32 = common.asI32;
const Ctx = common.Ctx;
const callI32 = common.callI32;

const FsSpec = struct { name: []const u8, params: []const W.ValType };

const fs_specs = [_]FsSpec{
    .{ .name = "fd_write", .params = &.{ .i32, .i32, .i32, .i32 } },
    .{ .name = "fd_read", .params = &.{ .i32, .i32, .i32, .i32 } },
    .{ .name = "fd_close", .params = &.{.i32} },
    .{ .name = "fd_seek", .params = &.{ .i32, .i64, .i32, .i32 } },
    .{ .name = "fd_tell", .params = &.{ .i32, .i32 } },
    .{ .name = "fd_fdstat_get", .params = &.{ .i32, .i32 } },
    .{ .name = "fd_fdstat_set_flags", .params = &.{ .i32, .i32 } },
    .{ .name = "fd_filestat_get", .params = &.{ .i32, .i32 } },
    .{ .name = "fd_filestat_set_size", .params = &.{ .i32, .i64 } },
    .{ .name = "fd_prestat_get", .params = &.{ .i32, .i32 } },
    .{ .name = "fd_prestat_dir_name", .params = &.{ .i32, .i32, .i32 } },
    .{ .name = "fd_readdir", .params = &.{ .i32, .i32, .i32, .i64, .i32 } },
    .{ .name = "path_open", .params = &.{ .i32, .i32, .i32, .i32, .i32, .i64, .i64, .i32, .i32 } },
    .{ .name = "path_filestat_get", .params = &.{ .i32, .i32, .i32, .i32, .i32 } },
    .{ .name = "path_create_directory", .params = &.{ .i32, .i32, .i32 } },
    .{ .name = "path_remove_directory", .params = &.{ .i32, .i32, .i32 } },
    .{ .name = "path_unlink_file", .params = &.{ .i32, .i32, .i32 } },
    .{ .name = "path_rename", .params = &.{ .i32, .i32, .i32, .i32, .i32, .i32 } },
    .{ .name = "fd_sync", .params = &.{.i32} },
    .{ .name = "fd_pread", .params = &.{ .i32, .i32, .i32, .i64, .i32 } },
    .{ .name = "fd_pwrite", .params = &.{ .i32, .i32, .i32, .i64, .i32 } },
    .{ .name = "fd_filestat_set_times", .params = &.{ .i32, .i64, .i64, .i32 } },
    .{ .name = "path_symlink", .params = &.{ .i32, .i32, .i32, .i32, .i32 } },
    .{ .name = "path_readlink", .params = &.{ .i32, .i32, .i32, .i32, .i32, .i32 } },
};

fn buildFsModule(allocator: std.mem.Allocator) ![]u8 {
    var b = try B.init(allocator);
    errdefer b.deinit();
    const n = fs_specs.len;

    // One distinct type per WASI import, all returning i32.
    var types = std.ArrayList(W.TypeDef).init(allocator);
    defer types.deinit();
    for (fs_specs) |sp| {
        try types.append(.{ .params = sp.params, .results = &.{.i32} });
    }
    try b.addTypes(types.items);

    var imports = std.ArrayList(W.ImportDef).init(allocator);
    defer imports.deinit();
    for (fs_specs, 0..) |sp, i| {
        try imports.append(.{
            .module = "wasi_snapshot_preview1",
            .name = sp.name,
            .kind = .{ .func = @intCast(i) },
        });
    }
    try b.addImports(imports.items);

    // Defined wrappers with the same signature forward to each import.
    var func_types = std.ArrayList(u32).init(allocator);
    defer func_types.deinit();
    for (0..n) |i| try func_types.append(@intCast(i));
    try b.addFunctions(func_types.items);
    try b.addMemories(&.{.{ .min = 1 }});

    var exports = std.ArrayList(W.ExportDef).init(allocator);
    defer exports.deinit();
    for (fs_specs, 0..) |sp, i| {
        try exports.append(.{ .name = sp.name, .kind = 0, .index = @intCast(n + i) });
    }
    try b.addExports(exports.items);

    var code_bufs = std.ArrayList([]u8).init(allocator);
    defer {
        for (code_bufs.items) |cb| allocator.free(cb);
        code_bufs.deinit();
    }
    var entries = std.ArrayList(W.CodeEntry).init(allocator);
    defer entries.deinit();
    for (fs_specs, 0..) |sp, i| {
        var cb = std.ArrayList(u8).init(allocator);
        errdefer cb.deinit();
        for (0..sp.params.len) |j| {
            try cb.append(0x20); // local.get
            try cb.append(@intCast(j));
        }
        try cb.append(0x10); // call import i
        try cb.append(@intCast(i));
        const owned = try cb.toOwnedSlice();
        try code_bufs.append(owned);
        try entries.append(.{ .code = owned });
    }
    try b.addCode(entries.items);
    return try b.toOwned();
}

// Scratch offsets in wasm linear memory used by the test.
const OFF_IOV = 0; // 8 bytes {ptr, len}
const OFF_PATH = 16; // up to 96 bytes
const OFF_PATH2 = 112;
const OFF_FD_OUT = 128; // opened fd (u32)
const OFF_N = 132; // nread/nwritten (u32)
const OFF_POS = 136; // u64 seek/tell result
const OFF_STAT = 144; // 64-byte filestat
const OFF_FDSTAT = 208; // 24-byte fdstat
const OFF_PRESTAT = 232; // 8-byte prestat
const OFF_PRESTAT_NAME = 256;
const OFF_DIRENT = 300; // 512 bytes dirent buffer
const OFF_USED = 812; // u32
const OFF_DATA = 1000; // 128 bytes i/o data
const OFF_DATA2 = 1200; // 128 bytes second i/o data

fn memWrite(rt: ?*anyopaque, off: usize, bytes: []const u8) !void {
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_write(rt, off, bytes.ptr, bytes.len));
}
fn memRead(rt: ?*anyopaque, off: usize, dst: []u8) !void {
    try testing.expectEqual(@as(i32, 0), w.wasmy_memory_read(rt, off, dst.ptr, dst.len));
}
fn memReadU32(rt: ?*anyopaque, off: usize) !u32 {
    var b: [4]u8 = undefined;
    try memRead(rt, off, &b);
    return std.mem.readInt(u32, &b, .little);
}
fn memReadU64(rt: ?*anyopaque, off: usize) !u64 {
    var b: [8]u8 = undefined;
    try memRead(rt, off, &b);
    return std.mem.readInt(u64, &b, .little);
}
fn rd32(m: []const u8, off: usize) u32 {
    return @as(u32, m[off]) | (@as(u32, m[off + 1]) << 8) | (@as(u32, m[off + 2]) << 16) | (@as(u32, m[off + 3]) << 24);
}
fn rd64(m: []const u8, off: usize) u64 {
    return @as(u64, rd32(m, off)) | (@as(u64, rd32(m, off + 4)) << 32);
}
fn writeIov(rt: ?*anyopaque, base: u32, len: u32) !void {
    var buf: [8]u8 = undefined;
    buf[0] = @truncate(base);
    buf[1] = @truncate(base >> 8);
    buf[2] = @truncate(base >> 16);
    buf[3] = @truncate(base >> 24);
    buf[4] = @truncate(len);
    buf[5] = @truncate(len >> 8);
    buf[6] = @truncate(len >> 16);
    buf[7] = @truncate(len >> 24);
    try memWrite(rt, OFF_IOV, &buf);
}

test "WASI filesystem: preopen, path_open, file I/O, metadata, readdir, dir/file management, sandbox" {
    var tmp = std.testing.tmpDir(.{});
    defer tmp.cleanup();
    const host_path = try tmp.dir.realpathAlloc(testing.allocator, ".");
    defer testing.allocator.free(host_path);
    const host_z = try testing.allocator.dupeZ(u8, host_path);
    defer testing.allocator.free(host_z);

    const wasm = try buildFsModule(testing.allocator);
    defer testing.allocator.free(wasm);
    var c = try Ctx.fromWasm(wasm);
    defer c.deinit();
    try testing.expectEqual(@as(i32, 0), c.instantiate());

    // No preopen yet: fd 3 unknown.
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "fd_prestat_get", &.{ i32v(3), i32v(OFF_PRESTAT) }));

    // Register preopen "/" -> host temp dir.
    const root_fd = w.wasmy_add_preopen(c.rt, "/", host_z.ptr);
    try testing.expect(root_fd >= 3);
    const root: i32 = root_fd;

    // Preopen metadata.
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_prestat_get", &.{ i32v(root), i32v(OFF_PRESTAT) }));
    try testing.expectEqual(@as(u32, 1), try memReadU32(c.rt, OFF_PRESTAT + 4));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_prestat_dir_name", &.{ i32v(root), i32v(OFF_PRESTAT_NAME), i32v(1) }));
    var name1: [1]u8 = undefined;
    try memRead(c.rt, OFF_PRESTAT_NAME, &name1);
    try testing.expectEqual(@as(u8, '/'), name1[0]);
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "fd_prestat_get", &.{ i32v(root + 1), i32v(OFF_PRESTAT) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_fdstat_get", &.{ i32v(root), i32v(OFF_FDSTAT) }));
    var fdstat: [24]u8 = undefined;
    try memRead(c.rt, OFF_FDSTAT, &fdstat);
    try testing.expectEqual(@as(u8, 3), fdstat[0]); // directory

    // path_open CREAT + read/write for hello.txt
    const path_hello = "hello.txt";
    try memWrite(c.rt, OFF_PATH, path_hello);
    const rights_rw: i64 = 2 | 64; // FD_READ | FD_WRITE
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_hello.len)),
        i32v(1), // CREAT
        i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const f1: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try testing.expect(f1 >= root + 1);

    // fd_write "hello"
    try memWrite(c.rt, OFF_DATA, "hello");
    try writeIov(c.rt, OFF_DATA, 5);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{
        i32v(f1), i32v(OFF_IOV), i32v(1), i32v(OFF_N),
    }));
    try testing.expectEqual(@as(u32, 5), try memReadU32(c.rt, OFF_N));
    // fd_tell -> 5
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_tell", &.{ i32v(f1), i32v(OFF_POS) }));
    try testing.expectEqual(@as(u64, 5), try memReadU64(c.rt, OFF_POS));
    // fd_sync succeeds
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_sync", &.{i32v(f1)}));

    // filestat + fdstat on the open file
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_filestat_get", &.{ i32v(f1), i32v(OFF_STAT) }));
    var statbuf: [64]u8 = undefined;
    try memRead(c.rt, OFF_STAT, &statbuf);
    try testing.expectEqual(@as(u8, 4), statbuf[16]); // regular_file
    try testing.expectEqual(@as(u64, 5), rd64(&statbuf, 32));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_fdstat_get", &.{ i32v(f1), i32v(OFF_FDSTAT) }));
    try memRead(c.rt, OFF_FDSTAT, &fdstat);
    try testing.expectEqual(@as(u8, 4), fdstat[0]);

    // seek back and read "hello"
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_seek", &.{ i32v(f1), i64v(-5), i32v(1), i32v(OFF_POS) }));
    try testing.expectEqual(@as(u64, 0), try memReadU64(c.rt, OFF_POS));
    try writeIov(c.rt, OFF_DATA2, 5);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_read", &.{ i32v(f1), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(u32, 5), try memReadU32(c.rt, OFF_N));
    var rbuf: [5]u8 = undefined;
    try memRead(c.rt, OFF_DATA2, &rbuf);
    try testing.expectEqualStrings("hello", &rbuf);

    // truncate via fd_filestat_set_size
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_filestat_set_size", &.{ i32v(f1), i64v(2) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_seek", &.{ i32v(f1), i64v(0), i32v(0), i32v(OFF_POS) }));
    try writeIov(c.rt, OFF_DATA2, 10);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_read", &.{ i32v(f1), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(u32, 2), try memReadU32(c.rt, OFF_N));
    try memRead(c.rt, OFF_DATA2, rbuf[0..2]);
    try testing.expectEqualStrings("he", rbuf[0..2]);

    // close and EBADF after close
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(f1)}));
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "fd_close", &.{i32v(f1)}));
    try testing.expectEqual(@as(i32, 8), try callI32(&c, "fd_filestat_get", &.{ i32v(f1), i32v(OFF_STAT) }));

    // Reopen read-only and stat via path_filestat_get
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_hello.len)),
        i32v(0), i64v(2), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const f2: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try writeIov(c.rt, OFF_DATA2, 10);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_read", &.{ i32v(f2), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(u32, 2), try memReadU32(c.rt, OFF_N));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(f2)}));

    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_filestat_get", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_hello.len)), i32v(OFF_STAT),
    }));
    try memRead(c.rt, OFF_STAT, &statbuf);
    try testing.expectEqual(@as(u64, 2), rd64(&statbuf, 32));

    // Missing file without CREAT -> ENOENT (44)
    const path_missing = "missing.bin";
    try memWrite(c.rt, OFF_PATH, path_missing);
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_missing.len)),
        i32v(0), i64v(2), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_filestat_get", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_missing.len)), i32v(OFF_STAT),
    }));

    // path_open never creates directories: DIRECTORY|CREAT on missing -> ENOENT
    const path_nodir = "nodir";
    try memWrite(c.rt, OFF_PATH, path_nodir);
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_nodir.len)),
        i32v(3), // CREAT | DIRECTORY
        i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));

    // Sandbox rejection: traversal, absolute path, drive/colon, empty path.
    const bad_paths = [_]struct { p: []const u8, errno: i32 }{
        .{ .p = "../escape.txt", .errno = 76 },
        .{ .p = "/etc/passwd", .errno = 76 },
        .{ .p = "C:escape.txt", .errno = 76 },
        .{ .p = "sub/../../escape.txt", .errno = 76 },
        .{ .p = "", .errno = 28 },
    };
    for (bad_paths) |bp| {
        if (bp.p.len > 0) try memWrite(c.rt, OFF_PATH, bp.p);
        try testing.expectEqual(bp.errno, try callI32(&c, "path_open", &.{
            i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(bp.p.len)),
            i32v(1), i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
        }));
    }

    // Append mode: write "AB", seek 0, enable append flag, write "CD" -> "ABCD".
    const path_app = "append.txt";
    try memWrite(c.rt, OFF_PATH, path_app);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_app.len)),
        i32v(9), // CREAT | TRUNC
        i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const fa: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "AB");
    try writeIov(c.rt, OFF_DATA, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(fa), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_seek", &.{ i32v(fa), i64v(0), i32v(0), i32v(OFF_POS) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_fdstat_set_flags", &.{ i32v(fa), i32v(1) }));
    try memWrite(c.rt, OFF_DATA, "CD");
    try writeIov(c.rt, OFF_DATA, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(fa), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(fa)}));
    const app_content = try tmp.dir.readFileAlloc(testing.allocator, path_app, 128);
    defer testing.allocator.free(app_content);
    try testing.expectEqualStrings("ABCD", app_content);

    // pwrite / pread on a real file
    const path_pw = "pwrite.txt";
    try memWrite(c.rt, OFF_PATH, path_pw);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_pw.len)),
        i32v(9), // CREAT | TRUNC
        i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const fpw: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "XY");
    try writeIov(c.rt, OFF_DATA, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_pwrite", &.{
        i32v(fpw), i32v(OFF_IOV), i32v(1), i64v(2), i32v(OFF_N),
    }));
    try testing.expectEqual(@as(u32, 2), try memReadU32(c.rt, OFF_N));
    try memWrite(c.rt, OFF_DATA, "AB");
    try writeIov(c.rt, OFF_DATA, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_pwrite", &.{
        i32v(fpw), i32v(OFF_IOV), i32v(1), i64v(0), i32v(OFF_N),
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(fpw)}));
    const pw_content = try tmp.dir.readFileAlloc(testing.allocator, path_pw, 128);
    defer testing.allocator.free(pw_content);
    try testing.expectEqualStrings("ABXY", pw_content);

    // reopen and pread at offset 2; file cursor must stay at 0
    // rights = FD_READ | FD_FILESTAT_SET_TIMES (meta-write opens r/w on Windows)
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_pw.len)),
        i32v(0), i64v(2 | (1 << 23)), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const fpr: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try writeIov(c.rt, OFF_DATA2, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_pread", &.{
        i32v(fpr), i32v(OFF_IOV), i32v(1), i64v(2), i32v(OFF_N),
    }));
    try testing.expectEqual(@as(u32, 2), try memReadU32(c.rt, OFF_N));
    try memRead(c.rt, OFF_DATA2, rbuf[0..2]);
    try testing.expectEqualStrings("XY", rbuf[0..2]);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_tell", &.{ i32v(fpr), i32v(OFF_POS) }));
    try testing.expectEqual(@as(u64, 0), try memReadU64(c.rt, OFF_POS));
    try testing.expectEqual(@as(i32, 28), try callI32(&c, "fd_pread", &.{
        i32v(fpr), i32v(OFF_IOV), i32v(1), i64v(-1), i32v(OFF_N),
    }));

    // fd_filestat_set_times updates atim/mtim
    const ts_ns: i64 = 1000000000;
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_filestat_set_times", &.{
        i32v(fpr), i64v(ts_ns), i64v(ts_ns), i32v(5), // ATIM | MTIM
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_filestat_get", &.{ i32v(fpr), i32v(OFF_STAT) }));
    try memRead(c.rt, OFF_STAT, &statbuf);
    try testing.expectEqual(@as(u64, 1000000000), rd64(&statbuf, 40));
    try testing.expectEqual(@as(u64, 1000000000), rd64(&statbuf, 48));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(fpr)}));

    // Directory operations + nested path_open + fd_readdir
    const path_sub = "sub";
    try memWrite(c.rt, OFF_PATH, path_sub);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_create_directory", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_sub.len)),
    }));
    try testing.expectEqual(@as(i32, 20), try callI32(&c, "path_create_directory", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_sub.len)),
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_sub.len)),
        i32v(2), // DIRECTORY
        i64v(0), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const sub_fd: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_PATH2, "inner.txt");
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(sub_fd), i32v(0), i32v(OFF_PATH2), i32v(9),
        i32v(1), i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const inner_fd: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "xy");
    try writeIov(c.rt, OFF_DATA, 2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(inner_fd), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(inner_fd)}));

    // create a second file so readdir order/cookies can be tested (sorted)
    try memWrite(c.rt, OFF_PATH2, "another.txt");
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(sub_fd), i32v(0), i32v(OFF_PATH2), i32v(11),
        i32v(1), i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const f_another: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "q");
    try writeIov(c.rt, OFF_DATA, 1);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(f_another), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(f_another)}));

    // fd_readdir on sub_fd: sorted entries "another.txt" (35 bytes) then "inner.txt".
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_readdir", &.{
        i32v(sub_fd), i32v(OFF_DIRENT), i32v(35), i64v(0), i32v(OFF_USED),
    }));
    const used_first = try memReadU32(c.rt, OFF_USED);
    try testing.expectEqual(@as(u32, 35), used_first);
    var dent: [35]u8 = undefined;
    try memRead(c.rt, OFF_DIRENT, &dent);
    try testing.expectEqual(@as(u64, 1), rd64(&dent, 0));
    try testing.expectEqual(@as(u32, 11), rd32(&dent, 16));
    try testing.expectEqualStrings("another.txt", dent[24..35]);
    try testing.expectEqual(@as(u8, 4), dent[20]);
    // Cookie = 1 continues with "inner.txt"
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_readdir", &.{
        i32v(sub_fd), i32v(OFF_DIRENT), i32v(512), i64v(1), i32v(OFF_USED),
    }));
    const used_second = try memReadU32(c.rt, OFF_USED);
    try testing.expectEqual(@as(u32, 33), used_second);
    var dent2: [33]u8 = undefined;
    try memRead(c.rt, OFF_DIRENT, &dent2);
    try testing.expectEqual(@as(u64, 2), rd64(&dent2, 0));
    try testing.expectEqual(@as(u32, 9), rd32(&dent2, 16));
    try testing.expectEqualStrings("inner.txt", dent2[24..33]);
    try testing.expectEqual(@as(u8, 4), dent2[20]);
    // Cookie past the end -> 0 bytes used
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_readdir", &.{
        i32v(sub_fd), i32v(OFF_DIRENT), i32v(512), i64v(2), i32v(OFF_USED),
    }));
    try testing.expectEqual(@as(u32, 0), try memReadU32(c.rt, OFF_USED));

    // fd_readdir on root: contains "sub" (dir), "append.txt", "hello.txt".
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_readdir", &.{
        i32v(root), i32v(OFF_DIRENT), i32v(512), i64v(0), i32v(OFF_USED),
    }));
    const used_root = try memReadU32(c.rt, OFF_USED);
    var dirbuf: [512]u8 = undefined;
    try memRead(c.rt, OFF_DIRENT, dirbuf[0..used_root]);
    var found_sub = false;
    var found_append = false;
    var found_hello = false;
    var pos: usize = 0;
    while (pos + 24 <= used_root) {
        const nl = rd32(&dirbuf, pos + 16);
        const nm = dirbuf[pos + 24 .. pos + 24 + nl];
        if (std.mem.eql(u8, nm, "sub")) {
            found_sub = true;
            try testing.expectEqual(@as(u8, 3), dirbuf[pos + 20]);
        }
        if (std.mem.eql(u8, nm, "append.txt")) found_append = true;
        if (std.mem.eql(u8, nm, "hello.txt")) found_hello = true;
        pos += 24 + nl;
    }
    try testing.expect(found_sub and found_append and found_hello);

    // fd_readdir on a regular file -> ENOTDIR (54); partial buffer is safe.
    try memWrite(c.rt, OFF_PATH, path_app);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_app.len)),
        i32v(0), i64v(2), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const fapp: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try testing.expectEqual(@as(i32, 54), try callI32(&c, "fd_readdir", &.{
        i32v(fapp), i32v(OFF_DIRENT), i32v(512), i64v(0), i32v(OFF_USED),
    }));
    // OFLAGS_DIRECTORY on a regular file -> ENOTDIR (54)
    try testing.expectEqual(@as(i32, 54), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_app.len)),
        i32v(2), i64v(0), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_readdir", &.{
        i32v(root), i32v(OFF_DIRENT), i32v(10), i64v(0), i32v(OFF_USED),
    }));
    const small_used = try memReadU32(c.rt, OFF_USED);
    try testing.expect(small_used <= 10);
    // fd_write/read on directory return EISDIR (31)
    try writeIov(c.rt, OFF_DATA, 1);
    try testing.expectEqual(@as(i32, 31), try callI32(&c, "fd_write", &.{ i32v(sub_fd), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 31), try callI32(&c, "fd_read", &.{ i32v(sub_fd), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));

    // path_filestat_get on directory
    try memWrite(c.rt, OFF_PATH, path_sub);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_filestat_get", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_sub.len)), i32v(OFF_STAT),
    }));
    try memRead(c.rt, OFF_STAT, &statbuf);
    try testing.expectEqual(@as(u8, 3), statbuf[16]);

    // rename: create ren1.txt then rename -> ren2.txt
    const path_ren1 = "ren1.txt";
    const path_ren2 = "ren2.txt";
    try memWrite(c.rt, OFF_PATH, path_ren1);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_ren1.len)),
        i32v(1), i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const fr: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "Z");
    try writeIov(c.rt, OFF_DATA, 1);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(fr), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(fr)}));
    try memWrite(c.rt, OFF_PATH2, path_ren2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_rename", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_ren1.len)),
        i32v(root), i32v(OFF_PATH2), i32v(@intCast(path_ren2.len)),
    }));
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_filestat_get", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_ren1.len)), i32v(OFF_STAT),
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_filestat_get", &.{
        i32v(root), i32v(0), i32v(OFF_PATH2), i32v(@intCast(path_ren2.len)), i32v(OFF_STAT),
    }));

    // symlink: create target, symlink, readlink, read through link
    const path_target = "target.txt";
    const path_link = "link.txt";
    try memWrite(c.rt, OFF_PATH, path_target);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
        i32v(root), i32v(0), i32v(OFF_PATH), i32v(@intCast(path_target.len)),
        i32v(9), i64v(rights_rw), i64v(0), i32v(0), i32v(OFF_FD_OUT),
    }));
    const ft: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
    try memWrite(c.rt, OFF_DATA, "T");
    try writeIov(c.rt, OFF_DATA, 1);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_write", &.{ i32v(ft), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(ft)}));
    try memWrite(c.rt, OFF_PATH2, path_link);
    // target outside sandbox rejected
    try memWrite(c.rt, OFF_PATH, "../escape");
    try testing.expectEqual(@as(i32, 76), try callI32(&c, "path_symlink", &.{
        i32v(OFF_PATH), i32v(9), i32v(root), i32v(OFF_PATH2), i32v(@intCast(path_link.len)),
    }));
    try memWrite(c.rt, OFF_PATH, path_target);
    const sym_rc = try callI32(&c, "path_symlink", &.{
        i32v(OFF_PATH), i32v(@intCast(path_target.len)), i32v(root), i32v(OFF_PATH2), i32v(@intCast(path_link.len)),
    });
    if (sym_rc == 0) {
        var linkbuf: [64]u8 = undefined;
        try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_readlink", &.{
            i32v(root), i32v(OFF_PATH2), i32v(@intCast(path_link.len)),
            i32v(OFF_DIRENT), i32v(64), i32v(OFF_USED),
        }));
        const linklen = try memReadU32(c.rt, OFF_USED);
        try testing.expectEqual(@as(u32, @intCast(path_target.len)), linklen);
        try memRead(c.rt, OFF_DIRENT, linkbuf[0..linklen]);
        try testing.expectEqualStrings(path_target, linkbuf[0..linklen]);
        // read through the symlink
        try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_open", &.{
            i32v(root), i32v(0), i32v(OFF_PATH2), i32v(@intCast(path_link.len)),
            i32v(0), i64v(2), i64v(0), i32v(0), i32v(OFF_FD_OUT),
        }));
        const fl: i32 = @intCast(try memReadU32(c.rt, OFF_FD_OUT));
        try writeIov(c.rt, OFF_DATA2, 1);
        try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_read", &.{ i32v(fl), i32v(OFF_IOV), i32v(1), i32v(OFF_N) }));
        try testing.expectEqual(@as(u32, 1), try memReadU32(c.rt, OFF_N));
        try memRead(c.rt, OFF_DATA2, rbuf[0..1]);
        try testing.expectEqualStrings("T", rbuf[0..1]);
        try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(fl)}));
        try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
            i32v(root), i32v(OFF_PATH2), i32v(@intCast(path_link.len)),
        }));
    } else {
        // Windows without symlink privilege: EPERM/EACCES/NotSupported are acceptable.
        try testing.expect(sym_rc == 2 or sym_rc == 63 or sym_rc == 52 or sym_rc == 58 or sym_rc == 29);
    }
    try memWrite(c.rt, OFF_PATH, path_target);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_target.len)),
    }));

    // unlink files, clean nested dir and remove directories
    try memWrite(c.rt, OFF_PATH, path_hello);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_hello.len)),
    }));
    try memWrite(c.rt, OFF_PATH, path_app);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_app.len)),
    }));
    try memWrite(c.rt, OFF_PATH, path_ren2);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_ren2.len)),
    }));
    try memWrite(c.rt, OFF_PATH2, "inner.txt");
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(sub_fd), i32v(OFF_PATH2), i32v(9),
    }));
    try memWrite(c.rt, OFF_PATH2, "another.txt");
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(sub_fd), i32v(OFF_PATH2), i32v(11),
    }));
    try memWrite(c.rt, OFF_PATH, path_pw);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_pw.len)),
    }));
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "fd_close", &.{i32v(sub_fd)}));
    try memWrite(c.rt, OFF_PATH, path_sub);
    try testing.expectEqual(@as(i32, 0), try callI32(&c, "path_remove_directory", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_sub.len)),
    }));
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_remove_directory", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_sub.len)),
    }));

    // Unlink of missing file -> ENOENT
    try memWrite(c.rt, OFF_PATH, path_hello);
    try testing.expectEqual(@as(i32, 44), try callI32(&c, "path_unlink_file", &.{
        i32v(root), i32v(OFF_PATH), i32v(@intCast(path_hello.len)),
    }));

    // stdio semantics unchanged
    try testing.expectEqual(@as(i32, 70), try callI32(&c, "fd_seek", &.{ i32v(1), i64v(0), i32v(0), i32v(OFF_POS) }));
}
