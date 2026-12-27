//! Shared test helpers for libwasmyberry pure-Zig tests.

pub const std = @import("std");
pub const testing = std.testing;
pub const w = @import("wasmyberry");
pub const W = @import("wasm_builder.zig");
pub const B = W.Builder;
pub const WasmyValue = w.WasmyValue;

pub fn mk(tag: u8, payload: u64) WasmyValue {
    return .{ .tag = tag, .payload = payload };
}
pub fn i32v(x: i32) WasmyValue {
    return mk(0, @as(u32, @bitCast(x)));
}
pub fn i64v(x: i64) WasmyValue {
    return mk(1, @bitCast(x));
}
pub fn f32v(x: f32) WasmyValue {
    return mk(2, @as(u32, @bitCast(x)));
}
pub fn f64v(x: f64) WasmyValue {
    return mk(3, @bitCast(x));
}
pub fn asI32(v: WasmyValue) i32 {
    return @bitCast(@as(u32, @truncate(v.payload)));
}
pub fn asI64(v: WasmyValue) i64 {
    return @bitCast(v.payload);
}
pub fn asF32(v: WasmyValue) f32 {
    return @bitCast(@as(u32, @truncate(v.payload)));
}
pub fn asF64(v: WasmyValue) f64 {
    return @bitCast(v.payload);
}

pub const Ctx = struct {
    mod: ?*anyopaque,
    rt: ?*anyopaque,

    pub fn fromWasm(wasm: []const u8) !Ctx {
        const mod = w.wasmy_module_parse(wasm.ptr, wasm.len);
        if (mod == null) return error.ParseFailed;
        const rt = w.wasmy_runtime_new(mod);
        if (rt == null) {
            w.wasmy_module_free(mod);
            return error.RuntimeFailed;
        }
        return .{ .mod = mod, .rt = rt };
    }

    pub fn deinit(self: *Ctx) void {
        w.wasmy_runtime_free(self.rt);
        w.wasmy_module_free(self.mod);
    }

    pub fn instantiate(self: *Ctx) i32 {
        return w.wasmy_instantiate(self.rt);
    }

    pub fn callCode(self: *Ctx, name: [:0]const u8, args: []const WasmyValue, out: []WasmyValue) i32 {
        const fi = w.wasmy_export_func_index(self.rt, name.ptr);
        if (fi < 0) return -100;
        var dummy_arg = [_]WasmyValue{mk(0, 0)};
        var dummy_out = [_]WasmyValue{mk(0, 0)} ** 8;
        const aptr: [*]const WasmyValue = if (args.len == 0) dummy_arg[0..].ptr else args.ptr;
        const optr: [*]WasmyValue = if (out.len == 0) dummy_out[0..].ptr else out.ptr;
        const cap: usize = if (out.len == 0) dummy_out.len else out.len;
        var n: usize = 0;
        return w.wasmy_call(self.rt, @intCast(fi), aptr, args.len, optr, cap, &n);
    }

    pub fn invoke(self: *Ctx, name: [:0]const u8, args: []const WasmyValue, out: []WasmyValue) !usize {
        const fi = w.wasmy_export_func_index(self.rt, name.ptr);
        if (fi < 0) return error.ExportNotFound;
        var dummy_arg = [_]WasmyValue{mk(0, 0)};
        var dummy_out = [_]WasmyValue{mk(0, 0)} ** 8;
        const aptr: [*]const WasmyValue = if (args.len == 0) dummy_arg[0..].ptr else args.ptr;
        const optr: [*]WasmyValue = if (out.len == 0) dummy_out[0..].ptr else out.ptr;
        const cap: usize = if (out.len == 0) dummy_out.len else out.len;
        var n: usize = 0;
        if (w.wasmy_call(self.rt, @intCast(fi), aptr, args.len, optr, cap, &n) != 0) return error.CallFailed;
        return n;
    }

    pub fn lastError(self: *Ctx) [:0]const u8 {
        return std.mem.span(w.wasmy_last_error(self.rt));
    }
};

pub fn callI32(c: *Ctx, name: [:0]const u8, args: []const WasmyValue) !i32 {
    var out: [1]WasmyValue = undefined;
    const n = try c.invoke(name, args, &out);
    if (n != 1 or out[0].tag != 0) return error.UnexpectedResult;
    return asI32(out[0]);
}

pub fn callI64(c: *Ctx, name: [:0]const u8, args: []const WasmyValue) !i64 {
    var out: [1]WasmyValue = undefined;
    const n = try c.invoke(name, args, &out);
    if (n != 1 or out[0].tag != 1) return error.UnexpectedResult;
    return asI64(out[0]);
}

pub fn callF32(c: *Ctx, name: [:0]const u8, args: []const WasmyValue) !f32 {
    var out: [1]WasmyValue = undefined;
    const n = try c.invoke(name, args, &out);
    if (n != 1 or out[0].tag != 2) return error.UnexpectedResult;
    return asF32(out[0]);
}

pub fn callF64(c: *Ctx, name: [:0]const u8, args: []const WasmyValue) !f64 {
    var out: [1]WasmyValue = undefined;
    const n = try c.invoke(name, args, &out);
    if (n != 1 or out[0].tag != 3) return error.UnexpectedResult;
    return asF64(out[0]);
}

pub fn readMem(c: *Ctx, offset: usize, dst: []u8) !void {
    if (w.wasmy_memory_read(c.rt, offset, dst.ptr, dst.len) != 0) return error.ReadMemFailed;
}
