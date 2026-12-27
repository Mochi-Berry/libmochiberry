// wasmyberry — a minimal WebAssembly (core 1.0/2.0) binary interpreter in Zig 0.13.
//
// Parses the WASM binary format (magic 0x6d736100, version 1), decodes the
// type/import/function/memory/global/export/code/data sections, instantiates a
// module (memory + globals + data segments), and interprets functions with a
// flat instruction array plus a runtime control stack.
//
// Supported instruction set: i32/i64/f32/f64 core arithmetic, comparison,
// bitwise, shift/rotate, conversions; control flow (block/loop/if/else/end,
// br, br_if, br_table, return, call, unreachable, nop); locals & globals;
// memory load/store (all widths); select/drop; memory.size/grow. Plus a tiny
// WASI-ish host shim (fd_write, fd_close, fd_seek, proc_exit, random_get).
//
// CLI: wasmyberry <file.wasm> <export-name> [i32 args...]

const std = @import("std");
const Allocator = std.mem.Allocator;

const PAGE_SIZE: usize = 65536;
const FUNC_RETURN_SENTINEL: usize = std.math.maxInt(usize);

// ---------------------------------------------------------------------------
// Value types & values
// ---------------------------------------------------------------------------

const ValueType = enum(u8) {
    i32 = 0x7F,
    i64 = 0x7E,
    f32 = 0x7D,
    f64 = 0x7C,
    v128 = 0x7B,
    funcref = 0x70,
    externref = 0x6F,

    fn fromByte(b: u8) !ValueType {
        return switch (b) {
            0x7F => .i32,
            0x7E => .i64,
            0x7D => .f32,
            0x7C => .f64,
            0x7B => .v128,
            0x70 => .funcref,
            0x6F => .externref,
            else => error.UnknownValueType,
        };
    }

    fn isNumeric(self: ValueType) bool {
        return switch (self) {
            .i32, .i64, .f32, .f64 => true,
            else => false,
        };
    }
};

const FuncType = struct {
    params: []ValueType,
    results: []ValueType,
};

const Value = union(enum) {
    i32: i32,
    i64: i64,
    f32: f32,
    f64: f64,
    ref: u32, // placeholder for funcref/externref indices
};

// ---------------------------------------------------------------------------
// LEB128 reader
// ---------------------------------------------------------------------------

const Reader = struct {
    data: []const u8,
    pos: usize = 0,

    fn eof(r: *Reader) bool {
        return r.pos >= r.data.len;
    }

    fn byte(r: *Reader) !u8 {
        if (r.pos >= r.data.len) return error.UnexpectedEof;
        const b = r.data[r.pos];
        r.pos += 1;
        return b;
    }

    fn bytes(r: *Reader, n: usize) ![]const u8 {
        if (r.pos + n > r.data.len) return error.UnexpectedEof;
        const s = r.data[r.pos .. r.pos + n];
        r.pos += n;
        return s;
    }

    fn u32leb(r: *Reader) !u32 {
        return r.uLEB(u32);
    }
    fn u64leb(r: *Reader) !u64 {
        return r.uLEB(u64);
    }
    fn s32leb(r: *Reader) !i32 {
        return r.sLEB(i32);
    }
    fn s64leb(r: *Reader) !i64 {
        return r.sLEB(i64);
    }
    fn s33leb(r: *Reader) !i64 {
        return r.sLEB(i64);
    }

    fn uLEB(r: *Reader, comptime T: type) !T {
        const Log2T = std.math.Log2Int(T);
        var result: T = 0;
        var shift: u7 = 0;
        while (true) {
            const b = try r.byte();
            result |= @as(T, b & 0x7f) << @as(Log2T, @intCast(shift));
            if (b & 0x80 == 0) break;
            shift += 7;
            if (shift >= @bitSizeOf(T)) return error.InvalidLEB;
        }
        return result;
    }

    fn sLEB(r: *Reader, comptime T: type) !T {
        const U = std.meta.Int(.unsigned, @bitSizeOf(T));
        const Log2U = std.math.Log2Int(U);
        var result: U = 0;
        var shift: u7 = 0;
        var b: u8 = undefined;
        const max_bytes = (@bitSizeOf(T) + 6) / 7;
        var count: u8 = 0;
        while (true) {
            count += 1;
            if (count > max_bytes) return error.InvalidLEB;
            b = try r.byte();
            result |= @as(U, b & 0x7f) << @as(Log2U, @intCast(shift));
            shift += 7;
            if (b & 0x80 == 0) break;
        }
        if (shift < @bitSizeOf(T) and (b & 0x40) != 0) {
            result |= (~@as(U, 0)) << @as(Log2U, @intCast(shift));
        }
        return @bitCast(result);
    }
};

// ---------------------------------------------------------------------------
// Module structures
// ---------------------------------------------------------------------------

const Limits = struct { min: u32, max: ?u32 };
const MemoryType = Limits;
const TableType = struct { elem: ValueType, limits: Limits };
const GlobalType = struct { valtype: ValueType, mutable: bool };

const Import = struct {
    module: []const u8,
    name: []const u8,
    kind: union(enum) {
        func: u32, // type index
        table: TableType,
        memory: MemoryType,
        global: GlobalType,
    },
};

const Export = struct {
    name: []const u8,
    kind: u8, // 0=func 1=table 2=mem 3=global
    index: u32,
};

const ImportedFunc = struct {
    module: []const u8,
    name: []const u8,
    type_idx: u32,
};

const DataSegment = struct {
    offset_expr: []const u8,
    data: []const u8,
};

const BlockKind = enum { block, loop, if_ };

const BlockInfo = struct {
    end_pc: usize = 0, // index of instruction after the matching end
    else_pc: ?usize = null, // for if: index after the else opcode
    param_count: usize = 0,
    label_arity: usize = 0, // block/if: result count; loop: param count
};

const MemArg = struct { align_: u32 = 0, offset: u32 = 0 };

const Instr = union(enum) {
    // control
    unreachable_: void,
    nop: void,
    block: BlockInfo,
    loop: BlockInfo,
    if_: BlockInfo,
    else_: struct { end_pc: usize = 0 },
    end: void,
    br: u32,
    br_if: u32,
    br_table: []u32,
    ret: void,
    call: u32,
    call_indirect: struct { type_idx: u32, table_idx: u32 },
    drop: void,
    select_: void,

    // locals & globals
    local_get: u32,
    local_set: u32,
    local_tee: u32,
    global_get: u32,
    global_set: u32,

    // memory
    i32_load: MemArg,
    i64_load: MemArg,
    f32_load: MemArg,
    f64_load: MemArg,
    i32_load8_s: MemArg,
    i32_load8_u: MemArg,
    i32_load16_s: MemArg,
    i32_load16_u: MemArg,
    i64_load8_s: MemArg,
    i64_load8_u: MemArg,
    i64_load16_s: MemArg,
    i64_load16_u: MemArg,
    i64_load32_s: MemArg,
    i64_load32_u: MemArg,
    i32_store: MemArg,
    i64_store: MemArg,
    f32_store: MemArg,
    f64_store: MemArg,
    i32_store8: MemArg,
    i32_store16: MemArg,
    i64_store8: MemArg,
    i64_store16: MemArg,
    i64_store32: MemArg,
    memory_size: void,
    memory_grow: void,

    // constants
    i32_const: i32,
    i64_const: i64,
    f32_const: f32,
    f64_const: f64,

    // numeric — i32
    i32_eqz: void,
    i32_eq: void,
    i32_ne: void,
    i32_lt_s: void,
    i32_lt_u: void,
    i32_gt_s: void,
    i32_gt_u: void,
    i32_le_s: void,
    i32_le_u: void,
    i32_ge_s: void,
    i32_ge_u: void,
    i32_clz: void,
    i32_ctz: void,
    i32_popcnt: void,
    i32_add: void,
    i32_sub: void,
    i32_mul: void,
    i32_div_s: void,
    i32_div_u: void,
    i32_rem_s: void,
    i32_rem_u: void,
    i32_and: void,
    i32_or: void,
    i32_xor: void,
    i32_shl: void,
    i32_shr_s: void,
    i32_shr_u: void,
    i32_rotl: void,
    i32_rotr: void,

    // numeric — i64
    i64_eqz: void,
    i64_eq: void,
    i64_ne: void,
    i64_lt_s: void,
    i64_lt_u: void,
    i64_gt_s: void,
    i64_gt_u: void,
    i64_le_s: void,
    i64_le_u: void,
    i64_ge_s: void,
    i64_ge_u: void,
    i64_clz: void,
    i64_ctz: void,
    i64_popcnt: void,
    i64_add: void,
    i64_sub: void,
    i64_mul: void,
    i64_div_s: void,
    i64_div_u: void,
    i64_rem_s: void,
    i64_rem_u: void,
    i64_and: void,
    i64_or: void,
    i64_xor: void,
    i64_shl: void,
    i64_shr_s: void,
    i64_shr_u: void,
    i64_rotl: void,
    i64_rotr: void,

    // numeric — f32
    f32_abs: void,
    f32_neg: void,
    f32_ceil: void,
    f32_floor: void,
    f32_trunc: void,
    f32_nearest: void,
    f32_sqrt: void,
    f32_add: void,
    f32_sub: void,
    f32_mul: void,
    f32_div: void,
    f32_min: void,
    f32_max: void,
    f32_copysign: void,
    f32_eq: void,
    f32_ne: void,
    f32_lt: void,
    f32_gt: void,
    f32_le: void,
    f32_ge: void,

    // numeric — f64
    f64_abs: void,
    f64_neg: void,
    f64_ceil: void,
    f64_floor: void,
    f64_trunc: void,
    f64_nearest: void,
    f64_sqrt: void,
    f64_add: void,
    f64_sub: void,
    f64_mul: void,
    f64_div: void,
    f64_min: void,
    f64_max: void,
    f64_copysign: void,
    f64_eq: void,
    f64_ne: void,
    f64_lt: void,
    f64_gt: void,
    f64_le: void,
    f64_ge: void,

    // conversions
    i32_wrap_i64: void,
    i32_trunc_f32_s: void,
    i32_trunc_f32_u: void,
    i32_trunc_f64_s: void,
    i32_trunc_f64_u: void,
    i64_extend_i32_s: void,
    i64_extend_i32_u: void,
    i64_trunc_f32_s: void,
    i64_trunc_f32_u: void,
    i64_trunc_f64_s: void,
    i64_trunc_f64_u: void,
    f32_convert_i32_s: void,
    f32_convert_i32_u: void,
    f32_convert_i64_s: void,
    f32_convert_i64_u: void,
    f32_demote_f64: void,
    f64_convert_i32_s: void,
    f64_convert_i32_u: void,
    f64_convert_i64_s: void,
    f64_convert_i64_u: void,
    f64_promote_f32: void,
    i32_reinterpret_f32: void,
    i64_reinterpret_f64: void,
    f32_reinterpret_i32: void,
    f64_reinterpret_i64: void,
    i32_extend8_s: void,
    i32_extend16_s: void,
    i64_extend8_s: void,
    i64_extend16_s: void,
    i64_extend32_s: void,
};

