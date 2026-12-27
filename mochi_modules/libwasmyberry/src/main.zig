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
    v128: u128,
    ref: u32, // placeholder for funcref/externref indices
};

/// SIMD instruction: 0xFD sub-opcode plus its optional immediates.
const SimdInstr = struct {
    op: u32,
    memarg: MemArg = .{},
    lane: u8 = 0,
    imm: [16]u8 = [_]u8{0} ** 16,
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
    passive: bool = false, // passive segment (no offset expr, dropped via data.drop)
};

const ElemSegment = struct {
    // flags & mode
    active: bool = true,
    declarative: bool = false,
    table_idx: u32 = 0,
    offset_expr: ?[]const u8 = null,
    // item form: if use_func_indices, items are func indices; else they are expr bytes
    use_func_indices: bool = true,
    elem_kind: u8 = 0, // 0x00 funcref
    func_indices: []const u32 = &[_]u32{},
    exprs: []const u8 = &[_]u8{}, // raw expr encodings if use_func_indices == false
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
    simd: SimdInstr,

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

    // saturating truncation (0xFC 0..7)
    i32_trunc_sat_f32_s: void,
    i32_trunc_sat_f32_u: void,
    i32_trunc_sat_f64_s: void,
    i32_trunc_sat_f64_u: void,
    i64_trunc_sat_f32_s: void,
    i64_trunc_sat_f32_u: void,
    i64_trunc_sat_f64_s: void,
    i64_trunc_sat_f64_u: void,

    // bulk memory (0xFC 8..17)
    memory_init: struct { data_idx: u32, mem_idx: u32 },
    data_drop: u32,
    memory_copy: struct { dst: u32, src: u32 },
    memory_fill: struct { mem_idx: u32 },
    table_init: struct { elem_idx: u32, table_idx: u32 },
    elem_drop: u32,
    table_copy: struct { dst: u32, src: u32 },
    table_grow: struct { table_idx: u32 },
    table_size: struct { table_idx: u32 },
    table_fill: struct { table_idx: u32 },

    // reference types
    ref_null: u8, // heap type byte
    ref_is_null: void,
    ref_func: u32,
    ref_eq: void,

    // table access
    table_get: struct { table_idx: u32 },
    table_set: struct { table_idx: u32 },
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
    elems: std.ArrayList(ElemSegment) = undefined,
    data_count: ?u32 = null, // from DataCount section (12)
    start_func: ?u32 = null, // from Start section (8)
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
            .elems = std.ArrayList(ElemSegment).init(allocator),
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
        for (self.elems.items) |e| {
            if (e.func_indices.len > 0) self.allocator.free(e.func_indices);
            if (e.exprs.len > 0) self.allocator.free(e.exprs);
        }
        self.elems.deinit();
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
    if ((flags & ~@as(u32, 1)) != 0) return error.InvalidLimits;
    const has_max = (flags & 1) != 0;
    const min = try r.u32leb();
    var max: ?u32 = null;
    if (has_max) {
        max = try r.u32leb();
        if (max.? < min) return error.InvalidLimits;
    }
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
            4 => try parseTableSection(allocator, mod, &sr),
            5 => try parseMemorySection(allocator, mod, &sr),
            6 => try parseGlobalSection(allocator, mod, &sr),
            7 => try parseExportSection(allocator, mod, &sr),
            8 => mod.start_func = try sr.u32leb(),
            9 => try parseElemSection(allocator, mod, &sr),
            10 => try parseCodeSection(allocator, mod, &sr),
            11 => try parseDataSection(allocator, mod, &sr),
            12 => try parseDataCountSection(allocator, mod, &sr),
            else => {},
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
    // Every function's type index must point at a declared type.
    for (mod.func_types.items) |ti| {
        if (ti >= mod.types.items.len) return error.BadTypeIndex;
    }
    // Export names must be unique and point into the right index space.
    var ei: usize = 0;
    while (ei < mod.exports.items.len) : (ei += 1) {
        const exp = mod.exports.items[ei];
        const ok = switch (exp.kind) {
            0 => exp.index < mod.func_types.items.len,
            1 => exp.index < mod.tables.items.len,
            2 => exp.index < mod.memories.items.len,
            3 => exp.index < mod.globals.items.len,
            else => false,
        };
        if (!ok) return error.BadExport;
        var ej: usize = ei + 1;
        while (ej < mod.exports.items.len) : (ej += 1) {
            if (std.mem.eql(u8, exp.name, mod.exports.items[ej].name)) return error.DuplicateExport;
        }
    }
    // Element segments may only reference declared functions (0xFFFFFFFF = null).
    for (mod.elems.items) |seg| {
        for (seg.func_indices) |fi| {
            if (fi != 0xFFFFFFFF and fi >= mod.func_types.items.len) return error.BadElemFunc;
        }
    }
    // A start function must exist and have the () -> () signature.
    if (mod.start_func) |sf| {
        if (sf >= mod.func_types.items.len) return error.BadStartFunction;
        const st = mod.types.items[mod.func_types.items[sf]];
        if (st.params.len != 0 or st.results.len != 0) return error.BadStartFunction;
    }
    if (mod.data_count) |dc| {
        if (dc != mod.data.items.len) return error.DataCountMismatch;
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
                // Imported globals have no init expr; instantiate() gives them
                // the zero/ref-null default value of their declared type.
                try mod.globals.append(.{ .type = gt, .init_expr = &[_]u8{} });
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

fn parseTableSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const elem = try readValType(r);
        const limits = try readLimits(r);
        try mod.tables.append(.{ .elem = elem, .limits = limits });
    }
}

fn parseDataCountSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    _ = allocator;
    mod.data_count = try r.u32leb();
}

