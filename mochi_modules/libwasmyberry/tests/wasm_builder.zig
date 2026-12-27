//! Minimal pure-Zig WebAssembly binary builder for libwasmyberry tests.
//!
//! No external tools (wat2wasm / python) are involved: every test module is
//! assembled byte-by-byte with the helpers below, keeping the whole test
//! suite "full Zig" (run with `zig build test`).

const std = @import("std");

pub const ValType = enum(u8) {
    i32 = 0x7F,
    i64 = 0x7E,
    f32 = 0x7D,
    f64 = 0x7C,
    v128 = 0x7B,
    funcref = 0x70,
    externref = 0x6F,
};

pub const Limits = struct { min: u32, max: ?u32 = null };
pub const TableDef = struct { elem: ValType = .funcref, limits: Limits };
pub const GlobalDef = struct { valtype: ValType, mutable: bool = false, init_i32: ?i32 = null, init_i64: ?i64 = null, init_f32: ?f32 = null, init_f64: ?f64 = null, init_v128: ?[16]u8 = null, init_ref_null: bool = false };
pub const TypeDef = struct { params: []const ValType = &[_]ValType{}, results: []const ValType = &[_]ValType{} };
pub const ExportDef = struct { name: []const u8, kind: u8, index: u32 };
pub const CodeEntry = struct { locals: []const u8 = &[_]u8{0}, code: []const u8 };

pub const ImportKind = union(enum) {
    func: u32, // type index
    table: TableDef,
    memory: Limits,
    global: struct { valtype: ValType, mutable: bool = false },
};

pub const ImportDef = struct {
    module: []const u8,
    name: []const u8,
    kind: ImportKind,
};