const Module = struct {
    allocator: Allocator,
    types: std.ArrayList(FuncType) = undefined,
    imports: std.ArrayList(Import) = undefined,
    imported_funcs: std.ArrayList(ImportedFunc) = undefined,
    func_type_indices: std.ArrayList(u32) = undefined, // defined funcs' type indices
    func_local_counts: std.ArrayList(usize) = undefined, // per defined func
    memories: std.ArrayList(MemoryType) = undefined,
    tables: std.ArrayList(TableType) = undefined,
    globals: std.ArrayList(Global) = undefined,
    exports: std.ArrayList(Export) = undefined,
    data: std.ArrayList(DataSegment) = undefined,
    code: std.ArrayList([]Instr) = undefined,
    func_types: std.ArrayList(u32) = undefined, // type index per func in func space

    const Global = struct { type: GlobalType, init_expr: []const u8 };

    fn init(allocator: Allocator) Module {
        return .{
            .allocator = allocator,
            .types = std.ArrayList(FuncType).init(allocator),
            .imports = std.ArrayList(Import).init(allocator),
            .imported_funcs = std.ArrayList(ImportedFunc).init(allocator),
            .func_type_indices = std.ArrayList(u32).init(allocator),
            .func_local_counts = std.ArrayList(usize).init(allocator),
            .memories = std.ArrayList(MemoryType).init(allocator),
            .tables = std.ArrayList(TableType).init(allocator),
            .globals = std.ArrayList(Global).init(allocator),
            .exports = std.ArrayList(Export).init(allocator),
            .data = std.ArrayList(DataSegment).init(allocator),
            .code = std.ArrayList([]Instr).init(allocator),
            .func_types = std.ArrayList(u32).init(allocator),
        };
    }

    fn numDefinedFuncs(self: *Module) usize {
        return self.code.items.len;
    }

    fn funcTypeIndex(self: *Module, func_idx: usize) u32 {
        return self.func_types.items[func_idx];
    }

    pub fn deinit(self: *Module) void {
        self.types.deinit();
        self.imports.deinit();
        self.imported_funcs.deinit();
        self.func_type_indices.deinit();
        self.func_local_counts.deinit();
        self.memories.deinit();
        self.tables.deinit();
        self.globals.deinit();
        self.exports.deinit();
        self.data.deinit();
        for (self.code.items) |body| self.allocator.free(body);
        self.code.deinit();
        self.func_types.deinit();
    }
};

// ---------------------------------------------------------------------------
// Decoder
// ---------------------------------------------------------------------------

fn readLimits(r: *Reader) !Limits {
    const flags = try r.u32leb();
    const has_max = (flags & 1) != 0;
    const min = try r.u32leb();
    var max: ?u32 = null;
    if (has_max) max = try r.u32leb();
    return .{ .min = min, .max = max };
}

fn readValType(r: *Reader) !ValueType {
    return ValueType.fromByte(try r.byte());
}

pub fn parseModule(allocator: Allocator, bytes: []const u8) !*Module {
    var r = Reader{ .data = bytes };
    // header
    const magic = try r.bytes(4);
    if (!std.mem.eql(u8, magic, &[_]u8{ 0x00, 0x61, 0x73, 0x6d })) return error.BadMagic;
    const version = try r.bytes(4);
    if (!std.mem.eql(u8, version, &[_]u8{ 1, 0, 0, 0 })) return error.BadVersion;

    const mod = try allocator.create(Module);
    mod.* = Module.init(allocator);

    while (!r.eof()) {
        const id = try r.byte();
        const size = try r.u32leb();
        const payload = try r.bytes(size);
        var sr = Reader{ .data = payload };
        switch (id) {
            0 => {}, // custom section: skip
            1 => try parseTypeSection(allocator, mod, &sr),
            2 => try parseImportSection(allocator, mod, &sr),
            3 => try parseFunctionSection(allocator, mod, &sr),
            5 => try parseMemorySection(allocator, mod, &sr),
            6 => try parseGlobalSection(allocator, mod, &sr),
            7 => try parseExportSection(allocator, mod, &sr),
            10 => try parseCodeSection(allocator, mod, &sr),
            11 => try parseDataSection(allocator, mod, &sr),
            else => {}, // table(4), start(8), elem(9), datacount(12): not needed
        }
    }

    // Build func-space type indices: imported funcs first, then defined funcs.
    for (mod.imported_funcs.items) |if_| {
        try mod.func_types.append(if_.type_idx);
    }
    for (mod.func_type_indices.items) |ti| {
        try mod.func_types.append(ti);
    }
    if (mod.func_types.items.len != mod.imported_funcs.items.len + mod.code.items.len) {
        return error.FunctionTypeMismatch;
    }
    return mod;
}

fn parseTypeSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const form = try r.byte();
        if (form != 0x60) return error.BadFuncType;
        const np = try r.u32leb();
        const params = try allocator.alloc(ValueType, np);
        for (params) |*p| p.* = try readValType(r);
        const nr = try r.u32leb();
        const results = try allocator.alloc(ValueType, nr);
        for (results) |*p| p.* = try readValType(r);
        try mod.types.append(.{ .params = params, .results = results });
    }
}

fn parseImportSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const module = try r.bytes(try r.u32leb());
        const name = try r.bytes(try r.u32leb());
        const kind = try r.byte();
        switch (kind) {
            0x00 => { // func
                const type_idx = try r.u32leb();
                try mod.imported_funcs.append(.{ .module = module, .name = name, .type_idx = type_idx });
                try mod.imports.append(.{ .module = module, .name = name, .kind = .{ .func = type_idx } });
            },
            0x01 => { // table
                const elem = try readValType(r);
                const limits = try readLimits(r);
                try mod.tables.append(.{ .elem = elem, .limits = limits });
                try mod.imports.append(.{ .module = module, .name = name, .kind = .{ .table = .{ .elem = elem, .limits = limits } } });
            },
            0x02 => { // memory
                const limits = try readLimits(r);
                try mod.memories.append(limits);
                try mod.imports.append(.{ .module = module, .name = name, .kind = .{ .memory = limits } });
            },
            0x03 => { // global
                const gt = GlobalType{ .valtype = try readValType(r), .mutable = (try r.byte()) != 0 };
                try mod.globals.append(.{ .type = gt, .init_expr = undefined });
                try mod.imports.append(.{ .module = module, .name = name, .kind = .{ .global = gt } });
            },
            else => return error.BadImportKind,
        }
    }
}

fn parseFunctionSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        try mod.func_type_indices.append(try r.u32leb());
    }
}

fn parseMemorySection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        try mod.memories.append(try readLimits(r));
    }
}

fn parseGlobalSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const valtype = try readValType(r);
        const mutable = (try r.byte()) != 0;
        // init expr: read until the end (0x0B) opcode
        const start = r.pos;
        while (!r.eof()) {
            const op = try r.byte();
            if (op == 0x0B) break;
        }
        const expr = r.data[start .. r.pos - 1];
        try mod.globals.append(.{ .type = .{ .valtype = valtype, .mutable = mutable }, .init_expr = expr });
    }
}

fn parseExportSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const name = try r.bytes(try r.u32leb());
        const kind = try r.byte();
        const index = try r.u32leb();
        try mod.exports.append(.{ .name = name, .kind = kind, .index = index });
    }
}

fn parseDataSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const flags = try r.u32leb();
        if (flags != 0) return error.UnsupportedDataSegment; // only active mem 0
        const start = r.pos;
        while (!r.eof()) {
            const op = try r.byte();
            if (op == 0x0B) break;
        }
        const expr = r.data[start .. r.pos - 1];
        const data = try r.bytes(try r.u32leb());
        try mod.data.append(.{ .offset_expr = expr, .data = data });
    }
}

const BlockOpen = struct { instr_idx: usize, kind: BlockKind, else_idx: ?usize = null };

fn readBlockType(r: *Reader, mod: *Module) !struct { param_count: usize, result_count: usize } {
    if (r.pos >= r.data.len) return error.UnexpectedEof;
    const b = r.data[r.pos];
    if (b == 0x40) {
        r.pos += 1;
        return .{ .param_count = 0, .result_count = 0 };
    }
    if (b == 0x7F or b == 0x7E or b == 0x7D or b == 0x7C) {
        r.pos += 1;
        return .{ .param_count = 0, .result_count = 1 };
    }
    // type index encoded as positive signed 33-bit int
    const ti = try r.s33leb();
    if (ti < 0) return error.BadBlockType;
    const t = mod.types.items[@as(usize, @intCast(ti))];
    return .{ .param_count = t.params.len, .result_count = t.results.len };
}