fn parseElemSection(allocator: Allocator, mod: *Module, r: *Reader) !void {
    const count = try r.u32leb();
    var i: u32 = 0;
    while (i < count) : (i += 1) {
        const flags = try r.u32leb();
        if (flags > 7) return error.BadElemFlags;
        // Element segment encodings (spec 2.0):
        //   0 active table0 funcidx      1 passive funcidx
        //   2 active tableN funcidx      3 declarative funcidx
        //   4 active table0 expr         5 passive expr
        //   6 active tableN expr         7 declarative expr
        // bit0 = passive/declarative (not active), bit1 = explicit table idx,
        // bit2 = expression items.
        const is_active = (flags & 1) == 0;
        const is_declarative = (flags == 3 or flags == 7);
        const has_table = (flags & 2) != 0;
        const is_expr = (flags & 4) != 0;

        var table_idx: u32 = 0;
        var offset_expr: ?[]const u8 = null;
        if (is_active) {
            if (has_table) table_idx = try r.u32leb();
            const start = r.pos;
            while (!r.eof()) {
                if (try r.byte() == 0x0B) break;
            }
            offset_expr = r.data[start .. r.pos - 1];
        }

        var elem_kind: u8 = 0;
        if (!is_expr and (flags == 1 or flags == 2 or flags == 3)) {
            elem_kind = try r.byte(); // elemkind (0x00 = funcref)
        } else if (is_expr and (flags == 5 or flags == 6 or flags == 7)) {
            const rt = try r.byte(); // reftype
            if (rt != 0x70 and rt != 0x6F) return error.BadElemKind;
            elem_kind = rt;
        }

        const n = try r.u32leb();
        // Both forms are decoded into func_indices immediately (0xFFFFFFFF =
        // null ref) so instantiate()/table.init can treat them uniformly.
        const funcs = try allocator.alloc(u32, n);
        if (is_expr) {
            var exprbuf = std.ArrayList(u8).init(allocator);
            defer exprbuf.deinit();
            var j: u32 = 0;
            while (j < n) : (j += 1) {
                const estart = r.pos;
                var ref: u32 = 0xFFFFFFFF;
                while (!r.eof()) {
                    const op = try r.byte();
                    if (op == 0x0B) break;
                    if (op == 0xD2) { // ref.func idx
                        ref = try r.u32leb();
                    } else if (op == 0xD0) { // ref.null heaptype
                        _ = try r.byte();
                        ref = 0xFFFFFFFF;
                    } else if (op == 0x41 or op == 0x42) {
                        _ = try r.s33leb();
                    } else {
                        return error.BadElemExpr;
                    }
                }
                funcs[j] = ref;
                try exprbuf.appendSlice(r.data[estart..r.pos]);
            }
            const exprs = try allocator.dupe(u8, exprbuf.items);
            try mod.elems.append(.{ .active = is_active, .declarative = is_declarative, .table_idx = table_idx, .offset_expr = offset_expr, .use_func_indices = false, .elem_kind = elem_kind, .func_indices = funcs, .exprs = exprs });
        } else {
            for (funcs) |*f| f.* = try r.u32leb();
            try mod.elems.append(.{ .active = is_active, .declarative = is_declarative, .table_idx = table_idx, .offset_expr = offset_expr, .use_func_indices = true, .elem_kind = elem_kind, .func_indices = funcs });
        }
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
        if (flags == 0) {
            // active, memory 0
            const start = r.pos;
            while (!r.eof()) {
                const op = try r.byte();
                if (op == 0x0B) break;
            }
            const expr = r.data[start .. r.pos - 1];
            const data = try r.bytes(try r.u32leb());
            try mod.data.append(.{ .offset_expr = expr, .data = data, .passive = false });
        } else if (flags == 1) {
            // passive
            const data = try r.bytes(try r.u32leb());
            try mod.data.append(.{ .offset_expr = &[_]u8{}, .data = data, .passive = true });
        } else if (flags == 2) {
            // active with explicit memory index
            _ = try r.u32leb(); // memory index
            const start = r.pos;
            while (!r.eof()) {
                const op = try r.byte();
                if (op == 0x0B) break;
            }
            const expr = r.data[start .. r.pos - 1];
            const data = try r.bytes(try r.u32leb());
            try mod.data.append(.{ .offset_expr = expr, .data = data, .passive = false });
        } else {
            return error.UnsupportedDataSegment;
        }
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
            // memory.size / memory.grow carry a memidx immediate byte (always 0x00 for MVP)
            0x3F => {
                _ = try r.byte();
                try instrs.append(.memory_size);
            },
            0x40 => {
                _ = try r.byte();
                try instrs.append(.memory_grow);
            },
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
            0x25 => try instrs.append(.{ .table_get = .{ .table_idx = try r.u32leb() } }),
            0x26 => try instrs.append(.{ .table_set = .{ .table_idx = try r.u32leb() } }),
            0xD0 => try instrs.append(.{ .ref_null = try r.byte() }),
            0xD1 => try instrs.append(.ref_is_null),
            0xD2 => try instrs.append(.{ .ref_func = try r.u32leb() }),
            0xD3 => try instrs.append(.ref_eq),
            0xFC => {
                const sub = try r.u32leb();
                switch (sub) {
                    0 => try instrs.append(.i32_trunc_sat_f32_s),
                    1 => try instrs.append(.i32_trunc_sat_f32_u),
                    2 => try instrs.append(.i32_trunc_sat_f64_s),
                    3 => try instrs.append(.i32_trunc_sat_f64_u),
                    4 => try instrs.append(.i64_trunc_sat_f32_s),
                    5 => try instrs.append(.i64_trunc_sat_f32_u),
                    6 => try instrs.append(.i64_trunc_sat_f64_s),
                    7 => try instrs.append(.i64_trunc_sat_f64_u),
                    8 => {
                        const data_idx = try r.u32leb();
                        const mem_idx = try r.u32leb();
                        try instrs.append(.{ .memory_init = .{ .data_idx = data_idx, .mem_idx = mem_idx } });
                    },
                    9 => try instrs.append(.{ .data_drop = try r.u32leb() }),
                    10 => {
                        const dst = try r.u32leb();
                        const src = try r.u32leb();
                        try instrs.append(.{ .memory_copy = .{ .dst = dst, .src = src } });
                    },
                    11 => try instrs.append(.{ .memory_fill = .{ .mem_idx = try r.u32leb() } }),
                    12 => {
                        const elem_idx = try r.u32leb();
                        const table_idx = try r.u32leb();
                        try instrs.append(.{ .table_init = .{ .elem_idx = elem_idx, .table_idx = table_idx } });
                    },
                    13 => try instrs.append(.{ .elem_drop = try r.u32leb() }),
                    14 => {
                        const dst = try r.u32leb();
                        const src = try r.u32leb();
                        try instrs.append(.{ .table_copy = .{ .dst = dst, .src = src } });
                    },
                    15 => try instrs.append(.{ .table_grow = .{ .table_idx = try r.u32leb() } }),
                    16 => try instrs.append(.{ .table_size = .{ .table_idx = try r.u32leb() } }),
                    17 => try instrs.append(.{ .table_fill = .{ .table_idx = try r.u32leb() } }),
                    else => return error.UnknownOpcode,
                }
            },
            0xFD => {
                const sub = try r.u32leb();
                var si = SimdInstr{ .op = sub };
                const has_memarg = (sub <= 0x0B) or (sub >= 0x54 and sub <= 0x5D);
                if (has_memarg) si.memarg = try readMemArg(&r);
                if (sub >= 0x54 and sub <= 0x5B) si.lane = try r.byte();
                if (sub >= 0x15 and sub <= 0x22) si.lane = try r.byte();
                if (sub == 0x0C or sub == 0x0D) {
                    const raw = try r.bytes(16);
                    @memcpy(&si.imm, raw);
                }
                try instrs.append(.{ .simd = si });
            },
            else => { @import("std").debug.print("UNKNOWN_OPCODE: 0x{x:0>2} at pc={d}\n", .{op, instrs.items.len}); return error.UnknownOpcode; },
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

pub const HostFunc = *const fn (ctx: ?*anyopaque, args: [*]const WasmyValue, nargs: usize, result: *WasmyValue) callconv(.C) i32;
const HostEntry = struct { module: []const u8, name: []const u8, func: HostFunc, ctx: ?*anyopaque };
/// WASI file-descriptor table entry. Fds 0/1/2 are stdio; directories and
/// files opened via preopens/path_open are tracked here and closed on deinit.
const FdEntry = union(enum) {
    stdio: u8,
    file: struct { file: std.fs.File, append: bool = false },
    dir: struct { dir: std.fs.Dir, preopen_guest: ?[]const u8 = null },
    closed: void,
};
pub const Runtime = struct {
    allocator: Allocator,
    mod: *Module,
    memory: []u8 = &[_]u8{},
    memory_cap: usize = 0, // allocated capacity; grows in place so the pointer (and any JS live view) stays valid
    tables: std.ArrayList([]Value) = undefined, // funcref tables (Value.ref = func index, or sentinel)
    dropped_data: std.ArrayList(bool) = undefined, // per passive data segment
    dropped_elems: std.ArrayList(bool) = undefined, // per elem segment
    globals: std.ArrayList(Value),
    call_stack: std.ArrayList(CallFrame),
    final_results: [64]Value = undefined,
    final_count: usize = 0,
    nested_results: [64]Value = undefined,
    nested_count: usize = 0,
    host_funcs: std.ArrayList(HostEntry),
    // WASI / embedder state
    args: std.ArrayList([]const u8),
    envp: std.ArrayList([]const u8),
    fds: std.ArrayList(FdEntry),
    exit_code: i32 = 0,
    exited: bool = false,
    last_error_buf: [96]u8 = [_]u8{0} ** 96,
    pub fn init(allocator: Allocator, mod: *Module) Runtime {
        var rt = Runtime{ .allocator = allocator, .mod = mod, .globals = std.ArrayList(Value).init(allocator), .call_stack = std.ArrayList(CallFrame).init(allocator), .host_funcs = std.ArrayList(HostEntry).init(allocator), .tables = std.ArrayList([]Value).init(allocator), .dropped_data = std.ArrayList(bool).init(allocator), .dropped_elems = std.ArrayList(bool).init(allocator), .args = std.ArrayList([]const u8).init(allocator), .envp = std.ArrayList([]const u8).init(allocator), .fds = std.ArrayList(FdEntry).init(allocator) };
        rt.fds.appendSlice(&[_]FdEntry{ .{ .stdio = 0 }, .{ .stdio = 1 }, .{ .stdio = 2 } }) catch unreachable;
        return rt;
    }
    pub fn deinit(self: *Runtime) void {
        for (self.call_stack.items) |*f| f.deinit();
        self.call_stack.deinit(); self.globals.deinit();
        for (self.host_funcs.items) |h| { self.allocator.free(h.module); self.allocator.free(h.name); }
        self.host_funcs.deinit();
        for (self.args.items) |s| self.allocator.free(s);
        self.args.deinit();
        for (self.envp.items) |s| self.allocator.free(s);
        self.envp.deinit();
        for (self.tables.items) |t| self.allocator.free(t);
        self.tables.deinit(); self.dropped_data.deinit(); self.dropped_elems.deinit();
        for (self.fds.items) |*ent| {
            switch (ent.*) {
                .file => |f| f.file.close(),
                .dir => |d| {
                    var dd = d;
                    dd.dir.close();
                    if (d.preopen_guest) |g| self.allocator.free(g);
                },
                else => {},
            }
        }
        self.fds.deinit();
        if (self.memory.len > 0) self.allocator.free(self.memory);
    }
    /// Register a WASI preopened directory: guest path (e.g. "/") maps to a
    /// host directory. Returns the new fd number (>= 3) or -1 on failure.
    pub fn addPreopen(self: *Runtime, guest: []const u8, host: []const u8) !i32 {
        var d = try std.fs.cwd().openDir(host, .{ .iterate = true });
        errdefer d.close();
        const g = try self.allocator.dupe(u8, guest);
        errdefer self.allocator.free(g);
        try self.fds.append(.{ .dir = .{ .dir = d, .preopen_guest = g } });
        return @intCast(self.fds.items.len - 1);
    }
    pub fn setLastError(self: *Runtime, msg: []const u8) void {
        const n = @min(msg.len, self.last_error_buf.len - 1);
        @memcpy(self.last_error_buf[0..n], msg[0..n]);
        self.last_error_buf[n] = 0;
    }
    /// Replace the WASI argv vector (duplicates every string).
    pub fn setArgs(self: *Runtime, argv: []const []const u8) !void {
        for (self.args.items) |s| self.allocator.free(s);
        self.args.clearRetainingCapacity();
        for (argv) |s| try self.args.append(try self.allocator.dupe(u8, s));
    }
    /// Replace the WASI environment vector (duplicates every string).
    pub fn setEnv(self: *Runtime, envv: []const []const u8) !void {
        for (self.envp.items) |s| self.allocator.free(s);
        self.envp.clearRetainingCapacity();
        for (envv) |s| try self.envp.append(try self.allocator.dupe(u8, s));
    }
    pub fn readMem(self: *Runtime, addr: usize, len: usize) ![]u8 {
        if (addr + len > self.memory.len) return error.OutOfBounds;
        return self.memory[addr .. addr + len];
    }
    pub fn registerHost(self: *Runtime, module: []const u8, name: []const u8, func: HostFunc, ctx: ?*anyopaque) !void {
        // The caller (native plugin) passes pointers to temporary stack
        // buffers. Dupe the strings into heap-owned memory so the HostEntry
        // slices stay valid after the caller returns.
        const m = try self.allocator.dupe(u8, module);
        errdefer self.allocator.free(m);
        const n = try self.allocator.dupe(u8, name);
        errdefer self.allocator.free(n);
        try self.host_funcs.append(.{ .module = m, .name = n, .func = func, .ctx = ctx });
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
        // Reserve headroom so memory.grow can extend in place without moving
        // the buffer. The wasm-bindgen glue holds a live view over the wasm
        // memory; if we realloc the buffer the view dangles (use-after-free).
        // Reserve min+2048 pages (~128 MiB) unless the module caps it smaller.
        var cap_pages: usize = lim.min + 2048;
        if (lim.max) |mx| cap_pages = @min(cap_pages, @as(usize, mx));
        if (cap_pages < lim.min) cap_pages = lim.min;
        const cap_bytes = cap_pages * PAGE_SIZE;
        const buf = try allocator.alloc(u8, cap_bytes);
        @memset(buf, 0);
        rt.memory = buf[0..bytes];
        rt.memory_cap = cap_bytes;
    }
    // globals (imported ones have an empty init_expr -> typed zero default)
    for (rt.mod.globals.items) |g| {
        const v = if (g.init_expr.len == 0) defaultGlobalValue(g.type.valtype) else try evalConstExpr(rt, g.init_expr);
        try rt.globals.append(v);
    }
    // tables: allocate min-size funcref tables, default entries to null (0xFFFFFFFF sentinel)
    const NULL_REF: u32 = 0xFFFFFFFF;
    for (rt.mod.tables.items) |tt| {
        const n: usize = tt.limits.min;
        const tbl = try allocator.alloc(Value, n);
        for (tbl) |*v| v.* = .{ .ref = NULL_REF };
        try rt.tables.append(tbl);
    }
    // elem segments: apply active ones, mark drop state.
    // Per spec, active and declarative segments are dropped right after
    // instantiation, so a later table.init from them traps for n > 0.
    for (rt.mod.elems.items) |seg| {
        try rt.dropped_elems.append(seg.active or seg.declarative);
        if (!seg.active) continue;
        const offset = try evalConstExpr(rt, seg.offset_expr.?);
        const base: usize = switch (offset) {
            .i32 => |v| @as(u32, @bitCast(v)),
            else => return error.BadElemOffset,
        };
        if (seg.table_idx >= rt.tables.items.len) return error.BadTableIndex;
        const tbl = rt.tables.items[seg.table_idx];
        var k: usize = 0;
        while (k < seg.func_indices.len) : (k += 1) {
            if (base + k >= tbl.len) return error.OutOfBounds;
            tbl[base + k] = .{ .ref = seg.func_indices[k] };
        }
    }
    // data segments (active segments are dropped after being applied)
    for (rt.mod.data.items) |seg| {
        try rt.dropped_data.append(!seg.passive);
        if (seg.passive) continue;
        const offset = try evalConstExpr(rt, seg.offset_expr);
        const off: usize = switch (offset) {
            .i32 => |v| @as(u32, @bitCast(v)),
            else => return error.BadDataOffset,
        };
        if (off + seg.data.len > rt.memory.len) return error.OutOfBounds;
        @memcpy(rt.memory[off .. off + seg.data.len], seg.data);
    }
    // Start function (section 8): invoked once after memory/tables/data init.
    if (rt.mod.start_func) |sf| {
        _ = try invoke(rt, sf, &[_]Value{});
    }
}

fn defaultGlobalValue(vt: ValueType) Value {
    return switch (vt) {
        .i32 => .{ .i32 = 0 },
        .i64 => .{ .i64 = 0 },
        .f32 => .{ .f32 = 0.0 },
        .f64 => .{ .f64 = 0.0 },
        .v128 => .{ .v128 = 0 },
        else => .{ .ref = 0xFFFFFFFF },
    };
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
            0xD0 => { // ref.null <heaptype>
                _ = try r.byte();
                v = .{ .ref = 0xFFFFFFFF };
            },
            0xD2 => { // ref.func <funcidx>
                v = .{ .ref = try r.u32leb() };
            },
            0xFD => {
                const sub = try r.u32leb();
                if (sub != 0x0C) return error.UnsupportedConstExpr;
                const raw = try r.bytes(16);
                var vb: [16]u8 = undefined;
                @memcpy(&vb, raw);
                v = .{ .v128 = @bitCast(vb) };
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

// WASI preview1 errno constants used by the shim.
const WASI_ESUCCESS: i32 = 0;
const WASI_EACCES: i32 = 2;
const WASI_EBADF: i32 = 8;
const WASI_EEXIST: i32 = 20;
const WASI_EFAULT: i32 = 21;
const WASI_EINVAL: i32 = 28;
const WASI_EIO: i32 = 29;
const WASI_EISDIR: i32 = 31;
const WASI_ELOOP: i32 = 32;
const WASI_EMFILE: i32 = 33;
const WASI_ENAMETOOLONG: i32 = 37;
const WASI_ENOENT: i32 = 44;
const WASI_ENOMEM: i32 = 48;
const WASI_ENOSPC: i32 = 51;
const WASI_ENOSYS: i32 = 52;
const WASI_ENOTDIR: i32 = 54;
const WASI_ENOTEMPTY: i32 = 55;
const WASI_EOVERFLOW: i32 = 61;
const WASI_EPERM: i32 = 63;
const WASI_EROFS: i32 = 69;
const WASI_ESPIPE: i32 = 70;
const WASI_ENOTCAPABLE: i32 = 76;

// WASI rights bits used to decide read/write open modes.
const WASI_RIGHTS_FD_READ: u64 = 1 << 1;
const WASI_RIGHTS_FD_WRITE: u64 = 1 << 6;
const WASI_RIGHTS_FD_FILESTAT_SET_SIZE: u64 = 1 << 22;
const WASI_RIGHTS_FD_FILESTAT_SET_TIMES: u64 = 1 << 23;
// WASI open flags and fd flags.
const WASI_OFLAGS_CREAT: i32 = 1;
const WASI_OFLAGS_DIRECTORY: i32 = 2;
const WASI_OFLAGS_EXCL: i32 = 4;
const WASI_OFLAGS_TRUNC: i32 = 8;
const WASI_FDFLAGS_APPEND: i32 = 1;

fn fsErrno(e: anyerror) i32 {
    return switch (e) {
        error.FileNotFound, error.PathNotFound => WASI_ENOENT,
        error.AccessDenied, error.PermissionDenied => WASI_EACCES,
        error.IsDir => WASI_EISDIR,
        error.NotDir => WASI_ENOTDIR,
        error.PathAlreadyExists => WASI_EEXIST,
        error.DirNotEmpty => WASI_ENOTEMPTY,
        error.NameTooLong => WASI_ENAMETOOLONG,
        error.NoSpaceLeft => WASI_ENOSPC,
        error.DiskQuota => WASI_EIO,
        error.ReadOnlyFileSystem => WASI_EROFS,
        error.SymLinkLoop => WASI_ELOOP,
        error.ProcessFdQuotaExceeded, error.SystemFdQuotaExceeded => WASI_EMFILE,
        error.FileTooBig => 22,
        error.OutOfMemory => WASI_ENOMEM,
        error.InvalidArgument, error.InvalidUtf8 => WASI_EINVAL,
        error.NotOpenForWriting, error.NotOpenForReading => WASI_EBADF,
        error.Overflow => WASI_EOVERFLOW,
        error.PrivilegeNotHeld => WASI_EPERM,
        else => WASI_EIO,
    };
}

fn getFdEntry(rt: *Runtime, fd: i32) ?*FdEntry {
    if (fd < 0) return null;
    const u: usize = @intCast(fd);
    if (u >= rt.fds.items.len) return null;
    return &rt.fds.items[u];
}

fn getDirPtr(rt: *Runtime, fd: i32) ?*std.fs.Dir {
    const ent = getFdEntry(rt, fd) orelse return null;
    switch (ent.*) {
        .dir => |*d| return &d.dir,
        else => return null,
    }
}

/// Resolve a guest path relative to a dirfd: rejects absolute paths, drive
/// prefixes (`:`), NULs, and `..` traversal so the preopen acts as a sandbox.
const ResolvedPath = union(enum) { path: []u8, err: i32 };

fn resolveGuestPath(rt: *Runtime, ptr: i32, len: i32) ResolvedPath {
    const p: usize = @as(u32, @bitCast(ptr));
    const l: usize = @as(u32, @bitCast(len));
    const raw = rt.readMem(p, l) catch return .{ .err = WASI_EFAULT };
    if (raw.len == 0) return .{ .err = WASI_EINVAL };
    if (raw[0] == '/' or raw[0] == '\\') return .{ .err = WASI_ENOTCAPABLE };
    if (std.mem.indexOfScalar(u8, raw, 0) != null) return .{ .err = WASI_EINVAL };
    if (std.mem.indexOfScalar(u8, raw, ':') != null) return .{ .err = WASI_ENOTCAPABLE };
    var parts = std.ArrayList([]const u8).init(rt.allocator);
    defer parts.deinit();
    var it = std.mem.tokenizeAny(u8, raw, "/\\");
    while (it.next()) |comp| {
        if (std.mem.eql(u8, comp, ".")) continue;
        if (std.mem.eql(u8, comp, "..")) return .{ .err = WASI_ENOTCAPABLE };
        parts.append(comp) catch return .{ .err = WASI_ENOMEM };
    }
    if (parts.items.len == 0) {
        const dot = rt.allocator.dupe(u8, ".") catch return .{ .err = WASI_ENOMEM };
        return .{ .path = dot };
    }
    const joined = std.fs.path.join(rt.allocator, parts.items) catch return .{ .err = WASI_ENOMEM };
    return .{ .path = joined };
}

fn wasiFiletype(kind: std.fs.File.Kind) u8 {
    return switch (kind) {
        .directory => 3,
        .file => 4,
        .sym_link => 7,
        .character_device => 2,
        .block_device => 1,
        .named_pipe => 6,
        .unix_domain_socket => 6,
        else => 0,
    };
}

fn fillFilestat(mem: []u8, filetype: u8, size: u64, mtime_ns: u64) void {
    @memset(mem, 0);
    mem[16] = filetype;
    writeU64(mem, 24, 1); // nlink
    writeU64(mem, 32, size);
    writeU64(mem, 40, mtime_ns); // atim
    writeU64(mem, 48, mtime_ns); // mtim
    writeU64(mem, 56, mtime_ns); // ctim
}

/// Stat a path relative to dir; Windows statFile cannot stat directories, so
/// fall back to opening the directory and calling stat() on its handle.
fn statGuest(dir: *std.fs.Dir, rel: []const u8) !std.fs.File.Stat {
    return dir.statFile(rel) catch |e| {
        if (e == error.IsDir) {
            var d = try dir.openDir(rel, .{});
            defer d.close();
            return d.stat();
        }
        return e;
    };
}

fn statMtimeNs(st: std.fs.File.Stat) u64 {
    const ns: i128 = st.mtime;
    if (ns <= 0) return 0;
    return @truncate(@as(u128, @bitCast(ns)));
}

fn hostFdWrite(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const iovs_ptr = @as(u32, @bitCast(args[1].i32));
    const iovs_len = @as(u32, @bitCast(args[2].i32));
    const nwritten_ptr = @as(u32, @bitCast(args[3].i32));
    if (fd == 1 or fd == 2) {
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
        return .{ .i32 = WASI_ESUCCESS };
    }
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            var total: u32 = 0;
            var i: u32 = 0;
            while (i < iovs_len) : (i += 1) {
                const base = @as(usize, iovs_ptr) + @as(usize, i) * 8;
                const iov = rt.readMem(base, 8) catch return .{ .i32 = WASI_EFAULT };
                const iov_base = readU32(iov, 0);
                const iov_len = readU32(iov, 4);
                const bytes = rt.readMem(iov_base, iov_len) catch return .{ .i32 = WASI_EFAULT };
                if (f.append) f.file.seekFromEnd(0) catch |e| return .{ .i32 = fsErrno(e) };
                f.file.writeAll(bytes) catch |e| return .{ .i32 = fsErrno(e) };
                total += iov_len;
            }
            const nw = rt.readMem(nwritten_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
            writeU32(nw, 0, total);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdRead(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const iovs_ptr: u32 = @bitCast(args[1].i32);
    const iovs_len: u32 = @bitCast(args[2].i32);
    const nread_ptr: u32 = @bitCast(args[3].i32);
    if (fd == 0) {
        var total: u32 = 0;
        var i: u32 = 0;
        while (i < iovs_len) : (i += 1) {
            const iov = try rt.readMem(@as(usize, iovs_ptr) + @as(usize, i) * 8, 8);
            const base = readU32(iov, 0);
            const len = readU32(iov, 4);
            if (len == 0) continue;
            const dst = try rt.readMem(base, len);
            const n = std.io.getStdIn().read(dst) catch 0;
            total += @intCast(n);
            if (n < len) break;
        }
        const nr = try rt.readMem(nread_ptr, 4);
        writeU32(nr, 0, total);
        return .{ .i32 = WASI_ESUCCESS };
    }
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            var total: u32 = 0;
            var i: u32 = 0;
            while (i < iovs_len) : (i += 1) {
                const iov = rt.readMem(@as(usize, iovs_ptr) + @as(usize, i) * 8, 8) catch return .{ .i32 = WASI_EFAULT };
                const base = readU32(iov, 0);
                const len = readU32(iov, 4);
                if (len == 0) continue;
                const dst = rt.readMem(base, len) catch return .{ .i32 = WASI_EFAULT };
                const n = f.file.read(dst) catch |e| return .{ .i32 = fsErrno(e) };
                total += @intCast(n);
                if (n == 0 or n < len) break;
            }
            const nr = rt.readMem(nread_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
            writeU32(nr, 0, total);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdPread(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const iovs_ptr: u32 = @bitCast(args[1].i32);
    const iovs_len: u32 = @bitCast(args[2].i32);
    const offset = args[3].i64;
    const nread_ptr: u32 = @bitCast(args[4].i32);
    if (offset < 0) return .{ .i32 = WASI_EINVAL };
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            // Zig's File.pread alters the file pointer on Windows; save and
            // restore it so WASI fd_pread keeps POSIX "current offset" semantics.
            const saved_pos = f.file.getPos() catch |e| return .{ .i32 = fsErrno(e) };
            var rc: i32 = WASI_ESUCCESS;
            var total: u32 = 0;
            var i: u32 = 0;
            outer: while (i < iovs_len) : (i += 1) {
                const iov = rt.readMem(@as(usize, iovs_ptr) + @as(usize, i) * 8, 8) catch {
                    rc = WASI_EFAULT;
                    break :outer;
                };
                const base = readU32(iov, 0);
                const len = readU32(iov, 4);
                if (len == 0) continue;
                const dst = rt.readMem(base, len) catch {
                    rc = WASI_EFAULT;
                    break :outer;
                };
                const pos: u64 = @as(u64, @intCast(offset)) + @as(u64, total);
                const n = f.file.pread(dst, pos) catch |e| {
                    rc = fsErrno(e);
                    break :outer;
                };
                total += @intCast(n);
                if (n == 0 or n < len) break;
            }
            f.file.seekTo(saved_pos) catch {};
            if (rc != WASI_ESUCCESS) return .{ .i32 = rc };
            const nr = rt.readMem(nread_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
            writeU32(nr, 0, total);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdPwrite(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const iovs_ptr: u32 = @bitCast(args[1].i32);
    const iovs_len: u32 = @bitCast(args[2].i32);
    const offset = args[3].i64;
    const nwritten_ptr: u32 = @bitCast(args[4].i32);
    if (offset < 0) return .{ .i32 = WASI_EINVAL };
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            const saved_pos = f.file.getPos() catch |e| return .{ .i32 = fsErrno(e) };
            var rc: i32 = WASI_ESUCCESS;
            var total: u32 = 0;
            var i: u32 = 0;
            outer: while (i < iovs_len) : (i += 1) {
                const iov = rt.readMem(@as(usize, iovs_ptr) + @as(usize, i) * 8, 8) catch {
                    rc = WASI_EFAULT;
                    break :outer;
                };
                const base = readU32(iov, 0);
                const len = readU32(iov, 4);
                const bytes = rt.readMem(base, len) catch {
                    rc = WASI_EFAULT;
                    break :outer;
                };
                const pos: u64 = @as(u64, @intCast(offset)) + @as(u64, total);
                f.file.pwriteAll(bytes, pos) catch |e| {
                    rc = fsErrno(e);
                    break :outer;
                };
                total += len;
            }
            f.file.seekTo(saved_pos) catch {};
            if (rc != WASI_ESUCCESS) return .{ .i32 = rc };
            const nw = rt.readMem(nwritten_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
            writeU32(nw, 0, total);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdFilestatSetTimes(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const atim = args[1].i64;
    const mtim = args[2].i64;
    const flags = args[3].i32;
    if ((flags & 0xF) == 0) return .{ .i32 = WASI_ESUCCESS };
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            const st = f.file.stat() catch |e| return .{ .i32 = fsErrno(e) };
            var atime_ns: i128 = st.atime;
            var mtime_ns: i128 = st.mtime;
            if ((flags & 1) != 0) atime_ns = atim else if ((flags & 2) != 0) atime_ns = std.time.nanoTimestamp();
            if ((flags & 4) != 0) mtime_ns = mtim else if ((flags & 8) != 0) mtime_ns = std.time.nanoTimestamp();
            f.file.updateTimes(atime_ns, mtime_ns) catch |e| return .{ .i32 = fsErrno(e) };
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdClose(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    if (fd >= 0 and fd <= 2) return .{ .i32 = WASI_ESUCCESS };
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |f| {
            f.file.close();
            ent.* = .closed;
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => |d| {
            var dd = d;
            dd.dir.close();
            if (d.preopen_guest) |g| rt.allocator.free(g);
            ent.* = .closed;
            return .{ .i32 = WASI_ESUCCESS };
        },
        .closed => return .{ .i32 = WASI_EBADF },
        .stdio => return .{ .i32 = WASI_ESUCCESS },
    }
}

fn hostFdSeek(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const offset = args[1].i64;
    const whence = args[2].i32;
    const newoffset_ptr: u32 = @bitCast(args[3].i32);
    if (fd >= 0 and fd <= 2) return .{ .i32 = WASI_ESPIPE };
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            switch (whence) {
                0 => {
                    if (offset < 0) return .{ .i32 = WASI_EINVAL };
                    f.file.seekTo(@intCast(offset)) catch |e| return .{ .i32 = fsErrno(e) };
                },
                1 => f.file.seekBy(offset) catch |e| return .{ .i32 = fsErrno(e) },
                2 => f.file.seekFromEnd(offset) catch |e| return .{ .i32 = fsErrno(e) },
                else => return .{ .i32 = WASI_EINVAL },
            }
            const new_pos: u64 = f.file.getPos() catch |e| return .{ .i32 = fsErrno(e) };
            const mem = rt.readMem(newoffset_ptr, 8) catch return .{ .i32 = WASI_EFAULT };
            writeU64(mem, 0, new_pos);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdTell(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const offset_ptr: u32 = @bitCast(args[1].i32);
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            const pos = f.file.getPos() catch |e| return .{ .i32 = fsErrno(e) };
            const mem = rt.readMem(offset_ptr, 8) catch return .{ .i32 = WASI_EFAULT };
            writeU64(mem, 0, pos);
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdSync(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            f.file.sync() catch |e| return .{ .i32 = fsErrno(e) };
            return .{ .i32 = WASI_ESUCCESS };
        },
        .stdio => return .{ .i32 = WASI_ESUCCESS },
        .dir => return .{ .i32 = WASI_ESUCCESS },
        .closed => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdFdstatGet(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const stat_ptr: u32 = @bitCast(args[1].i32);
    const mem = try rt.readMem(stat_ptr, 24);
    @memset(mem, 0);
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .stdio => {
            mem[0] = 2; // character_device
        },
        .file => |*f| {
            mem[0] = 4; // regular_file
            writeU16(mem, 2, if (f.append) 1 else 0);
        },
        .dir => {
            mem[0] = 3; // directory
        },
        .closed => return .{ .i32 = WASI_EBADF },
    }
    writeU64(mem, 8, 0xffffffffffffffff);
    writeU64(mem, 16, 0xffffffffffffffff);
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostFdFilestatGet(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const buf_ptr: u32 = @bitCast(args[1].i32);
    const mem = try rt.readMem(buf_ptr, 64);
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .stdio => fillFilestat(mem, 2, 0, 0),
        .file => |*f| {
            const st = f.file.stat() catch |e| return .{ .i32 = fsErrno(e) };
            fillFilestat(mem, wasiFiletype(st.kind), st.size, statMtimeNs(st));
        },
        .dir => fillFilestat(mem, 3, 0, 0),
        .closed => return .{ .i32 = WASI_EBADF },
    }
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostFdFilestatSetSize(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const size = args[1].i64;
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            if (size < 0) return .{ .i32 = WASI_EINVAL };
            f.file.setEndPos(@intCast(size)) catch |e| return .{ .i32 = fsErrno(e) };
            return .{ .i32 = WASI_ESUCCESS };
        },
        .dir => return .{ .i32 = WASI_EISDIR },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdFdstatSetFlags(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const flags = args[1].i32;
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .file => |*f| {
            f.append = (flags & WASI_FDFLAGS_APPEND) != 0;
            return .{ .i32 = WASI_ESUCCESS };
        },
        .stdio, .dir => return .{ .i32 = WASI_ESUCCESS },
        .closed => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdPrestatGet(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const buf_ptr: u32 = @bitCast(args[1].i32);
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .dir => |d| {
            const g = d.preopen_guest orelse return .{ .i32 = WASI_EBADF };
            const mem = try rt.readMem(buf_ptr, 8);
            @memset(mem, 0);
            mem[0] = 0; // preopentype: dir
            writeU32(mem, 4, @intCast(g.len));
            return .{ .i32 = WASI_ESUCCESS };
        },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdPrestatDirName(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const path_ptr: u32 = @bitCast(args[1].i32);
    const path_len: u32 = @bitCast(args[2].i32);
    const ent = getFdEntry(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    switch (ent.*) {
        .dir => |d| {
            const g = d.preopen_guest orelse return .{ .i32 = WASI_EBADF };
            if (path_len < g.len) return .{ .i32 = WASI_EINVAL };
            const mem = try rt.readMem(path_ptr, g.len);
            @memcpy(mem, g);
            return .{ .i32 = WASI_ESUCCESS };
        },
        else => return .{ .i32 = WASI_EBADF },
    }
}

fn hostFdReaddir(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const buf_ptr: u32 = @bitCast(args[1].i32);
    const buf_len: u32 = @bitCast(args[2].i32);
    const cookie = args[3].i64;
    const bufused_ptr: u32 = @bitCast(args[4].i32);
    const dir = getDirPtr(rt, fd) orelse {
        if (getFdEntry(rt, fd)) |e| switch (e.*) {
            .file => return .{ .i32 = WASI_ENOTDIR },
            else => {},
        };
        return .{ .i32 = WASI_EBADF };
    };
    if (cookie < 0) return .{ .i32 = WASI_EINVAL };

    const Entry = struct { name: []u8, kind: std.fs.File.Kind };
    var entries = std.ArrayList(Entry).init(rt.allocator);
    defer {
        for (entries.items) |e| rt.allocator.free(e.name);
        entries.deinit();
    }
    var it = dir.iterate();
    while (it.next() catch |e| return .{ .i32 = fsErrno(e) }) |e| {
        if (std.mem.eql(u8, e.name, ".") or std.mem.eql(u8, e.name, "..")) continue;
        const nm = rt.allocator.dupe(u8, e.name) catch return .{ .i32 = WASI_ENOMEM };
        entries.append(.{ .name = nm, .kind = e.kind }) catch {
            rt.allocator.free(nm);
            return .{ .i32 = WASI_ENOMEM };
        };
    }
    // Stable order so d_next cookies work across repeated calls.
    var si: usize = 1;
    while (si < entries.items.len) : (si += 1) {
        var sj = si;
        while (sj > 0 and std.mem.order(u8, entries.items[sj - 1].name, entries.items[sj].name) == .gt) : (sj -= 1) {
            const tmp = entries.items[sj - 1];
            entries.items[sj - 1] = entries.items[sj];
            entries.items[sj] = tmp;
        }
    }
    const start: usize = @intCast(cookie);
    const dst = rt.readMem(buf_ptr, buf_len) catch return .{ .i32 = WASI_EFAULT };
    var used: usize = 0;
    var idx = start;
    while (idx < entries.items.len) : (idx += 1) {
        const e = entries.items[idx];
        var header: [24]u8 = [_]u8{0} ** 24;
        writeU64(&header, 0, @intCast(idx + 1)); // d_next cookie
        writeU64(&header, 8, 0); // d_ino
        writeU32(&header, 16, @intCast(e.name.len));
        header[20] = wasiFiletype(e.kind);
        const rec_len = 24 + e.name.len;
        if (used + rec_len <= dst.len) {
            @memcpy(dst[used .. used + 24], &header);
            @memcpy(dst[used + 24 .. used + rec_len], e.name);
            used += rec_len;
        } else {
            // Partial record at the end of the buffer is allowed by WASI.
            const rem = dst.len - used;
            if (rem > 0) {
                const n_hdr = @min(rem, @as(usize, 24));
                @memcpy(dst[used .. used + n_hdr], header[0..n_hdr]);
                if (rem > 24) {
                    const n_name = @min(rem - 24, e.name.len);
                    @memcpy(dst[used + 24 .. used + 24 + n_name], e.name[0..n_name]);
                }
                used = dst.len;
            }
            break;
        }
    }
    const bu = rt.readMem(bufused_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
    writeU32(bu, 0, @intCast(used));
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathOpen(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const path_ptr = args[2].i32;
    const path_len = args[3].i32;
    const oflags = args[4].i32;
    const rights_base = args[5].i64;
    const fdflags = args[7].i32;
    const opened_fd_ptr: u32 = @bitCast(args[8].i32);

    const resolved = resolveGuestPath(rt, path_ptr, path_len);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);

    const out_mem = rt.readMem(opened_fd_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
    const dir = getDirPtr(rt, fd) orelse {
        if (getFdEntry(rt, fd)) |e| switch (e.*) {
            .closed => return .{ .i32 = WASI_EBADF },
            else => {},
        };
        return .{ .i32 = WASI_ENOTDIR };
    };

    const want_read = (rights_base == 0) or ((rights_base & WASI_RIGHTS_FD_READ) != 0);
    const want_write = ((rights_base & WASI_RIGHTS_FD_WRITE) != 0) or
        ((rights_base & (WASI_RIGHTS_FD_FILESTAT_SET_SIZE | WASI_RIGHTS_FD_FILESTAT_SET_TIMES)) != 0) or
        ((oflags & (WASI_OFLAGS_CREAT | WASI_OFLAGS_TRUNC)) != 0);

    // Determine if target exists and whether it is a directory.
    var exists = false;
    var is_dir = (oflags & WASI_OFLAGS_DIRECTORY) != 0;
    if (statGuest(dir, rel)) |st| {
        exists = true;
        if (st.kind == .directory) is_dir = true;
    } else |e| switch (e) {
        error.FileNotFound => {},
        else => return .{ .i32 = fsErrno(e) },
    }

    if (is_dir) {
        if (exists and (oflags & WASI_OFLAGS_EXCL) != 0) return .{ .i32 = WASI_EEXIST };
        // path_open never creates directories; use path_create_directory.
        if (!exists) return .{ .i32 = WASI_ENOENT };
        var d = dir.openDir(rel, .{ .iterate = true }) catch |e| return .{ .i32 = fsErrno(e) };
        const new_fd: i32 = @intCast(rt.fds.items.len);
        rt.fds.append(.{ .dir = .{ .dir = d, .preopen_guest = null } }) catch {
            d.close();
            return .{ .i32 = WASI_ENOMEM };
        };
        writeU32(out_mem, 0, @intCast(new_fd));
        return .{ .i32 = WASI_ESUCCESS };
    }

    var file: std.fs.File = undefined;
    if (exists) {
        if ((oflags & WASI_OFLAGS_EXCL) != 0) return .{ .i32 = WASI_EEXIST };
        const mode: std.fs.File.OpenMode = if (want_read and want_write) .read_write else if (want_write) .write_only else .read_only;
        file = dir.openFile(rel, .{ .mode = mode }) catch |e| return .{ .i32 = fsErrno(e) };
        if ((oflags & WASI_OFLAGS_TRUNC) != 0) {
            file.setEndPos(0) catch |e| {
                file.close();
                return .{ .i32 = fsErrno(e) };
            };
        }
    } else {
        if ((oflags & WASI_OFLAGS_CREAT) == 0) return .{ .i32 = WASI_ENOENT };
        file = dir.createFile(rel, .{ .read = want_read, .truncate = true, .exclusive = (oflags & WASI_OFLAGS_EXCL) != 0 }) catch |e| return .{ .i32 = fsErrno(e) };
    }
    const new_fd: i32 = @intCast(rt.fds.items.len);
    rt.fds.append(.{ .file = .{ .file = file, .append = (fdflags & WASI_FDFLAGS_APPEND) != 0 } }) catch {
        file.close();
        return .{ .i32 = WASI_ENOMEM };
    };
    writeU32(out_mem, 0, @intCast(new_fd));
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathFilestatGet(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const path_ptr = args[2].i32;
    const path_len = args[3].i32;
    const buf_ptr: u32 = @bitCast(args[4].i32);
    const resolved = resolveGuestPath(rt, path_ptr, path_len);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);
    const dir = getDirPtr(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    const mem = try rt.readMem(buf_ptr, 64);
    const st = statGuest(dir, rel) catch |e| return .{ .i32 = fsErrno(e) };
    fillFilestat(mem, wasiFiletype(st.kind), st.size, statMtimeNs(st));
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathCreateDirectory(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const resolved = resolveGuestPath(rt, args[1].i32, args[2].i32);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);
    const dir = getDirPtr(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    dir.makeDir(rel) catch |e| return .{ .i32 = fsErrno(e) };
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathRemoveDirectory(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const resolved = resolveGuestPath(rt, args[1].i32, args[2].i32);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);
    const dir = getDirPtr(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    dir.deleteDir(rel) catch |e| return .{ .i32 = fsErrno(e) };
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathUnlinkFile(rt: *Runtime, args: []const Value) !Value {
    const fd = args[0].i32;
    const resolved = resolveGuestPath(rt, args[1].i32, args[2].i32);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);
    const dir = getDirPtr(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    dir.deleteFile(rel) catch |e| return .{ .i32 = fsErrno(e) };
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathSymlink(rt: *Runtime, args: []const Value) !Value {
    // WASI: path_symlink(old_path, old_len, fd, new_path, new_len)
    const old_res = resolveGuestPath(rt, args[0].i32, args[1].i32);
    const target = switch (old_res) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(target);
    const new_res = resolveGuestPath(rt, args[3].i32, args[4].i32);
    const link_rel = switch (new_res) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(link_rel);
    const dir = getDirPtr(rt, args[2].i32) orelse return .{ .i32 = WASI_EBADF };
    dir.symLink(target, link_rel, .{}) catch |e| return .{ .i32 = fsErrno(e) };
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathReadlink(rt: *Runtime, args: []const Value) !Value {
    // WASI: path_readlink(fd, path, path_len, buf, buf_len, bufused)
    const fd = args[0].i32;
    const resolved = resolveGuestPath(rt, args[1].i32, args[2].i32);
    const rel = switch (resolved) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(rel);
    const dir = getDirPtr(rt, fd) orelse return .{ .i32 = WASI_EBADF };
    var tmp: [4096]u8 = undefined;
    const target = dir.readLink(rel, &tmp) catch |e| return .{ .i32 = fsErrno(e) };
    const buf_ptr: u32 = @bitCast(args[3].i32);
    const buf_len: u32 = @bitCast(args[4].i32);
    const used_ptr: u32 = @bitCast(args[5].i32);
    const n: usize = @min(target.len, @as(usize, buf_len));
    if (n > 0) {
        const mem = rt.readMem(buf_ptr, n) catch return .{ .i32 = WASI_EFAULT };
        @memcpy(mem, target[0..n]);
    }
    const used_mem = rt.readMem(used_ptr, 4) catch return .{ .i32 = WASI_EFAULT };
    writeU32(used_mem, 0, @intCast(n));
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostPathRename(rt: *Runtime, args: []const Value) !Value {
    const old_fd = args[0].i32;
    const new_fd = args[3].i32;
    const old_res = resolveGuestPath(rt, args[1].i32, args[2].i32);
    const old_rel = switch (old_res) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(old_rel);
    const new_res = resolveGuestPath(rt, args[4].i32, args[5].i32);
    const new_rel = switch (new_res) {
        .path => |p| p,
        .err => |e| return .{ .i32 = e },
    };
    defer rt.allocator.free(new_rel);
    const old_dir = getDirPtr(rt, old_fd) orelse return .{ .i32 = WASI_EBADF };
    _ = getDirPtr(rt, new_fd) orelse return .{ .i32 = WASI_EBADF };
    if (old_fd != new_fd) return .{ .i32 = 75 }; // EXDEV: cross-dir rename unsupported
    old_dir.rename(old_rel, new_rel) catch |e| return .{ .i32 = fsErrno(e) };
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostRandomGet(rt: *Runtime, args: []const Value) !Value {
    const ptr = @as(u32, @bitCast(args[0].i32));
    const len = @as(u32, @bitCast(args[1].i32));
    const bytes = try rt.readMem(ptr, len);
    std.crypto.random.bytes(bytes);
    return .{ .i32 = 0 };
}

fn writeWasiStrings(rt: *Runtime, list: []const []const u8, ptrs_ptr: u32, buf_ptr: u32) !Value {
    var p: usize = buf_ptr;
    for (list, 0..) |s, i| {
        const slot = try rt.readMem(@as(usize, ptrs_ptr) + i * 4, 4);
        writeU32(slot, 0, @intCast(p));
        const dst = try rt.readMem(p, s.len + 1);
        @memcpy(dst[0..s.len], s);
        dst[s.len] = 0;
        p += s.len + 1;
    }
    return .{ .i32 = WASI_ESUCCESS };
}

fn wasiSizesGet(rt: *Runtime, list: []const []const u8, count_ptr: u32, size_ptr: u32) !Value {
    var total: u32 = 0;
    for (list) |s| total += @intCast(s.len + 1);
    const cp = try rt.readMem(count_ptr, 4);
    writeU32(cp, 0, @intCast(list.len));
    const sp = try rt.readMem(size_ptr, 4);
    writeU32(sp, 0, total);
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostArgsSizesGet(rt: *Runtime, args: []const Value) !Value {
    return wasiSizesGet(rt, rt.args.items, @bitCast(args[0].i32), @bitCast(args[1].i32));
}

fn hostArgsGet(rt: *Runtime, args: []const Value) !Value {
    return writeWasiStrings(rt, rt.args.items, @bitCast(args[0].i32), @bitCast(args[1].i32));
}

fn hostEnvironSizesGet(rt: *Runtime, args: []const Value) !Value {
    return wasiSizesGet(rt, rt.envp.items, @bitCast(args[0].i32), @bitCast(args[1].i32));
}

fn hostEnvironGet(rt: *Runtime, args: []const Value) !Value {
    return writeWasiStrings(rt, rt.envp.items, @bitCast(args[0].i32), @bitCast(args[1].i32));
}

fn hostClockResGet(rt: *Runtime, args: []const Value) !Value {
    const res_ptr: u32 = @bitCast(args[1].i32);
    const mem = try rt.readMem(res_ptr, 8);
    writeU64(mem, 0, 1000); // 1 us resolution
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostClockTimeGet(rt: *Runtime, args: []const Value) !Value {
    const id = args[0].i32;
    if (id < 0 or id > 3) return .{ .i32 = WASI_EINVAL };
    const time_ptr: u32 = @bitCast(args[2].i32);
    const mem = try rt.readMem(time_ptr, 8);
    const ns: i64 = @truncate(@as(i128, std.time.nanoTimestamp()));
    writeU64(mem, 0, @bitCast(ns));
    return .{ .i32 = WASI_ESUCCESS };
}

fn hostProcExit(rt: *Runtime, args: []const Value) !Value {
    rt.exit_code = if (args.len > 0) args[0].i32 else 0;
    rt.exited = true;
    return error.ProcExit;
}

fn hostWasiSimple(args: []const Value) Value {
    _ = args;
    return .{ .i32 = WASI_ESUCCESS };
}

fn callHost(rt: *Runtime, func_idx: usize, args: []const Value) !Value {
    const imp = rt.mod.imported_funcs.items[func_idx];
    for (rt.host_funcs.items) |h| {
        if (std.mem.eql(u8, h.module, imp.module) and std.mem.eql(u8, h.name, imp.name)) {
            var cargs: [32]WasmyValue = undefined;
            const n = @min(args.len, cargs.len);
            for (0..n) |i| cargs[i] = valToC(args[i]);
            var outc: WasmyValue = .{ .tag = 0, .payload = 0 };
            const rc = h.func(h.ctx, &cargs, n, &outc);
            if (rc != 0) return error.HostCallFailed;
            // Coerce the host's return value to the wasm function's declared
            // result type. The plugin's host thunk returns f64 for any JS
            // number, but a wasm function expecting i32 must receive an i32,
            // otherwise downstream operations interpret garbage and trap.
            const res = cToVal(outc);
            const tindex = rt.mod.funcTypeIndex(func_idx);
            const ft = rt.mod.types.items[tindex];
            if (ft.results.len >= 1) return coerceToType(res, ft.results[0]);
            return res;
        }
    }
    if (std.mem.eql(u8, imp.module, "wasi_snapshot_preview1") or std.mem.eql(u8, imp.module, "wasi_unstable")) {
        const n = imp.name;
        if (std.mem.eql(u8, n, "fd_write")) return hostFdWrite(rt, args);
        if (std.mem.eql(u8, n, "fd_read")) return hostFdRead(rt, args);
        if (std.mem.eql(u8, n, "fd_close")) return hostFdClose(rt, args);
        if (std.mem.eql(u8, n, "fd_seek")) return hostFdSeek(rt, args);
        if (std.mem.eql(u8, n, "fd_tell")) return hostFdTell(rt, args);
        if (std.mem.eql(u8, n, "fd_pread")) return hostFdPread(rt, args);
        if (std.mem.eql(u8, n, "fd_pwrite")) return hostFdPwrite(rt, args);
        if (std.mem.eql(u8, n, "fd_sync") or std.mem.eql(u8, n, "fd_datasync")) return hostFdSync(rt, args);
        if (std.mem.eql(u8, n, "fd_fdstat_get")) return hostFdFdstatGet(rt, args);
        if (std.mem.eql(u8, n, "fd_fdstat_set_flags")) return hostFdFdstatSetFlags(rt, args);
        if (std.mem.eql(u8, n, "fd_filestat_get")) return hostFdFilestatGet(rt, args);
        if (std.mem.eql(u8, n, "fd_filestat_set_size")) return hostFdFilestatSetSize(rt, args);
        if (std.mem.eql(u8, n, "fd_filestat_set_times")) return hostFdFilestatSetTimes(rt, args);
        if (std.mem.eql(u8, n, "fd_prestat_get")) return hostFdPrestatGet(rt, args);
        if (std.mem.eql(u8, n, "fd_prestat_dir_name")) return hostFdPrestatDirName(rt, args);
        if (std.mem.eql(u8, n, "fd_readdir")) return hostFdReaddir(rt, args);
        if (std.mem.eql(u8, n, "path_open")) return hostPathOpen(rt, args);
        if (std.mem.eql(u8, n, "path_filestat_get")) return hostPathFilestatGet(rt, args);
        if (std.mem.eql(u8, n, "path_create_directory")) return hostPathCreateDirectory(rt, args);
        if (std.mem.eql(u8, n, "path_remove_directory")) return hostPathRemoveDirectory(rt, args);
        if (std.mem.eql(u8, n, "path_unlink_file")) return hostPathUnlinkFile(rt, args);
        if (std.mem.eql(u8, n, "path_rename")) return hostPathRename(rt, args);
        if (std.mem.eql(u8, n, "path_symlink")) return hostPathSymlink(rt, args);
        if (std.mem.eql(u8, n, "path_readlink")) return hostPathReadlink(rt, args);
        if (std.mem.eql(u8, n, "fd_fdstat_set_rights") or std.mem.eql(u8, n, "fd_advise") or
            std.mem.eql(u8, n, "fd_allocate") or std.mem.eql(u8, n, "sched_yield"))
            return hostWasiSimple(args);
        if (std.mem.eql(u8, n, "random_get")) return hostRandomGet(rt, args);
        if (std.mem.eql(u8, n, "proc_exit")) return hostProcExit(rt, args);
        if (std.mem.eql(u8, n, "args_sizes_get")) return hostArgsSizesGet(rt, args);
        if (std.mem.eql(u8, n, "args_get")) return hostArgsGet(rt, args);
        if (std.mem.eql(u8, n, "environ_sizes_get")) return hostEnvironSizesGet(rt, args);
        if (std.mem.eql(u8, n, "environ_get")) return hostEnvironGet(rt, args);
        if (std.mem.eql(u8, n, "clock_res_get")) return hostClockResGet(rt, args);
        if (std.mem.eql(u8, n, "clock_time_get")) return hostClockTimeGet(rt, args);
        // Known-but-unimplemented WASI entry points return ENOSYS instead of
        // trapping so modules can degrade gracefully.
        return .{ .i32 = WASI_ENOSYS };
    }
    @import("std").debug.print("UNSUPPORTED_IMPORT: {s}.{s} (registered={d})\n", .{imp.module, imp.name, rt.host_funcs.items.len});
    for (rt.host_funcs.items, 0..) |h, hi| {
        if (hi < 6) @import("std").debug.print("  reg[{d}]: {s}.{s}\n", .{hi, h.module, h.name});
    }
    return error.UnsupportedImport;
}
fn callHostDbg(rt: *Runtime, func_idx: usize, args: []const Value) !Value {
    _ = rt; _ = func_idx; _ = args;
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
    if (frame.value_stack.items.len < n) return error.StackUnderflow;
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

// Saturating truncation: NaN -> 0, out-of-range clamps to min/max.
fn satF32ToI32(v: f32) i32 {
    if (std.math.isNan(v)) return 0;
    if (v <= -2147483648.0) return -2147483648;
    if (v >= 2147483647.0) return 2147483647;
    return @intFromFloat(v);
}
fn satF32ToU32(v: f32) u32 {
    if (std.math.isNan(v)) return 0;
    if (v <= 0.0) return 0;
    if (v >= 4294967295.0) return 4294967295;
    return @intFromFloat(v);
}
fn satF64ToI32(v: f64) i32 {
    if (std.math.isNan(v)) return 0;
    if (v <= -2147483648.0) return -2147483648;
    if (v >= 2147483647.0) return 2147483647;
    return @intFromFloat(v);
}
fn satF64ToU32(v: f64) u32 {
    if (std.math.isNan(v)) return 0;
    if (v <= 0.0) return 0;
    if (v >= 4294967295.0) return 4294967295;
    return @intFromFloat(v);
}
fn satF32ToI64(v: f32) i64 {
    if (std.math.isNan(v)) return 0;
    if (v <= -9223372036854775808.0) return -9223372036854775808;
    if (v >= 9223372036854775807.0) return 9223372036854775807;
    return @intFromFloat(v);
}
fn satF32ToU64(v: f32) u64 {
    if (std.math.isNan(v)) return 0;
    if (v <= 0.0) return 0;
    if (v >= 18446744073709551615.0) return 18446744073709551615;
    return @intFromFloat(v);
}
fn satF64ToI64(v: f64) i64 {
    if (std.math.isNan(v)) return 0;
    if (v <= -9223372036854775808.0) return -9223372036854775808;
    if (v >= 9223372036854775807.0) return 9223372036854775807;
    return @intFromFloat(v);
}
fn satF64ToU64(v: f64) u64 {
    if (std.math.isNan(v)) return 0;
    if (v <= 0.0) return 0;
    if (v >= 18446744073709551615.0) return 18446744073709551615;
    return @intFromFloat(v);
}

/// Grow linear memory by `delta` pages; returns previous page count or -1.
/// Enforces the module's declared maximum (50) and the 4 GiB / 65536 page cap.
fn growMemory(rt: *Runtime, delta: u32) !i32 {
    const allocator = rt.allocator;
    const old_pages: u32 = @intCast(rt.memory.len / PAGE_SIZE);
    const new_pages = @as(u64, old_pages) + @as(u64, delta);
    if (new_pages > 0x10000) return -1;
    if (rt.mod.memories.items.len > 0) {
        if (rt.mod.memories.items[0].max) |mx| {
            if (new_pages > mx) return -1;
        }
    }
    const new_bytes = @as(usize, @intCast(new_pages)) * PAGE_SIZE;
    if (new_bytes <= rt.memory_cap) {
        // Grow in place: the buffer pointer stays put, so any live JS view
        // over the wasm memory remains valid (no use-after-free).
        rt.memory.len = new_bytes;
        return @intCast(old_pages);
    }
    const old = rt.memory;
    const new_mem = allocator.alloc(u8, new_bytes) catch return -1;
    @memset(new_mem, 0);
    @memcpy(new_mem[0..old.len], old);
    allocator.free(old);
    rt.memory = new_mem;
    rt.memory_cap = new_mem.len;
    return @intCast(old_pages);
}

fn funcTypesEqual(a: FuncType, b: FuncType) bool {
    if (a.params.len != b.params.len or a.results.len != b.results.len) return false;
    for (a.params, b.params) |x, y| {
        if (x != y) return false;
    }
    for (a.results, b.results) |x, y| {
        if (x != y) return false;
    }
    return true;
}

fn execStep(rt: *Runtime) !void {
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
                // callHost may re-enter wasm (host imports can call back into
                // the runtime), which can reallocate rt.call_stack and leave
                // `frame` dangling: re-fetch it before touching the stack.
                const caller = &rt.call_stack.items[rt.call_stack.items.len - 1];
                if (ft.results.len > 0) try caller.pushValue(res);
            } else {
                try pushWasmFrame(rt, fi, args[0..np]);
            }
        },
        .call_indirect => |ci| {
            const elem = try frame.popValue(); // element index
            const elem_idx: usize = @as(u32, @bitCast(elem.i32));
            if (ci.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const tbl = rt.tables.items[ci.table_idx];
            if (elem_idx >= tbl.len) return error.OutOfBounds;
            const refv = tbl[elem_idx].ref;
            if (refv == 0xFFFFFFFF) return error.UninitializedTable;
            const target_fi: usize = refv;
            // Type check is structural (spec): identical signatures match
            // even when declared as distinct type-section entries.
            const target_tindex = rt.mod.funcTypeIndex(target_fi);
            if (target_tindex >= rt.mod.types.items.len or ci.type_idx >= rt.mod.types.items.len)
                return error.IndirectTypeMismatch;
            const ft_target = rt.mod.types.items[target_tindex];
            const ft_expected = rt.mod.types.items[ci.type_idx];
            if (!funcTypesEqual(ft_expected, ft_target)) return error.IndirectTypeMismatch;
            const ft = ft_target;
            const np = ft.params.len;
            var args: [64]Value = undefined;
            if (np > args.len) return error.TooManyParams;
            var i: usize = 0;
            while (i < np) : (i += 1) args[np - 1 - i] = try frame.popValue();
            if (target_fi < rt.mod.imported_funcs.items.len) {
                const res = try callHost(rt, target_fi, args[0..np]);
                // callHost may re-enter wasm and reallocate rt.call_stack:
                // re-fetch the caller frame before pushing the result.
                const caller = &rt.call_stack.items[rt.call_stack.items.len - 1];
                if (ft.results.len > 0) try caller.pushValue(res);
            } else {
                try pushWasmFrame(rt, target_fi, args[0..np]);
            }
        },
        .simd => |si| try execSimd(rt, frame, si),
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
            try frame.pushValue(.{ .i32 = try growMemory(rt, delta) });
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

        // ---- saturating truncation ----
        .i32_trunc_sat_f32_s => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = satF32ToI32(a) });
        },
        .i32_trunc_sat_f32_u => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i32 = @bitCast(satF32ToU32(a)) });
        },
        .i32_trunc_sat_f64_s => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = satF64ToI32(a) });
        },
        .i32_trunc_sat_f64_u => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i32 = @bitCast(satF64ToU32(a)) });
        },
        .i64_trunc_sat_f32_s => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i64 = satF32ToI64(a) });
        },
        .i64_trunc_sat_f32_u => {
            const a = (try frame.popValue()).f32;
            try frame.pushValue(.{ .i64 = @bitCast(satF32ToU64(a)) });
        },
        .i64_trunc_sat_f64_s => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i64 = satF64ToI64(a) });
        },
        .i64_trunc_sat_f64_u => {
            const a = (try frame.popValue()).f64;
            try frame.pushValue(.{ .i64 = @bitCast(satF64ToU64(a)) });
        },

        // ---- bulk memory ----
        .memory_init => |mi| {
            const n = (try frame.popValue()).i32;
            const s = (try frame.popValue()).i32;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const s_us: usize = @as(u32, @bitCast(s));
            const d_us: usize = @as(u32, @bitCast(d));
            if (mi.data_idx >= rt.mod.data.items.len) return error.BadDataIndex;
            const dropped = rt.dropped_data.items[mi.data_idx];
            const seg_len: usize = if (dropped) 0 else rt.mod.data.items[mi.data_idx].data.len;
            if (s_us + n_us > seg_len) return error.OutOfBounds;
            if (d_us + n_us > rt.memory.len) return error.OutOfBounds;
            if (!dropped and n_us > 0) {
                const seg = rt.mod.data.items[mi.data_idx];
                @memcpy(rt.memory[d_us .. d_us + n_us], seg.data[s_us .. s_us + n_us]);
            }
        },
        .data_drop => |di| {
            if (di < rt.dropped_data.items.len) rt.dropped_data.items[di] = true;
        },
        .memory_copy => |_| {
            const n = (try frame.popValue()).i32;
            const s = (try frame.popValue()).i32;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const s_us: usize = @as(u32, @bitCast(s));
            const d_us: usize = @as(u32, @bitCast(d));
            if (s_us + n_us > rt.memory.len) return error.OutOfBounds;
            if (d_us + n_us > rt.memory.len) return error.OutOfBounds;
            if (n_us > 0) {
                if (d_us <= s_us) {
                    std.mem.copyForwards(u8, rt.memory[d_us .. d_us + n_us], rt.memory[s_us .. s_us + n_us]);
                } else {
                    std.mem.copyBackwards(u8, rt.memory[d_us .. d_us + n_us], rt.memory[s_us .. s_us + n_us]);
                }
            }
        },
        .memory_fill => |_| {
            const n = (try frame.popValue()).i32;
            const val = (try frame.popValue()).i32;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const d_us: usize = @as(u32, @bitCast(d));
            if (d_us + n_us > rt.memory.len) return error.OutOfBounds;
            @memset(rt.memory[d_us .. d_us + n_us], @as(u8, @truncate(@as(u32, @bitCast(val)))));
        },
        .table_init => |ti| {
            const n = (try frame.popValue()).i32;
            const s = (try frame.popValue()).i32;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const s_us: usize = @as(u32, @bitCast(s));
            const d_us: usize = @as(u32, @bitCast(d));
            if (ti.elem_idx >= rt.mod.elems.items.len) return error.BadElemIndex;
            if (ti.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const dropped = rt.dropped_elems.items[ti.elem_idx];
            const seg_len: usize = if (dropped) 0 else rt.mod.elems.items[ti.elem_idx].func_indices.len;
            if (s_us + n_us > seg_len) return error.OutOfBounds;
            const tbl = rt.tables.items[ti.table_idx];
            if (d_us + n_us > tbl.len) return error.OutOfBounds;
            if (!dropped) {
                const seg = rt.mod.elems.items[ti.elem_idx];
                var k: usize = 0;
                while (k < n_us) : (k += 1) tbl[d_us + k] = .{ .ref = seg.func_indices[s_us + k] };
            }
        },
        .elem_drop => |ei| {
            if (ei < rt.dropped_elems.items.len) rt.dropped_elems.items[ei] = true;
        },
        .table_copy => |tc| {
            const n = (try frame.popValue()).i32;
            const s = (try frame.popValue()).i32;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const s_us: usize = @as(u32, @bitCast(s));
            const d_us: usize = @as(u32, @bitCast(d));
            if (tc.dst >= rt.tables.items.len or tc.src >= rt.tables.items.len) return error.BadTableIndex;
            const dtbl = rt.tables.items[tc.dst];
            const stbl = rt.tables.items[tc.src];
            if (s_us + n_us > stbl.len) return error.OutOfBounds;
            if (d_us + n_us > dtbl.len) return error.OutOfBounds;
            if (n_us > 0) {
                if (d_us <= s_us) {
                    std.mem.copyForwards(Value, dtbl[d_us .. d_us + n_us], stbl[s_us .. s_us + n_us]);
                } else {
                    std.mem.copyBackwards(Value, dtbl[d_us .. d_us + n_us], stbl[s_us .. s_us + n_us]);
                }
            }
        },
        .table_grow => |tg| {
            const n = (try frame.popValue()).i32;
            const init = (try frame.popValue()).ref;
            if (tg.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const old = rt.tables.items[tg.table_idx];
            const n_us: usize = @as(u32, @bitCast(n));
            const limit: usize = if (rt.mod.tables.items[tg.table_idx].limits.max) |mx| mx else std.math.maxInt(usize);
            if (old.len + n_us > limit) {
                try frame.pushValue(.{ .i32 = -1 });
                return;
            }
            const newtbl = try rt.allocator.alloc(Value, old.len + n_us);
            @memcpy(newtbl[0..old.len], old);
            var k: usize = 0;
            while (k < n_us) : (k += 1) newtbl[old.len + k] = .{ .ref = init };
            rt.allocator.free(old);
            rt.tables.items[tg.table_idx] = newtbl;
            try frame.pushValue(.{ .i32 = @intCast(old.len) });
        },
        .table_size => |ts| {
            if (ts.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            try frame.pushValue(.{ .i32 = @intCast(rt.tables.items[ts.table_idx].len) });
        },
        .table_fill => |tf| {
            const n = (try frame.popValue()).i32;
            const val = (try frame.popValue()).ref;
            const d = (try frame.popValue()).i32;
            const n_us: usize = @as(u32, @bitCast(n));
            const d_us: usize = @as(u32, @bitCast(d));
            if (tf.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const tbl = rt.tables.items[tf.table_idx];
            if (d_us + n_us > tbl.len) return error.OutOfBounds;
            var k: usize = 0;
            while (k < n_us) : (k += 1) tbl[d_us + k] = .{ .ref = val };
        },

        // ---- reference types ----
        .ref_null => try frame.pushValue(.{ .ref = 0xFFFFFFFF }),
        .ref_is_null => {
            const a = (try frame.popValue()).ref;
            try frame.pushValue(.{ .i32 = if (a == 0xFFFFFFFF) 1 else 0 });
        },
        .ref_func => |fi| try frame.pushValue(.{ .ref = fi }),
        .ref_eq => {
            const b = (try frame.popValue()).ref;
            const a = (try frame.popValue()).ref;
            try frame.pushValue(.{ .i32 = if (a == b) 1 else 0 });
        },

        // ---- table access ----
        .table_get => |tg| {
            if (tg.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const tbl = rt.tables.items[tg.table_idx];
            const i = (try frame.popValue()).i32;
            const i_us: usize = @as(u32, @bitCast(i));
            if (i_us >= tbl.len) return error.OutOfBounds;
            try frame.pushValue(tbl[i_us]);
        },
        .table_set => |ts| {
            if (ts.table_idx >= rt.tables.items.len) return error.BadTableIndex;
            const v = (try frame.popValue()).ref;
            const i = (try frame.popValue()).i32;
            const i_us: usize = @as(u32, @bitCast(i));
            const tbl = rt.tables.items[ts.table_idx];
            if (i_us >= tbl.len) return error.OutOfBounds;
            tbl[i_us] = .{ .ref = v };
        },
    }
}

// ---------------------------------------------------------------------------
// SIMD (v128) helpers and interpreter
// ---------------------------------------------------------------------------

fn vBytes(v: u128) [16]u8 {
    return @bitCast(v);
}
fn vFrom(b: [16]u8) u128 {
    return @bitCast(b);
}
fn laneGet(comptime U: type, b: *const [16]u8, idx: usize) U {
    const N = @sizeOf(U);
    var tmp: [N]u8 = undefined;
    @memcpy(tmp[0..N], b[idx * N ..][0..N]);
    return std.mem.readInt(U, &tmp, .little);
}
fn laneSet(comptime U: type, b: *[16]u8, idx: usize, val: U) void {
    const N = @sizeOf(U);
    var tmp: [N]u8 = undefined;
    std.mem.writeInt(U, &tmp, val, .little);
    @memcpy(b[idx * N ..][0..N], tmp[0..N]);
}
fn popV(frame: *CallFrame) !u128 {
    return (try frame.popValue()).v128;
}
fn pushV(frame: *CallFrame, b: [16]u8) !void {
    try frame.pushValue(.{ .v128 = vFrom(b) });
}

const IntCmp = enum { eq, ne, lt_s, lt_u, gt_s, gt_u, le_s, le_u, ge_s, ge_u };
const FloatCmp = enum { eq, ne, lt, gt, le, ge };
const IntBin = enum { add, sub, mul, add_sat_s, add_sat_u, sub_sat_s, sub_sat_u, min_s, min_u, max_s, max_u };
const IntUn = enum { abs, neg };
const ShiftKind = enum { shl, shr_s, shr_u };
const FloatUn = enum { abs, neg, sqrt, ceil, floor, trunc, nearest };
const FloatBin = enum { add, sub, mul, div, min, max, pmin, pmax };

fn intCmpFromIdx(i: u32) IntCmp {
    return switch (i) {
        0 => .eq,
        1 => .ne,
        2 => .lt_s,
        3 => .lt_u,
        4 => .gt_s,
        5 => .gt_u,
        6 => .le_s,
        7 => .le_u,
        8 => .ge_s,
        else => .ge_u,
    };
}
fn int64CmpFromIdx(i: u32) IntCmp {
    return switch (i) {
        0 => .eq,
        1 => .ne,
        2 => .lt_s,
        3 => .gt_s,
        4 => .le_s,
        else => .ge_s,
    };
}
fn floatCmpFromIdx(i: u32) FloatCmp {
    return switch (i) {
        0 => .eq,
        1 => .ne,
        2 => .lt,
        3 => .gt,
        4 => .le,
        else => .ge,
    };
}

fn simdCmpInt(comptime I: type, comptime U: type, comptime N: usize, op: IntCmp, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const ua = laneGet(U, &a, k);
        const ub = laneGet(U, &b, k);
        const sa: I = @bitCast(ua);
        const sb: I = @bitCast(ub);
        const res = switch (op) {
            .eq => ua == ub,
            .ne => ua != ub,
            .lt_s => sa < sb,
            .lt_u => ua < ub,
            .gt_s => sa > sb,
            .gt_u => ua > ub,
            .le_s => sa <= sb,
            .le_u => ua <= ub,
            .ge_s => sa >= sb,
            .ge_u => ua >= ub,
        };
        laneSet(U, &out, k, if (res) std.math.maxInt(U) else 0);
    }
    return out;
}

fn simdCmpF32(op: FloatCmp, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 4) : (k += 1) {
        const fa: f32 = @bitCast(laneGet(u32, &a, k));
        const fb: f32 = @bitCast(laneGet(u32, &b, k));
        const res = switch (op) {
            .eq => fa == fb,
            .ne => fa != fb,
            .lt => fa < fb,
            .gt => fa > fb,
            .le => fa <= fb,
            .ge => fa >= fb,
        };
        laneSet(u32, &out, k, if (res) 0xffffffff else 0);
    }
    return out;
}

fn simdCmpF64(op: FloatCmp, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 2) : (k += 1) {
        const fa: f64 = @bitCast(laneGet(u64, &a, k));
        const fb: f64 = @bitCast(laneGet(u64, &b, k));
        const res = switch (op) {
            .eq => fa == fb,
            .ne => fa != fb,
            .lt => fa < fb,
            .gt => fa > fb,
            .le => fa <= fb,
            .ge => fa >= fb,
        };
        laneSet(u64, &out, k, if (res) 0xffffffffffffffff else 0);
    }
    return out;
}

fn simdIntBin(comptime I: type, comptime U: type, comptime N: usize, kind: IntBin, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const ua = laneGet(U, &a, k);
        const ub = laneGet(U, &b, k);
        const sa: I = @bitCast(ua);
        const sb: I = @bitCast(ub);
        const r: U = switch (kind) {
            .add => ua +% ub,
            .sub => ua -% ub,
            .mul => ua *% ub,
            .add_sat_s => @bitCast(sa +| sb),
            .add_sat_u => ua +| ub,
            .sub_sat_s => @bitCast(sa -| sb),
            .sub_sat_u => ua -| ub,
            .min_s => @bitCast(@min(sa, sb)),
            .min_u => @min(ua, ub),
            .max_s => @bitCast(@max(sa, sb)),
            .max_u => @max(ua, ub),
        };
        laneSet(U, &out, k, r);
    }
    return out;
}

fn simdIntUnary(comptime I: type, comptime U: type, comptime N: usize, kind: IntUn, a: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const ua = laneGet(U, &a, k);
        const sa: I = @bitCast(ua);
        const r: U = switch (kind) {
            .abs => if (sa < 0) @as(U, 0) -% ua else ua,
            .neg => @as(U, 0) -% ua,
        };
        laneSet(U, &out, k, r);
    }
    return out;
}

fn simdShift(comptime I: type, comptime U: type, comptime N: usize, kind: ShiftKind, shift: u32, a: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    const bits: u32 = @bitSizeOf(U);
    const amt: std.math.Log2Int(U) = @intCast(shift % bits);
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const ua = laneGet(U, &a, k);
        const sa: I = @bitCast(ua);
        const r: U = switch (kind) {
            .shl => ua << amt,
            .shr_u => ua >> amt,
            .shr_s => @bitCast(sa >> amt),
        };
        laneSet(U, &out, k, r);
    }
    return out;
}

fn simdBitmask(comptime U: type, comptime N: usize, a: [16]u8) i32 {
    var mask: u32 = 0;
    const top_bit: u32 = @bitSizeOf(U) - 1;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const v = laneGet(U, &a, k);
        if ((v >> @intCast(top_bit)) != 0) mask |= @as(u32, 1) << @intCast(k);
    }
    return @bitCast(mask);
}

fn simdAllTrue(comptime U: type, comptime N: usize, a: [16]u8) i32 {
    var k: usize = 0;
    while (k < N) : (k += 1) {
        if (laneGet(U, &a, k) == 0) return 0;
    }
    return 1;
}

fn simdF32Unary(kind: FloatUn, a: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 4) : (k += 1) {
        const x: f32 = @bitCast(laneGet(u32, &a, k));
        const r: f32 = switch (kind) {
            .abs => @abs(x),
            .neg => -x,
            .sqrt => @sqrt(x),
            .ceil => @ceil(x),
            .floor => @floor(x),
            .trunc => @trunc(x),
            .nearest => fNearestF32(x),
        };
        laneSet(u32, &out, k, @bitCast(r));
    }
    return out;
}

fn simdF64Unary(kind: FloatUn, a: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 2) : (k += 1) {
        const x: f64 = @bitCast(laneGet(u64, &a, k));
        const r: f64 = switch (kind) {
            .abs => @abs(x),
            .neg => -x,
            .sqrt => @sqrt(x),
            .ceil => @ceil(x),
            .floor => @floor(x),
            .trunc => @trunc(x),
            .nearest => fNearestF64(x),
        };
        laneSet(u64, &out, k, @bitCast(r));
    }
    return out;
}

fn simdF32Bin(kind: FloatBin, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 4) : (k += 1) {
        const fa: f32 = @bitCast(laneGet(u32, &a, k));
        const fb: f32 = @bitCast(laneGet(u32, &b, k));
        const r: f32 = switch (kind) {
            .add => fa + fb,
            .sub => fa - fb,
            .mul => fa * fb,
            .div => fa / fb,
            .min => fMinF32(fa, fb),
            .max => fMaxF32(fa, fb),
            .pmin => if (fb < fa) fb else fa,
            .pmax => if (fa < fb) fb else fa,
        };
        laneSet(u32, &out, k, @bitCast(r));
    }
    return out;
}

fn simdF64Bin(kind: FloatBin, a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 2) : (k += 1) {
        const fa: f64 = @bitCast(laneGet(u64, &a, k));
        const fb: f64 = @bitCast(laneGet(u64, &b, k));
        const r: f64 = switch (kind) {
            .add => fa + fb,
            .sub => fa - fb,
            .mul => fa * fb,
            .div => fa / fb,
            .min => fMinF64(fa, fb),
            .max => fMaxF64(fa, fb),
            .pmin => if (fb < fa) fb else fa,
            .pmax => if (fa < fb) fb else fa,
        };
        laneSet(u64, &out, k, @bitCast(r));
    }
    return out;
}

fn simdExtend(a: [16]u8, comptime SrcI: type, comptime SrcU: type, comptime DstI: type, comptime DstU: type, comptime N: usize, comptime signed_ext: bool, comptime high: bool) [16]u8 {
    var out: [16]u8 = undefined;
    const base: usize = if (high) N else 0;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const su = laneGet(SrcU, &a, base + k);
        const di: DstI = if (signed_ext) @as(DstI, @as(SrcI, @bitCast(su))) else @as(DstI, @intCast(su));
        laneSet(DstU, &out, k, @bitCast(di));
    }
    return out;
}

fn simdExtMul(a: [16]u8, b: [16]u8, comptime SrcI: type, comptime SrcU: type, comptime DstI: type, comptime DstU: type, comptime N: usize, comptime signed_ext: bool, comptime high: bool) [16]u8 {
    var out: [16]u8 = undefined;
    const base: usize = if (high) N else 0;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const sua = laneGet(SrcU, &a, base + k);
        const sub = laneGet(SrcU, &b, base + k);
        const ea: DstI = if (signed_ext) @as(DstI, @as(SrcI, @bitCast(sua))) else @as(DstI, @intCast(sua));
        const eb: DstI = if (signed_ext) @as(DstI, @as(SrcI, @bitCast(sub))) else @as(DstI, @intCast(sub));
        const prod: DstU = @bitCast(ea * eb);
        laneSet(DstU, &out, k, prod);
    }
    return out;
}

fn simdExtAddPairwise(a: [16]u8, comptime SrcI: type, comptime SrcU: type, comptime DstI: type, comptime DstU: type, comptime N: usize, comptime signed_ext: bool) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < N) : (k += 1) {
        const su0 = laneGet(SrcU, &a, 2 * k);
        const su1 = laneGet(SrcU, &a, 2 * k + 1);
        const e0: DstI = if (signed_ext) @as(DstI, @as(SrcI, @bitCast(su0))) else @as(DstI, @intCast(su0));
        const e1: DstI = if (signed_ext) @as(DstI, @as(SrcI, @bitCast(su1))) else @as(DstI, @intCast(su1));
        const sum = e0 + e1;
        laneSet(DstU, &out, k, @bitCast(sum));
    }
    return out;
}

fn simdNarrow(a: [16]u8, b: [16]u8, comptime SrcI: type, comptime SrcU: type, comptime DstI: type, comptime DstU: type, comptime signed_out: bool) [16]u8 {
    const src_n = 16 / @sizeOf(SrcI);
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < src_n) : (k += 1) {
        const va: SrcI = @bitCast(laneGet(SrcU, &a, k));
        const vb: SrcI = @bitCast(laneGet(SrcU, &b, k));
        var ra: DstU = undefined;
        var rb: DstU = undefined;
        if (signed_out) {
            const minv: SrcI = @as(SrcI, std.math.minInt(DstI));
            const maxv: SrcI = @as(SrcI, std.math.maxInt(DstI));
            const ca: DstI = if (va < minv) std.math.minInt(DstI) else if (va > maxv) std.math.maxInt(DstI) else @intCast(va);
            const cb: DstI = if (vb < minv) std.math.minInt(DstI) else if (vb > maxv) std.math.maxInt(DstI) else @intCast(vb);
            ra = @bitCast(ca);
            rb = @bitCast(cb);
        } else {
            const maxv: SrcI = @intCast(std.math.maxInt(DstU));
            const ca: DstU = if (va < 0) 0 else if (va > maxv) std.math.maxInt(DstU) else @intCast(va);
            const cb: DstU = if (vb < 0) 0 else if (vb > maxv) std.math.maxInt(DstU) else @intCast(vb);
            ra = ca;
            rb = cb;
        }
        laneSet(DstU, &out, k, ra);
        laneSet(DstU, &out, src_n + k, rb);
    }
    return out;
}