pub const Builder = struct {
    allocator: std.mem.Allocator,
    a: std.ArrayList(u8),

    pub fn init(allocator: std.mem.Allocator) !Builder {
        var b = Builder{ .allocator = allocator, .a = std.ArrayList(u8).init(allocator) };
        try b.a.appendSlice(&[_]u8{ 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00 });
        return b;
    }

    pub fn deinit(self: *Builder) void {
        self.a.deinit();
    }

    pub fn toOwned(self: *Builder) ![]u8 {
        return try self.a.toOwnedSlice();
    }

    // ---- primitive encoders ----
    pub fn u8v(self: *Builder, v: u8) !void {
        try self.a.append(v);
    }

    pub fn raw(self: *Builder, data: []const u8) !void {
        try self.a.appendSlice(data);
    }

    pub fn uleb(self: *Builder, v0: u64) !void {
        var v = v0;
        while (true) {
            var b: u8 = @truncate(v & 0x7f);
            v >>= 7;
            if (v != 0) b |= 0x80;
            try self.a.append(b);
            if (v == 0) break;
        }
    }

    pub fn sleb(self: *Builder, v0: i64) !void {
        var v = v0;
        while (true) {
            const b: u8 = @truncate(@as(u64, @bitCast(v)) & 0x7f);
            v >>= 7;
            const done = (v == 0 and (b & 0x40) == 0) or (v == -1 and (b & 0x40) != 0);
            try self.a.append(if (done) b else (b | 0x80));
            if (done) break;
        }
    }

    pub fn str(self: *Builder, s: []const u8) !void {
        try self.uleb(s.len);
        try self.raw(s);
    }

    pub fn section(self: *Builder, id: u8, payload: []const u8) !void {
        try self.u8v(id);
        try self.uleb(payload.len);
        try self.raw(payload);
    }

    fn writeLimits(b: *Builder, l: Limits) !void {
        if (l.max) |mx| {
            try b.u8v(1);
            try b.uleb(l.min);
            try b.uleb(mx);
        } else {
            try b.u8v(0);
            try b.uleb(l.min);
        }
    }

    // ---- sections ----
    pub fn addTypes(self: *Builder, types: []const TypeDef) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(types.len);
        for (types) |t| {
            try p.u8v(0x60);
            try p.uleb(t.params.len);
            for (t.params) |pt| try p.u8v(@intFromEnum(pt));
            try p.uleb(t.results.len);
            for (t.results) |rt| try p.u8v(@intFromEnum(rt));
        }
        try self.section(1, p.a.items);
    }

    pub fn addImports(self: *Builder, imports: []const ImportDef) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(imports.len);
        for (imports) |imp| {
            try p.str(imp.module);
            try p.str(imp.name);
            switch (imp.kind) {
                .func => |ti| {
                    try p.u8v(0x00);
                    try p.uleb(ti);
                },
                .table => |td| {
                    try p.u8v(0x01);
                    try p.u8v(@intFromEnum(td.elem));
                    try writeLimits(&p, td.limits);
                },
                .memory => |l| {
                    try p.u8v(0x02);
                    try writeLimits(&p, l);
                },
                .global => |g| {
                    try p.u8v(0x03);
                    try p.u8v(@intFromEnum(g.valtype));
                    try p.u8v(if (g.mutable) 1 else 0);
                },
            }
        }
        try self.section(2, p.a.items);
    }

    pub fn addFunctions(self: *Builder, type_indices: []const u32) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(type_indices.len);
        for (type_indices) |ti| try p.uleb(ti);
        try self.section(3, p.a.items);
    }

    pub fn addTables(self: *Builder, tables: []const TableDef) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(tables.len);
        for (tables) |t| {
            try p.u8v(@intFromEnum(t.elem));
            try writeLimits(&p, t.limits);
        }
        try self.section(4, p.a.items);
    }

    pub fn addMemories(self: *Builder, mems: []const Limits) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(mems.len);
        for (mems) |m| try writeLimits(&p, m);
        try self.section(5, p.a.items);
    }

    pub fn addGlobals(self: *Builder, globals: []const GlobalDef) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(globals.len);
        for (globals) |g| {
            try p.u8v(@intFromEnum(g.valtype));
            try p.u8v(if (g.mutable) 1 else 0);
            if (g.init_i32) |v| {
                try p.u8v(0x41);
                try p.sleb(v);
            } else if (g.init_i64) |v| {
                try p.u8v(0x42);
                try p.sleb(v);
            } else if (g.init_f32) |v| {
                try p.u8v(0x43);
                const bits: u32 = @bitCast(v);
                var rawb: [4]u8 = undefined;
                std.mem.writeInt(u32, &rawb, bits, .little);
                try p.raw(&rawb);
            } else if (g.init_f64) |v| {
                try p.u8v(0x44);
                const bits: u64 = @bitCast(v);
                var rawb: [8]u8 = undefined;
                std.mem.writeInt(u64, &rawb, bits, .little);
                try p.raw(&rawb);
            } else if (g.init_v128) |vb| {
                try p.u8v(0xFD);
                try p.uleb(0x0C);
                try p.raw(&vb);
            } else if (g.init_ref_null) {
                try p.u8v(0xD0);
                try p.u8v(0x70);
            } else {
                try p.i32Const(0);
            }
            try p.u8v(0x0B);
        }
        try self.section(6, p.a.items);
    }

    pub fn addExports(self: *Builder, exports: []const ExportDef) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(exports.len);
        for (exports) |e| {
            try p.str(e.name);
            try p.u8v(e.kind);
            try p.uleb(e.index);
        }
        try self.section(7, p.a.items);
    }

    pub fn addStart(self: *Builder, func_idx: u32) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(func_idx);
        try self.section(8, p.a.items);
    }

    /// Element segment, funcidx form: flags 0 (active table0), 2 (active
    /// explicit table) or 1 (passive) / 3 (declarative).
    pub fn addElemFuncs(self: *Builder, flags: u32, table_idx: u32, offset: i32, funcs: []const u32) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(1); // one segment
        try p.uleb(flags);
        const active = (flags & 1) == 0;
        if (active) {
            if ((flags & 2) != 0) try p.uleb(table_idx);
            try p.i32Const(offset);
            try p.u8v(0x0B);
        }
        if (flags == 1 or flags == 2 or flags == 3) try p.u8v(0x00); // elemkind funcref
        try p.uleb(funcs.len);
        for (funcs) |fi| try p.uleb(fi);
        try self.section(9, p.a.items);
    }

    /// Element segment, expr form: `items` entries are `?u32` (null = ref.null).
    pub fn addElemExprs(self: *Builder, flags: u32, table_idx: u32, offset: i32, items: []const ?u32) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(1); // one segment
        try p.uleb(flags);
        const active = (flags & 1) == 0;
        if (active) {
            if ((flags & 2) != 0) try p.uleb(table_idx);
            try p.i32Const(offset);
            try p.u8v(0x0B);
        }
        if (flags == 5 or flags == 6 or flags == 7) try p.u8v(0x70); // reftype funcref
        try p.uleb(items.len);
        for (items) |it| {
            if (it) |fi| {
                try p.u8v(0xD2); // ref.func
                try p.uleb(fi);
            } else {
                try p.u8v(0xD0); // ref.null funcref
                try p.u8v(0x70);
            }
            try p.u8v(0x0B);
        }
        try self.section(9, p.a.items);
    }

    pub fn addCode(self: *Builder, entries: []const CodeEntry) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(entries.len);
        for (entries) |e| {
            var body = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
            defer body.a.deinit();
            try body.raw(e.locals);
            try body.raw(e.code);
            try body.u8v(0x0B); // function end
            try p.uleb(body.a.items.len);
            try p.raw(body.a.items);
        }
        try self.section(10, p.a.items);
    }

    pub fn addDataActive(self: *Builder, offset: i32, data: []const u8) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(1); // one segment
        try p.uleb(0); // active, memory 0
        try p.i32Const(offset);
        try p.u8v(0x0B);
        try p.uleb(data.len);
        try p.raw(data);
        try self.section(11, p.a.items);
    }

    pub fn addDataPassive(self: *Builder, data: []const u8) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(1); // one segment
        try p.uleb(1);
        try p.uleb(data.len);
        try p.raw(data);
        try self.section(11, p.a.items);
    }

    /// One data section with several segments (active and/or passive).
    pub fn addDataSegments(self: *Builder, segs: []const DataSeg) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(segs.len);
        for (segs) |s| {
            switch (s) {
                .active => |a| {
                    try p.uleb(0);
                    try p.i32Const(a.offset);
                    try p.u8v(0x0B);
                    try p.uleb(a.data.len);
                    try p.raw(a.data);
                },
                .passive => |data| {
                    try p.uleb(1);
                    try p.uleb(data.len);
                    try p.raw(data);
                },
            }
        }
        try self.section(11, p.a.items);
    }

    pub const DataSeg = union(enum) {
        active: struct { offset: i32, data: []const u8 },
        passive: []const u8,
    };

    pub fn addDataCount(self: *Builder, count: u32) !void {
        var p = Builder{ .allocator = self.allocator, .a = std.ArrayList(u8).init(self.allocator) };
        defer p.a.deinit();
        try p.uleb(count);
        try self.section(12, p.a.items);
    }

    // ---- instruction helpers ----
    pub fn op(self: *Builder, code: u8) !void {
        try self.u8v(code);
    }

    pub fn i32Const(self: *Builder, v: i32) !void {
        try self.u8v(0x41);
        try self.sleb(v);
    }

    pub fn i64Const(self: *Builder, v: i64) !void {
        try self.u8v(0x42);
        try self.sleb(v);
    }

    pub fn localGet(self: *Builder, idx: u32) !void {
        try self.u8v(0x20);
        try self.uleb(idx);
    }

    pub fn localSet(self: *Builder, idx: u32) !void {
        try self.u8v(0x21);
        try self.uleb(idx);
    }

    pub fn globalGet(self: *Builder, idx: u32) !void {
        try self.u8v(0x23);
        try self.uleb(idx);
    }

    pub fn globalSet(self: *Builder, idx: u32) !void {
        try self.u8v(0x24);
        try self.uleb(idx);
    }

    pub fn call(self: *Builder, func_idx: u32) !void {
        try self.u8v(0x10);
        try self.uleb(func_idx);
    }

    pub fn callIndirect(self: *Builder, type_idx: u32, table_idx: u32) !void {
        try self.u8v(0x11);
        try self.uleb(type_idx);
        try self.uleb(table_idx);
    }

    pub fn memoryInit(self: *Builder, data_idx: u32, mem_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(8);
        try self.uleb(data_idx);
        try self.uleb(mem_idx);
    }

    pub fn dataDrop(self: *Builder, data_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(9);
        try self.uleb(data_idx);
    }

    pub fn memoryCopy(self: *Builder) !void {
        try self.u8v(0xFC);
        try self.uleb(10);
        try self.uleb(0);
        try self.uleb(0);
    }

    pub fn memoryFill(self: *Builder) !void {
        try self.u8v(0xFC);
        try self.uleb(11);
        try self.uleb(0);
    }

    pub fn tableInit(self: *Builder, elem_idx: u32, table_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(12);
        try self.uleb(elem_idx);
        try self.uleb(table_idx);
    }

    pub fn elemDrop(self: *Builder, elem_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(13);
        try self.uleb(elem_idx);
    }

    pub fn tableCopy(self: *Builder, dst: u32, src: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(14);
        try self.uleb(dst);
        try self.uleb(src);
    }

    pub fn tableGrow(self: *Builder, table_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(15);
        try self.uleb(table_idx);
    }

    pub fn tableSize(self: *Builder, table_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(16);
        try self.uleb(table_idx);
    }

    pub fn tableFill(self: *Builder, table_idx: u32) !void {
        try self.u8v(0xFC);
        try self.uleb(17);
        try self.uleb(table_idx);
    }

    // ---- SIMD helpers ----
    pub fn simdOp(self: *Builder, opcode: u32) !void {
        try self.u8v(0xFD);
        try self.uleb(opcode);
    }
    pub fn simdMem(self: *Builder, opcode: u32, align_log2: u32, offset: u32) !void {
        try self.simdOp(opcode);
        try self.uleb(align_log2);
        try self.uleb(offset);
    }
    pub fn simdLane(self: *Builder, opcode: u32, lane: u8) !void {
        try self.simdOp(opcode);
        try self.u8v(lane);
    }
    pub fn simdMemLane(self: *Builder, opcode: u32, align_log2: u32, offset: u32, lane: u8) !void {
        try self.simdOp(opcode);
        try self.uleb(align_log2);
        try self.uleb(offset);
        try self.u8v(lane);
    }
    pub fn v128Const(self: *Builder, bytes: [16]u8) !void {
        try self.simdOp(0x0C);
        try self.raw(&bytes);
    }
    pub fn shuffle(self: *Builder, lanes: [16]u8) !void {
        try self.simdOp(0x0D);
        try self.raw(&lanes);
    }

    /// Build a tiny component `wasm` module with the given exports for WASI
    /// tests: imports are supplied as raw bytes of the import section, kept
    /// simple by accepting the common wasi_snapshot_preview1 module name.
    pub fn wasiImports(self: *Builder, names: []const []const u8, type_idx: u32) !void {
        var list = std.ArrayList(ImportDef).init(self.allocator);
        defer list.deinit();
        for (names) |n| try list.append(.{ .module = "wasi_snapshot_preview1", .name = n, .kind = .{ .func = type_idx } });
        try self.addImports(list.items);
    }
};