fn readMemArg(r: *Reader) !MemArg {
    const align_bits = try r.u32leb();
        const offset = try r.u32leb();
        return .{ .align_ = align_bits, .offset = offset };
}

fn decodeBody(allocator: Allocator, mod: *Module, body: []const u8) ![]Instr {
    var r = Reader{ .data = body };
    var instrs = std.ArrayList(Instr).init(allocator);
    var blocks = std.ArrayList(BlockOpen).init(allocator);
    defer blocks.deinit();

    while (!r.eof()) {
        const idx = instrs.items.len;
        const op = try r.byte();
        switch (op) {
            0x00 => try instrs.append(.unreachable_),
            0x01 => try instrs.append(.nop),
            0x02, 0x03, 0x04 => {
                const bt = try readBlockType(&r, mod);
                const kind: BlockKind = switch (op) {
                    0x02 => .block,
                    0x03 => .loop,
                    else => .if_,
                };
                const label_arity = switch (kind) {
                    .loop => bt.param_count,
                    else => bt.result_count,
                };
                const bi = BlockInfo{ .param_count = bt.param_count, .label_arity = label_arity };
                try instrs.append(switch (kind) {
                    .block => Instr{ .block = bi },
                    .loop => Instr{ .loop = bi },
                    .if_ => Instr{ .if_ = bi },
                });
                try blocks.append(.{ .instr_idx = idx, .kind = kind });
            },
            0x05 => { // else
                if (blocks.items.len == 0) return error.ElseWithoutIf;
                const top = &blocks.items[blocks.items.len - 1];
                if (top.kind != .if_) return error.ElseWithoutIf;
                if (top.else_idx != null) return error.DuplicateElse;
                try instrs.append(Instr{ .else_ = .{} });
                top.else_idx = idx;
            },
            0x0B => { // end
                try instrs.append(.end);
                if (blocks.items.len > 0) {
                    const open = blocks.pop();
                    const end_pc = idx + 1;
                    switch (open.kind) {
                        .block => instrs.items[open.instr_idx].block.end_pc = end_pc,
                        .loop => instrs.items[open.instr_idx].loop.end_pc = end_pc,
                        .if_ => {
                            instrs.items[open.instr_idx].if_.end_pc = end_pc;
                            if (open.else_idx) |ei| {
                                instrs.items[open.instr_idx].if_.else_pc = ei + 1;
                                instrs.items[ei].else_.end_pc = end_pc;
                            }
                        },
                    }
                }
                // if blocks empty: this is the function's own end
            },
            0x0C => try instrs.append(.{ .br = try r.u32leb() }),
            0x0D => try instrs.append(.{ .br_if = try r.u32leb() }),
            0x0E => { // br_table
                const n = try r.u32leb();
                const targets = try allocator.alloc(u32, n + 1);
                for (targets[0..n]) |*t| t.* = try r.u32leb();
                targets[n] = try r.u32leb();
                try instrs.append(.{ .br_table = targets });
            },
            0x0F => try instrs.append(.ret),
            0x10 => try instrs.append(.{ .call = try r.u32leb() }),
            0x11 => { // call_indirect
                const type_idx = try r.u32leb();
                const table_idx = try r.u32leb();
                try instrs.append(.{ .call_indirect = .{ .type_idx = type_idx, .table_idx = table_idx } });
            },
            0x1A => try instrs.append(.drop),
            0x1B => try instrs.append(.select_),
            0x1C => { // typed select: read (and discard) value type vec
                const n = try r.u32leb();
                var i: u32 = 0;
                while (i < n) : (i += 1) _ = try readValType(&r);
                try instrs.append(.select_);
            },
            0x20 => try instrs.append(.{ .local_get = try r.u32leb() }),
            0x21 => try instrs.append(.{ .local_set = try r.u32leb() }),
            0x22 => try instrs.append(.{ .local_tee = try r.u32leb() }),
            0x23 => try instrs.append(.{ .global_get = try r.u32leb() }),
            0x24 => try instrs.append(.{ .global_set = try r.u32leb() }),
            0x28 => try instrs.append(.{ .i32_load = try readMemArg(&r) }),
            0x29 => try instrs.append(.{ .i64_load = try readMemArg(&r) }),
            0x2A => try instrs.append(.{ .f32_load = try readMemArg(&r) }),
            0x2B => try instrs.append(.{ .f64_load = try readMemArg(&r) }),
            0x2C => try instrs.append(.{ .i32_load8_s = try readMemArg(&r) }),
            0x2D => try instrs.append(.{ .i32_load8_u = try readMemArg(&r) }),
            0x2E => try instrs.append(.{ .i32_load16_s = try readMemArg(&r) }),
            0x2F => try instrs.append(.{ .i32_load16_u = try readMemArg(&r) }),
            0x30 => try instrs.append(.{ .i64_load8_s = try readMemArg(&r) }),
            0x31 => try instrs.append(.{ .i64_load8_u = try readMemArg(&r) }),
            0x32 => try instrs.append(.{ .i64_load16_s = try readMemArg(&r) }),
            0x33 => try instrs.append(.{ .i64_load16_u = try readMemArg(&r) }),
            0x34 => try instrs.append(.{ .i64_load32_s = try readMemArg(&r) }),
            0x35 => try instrs.append(.{ .i64_load32_u = try readMemArg(&r) }),
            0x36 => try instrs.append(.{ .i32_store = try readMemArg(&r) }),
            0x37 => try instrs.append(.{ .i64_store = try readMemArg(&r) }),
            0x38 => try instrs.append(.{ .f32_store = try readMemArg(&r) }),
            0x39 => try instrs.append(.{ .f64_store = try readMemArg(&r) }),
            0x3A => try instrs.append(.{ .i32_store8 = try readMemArg(&r) }),
            0x3B => try instrs.append(.{ .i32_store16 = try readMemArg(&r) }),
            0x3C => try instrs.append(.{ .i64_store8 = try readMemArg(&r) }),
            0x3D => try instrs.append(.{ .i64_store16 = try readMemArg(&r) }),
            0x3E => try instrs.append(.{ .i64_store32 = try readMemArg(&r) }),
            0x3F => try instrs.append(.memory_size),
            0x40 => try instrs.append(.memory_grow),
            0x41 => try instrs.append(.{ .i32_const = try r.s32leb() }),
            0x42 => try instrs.append(.{ .i64_const = try r.s64leb() }),
            0x43 => {
                const raw = try r.bytes(4);
                try instrs.append(.{ .f32_const = @bitCast(readU32(raw, 0)) });
            },
            0x44 => {
                const raw = try r.bytes(8);
                try instrs.append(.{ .f64_const = @bitCast(readU64(raw, 0)) });
            },
            0x45 => try instrs.append(.i32_eqz),
            0x46 => try instrs.append(.i32_eq),
            0x47 => try instrs.append(.i32_ne),
            0x48 => try instrs.append(.i32_lt_s),
            0x49 => try instrs.append(.i32_lt_u),
            0x4A => try instrs.append(.i32_gt_s),
            0x4B => try instrs.append(.i32_gt_u),
            0x4C => try instrs.append(.i32_le_s),
            0x4D => try instrs.append(.i32_le_u),
            0x4E => try instrs.append(.i32_ge_s),
            0x4F => try instrs.append(.i32_ge_u),
            0x50 => try instrs.append(.i64_eqz),
            0x51 => try instrs.append(.i64_eq),
            0x52 => try instrs.append(.i64_ne),
            0x53 => try instrs.append(.i64_lt_s),
            0x54 => try instrs.append(.i64_lt_u),
            0x55 => try instrs.append(.i64_gt_s),
            0x56 => try instrs.append(.i64_gt_u),
            0x57 => try instrs.append(.i64_le_s),
            0x58 => try instrs.append(.i64_le_u),
            0x59 => try instrs.append(.i64_ge_s),
            0x5A => try instrs.append(.i64_ge_u),
            0x5B => try instrs.append(.f32_eq),
            0x5C => try instrs.append(.f32_ne),
            0x5D => try instrs.append(.f32_lt),
            0x5E => try instrs.append(.f32_gt),
            0x5F => try instrs.append(.f32_le),
            0x60 => try instrs.append(.f32_ge),
            0x61 => try instrs.append(.f64_eq),
            0x62 => try instrs.append(.f64_ne),
            0x63 => try instrs.append(.f64_lt),
            0x64 => try instrs.append(.f64_gt),
            0x65 => try instrs.append(.f64_le),
            0x66 => try instrs.append(.f64_ge),
            0x67 => try instrs.append(.i32_clz),
            0x68 => try instrs.append(.i32_ctz),
            0x69 => try instrs.append(.i32_popcnt),
            0x6A => try instrs.append(.i32_add),
            0x6B => try instrs.append(.i32_sub),
            0x6C => try instrs.append(.i32_mul),
            0x6D => try instrs.append(.i32_div_s),
            0x6E => try instrs.append(.i32_div_u),
            0x6F => try instrs.append(.i32_rem_s),
            0x70 => try instrs.append(.i32_rem_u),
            0x71 => try instrs.append(.i32_and),
            0x72 => try instrs.append(.i32_or),
            0x73 => try instrs.append(.i32_xor),
            0x74 => try instrs.append(.i32_shl),
            0x75 => try instrs.append(.i32_shr_s),
            0x76 => try instrs.append(.i32_shr_u),
            0x77 => try instrs.append(.i32_rotl),
            0x78 => try instrs.append(.i32_rotr),
            0x79 => try instrs.append(.i64_clz),
            0x7A => try instrs.append(.i64_ctz),
            0x7B => try instrs.append(.i64_popcnt),
            0x7C => try instrs.append(.i64_add),
            0x7D => try instrs.append(.i64_sub),
            0x7E => try instrs.append(.i64_mul),
            0x7F => try instrs.append(.i64_div_s),
            0x80 => try instrs.append(.i64_div_u),
            0x81 => try instrs.append(.i64_rem_s),
            0x82 => try instrs.append(.i64_rem_u),
            0x83 => try instrs.append(.i64_and),
            0x84 => try instrs.append(.i64_or),
            0x85 => try instrs.append(.i64_xor),
            0x86 => try instrs.append(.i64_shl),
            0x87 => try instrs.append(.i64_shr_s),
            0x88 => try instrs.append(.i64_shr_u),
            0x89 => try instrs.append(.i64_rotl),
            0x8A => try instrs.append(.i64_rotr),
            0x8B => try instrs.append(.f32_abs),
            0x8C => try instrs.append(.f32_neg),
            0x8D => try instrs.append(.f32_ceil),
            0x8E => try instrs.append(.f32_floor),
            0x8F => try instrs.append(.f32_trunc),
            0x90 => try instrs.append(.f32_nearest),
            0x91 => try instrs.append(.f32_sqrt),
            0x92 => try instrs.append(.f32_add),
            0x93 => try instrs.append(.f32_sub),
            0x94 => try instrs.append(.f32_mul),
            0x95 => try instrs.append(.f32_div),
            0x96 => try instrs.append(.f32_min),
            0x97 => try instrs.append(.f32_max),
            0x98 => try instrs.append(.f32_copysign),
            0x99 => try instrs.append(.f64_abs),
            0x9A => try instrs.append(.f64_neg),
            0x9B => try instrs.append(.f64_ceil),
            0x9C => try instrs.append(.f64_floor),
            0x9D => try instrs.append(.f64_trunc),
            0x9E => try instrs.append(.f64_nearest),
            0x9F => try instrs.append(.f64_sqrt),
            0xA0 => try instrs.append(.f64_add),
            0xA1 => try instrs.append(.f64_sub),
            0xA2 => try instrs.append(.f64_mul),
            0xA3 => try instrs.append(.f64_div),
            0xA4 => try instrs.append(.f64_min),
            0xA5 => try instrs.append(.f64_max),
            0xA6 => try instrs.append(.f64_copysign),
            0xA7 => try instrs.append(.i32_wrap_i64),
            0xA8 => try instrs.append(.i32_trunc_f32_s),
            0xA9 => try instrs.append(.i32_trunc_f32_u),
            0xAA => try instrs.append(.i32_trunc_f64_s),
            0xAB => try instrs.append(.i32_trunc_f64_u),
            0xAC => try instrs.append(.i64_extend_i32_s),
            0xAD => try instrs.append(.i64_extend_i32_u),
            0xAE => try instrs.append(.i64_trunc_f32_s),
            0xAF => try instrs.append(.i64_trunc_f32_u),
            0xB0 => try instrs.append(.i64_trunc_f64_s),
            0xB1 => try instrs.append(.i64_trunc_f64_u),
            0xB2 => try instrs.append(.f32_convert_i32_s),
            0xB3 => try instrs.append(.f32_convert_i32_u),
            0xB4 => try instrs.append(.f32_convert_i64_s),
            0xB5 => try instrs.append(.f32_convert_i64_u),
            0xB6 => try instrs.append(.f32_demote_f64),
            0xB7 => try instrs.append(.f64_convert_i32_s),
            0xB8 => try instrs.append(.f64_convert_i32_u),
            0xB9 => try instrs.append(.f64_convert_i64_s),
            0xBA => try instrs.append(.f64_convert_i64_u),
            0xBB => try instrs.append(.f64_promote_f32),
            0xBC => try instrs.append(.i32_reinterpret_f32),
            0xBD => try instrs.append(.i64_reinterpret_f64),
            0xBE => try instrs.append(.f32_reinterpret_i32),
            0xBF => try instrs.append(.f64_reinterpret_i64),
            0xC0 => try instrs.append(.i32_extend8_s),
            0xC1 => try instrs.append(.i32_extend16_s),
            0xC2 => try instrs.append(.i64_extend8_s),
            0xC3 => try instrs.append(.i64_extend16_s),
            0xC4 => try instrs.append(.i64_extend32_s),
            else => return error.UnknownOpcode,
        }
    }
    return instrs.toOwnedSlice();
}