fn simdQ15Mulr(a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 8) : (k += 1) {
        const sa: i16 = @bitCast(laneGet(u16, &a, k));
        const sb: i16 = @bitCast(laneGet(u16, &b, k));
        const prod: i32 = @as(i32, sa) * @as(i32, sb) + 0x4000;
        const shifted: i32 = prod >> 15;
        const sat: i16 = if (shifted > 32767) 32767 else if (shifted < -32768) -32768 else @intCast(shifted);
        laneSet(u16, &out, k, @bitCast(sat));
    }
    return out;
}

fn simdDotI16(a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 4) : (k += 1) {
        const a0: i16 = @bitCast(laneGet(u16, &a, 2 * k));
        const a1: i16 = @bitCast(laneGet(u16, &a, 2 * k + 1));
        const b0: i16 = @bitCast(laneGet(u16, &b, 2 * k));
        const b1: i16 = @bitCast(laneGet(u16, &b, 2 * k + 1));
        const sum: i32 = (@as(i32, a0) * @as(i32, b0)) +% (@as(i32, a1) * @as(i32, b1));
        laneSet(u32, &out, k, @bitCast(sum));
    }
    return out;
}

fn simdRelaxedDotI8I7(a: [16]u8, b: [16]u8) [16]u8 {
    var out: [16]u8 = undefined;
    var k: usize = 0;
    while (k < 8) : (k += 1) {
        const a0: i16 = @as(i8, @bitCast(a[2 * k]));
        const a1: i16 = @as(i8, @bitCast(a[2 * k + 1]));
        const b0: i16 = @as(i16, b[2 * k] & 0x7F);
        const b1: i16 = @as(i16, b[2 * k + 1] & 0x7F);
        const sum: i16 = a0 * b0 + a1 * b1;
        laneSet(u16, &out, k, @bitCast(sum));
    }
    return out;
}