fn parseCodeSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const body_size = try r.u32leb();
        const body = try r.bytes(body_size);
        var br = Reader{ .data = body };
        // local declarations
        const local_groups = try br.u32leb();
        var total_locals: usize = 0;
        var g: u32 = 0;
        while (g < local_groups) : (g += 1) {
            const n = try br.u32leb();
            _ = try readValType(&br);
            total_locals += n;
        }
        try mod.func_local_counts.append(total_locals);
        // decode instructions from the remainder
        const instrs = try decodeBody(allocator, mod, body[br.pos..]);
        try mod.code.append(instrs);
    }
}

// ---------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------

const ControlFrame = struct {
    target_pc: usize,
    height: usize, // value-stack height at block entry minus param_count
    arity: usize, // label arity (block/if: results; loop: params)
    param_count: usize,
    result_count: usize,
    keep: bool, // loop frames persist across branch
};

const CallFrame = struct {
    allocator: Allocator,
    func_idx: usize,
    locals: std.ArrayList(Value),
    value_stack: std.ArrayList(Value),
    control_stack: std.ArrayList(ControlFrame),
    pc: usize,
    result_count: usize,

    fn init(allocator: Allocator, func_idx: usize, result_count: usize) CallFrame {
        return .{
            .allocator = allocator,
            .func_idx = func_idx,
            .locals = std.ArrayList(Value).init(allocator),
            .value_stack = std.ArrayList(Value).init(allocator),
            .control_stack = std.ArrayList(ControlFrame).init(allocator),
            .pc = 0,
            .result_count = result_count,
        };
    }

    fn deinit(self: *CallFrame) void {
        self.locals.deinit();
        self.value_stack.deinit();
        self.control_stack.deinit();
    }

    fn pushValue(self: *CallFrame, v: Value) !void {
        try self.value_stack.append(v);
    }

    fn popValue(self: *CallFrame) !Value {
        return self.value_stack.popOrNull() orelse error.StackUnderflow;
    }
};

pub const HostFunc = *const fn (ctx: ?*anyopaque, args: [*]const Value, nargs: usize, result: *Value) callconv(.C) i32;
const HostEntry = struct { module: []const u8, name: []const u8, func: HostFunc, ctx: ?*anyopaque };
pub const Runtime = struct {
    allocator: Allocator,
    mod: *Module,
    memory: []u8 = &[_]u8{},
    globals: std.ArrayList(Value),
    call_stack: std.ArrayList(CallFrame),
    final_results: [64]Value = undefined,
    final_count: usize = 0,
    host_funcs: std.ArrayList(HostEntry),
    pub fn init(allocator: Allocator, mod: *Module) Runtime {
        return .{ .allocator = allocator, .mod = mod, .globals = std.ArrayList(Value).init(allocator), .call_stack = std.ArrayList(CallFrame).init(allocator), .host_funcs = std.ArrayList(HostEntry).init(allocator) };
    }
    pub fn deinit(self: *Runtime) void {
        for (self.call_stack.items) |*f| f.deinit();
        self.call_stack.deinit(); self.globals.deinit(); self.host_funcs.deinit();
        if (self.memory.len > 0) self.allocator.free(self.memory);
    }
    pub fn readMem(self: *Runtime, addr: usize, len: usize) ![]u8 {
        if (addr + len > self.memory.len) return error.OutOfBounds;
        return self.memory[addr .. addr + len];
    }
    pub fn registerHost(self: *Runtime, module: []const u8, name: []const u8, func: HostFunc, ctx: ?*anyopaque) !void {
        try self.host_funcs.append(.{ .module = module, .name = name, .func = func, .ctx = ctx });
    }
};

// Little-endian helpers (avoid std.mem.readInt API churn)
fn readU16(m: []const u8, off: usize) u16 {
    return @as(u16, m[off]) | (@as(u16, m[off + 1]) << 8);
}
fn writeU16(m: []u8, off: usize, v: u16) void {
    m[off] = @truncate(v);
    m[off + 1] = @truncate(v >> 8);
}
fn readU32(m: []const u8, off: usize) u32 {
    return @as(u32, m[off]) | (@as(u32, m[off + 1]) << 8) | (@as(u32, m[off + 2]) << 16) | (@as(u32, m[off + 3]) << 24);
}
fn writeU32(m: []u8, off: usize, v: u32) void {
    m[off] = @truncate(v);
    m[off + 1] = @truncate(v >> 8);
    m[off + 2] = @truncate(v >> 16);
    m[off + 3] = @truncate(v >> 24);
}
fn readU64(m: []const u8, off: usize) u64 {
    return @as(u64, readU32(m, off)) | (@as(u64, readU32(m, off + 4)) << 32);
}
fn writeU64(m: []u8, off: usize, v: u64) void {
    writeU32(m, off, @truncate(v));
    writeU32(m, off + 4, @truncate(v >> 32));
}

fn effAddr(addr: i32, offset: u32) !usize {
    const a = @as(u64, @as(u32, @bitCast(addr))) + @as(u64, offset);
    if (a > 0xFFFFFFFF) return error.OutOfBounds;
    return @intCast(a);
}

pub fn instantiate(rt: *Runtime) !void {
    const allocator = rt.allocator;
    // memory
    if (rt.mod.memories.items.len > 0) {
        const lim = rt.mod.memories.items[0];
        const bytes = @as(usize, lim.min) * PAGE_SIZE;
        rt.memory = try allocator.alloc(u8, bytes);
        @memset(rt.memory, 0);
    }
    // globals
    for (rt.mod.globals.items) |g| {
        const v = try evalConstExpr(rt, g.init_expr);
        try rt.globals.append(v);
    }
    // data segments
    for (rt.mod.data.items) |seg| {
        const offset = try evalConstExpr(rt, seg.offset_expr);
        const off: usize = switch (offset) {
            .i32 => |v| @as(u32, @bitCast(v)),
            else => return error.BadDataOffset,
        };
        if (off + seg.data.len > rt.memory.len) return error.OutOfBounds;
        @memcpy(rt.memory[off .. off + seg.data.len], seg.data);
    }
}