fn bf16ToF32(bits: u16) f32 {
    return @bitCast(@as(u32, bits) << 16);
}

fn satI32FromF32(x: f32) i32 {
    if (std.math.isNan(x)) return 0;
    if (x >= 2147483648.0) return std.math.maxInt(i32);
    if (x < -2147483648.0) return std.math.minInt(i32);
    return @intFromFloat(x);
}
fn satI32FromF64(x: f64) i32 {
    if (std.math.isNan(x)) return 0;
    if (x >= 2147483648.0) return std.math.maxInt(i32);
    if (x < -2147483648.0) return std.math.minInt(i32);
    return @intFromFloat(x);
}
fn satU32FromF32(x: f32) u32 {
    if (std.math.isNan(x)) return 0;
    if (x <= 0.0) return 0;
    if (x >= 4294967296.0) return std.math.maxInt(u32);
    return @intFromFloat(x);
}
fn satU32FromF64(x: f64) u32 {
    if (std.math.isNan(x)) return 0;
    if (x <= 0.0) return 0;
    if (x >= 4294967296.0) return std.math.maxInt(u32);
    return @intFromFloat(x);
}

fn execSimd(rt: *Runtime, frame: *CallFrame, s: SimdInstr) !void {
    const op = s.op;
    switch (op) {
        // ---- loads / stores ----
        0x00 => { // v128.load
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 16);
            var b: [16]u8 = undefined;
            @memcpy(&b, mem);
            try pushV(frame, b);
        },
        0x01, 0x02 => { // load8x8_s/u
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 8);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 8) : (k += 1) {
                if (op == 0x01) {
                    const v: i16 = @as(i8, @bitCast(mem[k]));
                    laneSet(u16, &out, k, @bitCast(v));
                } else {
                    laneSet(u16, &out, k, mem[k]);
                }
            }
            try pushV(frame, out);
        },
        0x03, 0x04 => { // load16x4_s/u
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 8);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const raw = @as(u16, mem[2 * k]) | (@as(u16, mem[2 * k + 1]) << 8);
                if (op == 0x03) {
                    const v: i32 = @as(i16, @bitCast(raw));
                    laneSet(u32, &out, k, @bitCast(v));
                } else {
                    laneSet(u32, &out, k, raw);
                }
            }
            try pushV(frame, out);
        },
        0x05, 0x06 => { // load32x2_s/u
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 8);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 2) : (k += 1) {
                const raw: u32 = @as(u32, mem[4 * k]) | (@as(u32, mem[4 * k + 1]) << 8) | (@as(u32, mem[4 * k + 2]) << 16) | (@as(u32, mem[4 * k + 3]) << 24);
                if (op == 0x05) {
                    const v: i64 = @as(i32, @bitCast(raw));
                    laneSet(u64, &out, k, @bitCast(v));
                } else {
                    laneSet(u64, &out, k, raw);
                }
            }
            try pushV(frame, out);
        },
        0x07, 0x08, 0x09, 0x0A => { // loadN_splat
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const len: usize = switch (op) { 0x07 => 1, 0x08 => 2, 0x09 => 4, else => 8 };
            const mem = try rt.readMem(addr, len);
            var out: [16]u8 = undefined;
            var off: usize = 0;
            while (off < 16) : (off += len) {
                @memcpy(out[off .. off + len], mem);
            }
            try pushV(frame, out);
        },
        0x0B => { // v128.store
            const val = try popV(frame);
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 16);
            const b = vBytes(val);
            @memcpy(mem, &b);
        },
        0x5C => { // v128.load32_zero
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 4);
            var out = [_]u8{0} ** 16;
            @memcpy(out[0..4], mem);
            try pushV(frame, out);
        },
        0x5D => { // v128.load64_zero
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const mem = try rt.readMem(addr, 8);
            var out = [_]u8{0} ** 16;
            @memcpy(out[0..8], mem);
            try pushV(frame, out);
        },
        0x54, 0x55, 0x56, 0x57 => { // loadN_lane
            const val = try popV(frame);
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const len: usize = switch (op) { 0x54 => 1, 0x55 => 2, 0x56 => 4, else => 8 };
            if (s.lane >= 16 / len) return error.InvalidLane;
            const mem = try rt.readMem(addr, len);
            var b = vBytes(val);
            const off = @as(usize, s.lane) * len;
            @memcpy(b[off .. off + len], mem);
            try pushV(frame, b);
        },
        0x58, 0x59, 0x5A, 0x5B => { // storeN_lane
            const val = try popV(frame);
            const a = (try frame.popValue()).i32;
            const addr = try effAddr(a, s.memarg.offset);
            const len: usize = switch (op) { 0x58 => 1, 0x59 => 2, 0x5A => 4, else => 8 };
            if (s.lane >= 16 / len) return error.InvalidLane;
            const mem = try rt.readMem(addr, len);
            const b = vBytes(val);
            const off = @as(usize, s.lane) * len;
            @memcpy(mem, b[off .. off + len]);
        },
        0x0C => try pushV(frame, s.imm),
        0x0D => { // i8x16.shuffle
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 16) : (k += 1) {
                const idx = s.imm[k];
                if (idx >= 32) return error.InvalidLane;
                out[k] = if (idx < 16) va[idx] else vb[idx - 16];
            }
            try pushV(frame, out);
        },
        0x0E => { // i8x16.swizzle
            const vbidx = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 16) : (k += 1) {
                const idx = vbidx[k];
                out[k] = if (idx < 16) va[idx] else 0;
            }
            try pushV(frame, out);
        },
        0x0F => { // i8x16.splat
            const x: u8 = @truncate(@as(u32, @bitCast((try frame.popValue()).i32)));
            var out: [16]u8 = undefined;
            @memset(&out, x);
            try pushV(frame, out);
        },
        0x10 => { // i16x8.splat
            const x: u16 = @truncate(@as(u32, @bitCast((try frame.popValue()).i32)));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 8) : (k += 1) laneSet(u16, &out, k, x);
            try pushV(frame, out);
        },
        0x11 => { // i32x4.splat
            const x: u32 = @bitCast((try frame.popValue()).i32);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) laneSet(u32, &out, k, x);
            try pushV(frame, out);
        },
        0x12 => { // i64x2.splat
            const x: u64 = @bitCast((try frame.popValue()).i64);
            var out: [16]u8 = undefined;
            laneSet(u64, &out, 0, x);
            laneSet(u64, &out, 1, x);
            try pushV(frame, out);
        },
        0x13 => { // f32x4.splat
            const x: u32 = @bitCast((try frame.popValue()).f32);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) laneSet(u32, &out, k, x);
            try pushV(frame, out);
        },
        0x14 => { // f64x2.splat
            const x: u64 = @bitCast((try frame.popValue()).f64);
            var out: [16]u8 = undefined;
            laneSet(u64, &out, 0, x);
            laneSet(u64, &out, 1, x);
            try pushV(frame, out);
        },
        // ---- extract / replace lane ----
        0x15, 0x16 => { // i8x16.extract_lane_s/u
            const b = vBytes(try popV(frame));
            if (s.lane >= 16) return error.InvalidLane;
            if (op == 0x15) {
                const v: i8 = @bitCast(b[s.lane]);
                try frame.pushValue(.{ .i32 = v });
            } else {
                try frame.pushValue(.{ .i32 = b[s.lane] });
            }
        },
        0x17 => { // i8x16.replace_lane
            const val = (try frame.popValue()).i32;
            var b = vBytes(try popV(frame));
            if (s.lane >= 16) return error.InvalidLane;
            b[s.lane] = @truncate(@as(u32, @bitCast(val)));
            try pushV(frame, b);
        },
        0x18, 0x19 => { // i16x8.extract_lane_s/u
            const b = vBytes(try popV(frame));
            if (s.lane >= 8) return error.InvalidLane;
            const raw = laneGet(u16, &b, s.lane);
            if (op == 0x18) {
                const v: i16 = @bitCast(raw);
                try frame.pushValue(.{ .i32 = v });
            } else {
                try frame.pushValue(.{ .i32 = raw });
            }
        },
        0x1A => { // i16x8.replace_lane
            const val = (try frame.popValue()).i32;
            var b = vBytes(try popV(frame));
            if (s.lane >= 8) return error.InvalidLane;
            laneSet(u16, &b, s.lane, @truncate(@as(u32, @bitCast(val))));
            try pushV(frame, b);
        },
        0x1B => { // i32x4.extract_lane
            const b = vBytes(try popV(frame));
            if (s.lane >= 4) return error.InvalidLane;
            try frame.pushValue(.{ .i32 = @bitCast(laneGet(u32, &b, s.lane)) });
        },
        0x1C => { // i32x4.replace_lane
            const val = (try frame.popValue()).i32;
            var b = vBytes(try popV(frame));
            if (s.lane >= 4) return error.InvalidLane;
            laneSet(u32, &b, s.lane, @bitCast(val));
            try pushV(frame, b);
        },
        0x1D => { // i64x2.extract_lane
            const b = vBytes(try popV(frame));
            if (s.lane >= 2) return error.InvalidLane;
            try frame.pushValue(.{ .i64 = @bitCast(laneGet(u64, &b, s.lane)) });
        },
        0x1E => { // i64x2.replace_lane
            const val = (try frame.popValue()).i64;
            var b = vBytes(try popV(frame));
            if (s.lane >= 2) return error.InvalidLane;
            laneSet(u64, &b, s.lane, @bitCast(val));
            try pushV(frame, b);
        },
        0x1F => { // f32x4.extract_lane
            const b = vBytes(try popV(frame));
            if (s.lane >= 4) return error.InvalidLane;
            try frame.pushValue(.{ .f32 = @bitCast(laneGet(u32, &b, s.lane)) });
        },
        0x20 => { // f32x4.replace_lane
            const val = (try frame.popValue()).f32;
            var b = vBytes(try popV(frame));
            if (s.lane >= 4) return error.InvalidLane;
            laneSet(u32, &b, s.lane, @bitCast(val));
            try pushV(frame, b);
        },
        0x21 => { // f64x2.extract_lane
            const b = vBytes(try popV(frame));
            if (s.lane >= 2) return error.InvalidLane;
            try frame.pushValue(.{ .f64 = @bitCast(laneGet(u64, &b, s.lane)) });
        },
        0x22 => { // f64x2.replace_lane
            const val = (try frame.popValue()).f64;
            var b = vBytes(try popV(frame));
            if (s.lane >= 2) return error.InvalidLane;
            laneSet(u64, &b, s.lane, @bitCast(val));
            try pushV(frame, b);
        },
        // ---- comparisons ----
        0x23...0x2C => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpInt(i8, u8, 16, intCmpFromIdx(op - 0x23), a, b));
        },
        0x2D...0x36 => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpInt(i16, u16, 8, intCmpFromIdx(op - 0x2D), a, b));
        },
        0x37...0x40 => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpInt(i32, u32, 4, intCmpFromIdx(op - 0x37), a, b));
        },
        0x41...0x46 => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpF32(floatCmpFromIdx(op - 0x41), a, b));
        },
        0x47...0x4C => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpF64(floatCmpFromIdx(op - 0x47), a, b));
        },
        0xD6...0xDB => {
            const b = vBytes(try popV(frame));
            const a = vBytes(try popV(frame));
            try pushV(frame, simdCmpInt(i64, u64, 2, int64CmpFromIdx(op - 0xD6), a, b));
        },
        // ---- bitwise ----
        0x4D => { // v128.not
            const a = try popV(frame);
            try frame.pushValue(.{ .v128 = ~a });
        },
        0x4E => { // and
            const b = try popV(frame);
            const a = try popV(frame);
            try frame.pushValue(.{ .v128 = a & b });
        },
        0x4F => { // andnot
            const b = try popV(frame);
            const a = try popV(frame);
            try frame.pushValue(.{ .v128 = a & ~b });
        },
        0x50 => { // or
            const b = try popV(frame);
            const a = try popV(frame);
            try frame.pushValue(.{ .v128 = a | b });
        },
        0x51 => { // xor
            const b = try popV(frame);
            const a = try popV(frame);
            try frame.pushValue(.{ .v128 = a ^ b });
        },
        0x52 => { // bitselect
            const c = try popV(frame);
            const vb = try popV(frame);
            const va = try popV(frame);
            try frame.pushValue(.{ .v128 = (va & c) | (vb & ~c) });
        },
        0x53 => { // any_true
            const a = try popV(frame);
            try frame.pushValue(.{ .i32 = if (a != 0) 1 else 0 });
        },
        0x5E => { // f32x4.demote_f64x2_zero
            const b = vBytes(try popV(frame));
            var out = [_]u8{0} ** 16;
            const f0: f64 = @bitCast(laneGet(u64, &b, 0));
            const f1: f64 = @bitCast(laneGet(u64, &b, 1));
            laneSet(u32, &out, 0, @bitCast(@as(f32, @floatCast(f0))));
            laneSet(u32, &out, 1, @bitCast(@as(f32, @floatCast(f1))));
            try pushV(frame, out);
        },
        0x5F => { // f64x2.promote_low_f32x4
            const b = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            const f0: f32 = @bitCast(laneGet(u32, &b, 0));
            const f1: f32 = @bitCast(laneGet(u32, &b, 1));
            laneSet(u64, &out, 0, @bitCast(@as(f64, f0)));
            laneSet(u64, &out, 1, @bitCast(@as(f64, f1)));
            try pushV(frame, out);
        },
        // ---- unary integer ----
        0x60 => try pushV(frame, simdIntUnary(i8, u8, 16, .abs, vBytes(try popV(frame)))),
        0x61 => try pushV(frame, simdIntUnary(i8, u8, 16, .neg, vBytes(try popV(frame)))),
        0x62 => { // i8x16.popcnt
            const b = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 16) : (k += 1) out[k] = @popCount(b[k]);
            try pushV(frame, out);
        },
        0x63 => try frame.pushValue(.{ .i32 = simdAllTrue(u8, 16, vBytes(try popV(frame))) }),
        0x64 => try frame.pushValue(.{ .i32 = simdBitmask(u8, 16, vBytes(try popV(frame))) }),
        0x65 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdNarrow(va, vb, i16, u16, i8, u8, true));
        },
        0x66 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdNarrow(va, vb, i16, u16, i8, u8, false));
        },
        0x67...0x6A => try pushV(frame, simdF32Unary(switch (op) {
            0x67 => .ceil,
            0x68 => .floor,
            0x69 => .trunc,
            else => .nearest,
        }, vBytes(try popV(frame)))),
        0x74, 0x75, 0x7A, 0x94 => try pushV(frame, simdF64Unary(switch (op) {
            0x75 => .floor,
            0x7A => .trunc,
            0x94 => .nearest,
            else => .ceil,
        }, vBytes(try popV(frame)))),
        0x80 => try pushV(frame, simdIntUnary(i16, u16, 8, .abs, vBytes(try popV(frame)))),
        0x81 => try pushV(frame, simdIntUnary(i16, u16, 8, .neg, vBytes(try popV(frame)))),
        0x82 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdQ15Mulr(va, vb));
        },
        0x83 => try frame.pushValue(.{ .i32 = simdAllTrue(u16, 8, vBytes(try popV(frame))) }),
        0x84 => try frame.pushValue(.{ .i32 = simdBitmask(u16, 8, vBytes(try popV(frame))) }),
        0x85 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdNarrow(va, vb, i32, u32, i16, u16, true));
        },
        0x86 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdNarrow(va, vb, i32, u32, i16, u16, false));
        },
        0xA0 => try pushV(frame, simdIntUnary(i32, u32, 4, .abs, vBytes(try popV(frame)))),
        0xA1 => try pushV(frame, simdIntUnary(i32, u32, 4, .neg, vBytes(try popV(frame)))),
        0xA3 => try frame.pushValue(.{ .i32 = simdAllTrue(u32, 4, vBytes(try popV(frame))) }),
        0xA4 => try frame.pushValue(.{ .i32 = simdBitmask(u32, 4, vBytes(try popV(frame))) }),
        0xC0 => try pushV(frame, simdIntUnary(i64, u64, 2, .abs, vBytes(try popV(frame)))),
        0xC1 => try pushV(frame, simdIntUnary(i64, u64, 2, .neg, vBytes(try popV(frame)))),
        0xC3 => try frame.pushValue(.{ .i32 = simdAllTrue(u64, 2, vBytes(try popV(frame))) }),
        0xC4 => try frame.pushValue(.{ .i32 = simdBitmask(u64, 2, vBytes(try popV(frame))) }),
        // ---- extend ----
        0x87 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i8, u8, i16, u16, 8, true, false)),
        0x88 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i8, u8, i16, u16, 8, true, true)),
        0x89 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i8, u8, i16, u16, 8, false, false)),
        0x8A => try pushV(frame, simdExtend(vBytes(try popV(frame)), i8, u8, i16, u16, 8, false, true)),
        0xA7 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i16, u16, i32, u32, 4, true, false)),
        0xA8 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i16, u16, i32, u32, 4, true, true)),
        0xA9 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i16, u16, i32, u32, 4, false, false)),
        0xAA => try pushV(frame, simdExtend(vBytes(try popV(frame)), i16, u16, i32, u32, 4, false, true)),
        0xC7 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i32, u32, i64, u64, 2, true, false)),
        0xC8 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i32, u32, i64, u64, 2, true, true)),
        0xC9 => try pushV(frame, simdExtend(vBytes(try popV(frame)), i32, u32, i64, u64, 2, false, false)),
        0xCA => try pushV(frame, simdExtend(vBytes(try popV(frame)), i32, u32, i64, u64, 2, false, true)),
        // ---- shifts ----
        0x6B, 0x6C, 0x6D => {
            const sh: u32 = @bitCast((try frame.popValue()).i32);
            const a = vBytes(try popV(frame));
            try pushV(frame, simdShift(i8, u8, 16, switch (op) { 0x6B => .shl, 0x6C => .shr_s, else => .shr_u }, sh, a));
        },
        0x8B, 0x8C, 0x8D => {
            const sh: u32 = @bitCast((try frame.popValue()).i32);
            const a = vBytes(try popV(frame));
            try pushV(frame, simdShift(i16, u16, 8, switch (op) { 0x8B => .shl, 0x8C => .shr_s, else => .shr_u }, sh, a));
        },
        0xAB, 0xAC, 0xAD => {
            const sh: u32 = @bitCast((try frame.popValue()).i32);
            const a = vBytes(try popV(frame));
            try pushV(frame, simdShift(i32, u32, 4, switch (op) { 0xAB => .shl, 0xAC => .shr_s, else => .shr_u }, sh, a));
        },
        0xCB, 0xCC, 0xCD => {
            const sh: u32 = @bitCast((try frame.popValue()).i32);
            const a = vBytes(try popV(frame));
            try pushV(frame, simdShift(i64, u64, 2, switch (op) { 0xCB => .shl, 0xCC => .shr_s, else => .shr_u }, sh, a));
        },
        // ---- add/sub/sat ----
        0x6E => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i8, u8, 16, .add, va, vb));
        },
        0x8E => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i16, u16, 8, .add, va, vb));
        },
        0xAE => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i32, u32, 4, .add, va, vb));
        },
        0xCE => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i64, u64, 2, .add, va, vb));
        },
        0x6F, 0x70, 0x71, 0x72, 0x73, 0x76, 0x77, 0x78, 0x79 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: IntBin = switch (op) {
                0x6F => .add_sat_s,
                0x70 => .add_sat_u,
                0x71 => .sub,
                0x72 => .sub_sat_s,
                0x73 => .sub_sat_u,
                0x76 => .min_s,
                0x77 => .min_u,
                0x78 => .max_s,
                else => .max_u,
            };
            try pushV(frame, simdIntBin(i8, u8, 16, kind, va, vb));
        },
        0x8F, 0x90, 0x91, 0x92, 0x93, 0x96, 0x97, 0x98, 0x99 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: IntBin = switch (op) {
                0x8F => .add_sat_s,
                0x90 => .add_sat_u,
                0x91 => .sub,
                0x92 => .sub_sat_s,
                0x93 => .sub_sat_u,
                0x96 => .min_s,
                0x97 => .min_u,
                0x98 => .max_s,
                else => .max_u,
            };
            try pushV(frame, simdIntBin(i16, u16, 8, kind, va, vb));
        },
        0x95 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i16, u16, 8, .mul, va, vb));
        },
        0x9B => { // i16x8.avgr_u
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 8) : (k += 1) {
                const sum: u32 = @as(u32, laneGet(u16, &va, k)) + @as(u32, laneGet(u16, &vb, k)) + 1;
                laneSet(u16, &out, k, @intCast(sum >> 1));
            }
            try pushV(frame, out);
        },
        0x7B => { // i8x16.avgr_u
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 16) : (k += 1) {
                const sum: u16 = @as(u16, va[k]) + @as(u16, vb[k]) + 1;
                out[k] = @intCast(sum >> 1);
            }
            try pushV(frame, out);
        },
        0xB1 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i32, u32, 4, .sub, va, vb));
        },
        0xB5 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i32, u32, 4, .mul, va, vb));
        },
        0xB6, 0xB7, 0xB8, 0xB9 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: IntBin = switch (op) {
                0xB6 => .min_s,
                0xB7 => .min_u,
                0xB8 => .max_s,
                else => .max_u,
            };
            try pushV(frame, simdIntBin(i32, u32, 4, kind, va, vb));
        },
        0xD1 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i64, u64, 2, .sub, va, vb));
        },
        0xD5 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdIntBin(i64, u64, 2, .mul, va, vb));
        },
        // ---- pairwise extadd ----
        0x7C => try pushV(frame, simdExtAddPairwise(vBytes(try popV(frame)), i8, u8, i16, u16, 8, true)),
        0x7D => try pushV(frame, simdExtAddPairwise(vBytes(try popV(frame)), i8, u8, i16, u16, 8, false)),
        0x7E => try pushV(frame, simdExtAddPairwise(vBytes(try popV(frame)), i16, u16, i32, u32, 4, true)),
        0x7F => try pushV(frame, simdExtAddPairwise(vBytes(try popV(frame)), i16, u16, i32, u32, 4, false)),
        // ---- extmul ----
        0x9C, 0x9D, 0x9E, 0x9F => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, switch (op) {
                0x9C => simdExtMul(va, vb, i8, u8, i16, u16, 8, true, false),
                0x9D => simdExtMul(va, vb, i8, u8, i16, u16, 8, true, true),
                0x9E => simdExtMul(va, vb, i8, u8, i16, u16, 8, false, false),
                else => simdExtMul(va, vb, i8, u8, i16, u16, 8, false, true),
            });
        },
        0xBC, 0xBD, 0xBE, 0xBF => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, switch (op) {
                0xBC => simdExtMul(va, vb, i16, u16, i32, u32, 4, true, false),
                0xBD => simdExtMul(va, vb, i16, u16, i32, u32, 4, true, true),
                0xBE => simdExtMul(va, vb, i16, u16, i32, u32, 4, false, false),
                else => simdExtMul(va, vb, i16, u16, i32, u32, 4, false, true),
            });
        },
        0xDC, 0xDD, 0xDE, 0xDF => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, switch (op) {
                0xDC => simdExtMul(va, vb, i32, u32, i64, u64, 2, true, false),
                0xDD => simdExtMul(va, vb, i32, u32, i64, u64, 2, true, true),
                0xDE => simdExtMul(va, vb, i32, u32, i64, u64, 2, false, false),
                else => simdExtMul(va, vb, i32, u32, i64, u64, 2, false, true),
            });
        },
        0xBA => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdDotI16(va, vb));
        },
        // ---- f32x4 / f64x2 arithmetic ----
        0xE0 => try pushV(frame, simdF32Unary(.abs, vBytes(try popV(frame)))),
        0xE1 => try pushV(frame, simdF32Unary(.neg, vBytes(try popV(frame)))),
        0xE3 => try pushV(frame, simdF32Unary(.sqrt, vBytes(try popV(frame)))),
        0xE4...0xE7 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: FloatBin = switch (op) { 0xE4 => .add, 0xE5 => .sub, 0xE6 => .mul, else => .div };
            try pushV(frame, simdF32Bin(kind, va, vb));
        },
        0xE8, 0xE9, 0xEA, 0xEB => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: FloatBin = switch (op) { 0xE8 => .min, 0xE9 => .max, 0xEA => .pmin, else => .pmax };
            try pushV(frame, simdF32Bin(kind, va, vb));
        },
        0xEC => try pushV(frame, simdF64Unary(.abs, vBytes(try popV(frame)))),
        0xED => try pushV(frame, simdF64Unary(.neg, vBytes(try popV(frame)))),
        0xEF => try pushV(frame, simdF64Unary(.sqrt, vBytes(try popV(frame)))),
        0xF0...0xF3 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: FloatBin = switch (op) { 0xF0 => .add, 0xF1 => .sub, 0xF2 => .mul, else => .div };
            try pushV(frame, simdF64Bin(kind, va, vb));
        },
        0xF4, 0xF5, 0xF6, 0xF7 => {
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const kind: FloatBin = switch (op) { 0xF4 => .min, 0xF5 => .max, 0xF6 => .pmin, else => .pmax };
            try pushV(frame, simdF64Bin(kind, va, vb));
        },
        // ---- conversions ----
        0xF8 => { // i32x4.trunc_sat_f32x4_s
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const x: f32 = @bitCast(laneGet(u32, &a, k));
                laneSet(u32, &out, k, @bitCast(satI32FromF32(x)));
            }
            try pushV(frame, out);
        },
        0xF9 => { // i32x4.trunc_sat_f32x4_u
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const x: f32 = @bitCast(laneGet(u32, &a, k));
                laneSet(u32, &out, k, satU32FromF32(x));
            }
            try pushV(frame, out);
        },
        0xFA => { // f32x4.convert_i32x4_s
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const x: i32 = @bitCast(laneGet(u32, &a, k));
                laneSet(u32, &out, k, @bitCast(@as(f32, @floatFromInt(x))));
            }
            try pushV(frame, out);
        },
        0xFB => { // f32x4.convert_i32x4_u
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const x = laneGet(u32, &a, k);
                laneSet(u32, &out, k, @bitCast(@as(f32, @floatFromInt(x))));
            }
            try pushV(frame, out);
        },
        0xFC, 0xFD => { // i32x4.trunc_sat_f64x2_s/u_zero
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                if (k < 2) {
                    const x: f64 = @bitCast(laneGet(u64, &a, k));
                    if (op == 0xFC) {
                        laneSet(u32, &out, k, @bitCast(satI32FromF64(x)));
                    } else {
                        laneSet(u32, &out, k, satU32FromF64(x));
                    }
                } else {
                    laneSet(u32, &out, k, 0);
                }
            }
            try pushV(frame, out);
        },
        0xFE, 0xFF => { // f64x2.convert_low_i32x4_s/u
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 2) : (k += 1) {
                const raw = laneGet(u32, &a, k);
                const f: f64 = if (op == 0xFE) @floatFromInt(@as(i32, @bitCast(raw))) else @floatFromInt(raw);
                laneSet(u64, &out, k, @bitCast(f));
            }
            try pushV(frame, out);
        },
        // ---- relaxed SIMD (deterministic choices where the spec allows variety) ----
        0x100 => { // i8x16.relaxed_swizzle
            const vbidx = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 16) : (k += 1) {
                const idx = vbidx[k];
                out[k] = if (idx < 16) va[idx] else 0;
            }
            try pushV(frame, out);
        },
        0x101, 0x102 => { // relaxed_trunc_f32x4_s/u (use saturating)
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const x: f32 = @bitCast(laneGet(u32, &a, k));
                if (op == 0x101) {
                    laneSet(u32, &out, k, @bitCast(satI32FromF32(x)));
                } else {
                    laneSet(u32, &out, k, satU32FromF32(x));
                }
            }
            try pushV(frame, out);
        },
        0x103, 0x104 => { // relaxed_trunc_f64x2_s/u_zero
            const a = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                if (k < 2) {
                    const x: f64 = @bitCast(laneGet(u64, &a, k));
                    if (op == 0x103) {
                        laneSet(u32, &out, k, @bitCast(satI32FromF64(x)));
                    } else {
                        laneSet(u32, &out, k, satU32FromF64(x));
                    }
                } else {
                    laneSet(u32, &out, k, 0);
                }
            }
            try pushV(frame, out);
        },
        0x105, 0x106 => { // f32x4.relaxed_madd / nmadd
            const vc = vBytes(try popV(frame));
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const fa: f32 = @bitCast(laneGet(u32, &va, k));
                const fb: f32 = @bitCast(laneGet(u32, &vb, k));
                const fc: f32 = @bitCast(laneGet(u32, &vc, k));
                const r: f32 = if (op == 0x106) -@as(f32, fa * fb) + fc else fa * fb + fc;
                laneSet(u32, &out, k, @bitCast(r));
            }
            try pushV(frame, out);
        },
        0x107, 0x108 => { // f64x2.relaxed_madd / nmadd
            const vc = vBytes(try popV(frame));
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 2) : (k += 1) {
                const fa: f64 = @bitCast(laneGet(u64, &va, k));
                const fb: f64 = @bitCast(laneGet(u64, &vb, k));
                const fc: f64 = @bitCast(laneGet(u64, &vc, k));
                const r: f64 = if (op == 0x108) -@as(f64, fa * fb) + fc else fa * fb + fc;
                laneSet(u64, &out, k, @bitCast(r));
            }
            try pushV(frame, out);
        },
        0x109...0x10C => { // relaxed_laneselect (bitselect semantics are valid)
            const c = try popV(frame);
            const vb = try popV(frame);
            const va = try popV(frame);
            try frame.pushValue(.{ .v128 = (va & c) | (vb & ~c) });
        },
        0x10D, 0x10E => { // f32x4.relaxed_min/max
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdF32Bin(if (op == 0x10D) .min else .max, va, vb));
        },
        0x10F, 0x110 => { // f64x2.relaxed_min/max
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdF64Bin(if (op == 0x10F) .min else .max, va, vb));
        },
        0x111 => { // i16x8.relaxed_q15mulr_s
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdQ15Mulr(va, vb));
        },
        0x112 => { // i16x8.relaxed_dot_i8x16_i7x16_s
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            try pushV(frame, simdRelaxedDotI8I7(va, vb));
        },
        0x113 => { // i32x4.relaxed_dot_i8x16_i7x16_add_s
            const vc = vBytes(try popV(frame));
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            const dots = simdRelaxedDotI8I7(va, vb);
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const d0: i16 = @bitCast(laneGet(u16, &dots, 2 * k));
                const d1: i16 = @bitCast(laneGet(u16, &dots, 2 * k + 1));
                const cv: i32 = @bitCast(laneGet(u32, &vc, k));
                const sum: i32 = @as(i32, d0) +% @as(i32, d1) +% cv;
                laneSet(u32, &out, k, @bitCast(sum));
            }
            try pushV(frame, out);
        },
        0x114 => { // f32x4.relaxed_dot_bf16x8_add_f32x4
            const vc = vBytes(try popV(frame));
            const vb = vBytes(try popV(frame));
            const va = vBytes(try popV(frame));
            var out: [16]u8 = undefined;
            var k: usize = 0;
            while (k < 4) : (k += 1) {
                const a0 = bf16ToF32(laneGet(u16, &va, 2 * k));
                const a1 = bf16ToF32(laneGet(u16, &va, 2 * k + 1));
                const b0 = bf16ToF32(laneGet(u16, &vb, 2 * k));
                const b1 = bf16ToF32(laneGet(u16, &vb, 2 * k + 1));
                const fc: f32 = @bitCast(laneGet(u32, &vc, k));
                const r: f32 = a0 * b0 + a1 * b1 + fc;
                laneSet(u32, &out, k, @bitCast(r));
            }
            try pushV(frame, out);
        },
        else => return error.UnsupportedSimd,
    }
}