fn evalConstExpr(rt: *Runtime, expr: []const u8) !Value {
    var r = Reader{ .data = expr };
    var v: Value = .{ .i32 = 0 };
    while (!r.eof()) {
        const op = try r.byte();
        switch (op) {
            0x41 => v = .{ .i32 = try r.s32leb() },
            0x42 => v = .{ .i64 = try r.s64leb() },
            0x43 => {
                const raw = try r.bytes(4);
                v = .{ .f32 = @bitCast(readU32(raw, 0)) };
            },
            0x44 => {
                const raw = try r.bytes(8);
                v = .{ .f64 = @bitCast(readU64(raw, 0)) };
            },
            0x23 => {
                const gi = try r.u32leb();
                v = rt.globals.items[gi];
            },
            0x0B => break,
            else => return error.UnsupportedConstExpr,
        }
    }
    return v;
}

// ---------------------------------------------------------------------------
// Host (WASI-ish) functions
// ---------------------------------------------------------------------------

fn hostFdWrite(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const iovs_ptr = @as(u32, @bitCast(args[1].i32));
    const iovs_len = @as(u32, @bitCast(args[2].i32));
    const nwritten_ptr = @as(u32, @bitCast(args[3].i32));
    if (fd != 1 and fd != 2) return .{ .i32 = 8 }; // EBADF
    var total: u32 = 0;
    var i: u32 = 0;
    while (i < iovs_len) : (i += 1) {
        const base = @as(usize, iovs_ptr) + @as(usize, i) * 8;
        const data = try rt.readMem(base, 8);
        const iov_base = readU32(data, 0);
        const iov_len = readU32(data, 4);
        const bytes = try rt.readMem(iov_base, iov_len);
        const out = if (fd == 1) std.io.getStdOut() else std.io.getStdErr();
        out.writeAll(bytes) catch {};
        total += iov_len;
    }
    const nw = try rt.readMem(nwritten_ptr, 4);
    writeU32(nw, 0, total);
    return .{ .i32 = 0 };
}

fn hostFdClose(rt: *Runtime, args: []const Value) !Value {
    _ = rt;
    _ = args;
    return .{ .i32 = 0 };
}

fn hostFdSeek(rt: *Runtime, args: []const Value) !Value {
    _ = rt;
    _ = args;
    return .{ .i32 = 0 };
}

fn hostRandomGet(rt: *Runtime, args: []const Value) !Value {
    const ptr = @as(u32, @bitCast(args[0].i32));
    const len = @as(u32, @bitCast(args[1].i32));
    const bytes = try rt.readMem(ptr, len);
    @memset(bytes, 0);
    return .{ .i32 = 0 };
}

fn callHost(rt: *Runtime, func_idx: usize, args: []const Value) !Value {
    const imp = rt.mod.imported_funcs.items[func_idx];
    for (rt.host_funcs.items) |h| {
        if (std.mem.eql(u8, h.module, imp.module) and std.mem.eql(u8, h.name, imp.name)) {
            var out: Value = .{ .i32 = 0 };
            const rc = h.func(h.ctx, args.ptr, args.len, &out);
            if (rc != 0) return error.HostCallFailed;
            return out;
        }
    }
    if (std.mem.eql(u8, imp.module, "wasi_snapshot_preview1") or std.mem.eql(u8, imp.module, "wasi_unstable")) {
        if (std.mem.eql(u8, imp.name, "fd_write")) return hostFdWrite(rt, args);
        if (std.mem.eql(u8, imp.name, "fd_close")) return hostFdClose(rt, args);
        if (std.mem.eql(u8, imp.name, "fd_seek")) return hostFdSeek(rt, args);
        if (std.mem.eql(u8, imp.name, "random_get")) return hostRandomGet(rt, args);
        if (std.mem.eql(u8, imp.name, "proc_exit")) std.process.exit(0);
    }
    return error.UnsupportedImport;
}

// ---------------------------------------------------------------------------
// Interpreter
// ---------------------------------------------------------------------------

fn pushWasmFrame(rt: *Runtime, func_idx: usize, args: []const Value) !void {
    const allocator = rt.allocator;
    const tindex = rt.mod.funcTypeIndex(func_idx);
    const ft = rt.mod.types.items[tindex];
    const def_idx = func_idx - rt.mod.imported_funcs.items.len;
    const lc = rt.mod.func_local_counts.items[def_idx];

    var frame = CallFrame.init(allocator, func_idx, ft.results.len);
    try frame.locals.appendSlice(args);
    try frame.locals.appendNTimes(.{ .i32 = 0 }, lc);
    try frame.control_stack.append(.{
        .target_pc = FUNC_RETURN_SENTINEL,
        .height = 0,
        .arity = ft.results.len,
        .param_count = 0,
        .result_count = ft.results.len,
        .keep = false,
    });
    try rt.call_stack.append(frame);
}

fn doReturn(rt: *Runtime) !void {
    const last = rt.call_stack.items.len - 1;
    var frame = &rt.call_stack.items[last];
    const n = frame.result_count;
    var buf: [64]Value = undefined;
    if (n > buf.len) return error.TooManyResults;
    const start = frame.value_stack.items.len - n;
    @memcpy(buf[0..n], frame.value_stack.items[start..]);
    const caller_pushed = rt.call_stack.items.len > 1;

    // pop the frame (deinit after copying out)
    var old = rt.call_stack.pop();
    old.deinit();

    if (caller_pushed) {
        const caller = &rt.call_stack.items[rt.call_stack.items.len - 1];
        try caller.value_stack.appendSlice(buf[0..n]);
    } else {
        rt.final_count = n;
        @memcpy(rt.final_results[0..n], buf[0..n]);
    }
}

fn doBranch(rt: *Runtime, frame: *CallFrame, depth: u32) !void {
    const cstack = &frame.control_stack;
    if (depth >= cstack.items.len) return error.InvalidBranch;
    const target = cstack.items[cstack.items.len - 1 - depth];
    const n = target.arity;
    var buf: [64]Value = undefined;
    if (n > buf.len) return error.TooManyResults;
    const vs = &frame.value_stack;
    if (vs.items.len < n) return error.StackUnderflow;
    const start = vs.items.len - n;
    @memcpy(buf[0..n], vs.items[start..]);
    vs.items.len = target.height;
    try vs.appendSlice(buf[0..n]);
    // pop control frames
    cstack.items.len -= depth;
    if (!target.keep) _ = cstack.pop();

    if (target.target_pc == FUNC_RETURN_SENTINEL) {
        try doReturn(rt);
        return;
    }
    frame.pc = target.target_pc;
}

// ---- float helpers ----
fn fMinF32(a: f32, b: f32) f32 {
    if (std.math.isNan(a) or std.math.isNan(b)) return std.math.nan(f32);
    if (a == 0 and b == 0) {
        return if (std.math.signbit(a) or std.math.signbit(b)) -0.0 else 0.0;
    }
    return if (a < b) a else b;
}
fn fMaxF32(a: f32, b: f32) f32 {
    if (std.math.isNan(a) or std.math.isNan(b)) return std.math.nan(f32);
    if (a == 0 and b == 0) {
        return if (std.math.signbit(a) and std.math.signbit(b)) -0.0 else 0.0;
    }
    return if (a > b) a else b;
}
fn fMinF64(a: f64, b: f64) f64 {
    if (std.math.isNan(a) or std.math.isNan(b)) return std.math.nan(f64);
    if (a == 0 and b == 0) {
        return if (std.math.signbit(a) or std.math.signbit(b)) -0.0 else 0.0;
    }
    return if (a < b) a else b;
}
fn fMaxF64(a: f64, b: f64) f64 {
    if (std.math.isNan(a) or std.math.isNan(b)) return std.math.nan(f64);
    if (a == 0 and b == 0) {
        return if (std.math.signbit(a) and std.math.signbit(b)) -0.0 else 0.0;
    }
    return if (a > b) a else b;
}
fn fCopySignF32(a: f32, b: f32) f32 {
    const ua = @as(u32, @bitCast(a));
    const ub = @as(u32, @bitCast(b));
    return @bitCast((ua & 0x7FFFFFFF) | (ub & 0x80000000));
}
fn fCopySignF64(a: f64, b: f64) f64 {
    const ua = @as(u64, @bitCast(a));
    const ub = @as(u64, @bitCast(b));
    return @bitCast((ua & 0x7FFFFFFFFFFFFFFF) | (ub & 0x8000000000000000));
}
fn fNearestF32(x: f32) f32 {
    if (std.math.isNan(x) or std.math.isInf(x) or x == 0) return x;
    const fl = @floor(x);
    const diff = x - fl;
    if (diff < 0.5) return fl;
    if (diff > 0.5) return fl + 1.0;
    if (@mod(fl, 2.0) == 0.0) return fl else return fl + 1.0;
}
fn fNearestF64(x: f64) f64 {
    if (std.math.isNan(x) or std.math.isInf(x) or x == 0) return x;
    const fl = @floor(x);
    const diff = x - fl;
    if (diff < 0.5) return fl;
    if (diff > 0.5) return fl + 1.0;
    if (@mod(fl, 2.0) == 0.0) return fl else return fl + 1.0;
}

fn truncF32ToI32(v: f32) !i32 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 2147483648.0 or v <= -2147483649.0) return error.Trap;
    return @intFromFloat(v);
}
fn truncF32ToU32(v: f32) !i32 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 4294967296.0 or v <= -1.0) return error.Trap;
    return @bitCast(@as(u32, @intFromFloat(v)));
}
fn truncF64ToI32(v: f64) !i32 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 2147483648.0 or v <= -2147483649.0) return error.Trap;
    return @intFromFloat(v);
}
fn truncF64ToU32(v: f64) !i32 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 4294967296.0 or v <= -1.0) return error.Trap;
    return @bitCast(@as(u32, @intFromFloat(v)));
}
fn truncF32ToI64(v: f32) !i64 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 9223372036854775808.0 or v <= -9223372036854775809.0) return error.Trap;
    return @intFromFloat(v);
}
fn truncF32ToU64(v: f32) !i64 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 18446744073709551616.0 or v <= -1.0) return error.Trap;
    return @bitCast(@as(u64, @intFromFloat(v)));
}
fn truncF64ToI64(v: f64) !i64 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 9223372036854775808.0 or v <= -9223372036854775809.0) return error.Trap;
    return @intFromFloat(v);
}
fn truncF64ToU64(v: f64) !i64 {
    if (std.math.isNan(v) or std.math.isInf(v)) return error.Trap;
    if (v >= 18446744073709551616.0 or v <= -1.0) return error.Trap;
    return @bitCast(@as(u64, @intFromFloat(v)));
}