pub fn invoke(rt: *Runtime, func_idx: usize, args: []const Value) ![]const Value {
    // Re-entrancy: a host import may call back into wasm (wasm-bindgen glue
    // does this constantly, e.g. passStringToWasm0 -> __wbindgen_malloc).
    // The nested call must stop when it unwinds back to ITS entry depth, not
    // when the whole call stack is empty, otherwise it keeps running the
    // suspended outer function.
    const base = rt.call_stack.items.len;
    const tindex = rt.mod.funcTypeIndex(func_idx);
    const nres = rt.mod.types.items[tindex].results.len;
    errdefer {
        // A trap leaves frames behind: unwind them so the runtime stays sane.
        while (rt.call_stack.items.len > base) {
            var old = rt.call_stack.pop();
            old.deinit();
        }
    }
    try pushWasmFrame(rt, func_idx, args);
    while (rt.call_stack.items.len > base) {
        try execStep(rt);
    }
    if (base == 0) return rt.final_results[0..rt.final_count];
    // Nested call: doReturn pushed the results onto the caller's value stack.
    const caller = &rt.call_stack.items[base - 1];
    const vs = &caller.value_stack;
    if (vs.items.len < nres) return error.StackUnderflow;
    const start = vs.items.len - nres;
    @memcpy(rt.nested_results[0..nres], vs.items[start..]);
    vs.items.len = start;
    rt.nested_count = nres;
    return rt.nested_results[0..rt.nested_count];
}

// ---------------------------------------------------------------------------
// CLI
// ---------------------------------------------------------------------------

fn parseI64Arg(s: []const u8) !i64 {
    if (s.len == 0) return error.InvalidCharacter;
    var neg = false;
    var t = s;
    if (t[0] == '-') {
        neg = true;
        t = t[1..];
    } else if (t[0] == '+') {
        t = t[1..];
    }
    var base: u8 = 10;
    if (t.len > 2 and t[0] == '0' and (t[1] == 'x' or t[1] == 'X')) {
        base = 16;
        t = t[2..];
    }
    const u = try std.fmt.parseInt(u64, t, base);
    if (neg) {
        if (u > (@as(u64, 1) << 63)) return error.Overflow;
        if (u == (@as(u64, 1) << 63)) return std.math.minInt(i64);
        return -@as(i64, @intCast(u));
    }
    return @bitCast(u);
}

fn parseI32Arg(s: []const u8) !i32 {
    if (s.len == 0) return error.InvalidCharacter;
    if (s[0] == '-' or s[0] == '+') {
        const v = try parseI64Arg(s);
        if (v < std.math.minInt(i32) or v > std.math.maxInt(i32)) return error.Overflow;
        return @intCast(v);
    }
    var t = s;
    var base: u8 = 10;
    if (t.len > 2 and t[0] == '0' and (t[1] == 'x' or t[1] == 'X')) {
        base = 16;
        t = t[2..];
    }
    const u = try std.fmt.parseInt(u64, t, base);
    if (u > 0xffffffff) return error.Overflow;
    return @bitCast(@as(u32, @intCast(u)));
}