fn execStep(rt: *Runtime) !void {
    const allocator = rt.allocator;
    const frame = &rt.call_stack.items[rt.call_stack.items.len - 1];
    const def_idx = frame.func_idx - rt.mod.imported_funcs.items.len;
    const code = rt.mod.code.items[def_idx];
    if (frame.pc >= code.len) return error.PcOutOfBounds;
    const instr = code[frame.pc];
    frame.pc += 1;

    switch (instr) {
        .unreachable_ => return error.Trap,
        .nop => {},

        .block => |bi| {
            const height = frame.value_stack.items.len - bi.param_count;
            try frame.control_stack.append(.{
                .target_pc = bi.end_pc,
                .height = height,
                .arity = bi.label_arity,
                .param_count = bi.param_count,
                .result_count = bi.label_arity,
                .keep = false,
            });
        },
        .loop => |bi| {
            const height = frame.value_stack.items.len - bi.param_count;
            const body_start = frame.pc; // index of instruction after the loop opcode
            try frame.control_stack.append(.{
                .target_pc = body_start,
                .height = height,
                .arity = bi.label_arity,
                .param_count = bi.param_count,
                .result_count = bi.label_arity,
                .keep = true,
            });
        },
        .if_ => |bi| {
            const cond = try frame.popValue();
            const c = cond.i32;
            const height = frame.value_stack.items.len - bi.param_count;
            try frame.control_stack.append(.{
                .target_pc = bi.end_pc,
                .height = height,
                .arity = bi.label_arity,
                .param_count = bi.param_count,
                .result_count = bi.label_arity,
                .keep = false,
            });
            if (c != 0) {
                // fall through into then body
            } else if (bi.else_pc) |ep| {
                frame.pc = ep;
            } else {
                _ = frame.control_stack.pop();
                // drop block params (if any)
                if (bi.param_count > 0) {
                    const vs = &frame.value_stack;
                    if (bi.label_arity == 0) {
                        vs.items.len -= bi.param_count;
                    } else {
                        const n = bi.label_arity;
                        const p = bi.param_count;
                        const st = vs.items.len - n;
                        std.mem.copyForwards(Value, vs.items[st - p .. st], vs.items[st .. st + n]);
                        vs.items.len -= p;
                    }
                }
                frame.pc = bi.end_pc;
            }
        },
        .else_ => |ei| {
            _ = frame.control_stack.pop();
            frame.pc = ei.end_pc;
        },
        .end => {
            const popped = frame.control_stack.popOrNull() orelse {
                try doReturn(rt);
                return;
            };
            if (popped.param_count > 0) {
                const vs = &frame.value_stack;
                const n = popped.result_count;
                const p = popped.param_count;
                const st = vs.items.len - n;
                std.mem.copyForwards(Value, vs.items[st - p .. st], vs.items[st .. st + n]);
                vs.items.len -= p;
            }
            if (frame.control_stack.items.len == 0) {
                try doReturn(rt);
                return;
            }
        },

        .br => |d| try doBranch(rt, frame, d),
        .br_if => |d| {
            const cond = try frame.popValue();
            if (cond.i32 != 0) try doBranch(rt, frame, d);
        },
        .br_table => |targets| {
            const idx = try frame.popValue();
            const n = @as(u32, @bitCast(idx.i32));
            const t = if (n < targets.len - 1) targets[n] else targets[targets.len - 1];
            try doBranch(rt, frame, t);
        },
        .ret => {
            try doReturn(rt);
            return;
        },
        .call => |fi| {
            const tindex = rt.mod.funcTypeIndex(fi);
            const ft = rt.mod.types.items[tindex];
            const np = ft.params.len;
            var args: [64]Value = undefined;
            if (np > args.len) return error.TooManyParams;
            var i: usize = 0;
            while (i < np) : (i += 1) args[np - 1 - i] = try frame.popValue();
            if (fi < rt.mod.imported_funcs.items.len) {
                const res = try callHost(rt, fi, args[0..np]);
                if (ft.results.len > 0) try frame.pushValue(res);
            } else {
                try pushWasmFrame(rt, fi, args[0..np]);
            }
        },
        .call_indirect => return error.CallIndirectUnsupported,
        .drop => _ = try frame.popValue(),
        .select_ => {
            const cond = try frame.popValue();
            const b = try frame.popValue();
            const a = try frame.popValue();
            try frame.pushValue(if (cond.i32 != 0) a else b);
        },

        .local_get => |i| try frame.pushValue(frame.locals.items[i]),
        .local_set => |i| frame.locals.items[i] = try frame.popValue(),
        .local_tee => |i| {
            const v = try frame.popValue();
            frame.locals.items[i] = v;
            try frame.pushValue(v);
        },
        .global_get => |i| try frame.pushValue(rt.globals.items[i]),
        .global_set => |i| rt.globals.items[i] = try frame.popValue(),

        // ---- memory loads ----
        .i32_load => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            try frame.pushValue(.{ .i32 = @bitCast(readU32(m, 0)) });
        },
        .i64_load => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 8);
            try frame.pushValue(.{ .i64 = @bitCast(readU64(m, 0)) });
        },
        .f32_load => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            try frame.pushValue(.{ .f32 = @bitCast(readU32(m, 0)) });
        },
        .f64_load => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 8);
            try frame.pushValue(.{ .f64 = @bitCast(readU64(m, 0)) });
        },
        .i32_load8_s => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            try frame.pushValue(.{ .i32 = @as(i8, @bitCast(m[0])) });
        },
        .i32_load8_u => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            try frame.pushValue(.{ .i32 = m[0] });
        },
        .i32_load16_s => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            try frame.pushValue(.{ .i32 = @as(i16, @bitCast(readU16(m, 0))) });
        },
        .i32_load16_u => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            try frame.pushValue(.{ .i32 = readU16(m, 0) });
        },
        .i64_load8_s => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            try frame.pushValue(.{ .i64 = @as(i8, @bitCast(m[0])) });
        },
        .i64_load8_u => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            try frame.pushValue(.{ .i64 = m[0] });
        },
        .i64_load16_s => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            try frame.pushValue(.{ .i64 = @as(i16, @bitCast(readU16(m, 0))) });
        },
        .i64_load16_u => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            try frame.pushValue(.{ .i64 = readU16(m, 0) });
        },
        .i64_load32_s => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            try frame.pushValue(.{ .i64 = @as(i32, @bitCast(readU32(m, 0))) });
        },
        .i64_load32_u => |ma| {
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            try frame.pushValue(.{ .i64 = readU32(m, 0) });
        },

        // ---- memory stores ----
        .i32_store => |ma| {
            const v = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            writeU32(m, 0, @bitCast(v));
        },
        .i64_store => |ma| {
            const v = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 8);
            writeU64(m, 0, @bitCast(v));
        },
        .f32_store => |ma| {
            const v = (try frame.popValue()).f32;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            writeU32(m, 0, @bitCast(v));
        },
        .f64_store => |ma| {
            const v = (try frame.popValue()).f64;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 8);
            writeU64(m, 0, @bitCast(v));
        },
        .i32_store8 => |ma| {
            const v = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            m[0] = @truncate(@as(u32, @bitCast(v)));
        },
        .i32_store16 => |ma| {
            const v = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            writeU16(m, 0, @truncate(@as(u32, @bitCast(v))));
        },
        .i64_store8 => |ma| {
            const v = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 1);
            m[0] = @truncate(@as(u64, @bitCast(v)));
        },
        .i64_store16 => |ma| {
            const v = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 2);
            writeU16(m, 0, @truncate(@as(u64, @bitCast(v))));
        },
        .i64_store32 => |ma| {
            const v = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i32;
            const ea = try effAddr(a, ma.offset);
            const m = try rt.readMem(ea, 4);
            writeU32(m, 0, @truncate(@as(u64, @bitCast(v))));
        },

        .memory_size => {
            const pages: u32 = @intCast(rt.memory.len / PAGE_SIZE);
            try frame.pushValue(.{ .i32 = @bitCast(pages) });
        },
        .memory_grow => {
            const delta = @as(u32, @bitCast((try frame.popValue()).i32));
            const old_pages: u32 = @intCast(rt.memory.len / PAGE_SIZE);
            const new_pages = @as(u64, old_pages) + @as(u64, delta);
            if (new_pages > 0x10000) { // 4GiB / 64KiB
                try frame.pushValue(.{ .i32 = -1 });
            } else {
                const old = rt.memory;
                const new_mem = allocator.alloc(u8, @as(usize, @intCast(new_pages)) * PAGE_SIZE) catch {
                    try frame.pushValue(.{ .i32 = -1 });
                    return;
                };
                @memset(new_mem, 0);
                @memcpy(new_mem[0..old.len], old);
                allocator.free(old);
                rt.memory = new_mem;
                try frame.pushValue(.{ .i32 = @bitCast(old_pages) });
            }
        },

        .i32_const => |v| try frame.pushValue(.{ .i32 = v }),
        .i64_const => |v| try frame.pushValue(.{ .i64 = v }),
        .f32_const => |v| try frame.pushValue(.{ .f32 = v }),
        .f64_const => |v| try frame.pushValue(.{ .f64 = v }),

        // ---- i32 numeric ----
        .i32_eqz => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a == 0) });
        },
        .i32_eq => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a == b) });
        },
        .i32_ne => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a != b) });
        },
        .i32_lt_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .i32_lt_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .i32_gt_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .i32_gt_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .i32_le_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .i32_le_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .i32_ge_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },
        .i32_ge_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },
        .i32_clz => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @bitCast(@as(u32, @clz(a))) });
        },
        .i32_ctz => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @bitCast(@as(u32, @ctz(a))) });
        },
        .i32_popcnt => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i32 = @bitCast(@as(u32, @popCount(a))) });
        },
        .i32_add => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a +% b });
        },
        .i32_sub => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a -% b });
        },
        .i32_mul => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a *% b });
        },
        .i32_div_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            if (b == 0) return error.Trap;
            if (a == std.math.minInt(i32) and b == -1) return error.Trap;
            try frame.pushValue(.{ .i32 = @divTrunc(a, b) });
        },
        .i32_div_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            if (b == 0) return error.Trap;
            try frame.pushValue(.{ .i32 = @bitCast(@divTrunc(a, b)) });
        },
        .i32_rem_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            if (b == 0) return error.Trap;
            if (a == std.math.minInt(i32) and b == -1) {
                try frame.pushValue(.{ .i32 = 0 });
            } else {
                try frame.pushValue(.{ .i32 = @rem(a, b) });
            }
        },
        .i32_rem_u => {
            const b = @as(u32, @bitCast((try frame.popValue()).i32));
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            if (b == 0) return error.Trap;
            try frame.pushValue(.{ .i32 = @bitCast(@rem(a, b)) });
        },
        .i32_and => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a & b });
        },
        .i32_or => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a | b });
        },
        .i32_xor => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = a ^ b });
        },
        .i32_shl => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            const s: u5 = @truncate(@as(u32, @bitCast(b)));
            try frame.pushValue(.{ .i32 = a << s });
        },
        .i32_shr_s => {
            const b = (try frame.popValue()).i32;
            const a = (try frame.popValue()).i32;
            const s: u5 = @truncate(@as(u32, @bitCast(b)));
            try frame.pushValue(.{ .i32 = a >> s });
        },
        .i32_shr_u => {
            const b = (try frame.popValue()).i32;
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            const s: u5 = @truncate(@as(u32, @bitCast(b)));
            try frame.pushValue(.{ .i32 = @bitCast(a >> s) });
        },
        .i32_rotl => {
            const b = (try frame.popValue()).i32;
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            const s = @as(u32, @bitCast(b)) & 31;
            try frame.pushValue(.{ .i32 = @bitCast(std.math.rotl(u32, a, s)) });
        },
        .i32_rotr => {
            const b = (try frame.popValue()).i32;
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            const s = @as(u32, @bitCast(b)) & 31;
            try frame.pushValue(.{ .i32 = @bitCast(std.math.rotr(u32, a, s)) });
        },

        // ---- i64 numeric ----
        .i64_eqz => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a == 0) });
        },
        .i64_eq => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a == b) });
        },
        .i64_ne => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a != b) });
        },
        .i64_lt_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .i64_lt_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .i64_gt_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .i64_gt_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .i64_le_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .i64_le_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .i64_ge_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },
        .i64_ge_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },
        .i64_clz => {
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i64 = @bitCast(@as(u64, @clz(a))) });
        },
        .i64_ctz => {
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i64 = @bitCast(@as(u64, @ctz(a))) });
        },
        .i64_popcnt => {
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .i64 = @bitCast(@as(u64, @popCount(a))) });
        },
        .i64_add => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a +% b });
        },
        .i64_sub => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a -% b });
        },
        .i64_mul => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a *% b });
        },
        .i64_div_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            if (b == 0) return error.Trap;
            if (a == std.math.minInt(i64) and b == -1) return error.Trap;
            try frame.pushValue(.{ .i64 = @divTrunc(a, b) });
        },
        .i64_div_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            if (b == 0) return error.Trap;
            try frame.pushValue(.{ .i64 = @bitCast(@divTrunc(a, b)) });
        },
        .i64_rem_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            if (b == 0) return error.Trap;
            if (a == std.math.minInt(i64) and b == -1) {
                try frame.pushValue(.{ .i64 = 0 });
            } else {
                try frame.pushValue(.{ .i64 = @rem(a, b) });
            }
        },
        .i64_rem_u => {
            const b = @as(u64, @bitCast((try frame.popValue()).i64));
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            if (b == 0) return error.Trap;
            try frame.pushValue(.{ .i64 = @bitCast(@rem(a, b)) });
        },
        .i64_and => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a & b });
        },
        .i64_or => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a | b });
        },
        .i64_xor => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = a ^ b });
        },
        .i64_shl => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            const s: u6 = @truncate(@as(u64, @bitCast(b)));
            try frame.pushValue(.{ .i64 = a << s });
        },
        .i64_shr_s => {
            const b = (try frame.popValue()).i64;
            const a = (try frame.popValue()).i64;
            const s: u6 = @truncate(@as(u64, @bitCast(b)));
            try frame.pushValue(.{ .i64 = a >> s });
        },
        .i64_shr_u => {
            const b = (try frame.popValue()).i64;
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            const s: u6 = @truncate(@as(u64, @bitCast(b)));
            try frame.pushValue(.{ .i64 = @bitCast(a >> s) });
        },
        .i64_rotl => {
            const b = (try frame.popValue()).i64;
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            const s = @as(u64, @bitCast(b)) & 63;
            try frame.pushValue(.{ .i64 = @bitCast(std.math.rotl(u64, a, s)) });
        },
        .i64_rotr => {
            const b = (try frame.popValue()).i64;
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            const s = @as(u64, @bitCast(b)) & 63;
            try frame.pushValue(.{ .i64 = @bitCast(std.math.rotr(u64, a, s)) });
        },

        // ---- f32 ----
        .f32_abs => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = @abs(a) });
        },
        .f32_neg => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = -a });
        },
        .f32_ceil => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = @ceil(a) });
        },
        .f32_floor => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = @floor(a) });
        },
        .f32_trunc => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = @trunc(a) });
        },
        .f32_nearest => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = fNearestF32(a) });
        },
        .f32_sqrt => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = @sqrt(a) });
        },
        .f32_add => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = a + b });
        },
        .f32_sub => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = a - b });
        },
        .f32_mul => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = a * b });
        },
        .f32_div => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = a / b });
        },
        .f32_min => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = fMinF32(a, b) });
        },
        .f32_max => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = fMaxF32(a, b) });
        },
        .f32_copysign => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f32 = fCopySignF32(a, b) });
        },
        .f32_eq => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a == b) });
        },
        .f32_ne => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a != b) });
        },
        .f32_lt => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .f32_gt => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .f32_le => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .f32_ge => {
            const b = (try frame.popValue()).f32;
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },

        // ---- f64 ----
        .f64_abs => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = @abs(a) });
        },
        .f64_neg => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = -a });
        },
        .f64_ceil => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = @ceil(a) });
        },
        .f64_floor => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = @floor(a) });
        },
        .f64_trunc => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = @trunc(a) });
        },
        .f64_nearest => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = fNearestF64(a) });
        },
        .f64_sqrt => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = @sqrt(a) });
        },
        .f64_add => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = a + b });
        },
        .f64_sub => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = a - b });
        },
        .f64_mul => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = a * b });
        },
        .f64_div => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = a / b });
        },
        .f64_min => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = fMinF64(a, b) });
        },
        .f64_max => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = fMaxF64(a, b) });
        },
        .f64_copysign => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f64 = fCopySignF64(a, b) });
        },
        .f64_eq => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a == b) });
        },
        .f64_ne => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a != b) });
        },
        .f64_lt => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a < b) });
        },
        .f64_gt => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a > b) });
        },
        .f64_le => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a <= b) });
        },
        .f64_ge => {
            const b = (try frame.popValue()).f64;
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @intFromBool(a >= b) });
        },

        // ---- conversions ----
        .i32_wrap_i64 => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i32 = @truncate(a) });
        },
        .i32_trunc_f32_s => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = try truncF32ToI32(a) });
        },
        .i32_trunc_f32_u => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = try truncF32ToU32(a) });
        },
        .i32_trunc_f64_s => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = try truncF64ToI32(a) });
        },
        .i32_trunc_f64_u => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = try truncF64ToU32(a) });
        },
        .i64_extend_i32_s => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i64 = a });
        },
        .i64_extend_i32_u => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .i64 = a });
        },
        .i64_trunc_f32_s => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i64 = try truncF32ToI64(a) });
        },
        .i64_trunc_f32_u => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i64 = try truncF32ToU64(a) });
        },
        .i64_trunc_f64_s => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i64 = try truncF64ToI64(a) });
        },
        .i64_trunc_f64_u => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i64 = try truncF64ToU64(a) });
        },
        .f32_convert_i32_s => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .f32 = @floatFromInt(a) });
        },
        .f32_convert_i32_u => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .f32 = @floatFromInt(a) });
        },
        .f32_convert_i64_s => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .f32 = @floatFromInt(a) });
        },
        .f32_convert_i64_u => {
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .f32 = @floatFromInt(a) });
        },
        .f32_demote_f64 => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .f32 = @floatCast(a) });
        },
        .f64_convert_i32_s => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .f64 = @floatFromInt(a) });
        },
        .f64_convert_i32_u => {
            const a = @as(u32, @bitCast((try frame.popValue()).i32));
            try frame.pushValue(.{ .f64 = @floatFromInt(a) });
        },
        .f64_convert_i64_s => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .f64 = @floatFromInt(a) });
        },
        .f64_convert_i64_u => {
            const a = @as(u64, @bitCast((try frame.popValue()).i64));
            try frame.pushValue(.{ .f64 = @floatFromInt(a) });
        },
        .f64_promote_f32 => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .f64 = @floatCast(a) });
        },
        .i32_reinterpret_f32 => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @bitCast(a) });
        },
        .i64_reinterpret_f64 => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i64 = @bitCast(a) });
        },
        .f32_reinterpret_i32 => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .f32 = @bitCast(a) });
        },
        .f64_reinterpret_i64 => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .f64 = @bitCast(a) });
        },
        .i32_extend8_s => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @as(i8, @truncate(a)) });
        },
        .i32_extend16_s => {
            const a = (try frame.popValue()).i32;
            try frame.pushValue(.{ .i32 = @as(i16, @truncate(a)) });
        },
        .i64_extend8_s => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = @as(i8, @truncate(a)) });
        },
        .i64_extend16_s => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = @as(i16, @truncate(a)) });
        },
        .i64_extend32_s => {
            const a = (try frame.popValue()).i64;
            try frame.pushValue(.{ .i64 = @as(i32, @truncate(a)) });
        },
    }
}