fn parseArgForType(s: []const u8, t: ValueType) !Value {
    return switch (t) {
        .i32 => .{ .i32 = try parseI32Arg(s) },
        .i64 => .{ .i64 = try parseI64Arg(s) },
        .f32 => .{ .f32 = try std.fmt.parseFloat(f32, s) },
        .f64 => .{ .f64 = try std.fmt.parseFloat(f64, s) },
        else => error.UnsupportedArgType,
    };
}

fn valTypeName(t: ValueType) []const u8 {
    return switch (t) {
        .i32 => "i32",
        .i64 => "i64",
        .f32 => "f32",
        .f64 => "f64",
        .v128 => "v128",
        .funcref => "funcref",
        .externref => "externref",
    };
}

fn usage() void {
    std.io.getStdErr().writer().writeAll(
        "usage: wasmyberry [--preopen GUEST=HOST]... <file.wasm> --list | --version | --help\n" ++
            "       wasmyberry [--preopen GUEST=HOST]... <file.wasm> <export-name> [typed args...]\n" ++
            "  --preopen  register a WASI preopened directory (e.g. --preopen /=. or --preopen /data=C:/tmp)\n" ++
            "  --list     list module info and exports (functions with signatures)\n" ++
            "  --version  print the libwasmyberry version\n" ++
            "  args are parsed per the export's parameter type (i32/i64/f32/f64)\n",
    ) catch {};
}

fn printModuleExports(mod: *Module) !void {
    const out = std.io.getStdOut().writer();
    try out.print("imports={d} funcs={d} tables={d} memories={d} globals={d} elems={d} data={d}", .{
        mod.imported_funcs.items.len,
        mod.func_types.items.len,
        mod.tables.items.len,
        mod.memories.items.len,
        mod.globals.items.len,
        mod.elems.items.len,
        mod.data.items.len,
    });
    if (mod.start_func) |sf| try out.print(" start={d}", .{sf}) else try out.writeAll(" start=-");
    try out.writeAll("\n");
    for (mod.exports.items) |exp| {
        const kind: []const u8 = switch (exp.kind) {
            0 => "func",
            1 => "table",
            2 => "memory",
            3 => "global",
            else => "unknown",
        };
        try out.print("export {s} {s} {d}", .{ kind, exp.name, exp.index });
        if (exp.kind == 0 and exp.index < mod.func_types.items.len) {
            const ft = mod.types.items[mod.func_types.items[exp.index]];
            try out.writeAll(" (");
            for (ft.params, 0..) |p, i| {
                if (i > 0) try out.writeAll(", ");
                try out.writeAll(valTypeName(p));
            }
            try out.writeAll(") -> (");
            for (ft.results, 0..) |r, i| {
                if (i > 0) try out.writeAll(", ");
                try out.writeAll(valTypeName(r));
            }
            try out.writeAll(")");
        }
        try out.writeByte('\n');
    }
}

pub fn cliMain() !void {
    const allocator = std.heap.page_allocator;
    const args = try std.process.argsAlloc(allocator);
    if (args.len < 2) {
        usage();
        std.process.exit(2);
    }
    // Optional leading flags: --preopen GUEST=HOST (repeatable).
    const PreopenArg = struct { guest: []const u8, host: []const u8 };
    var preopens = std.ArrayList(PreopenArg).init(allocator);
    defer preopens.deinit();
    var arg_idx: usize = 1;
    while (arg_idx < args.len and std.mem.eql(u8, args[arg_idx], "--preopen")) {
        if (arg_idx + 1 >= args.len) {
            std.io.getStdErr().writer().writeAll("error: --preopen needs GUEST=HOST\n") catch {};
            std.process.exit(2);
        }
        const spec = args[arg_idx + 1];
        const eq = std.mem.indexOfScalar(u8, spec, '=') orelse {
            std.io.getStdErr().writer().writeAll("error: --preopen expects GUEST=HOST\n") catch {};
            std.process.exit(2);
        };
        try preopens.append(.{ .guest = spec[0..eq], .host = spec[eq + 1 ..] });
        arg_idx += 2;
    }
    if (arg_idx >= args.len) {
        usage();
        std.process.exit(2);
    }
    const file_path = args[arg_idx];
    if (std.mem.eql(u8, file_path, "--help") or std.mem.eql(u8, file_path, "-h")) {
        usage();
        return;
    }
    if (std.mem.eql(u8, file_path, "--version")) {
        try std.io.getStdOut().writer().print("wasmyberry {s}\n", .{WASMY_VERSION});
        return;
    }

    const wasm_bytes = std.fs.cwd().readFileAlloc(allocator, file_path, 1 << 30) catch |e| {
        std.io.getStdErr().writer().print("error: cannot read '{s}': {s}\n", .{ file_path, @errorName(e) }) catch {};
        std.process.exit(1);
    };

    const mod = parseModule(allocator, wasm_bytes) catch |e| {
        std.io.getStdErr().writer().print("error: parse failed: {s}\n", .{@errorName(e)}) catch {};
        std.process.exit(1);
    };

    if (args.len >= arg_idx + 2 and (std.mem.eql(u8, args[arg_idx + 1], "--list") or std.mem.eql(u8, args[arg_idx + 1], "--exports"))) {
        try printModuleExports(mod);
        return;
    }
    if (args.len < arg_idx + 2) {
        usage();
        std.process.exit(2);
    }
    const func_name = args[arg_idx + 1];

    var rt = Runtime.init(allocator, mod);
    for (preopens.items) |p| {
        _ = rt.addPreopen(p.guest, p.host) catch |e| {
            std.io.getStdErr().writer().print("error: --preopen {s}={s}: {s}\n", .{ p.guest, p.host, @errorName(e) }) catch {};
            std.process.exit(1);
        };
    }
    rt.setArgs(&[_][]const u8{file_path}) catch {};
    instantiate(&rt) catch |e| {
        if (e == error.ProcExit) std.process.exit(@truncate(@as(u32, @bitCast(rt.exit_code))));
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
        std.io.getStdErr().writer().print("error: export function '{s}' not found (try --list)\n", .{func_name}) catch {};
        std.process.exit(1);
    };

    const tindex = mod.funcTypeIndex(exp.index);
    const ft = mod.types.items[tindex];

    // build typed args
    const nargs = args.len - (arg_idx + 2);
    if (nargs != ft.params.len) {
        std.io.getStdErr().writer().print("error: expected {d} args, got {d}\n", .{ ft.params.len, nargs }) catch {};
        std.process.exit(1);
    }
    var fn_args: [64]Value = undefined;
    if (nargs > fn_args.len) return error.TooManyArgs;
    for (args[arg_idx + 2 ..], 0..) |a, i| {
        fn_args[i] = parseArgForType(a, ft.params[i]) catch |e| {
            std.io.getStdErr().writer().print("error: bad arg '{s}' for {s}: {s}\n", .{ a, valTypeName(ft.params[i]), @errorName(e) }) catch {};
            std.process.exit(1);
        };
    }

    const results = invoke(&rt, exp.index, fn_args[0..nargs]) catch |e| {
        if (e == error.ProcExit) std.process.exit(@truncate(@as(u32, @bitCast(rt.exit_code))));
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
                .v128 => |v| try out.print("v128(0x{x:0>32})", .{v}),
                .ref => |v| try out.print("ref({d})", .{v}),
            }
        }
        try out.writeByte('\n');
    }
}




// C embedding API
pub const WasmyValue = extern struct { tag: u8, _pad: [7]u8 = [_]u8{0} ** 7, payload: u64 };
fn valToC(v: Value) WasmyValue { return switch (v) { .i32 => |x| .{ .tag=0, .payload=@as(u32,@bitCast(x)) }, .i64 => |x| .{ .tag=1, .payload=@bitCast(x) }, .f32 => |x| .{ .tag=2, .payload=@as(u32,@bitCast(x)) }, .f64 => |x| .{ .tag=3, .payload=@bitCast(x) }, .v128 => |x| .{ .tag=4, .payload=@truncate(x) }, .ref => |x| .{ .tag=0, .payload=@as(u32,@bitCast(x)) } }; }
fn cToVal(v: WasmyValue) Value { return switch (v.tag) { 0 => .{ .i32=@bitCast(@as(u32,@truncate(v.payload))) }, 1 => .{ .i64=@bitCast(v.payload) }, 2 => .{ .f32=@bitCast(@as(u32,@truncate(v.payload))) }, 3 => .{ .f64=@bitCast(v.payload) }, 4 => .{ .v128 = @as(u128, v.payload) }, else => .{ .i32=0 } }; }
pub export fn wasmy_module_parse(bytes: [*]const u8, len: usize) callconv(.C) ?*anyopaque { const mod = parseModule(std.heap.page_allocator, bytes[0..len]) catch |e| { @import("std").debug.print("PARSE_ERR: {s}\n", .{@errorName(e)}); return null; }; return @ptrCast(mod); }
pub export fn wasmy_module_free(mod_ptr: ?*anyopaque) callconv(.C) void { if (mod_ptr) |p| { const mod: *Module = @ptrCast(@alignCast(p)); mod.deinit(); std.heap.page_allocator.destroy(mod); } }
pub export fn wasmy_runtime_new(mod_ptr: ?*anyopaque) callconv(.C) ?*anyopaque { const mod: *Module = @ptrCast(@alignCast(mod_ptr orelse return null)); const rt = std.heap.page_allocator.create(Runtime) catch return null; rt.* = Runtime.init(std.heap.page_allocator, mod); return @ptrCast(rt); }
pub export fn wasmy_runtime_free(rt_ptr: ?*anyopaque) callconv(.C) void { if (rt_ptr) |p| { const rt: *Runtime = @ptrCast(@alignCast(p)); rt.deinit(); std.heap.page_allocator.destroy(rt); } }
pub export fn wasmy_instantiate(rt_ptr: ?*anyopaque) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    instantiate(rt) catch |e| {
        rt.setLastError(@errorName(e));
        if (e == error.ProcExit) return 0; // start() exited cleanly
        return -1;
    };
    return 0;
}
pub export fn wasmy_register_host(rt_ptr: ?*anyopaque, mod_name: [*:0]const u8, fn_name: [*:0]const u8, func: HostFunc, ctx: ?*anyopaque) callconv(.C) i32 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1)); rt.registerHost(std.mem.span(mod_name), std.mem.span(fn_name), func, ctx) catch return -1; return 0; }
pub export fn wasmy_call(rt_ptr: ?*anyopaque, func_idx: u32, args: [*]const WasmyValue, nargs: usize, out: [*]WasmyValue, out_cap: usize, out_len: *usize) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    var argv: [64]Value = undefined; if (nargs > argv.len) return -2;
    // Coerce incoming args to the declared param types so JS numbers (which
    // arrive as f64) map correctly onto i32/i64 params, matching the CLI path.
    const tindex = rt.mod.funcTypeIndex(func_idx);
    const ft = rt.mod.types.items[tindex];
    for (0..nargs) |i| {
        var v = cToVal(args[i]);
        if (i < ft.params.len) v = coerceToType(v, ft.params[i]);
        argv[i] = v;
    }
    const results = invoke(rt, func_idx, argv[0..nargs]) catch |e| {
        rt.setLastError(@errorName(e));
        if (e == error.ProcExit) {
            out_len.* = 0;
            return 0; // proc_exit is a graceful exit; code is in wasmy_exit_code()
        }
        @import("std").debug.print("CALL_ERR: {s} func={d}\n", .{ @errorName(e), func_idx });
        return -1;
    };
    out_len.* = results.len; const n = @min(results.len, out_cap);
    for (0..n) |i| out[i] = valToC(results[i]);
    return 0;
}

fn coerceToType(v: Value, t: ValueType) Value {
    return switch (t) {
        .i32 => .{ .i32 = switch (v) { .i32 => |x| x, .i64 => |x| @truncate(x), .f32 => |x| @intFromFloat(x), .f64 => |x| @intFromFloat(x), else => 0 } },
        .i64 => .{ .i64 = switch (v) { .i64 => |x| x, .i32 => |x| @intCast(x), .f32 => |x| @intFromFloat(x), .f64 => |x| @intFromFloat(x), else => 0 } },
        .f32 => .{ .f32 = switch (v) { .f32 => |x| x, .f64 => |x| @floatCast(x), .i32 => |x| @floatFromInt(x), .i64 => |x| @floatFromInt(x), else => 0 } },
        .f64 => .{ .f64 = switch (v) { .f64 => |x| x, .f32 => |x| @floatCast(x), .i32 => |x| @floatFromInt(x), .i64 => |x| @floatFromInt(x), else => 0 } },
        .v128 => switch (v) { .v128 => v, else => .{ .v128 = 0 } },
        else => v,
    };
}
pub export fn wasmy_export_func_index(rt_ptr: ?*anyopaque, name: [*:0]const u8) callconv(.C) i32 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1)); const mod: *Module = rt.mod; const needle = std.mem.span(name); for (mod.exports.items) |exp| { if (exp.kind == 0 and std.mem.eql(u8, exp.name, needle)) return @intCast(exp.index); } return -1; }
pub export fn wasmy_memory_ptr(rt_ptr: ?*anyopaque) callconv(.C) ?[*]u8 { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return null)); if (rt.memory.len == 0) return null; return rt.memory.ptr; }
pub export fn wasmy_memory_len(rt_ptr: ?*anyopaque) callconv(.C) usize { const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return 0)); return rt.memory.len; }
pub export fn wasmy_dump_func(rt_ptr: ?*anyopaque, func_idx: u32) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (func_idx < rt.mod.imported_funcs.items.len) return -1;
    const di = func_idx - rt.mod.imported_funcs.items.len;
    if (di >= rt.mod.code.items.len) return -1;
    const code = rt.mod.code.items[di];
    @import("std").debug.print("dump func={d} (code idx {d}) len={d}\n", .{func_idx, di, code.len});
    @import("std").debug.print("  globals ({d}): ", .{rt.globals.items.len});
    for (rt.globals.items, 0..) |g, gi| {
        @import("std").debug.print("g{d}={} ", .{gi, g});
    }
    @import("std").debug.print("\n", .{});
    for (code, 0..) |instr, i| {
        @import("std").debug.print("  [{d}] {s}\n", .{i, @tagName(instr)});
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Extended C embedding API (v0.1.0 enrichment): version, errors, exports,
// globals, memory read/write/grow, tables, WASI args/env, exit status.
// ---------------------------------------------------------------------------

pub const WASMY_VERSION = "0.1.0";

pub export fn wasmy_version() callconv(.C) [*:0]const u8 {
    return WASMY_VERSION;
}

pub export fn wasmy_last_error(rt_ptr: ?*anyopaque) callconv(.C) [*:0]const u8 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return ""));
    return @ptrCast(&rt.last_error_buf[0]);
}

pub export fn wasmy_module_export_count(mod_ptr: ?*anyopaque) callconv(.C) i32 {
    const mod: *Module = @ptrCast(@alignCast(mod_ptr orelse return -1));
    return @intCast(mod.exports.items.len);
}

pub export fn wasmy_module_export_info(mod_ptr: ?*anyopaque, idx: u32, kind_out: *u8, index_out: *u32, name_buf: [*]u8, name_cap: usize) callconv(.C) i32 {
    const mod: *Module = @ptrCast(@alignCast(mod_ptr orelse return -1));
    if (idx >= mod.exports.items.len) return -1;
    const exp = mod.exports.items[idx];
    kind_out.* = exp.kind;
    index_out.* = exp.index;
    const n = @min(exp.name.len, name_cap);
    if (n > 0) @memcpy(name_buf[0..n], exp.name[0..n]);
    return @intCast(n);
}

pub export fn wasmy_export_global_index(rt_ptr: ?*anyopaque, name: [*:0]const u8) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    const needle = std.mem.span(name);
    for (rt.mod.exports.items) |exp| {
        if (exp.kind == 3 and std.mem.eql(u8, exp.name, needle)) return @intCast(exp.index);
    }
    return -1;
}

pub export fn wasmy_global_count(rt_ptr: ?*anyopaque) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return @intCast(rt.globals.items.len);
}

pub export fn wasmy_global_get(rt_ptr: ?*anyopaque, idx: u32, out: *WasmyValue) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (idx >= rt.globals.items.len) return -1;
    out.* = valToC(rt.globals.items[idx]);
    return 0;
}

pub export fn wasmy_global_set(rt_ptr: ?*anyopaque, idx: u32, val: WasmyValue) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (idx >= rt.globals.items.len) return -1;
    const gt = rt.mod.globals.items[idx].type;
    if (!gt.mutable) return -2; // immutable global
    rt.globals.items[idx] = coerceToType(cToVal(val), gt.valtype);
    return 0;
}

pub export fn wasmy_memory_grow(rt_ptr: ?*anyopaque, delta: u32) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return growMemory(rt, delta) catch -1;
}

pub export fn wasmy_memory_read(rt_ptr: ?*anyopaque, offset: usize, dst: [*]u8, len: usize) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (offset > rt.memory.len or len > rt.memory.len - offset) return -2;
    if (len > 0) @memcpy(dst[0..len], rt.memory[offset .. offset + len]);
    return 0;
}

pub export fn wasmy_memory_write(rt_ptr: ?*anyopaque, offset: usize, src: [*]const u8, len: usize) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (offset > rt.memory.len or len > rt.memory.len - offset) return -2;
    if (len > 0) @memcpy(rt.memory[offset .. offset + len], src[0..len]);
    return 0;
}

pub export fn wasmy_table_count(rt_ptr: ?*anyopaque) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return @intCast(rt.tables.items.len);
}

pub export fn wasmy_table_size(rt_ptr: ?*anyopaque, table_idx: u32) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (table_idx >= rt.tables.items.len) return -1;
    return @intCast(rt.tables.items[table_idx].len);
}

/// Returns 1 when the slot holds a function index (written to out_func),
/// 0 when it is a null reference, -1 on bad table/element index.
pub export fn wasmy_table_get_func(rt_ptr: ?*anyopaque, table_idx: u32, elem_idx: u32, out_func: *u32) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    if (table_idx >= rt.tables.items.len) return -1;
    const tbl = rt.tables.items[table_idx];
    if (elem_idx >= tbl.len) return -1;
    const r = tbl[elem_idx].ref;
    if (r == 0xFFFFFFFF) return 0;
    out_func.* = r;
    return 1;
}

fn setStringList(rt: *Runtime, argc: usize, argv: [*]const [*:0]const u8, env: bool) i32 {
    const max = 64;
    if (argc > max) return -1;
    var tmp: [max][]const u8 = undefined;
    for (0..argc) |i| tmp[i] = std.mem.span(argv[i]);
    if (env) rt.setEnv(tmp[0..argc]) catch return -1 else rt.setArgs(tmp[0..argc]) catch return -1;
    return 0;
}

pub export fn wasmy_set_args(rt_ptr: ?*anyopaque, argc: usize, argv: [*]const [*:0]const u8) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return setStringList(rt, argc, argv, false);
}

pub export fn wasmy_set_env(rt_ptr: ?*anyopaque, envc: usize, envp: [*]const [*:0]const u8) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return setStringList(rt, envc, envp, true);
}

/// Register a WASI preopened directory (guest path e.g. "/" -> host dir).
/// Returns the new fd number (>= 3) or -1 on failure.
pub export fn wasmy_add_preopen(rt_ptr: ?*anyopaque, guest_path: [*:0]const u8, host_path: [*:0]const u8) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return rt.addPreopen(std.mem.span(guest_path), std.mem.span(host_path)) catch -1;
}

pub export fn wasmy_exit_code(rt_ptr: ?*anyopaque) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return -1));
    return rt.exit_code;
}

pub export fn wasmy_exited(rt_ptr: ?*anyopaque) callconv(.C) i32 {
    const rt: *Runtime = @ptrCast(@alignCast(rt_ptr orelse return 0));
    return if (rt.exited) 1 else 0;
}