pub fn invoke(rt: *Runtime, func_idx: usize, args: []const Value) ![]const Value {
    try pushWasmFrame(rt, func_idx, args);
    while (rt.call_stack.items.len > 0) {
        try execStep(rt);
    }
    return rt.final_results[0..rt.final_count];
}

// ---------------------------------------------------------------------------
// CLI
// ---------------------------------------------------------------------------

fn parseArg(s: []const u8) !i32 {
    if (std.mem.startsWith(u8, s, "0x") or std.mem.startsWith(u8, s, "0X")) {
        return try std.fmt.parseInt(i32, s[2..], 16);
    }
    return try std.fmt.parseInt(i32, s, 10);
}

fn usage() void {
    std.io.getStdErr().writer().writeAll(
        "usage: wasmyberry <file.wasm> <export-name> [i32 args...]\n",
    ) catch {};
}

pub fn main() !void {
    const allocator = std.heap.page_allocator;
    const args = try std.process.argsAlloc(allocator);
    if (args.len < 3) {
        usage();
        std.process.exit(2);
    }
    const file_path = args[1];
    const func_name = args[2];

    const wasm_bytes = std.fs.cwd().readFileAlloc(allocator, file_path, 1 << 30) catch |e| {
        std.io.getStdErr().writer().print("error: cannot read '{s}': {s}\n", .{ file_path, @errorName(e) }) catch {};
        std.process.exit(1);
    };

    var mod = parseModule(allocator, wasm_bytes) catch |e| {
        std.io.getStdErr().writer().print("error: parse failed: {s}\n", .{@errorName(e)}) catch {};
        std.process.exit(1);
    };

    var rt = Runtime.init(allocator, mod);
    instantiate(&rt) catch |e| {
        std.io.getStdErr().writer().print("error: instantiate failed: {s}\n", .{@errorName(e)}) catch {};
        std.process.exit(1);
    };

    // find export
    var found: ?usize = null;
    for (mod.exports.items, 0..) |exp, i| {
        if (exp.kind == 0 and std.mem.eql(u8, exp.name, func_name)) {
            found = i;
            break;
        }
    }
    const exp = if (found) |i| mod.exports.items[i] else {
        std.io.getStdErr().writer().print("error: export function '{s}' not found\n", .{func_name}) catch {};
        std.process.exit(1);
    };

    const tindex = mod.funcTypeIndex(exp.index);
    const ft = mod.types.items[tindex];

    // build args
    const nargs = args.len - 3;
    if (nargs != ft.params.len) {
        std.io.getStdErr().writer().print("error: expected {d} args, got {d}\n", .{ ft.params.len, nargs }) catch {};
        std.process.exit(1);
    }
    var fn_args: [64]Value = undefined;
    if (nargs > fn_args.len) return error.TooManyArgs;
    for (args[3..], 0..) |a, i| {
        fn_args[i] = .{ .i32 = parseArg(a) catch |e| {
            std.io.getStdErr().writer().print("error: bad arg '{s}': {s}\n", .{ a, @errorName(e) }) catch {};
            std.process.exit(1);
        } };
    }

    const results = invoke(&rt, exp.index, fn_args[0..nargs]) catch |e| {
        std.io.getStdErr().writer().print("error: execution failed: {s}\n", .{@errorName(e)}) catch {};
        std.process.exit(1);
    };

    const out = std.io.getStdOut().writer();
    if (results.len == 0) {
        out.writeAll("(no result)\n") catch {};
    } else {
        for (results, 0..) |res, i| {
            if (i > 0) try out.writeByte(' ');
            switch (res) {
                .i32 => |v| try out.print("{d}", .{v}),
                .i64 => |v| try out.print("{d}", .{v}),
                .f32 => |v| try out.print("{d}", .{v}),
                .f64 => |v| try out.print("{d}", .{v}),
                .ref => |v| try out.print("ref({d})", .{v}),
            }
        }
        try out.writeByte('\n');
    }
}


// C embedding API
pub const WasmyValue = extern struct { tag: u8, _pad: [7]u8 = [_]u8{0} ** 7, payload: u64 };
fn valToC(v: Value) WasmyValue { return switch (v) { .i32 => |x| .{ .tag=0, .payload=@as(u32,@bitCast(x)) }, .i64 => |x| .{ .tag=1, .payload=@bitCast(x) }, .f32 => |x| .{ .tag=2, .payload=@as(u32,@bitCast(x)) }, .f64 => |x| .{ .tag=3, .payload=@bitCast(x) }, .ref => |x| .{ .tag=0, .payload=@as(u32,@bitCast(x)) } }; }
fn cToVal(v: WasmyValue) Value { return switch (v.tag) { 0 => .{ .i32=@bitCast(@as(u32,@truncate(v.payload))) }, 1 => .{ .i64=@bitCast(v.payload) }, 2 => .{ .f32=@bitCast(@as(u32,@truncate(v.payload))) }, 3 => .{ .f64=@bitCast(v.payload) }, else => .{ .i32=0 } }; }
pub export fn wasmy_module_parse(bytes: [*]const u8, len: usize) callconv(.C) ?*anyopaque { const mod = parseModule(std.heap.page_allocator, bytes[0..len]) catch return null; return @ptrCast(mod); }
pub export fn wasmy_module_free(mod_ptr: ?*anyopaque) callconv(.C) void { if (mod_ptr) |p| { const mod: *Module = @ptrCast(@alignCast(p)); mod.deinit(); std.heap.page_allocator.destroy(mod); } }
pub export fn wasmy_runtime_new(mod_ptr: ?*anyopaque) callconv(.C) ?*anyopaque { const mod: *Module = @ptrCast(@alignCast(mod_ptr orelse return null)); const rt = std.heap.page_allocator.create(Runtime) catch return null; rt.* = Runtime.init(std.heap.page_allocator, mod); return @ptrCast(rt); }
pub export fn wasmy_runtime_free(rt_ptr: ?*anyopaque) callconv(.C) void { if (rt_ptr) |p| { const rt: *Runtime = @ptrCast(@alignCast(p)); rt.deinit(); std.heap.page_allocator.destroy(rt); } }
pub export fn wasmy_instantiate(rt_ptr: ?*anyopaque) callconv(.C) i32 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1)); instantiate(rt) catch return -1; return 0; }
pub export fn wasmy_register_host(rt_ptr: ?*anyopaque, mod_name: [*:0]const u8, fn_name: [*:0]const u8, func: HostFunc, ctx: ?*anyopaque) callconv(.C) i32 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1)); rt.registerHost(std.mem.span(mod_name), std.mem.span(fn_name), func, ctx) catch return -1; return 0; }
pub export fn wasmy_call(rt_ptr: ?*anyopaque, func_idx: u32, args: [*]const WasmyValue, nargs: usize, out: [*]WasmyValue, out_cap: usize, out_len: *usize) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    var argv: [64]Value = undefined; if (nargs > argv.len) return -2;
    for (0..nargs) |i| argv[i] = cToVal(args[i]);
    const results = invoke(rt, func_idx, argv[0..nargs]) catch return -1;
    out_len.* = results.len; const n = @min(results.len, out_cap);
    for (0..n) |i| out[i] = valToC(results[i]);
    return 0;
}
pub export fn wasmy_export_func_index(mod_ptr: ?*anyopaque, name: [*:0]const u8) callconv(.C) i32 { const mod: *Module = @ptrCast(@alignCast(mod_ptr orelse return -1)); const needle = std.mem.span(name); for (mod.exports.items) |exp| { if (exp.kind == 0 and std.mem.eql(u8, exp.name, needle)) return @intCast(exp.index); } return -1; }
pub export fn wasmy_memory_ptr(rt_ptr: ?*anyopaque) callconv(.C) ?[*]u8 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return null)); if (rt.memory.len == 0) return null; return rt.memory.ptr; }
pub export fn wasmy_memory_len(rt_ptr: ?*anyopaque) callconv(.C) usize { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return 0)); return rt.memory.len; }
