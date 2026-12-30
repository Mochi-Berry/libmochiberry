// core.js — CGen class skeleton + infrastructure methods.
const { C_KEYWORDS, cStr, isNumeric, isObj, promote, isFloatLiteral } = require('./helpers');

class CGen {
  constructor(opts = {}) {
    this.opts = opts;
    this.scopes = [];             // stack of Map(name -> sym)
    this.structs = {};            // signature -> struct name
    this.structDefs = [];         // emitted struct definitions
    this.fnPtrTypedefs = [];      // emitted typedefs
    this.headers = new Set(['stdio.h', 'stdlib.h', 'string.h']);
    this.needMath = false;
    this.tmp = 0;                 // temp counter
    this.structCounter = 0;
    this.fnCounter = 0;
    this.fnPtrCounter = 0;
    this.pre = [];                // pending pre-lines
    this.ind = 1;
    this.lines = [];
    this.warnings = [];
    this.classes = {};            // name -> {fields, methods, parent}
    this.currentThis = null;
    this.cellNames = new Set();   // nama binding yang ditangkap closure/callback
    this.globalCells = [];        // cell top-level: alokasi sekali di awal main
    this.continueLabels = [];     // label update loop sinkron (continue -> goto)
    this.fnDepth = 0;             // >0 di dalam badan fungsi (closure bersarang)
    this.fnNameStack = [];        // nama fungsi untuk stack Error
    this.returnBox = false;       // return dibox ke mochi_val (impl closure)
    this.needMochiRountine = false; // intrinsic mr_* dipakai -> include header
    this.mrTrampolines = new Map(); // nama fn user -> nama trampoline fiber
    this.doubleVars = new Set();  // var int-init yang di-assign double (berry37)
    this.doubleFields = new Set(); // field struct int yang di-assign double (berry38)
  }

  /* Pre-scan: `let s = 0; s += <double>` dulu deklarasi int -> truncasi
     tiap iterasi (salah semantik JS + lambat: cvttsd2si di loop panas).
     Kumpulkan nama target assignment aritmetika ber-RHS double/mochi_val/
     unknown; deklarasinya dipromosikan ke double. Nama sama beda scope
     ikut naik -- aman, konteks int selalu cast eksplisit. */
  scanDoubleVars(prog) {
    const isDoubleish = (t) => t === 'double' || t === 'mochi_val' || t === 'unknown';
    /* Target pola destructuring: [s] = [s + 0.5] / ({v: s} = o) dulu
       tidak ter-scan (left bukan Identifier) -> s tetap int. Pasangkan
       target dengan tipe nilai pasangannya bila RHS literal; RHS lain
       (identifier/call/unknown) promosikan semua target Identifier. */
    const scanPattern = (pat, rhs) => {
      if (!pat || typeof pat !== 'object') return;
      if (pat.type === 'Identifier') {
        if (!rhs || isDoubleish(this.inferExprType(rhs))) this.doubleVars.add(pat.name);
      } else if (pat.type === 'AssignmentPattern') {
        if (isDoubleish(this.inferExprType(pat.right))) scanPattern(pat.left, null);
        else scanPattern(pat.left, rhs);
      } else if (pat.type === 'ArrayPattern') {
        pat.elements.forEach((el, i) => {
          const v = rhs && rhs.type === 'ArrayExpression' ? rhs.elements[i] : null;
          scanPattern(el, v || null);
        });
      } else if (pat.type === 'ObjectPattern') {
        for (const prop of pat.properties) {
          if (prop.type !== 'Property') continue;
          let v = null;
          if (rhs && rhs.type === 'ObjectExpression') {
            const key = prop.key.name || prop.key.value;
            const hit = rhs.properties.find(p => p.type === 'Property' &&
              (p.key.name || p.key.value) === key);
            if (hit) v = hit.value;
          }
          scanPattern(prop.value, v);
        }
      }
      else if (pat.type === 'MemberExpression' && !pat.computed) {
        // [o.x] = [0.5]: field tujuan ikut promosi double.
        if (!rhs || isDoubleish(this.inferExprType(rhs)))
          this.doubleFields.add(pat.property.name);
      }
      // RestElement: bukan var skalar, lewati.
    };
    const walk = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(walk); return; }
      if (n.type === 'AssignmentExpression' && n.left.type === 'Identifier' &&
          ['=', '+=', '-=', '*=', '/=', '%=', '**=', '||=', '&&=', '??='].includes(n.operator)) {
        const t = this.inferExprType(n.right);
        if (isDoubleish(t)) this.doubleVars.add(n.left.name);
      } else if (n.type === 'AssignmentExpression' && n.operator === '=' &&
          (n.left.type === 'ArrayPattern' || n.left.type === 'ObjectPattern')) {
        scanPattern(n.left, n.right);
      } else if (n.type === 'AssignmentExpression' &&
          n.left.type === 'MemberExpression' && !n.left.computed &&
          ['=', '+=', '-=', '*=', '/=', '%=', '**=', '||=', '&&=', '??='].includes(n.operator)) {
        // o.x += 0.5: field struct int truncasi tiap iterasi bila
        // tidak dipromosikan (dan operator dulu diabaikan emit).
        if (isDoubleish(this.inferExprType(n.right)))
          this.doubleFields.add(n.left.property.name);
      }
      for (const k in n) {
        if (k !== 'loc' && k !== 'start' && k !== 'end') walk(n[k]);
      }
    };
    walk(prog.body);
  }

  /* ---------- heap cell capture (by-reference) ---------- */
  isCellName(name) { return this.cellNames.has(name); }
  cellPtrType(type) { return this.cTypeName(type) + ' *'; }
  makeCellSym(name, type, elemType) {
    const cell = this.cName(name) + '__cell_' + (this.tmp++);
    return { cname: '(*' + cell + ')', type, elemType, cell };
  }
  symFromCaptured(c) {
    return { cname: c.cname, type: c.resolver || c.type,
      elemType: c.elemType, cell: c.cell || null };
  }
  capturedFromSym(name, v) {
    const type = this.asyncNormType ? this.asyncNormType(v.type) : v.type;
    return { name, cname: v.cname, type, elemType: v.elemType,
      cell: v.cell || null, field: v.cell || v.cname };
  }
  capturedField(c) { return c.field || c.cell || c.cname; }
  capturedFieldDecl(c) {
    return '    ' + (c.cell ? this.cellPtrType(c.type) : this.cTypeName(c.type)) +
      ' ' + this.capturedField(c) + ';';
  }
  capturedDeclFromCtx(c) {
    return '    ' + (c.cell ? this.cellPtrType(c.type) : this.cTypeName(c.type)) +
      ' ' + (c.cell || c.cname) + ' = __ctx->' + this.capturedField(c) + ';';
  }
  capturedCopyLine(c, ctxVar) {
    return ctxVar + '->' + this.capturedField(c) + ' = ' +
      (c.src || c.cell || c.cname) + ';';
  }
  declareCaptured(c) { this.declare(c.name, this.symFromCaptured(c)); }
  capturedDeclLines(list, skipNames) {
    const seen = new Set();
    const ls = [];
    for (const c of list) {
      if ((skipNames || []).includes(c.name)) continue;
      const declName = c.cell || c.cname;
      if (seen.has(declName)) continue;
      seen.add(declName);
      ls.push(this.capturedDeclFromCtx(c));
    }
    return ls;
  }
  /* Deklarasi variabel: binding tertangkap jadi heap cell pointer,
     semua baca/tulis lewat (*cell) sehingga mutasi setelah antre
     terlihat callback dan sebaliknya. Top-level cell jadi static
     global supaya fungsi lain bisa mengakses binding yang sama. */
  declareVarLines(name, type, elemType, initCode, initType, opts = {}) {
    const init = this.coerce(initCode, initType, type);
    if (!this.isCellName(name)) {
      const sym = { cname: this.cName(name), type, elemType };
      this.declare(name, sym);
      return { sym, lines: [this.cTypeName(type) + ' ' + sym.cname + ' = ' + init + ';'] };
    }
    const top = this.scopes[this.scopes.length - 1];
    const existing = top && top.get(name);
    if (existing && existing.cell && existing.globalCell && opts.global) {
      /* Cell global sudah dialokasi sekali di awal main (lihat
         globalCells): deklarasi hanya mengisi, jangan alokasi ulang —
         callback yang menangkap pointer cell sebelum deklarasi
         dieksekusi (mis. const p = Promise.resolve().then(() => p))
         harus melihat cell yang sama. */
      return { sym: existing, lines: ['*' + existing.cell + ' = ' + init + ';'] };
    }
    if (opts.reuse && existing && existing.cell) {
      return { sym: existing, lines: ['*' + existing.cell + ' = ' + init + ';'] };
    }
    const sym = this.makeCellSym(name, type, elemType);
    this.declare(name, sym);
    const alloc = '(' + this.cellPtrType(type) + ')mochi_alloc(sizeof(*' + sym.cell + '))';
    if (opts.global) {
      sym.globalCell = true;
      this.structDefs.push('static ' + this.cellPtrType(type) + ' ' + sym.cell + ';');
      return { sym, lines: [sym.cell + ' = ' + alloc + ';', '*' + sym.cell + ' = ' + init + ';'] };
    }
    return { sym, lines: [this.cellPtrType(type) + ' ' + sym.cell + ' = ' + alloc + ';',
      '*' + sym.cell + ' = ' + init + ';'] };
  }
  /* Pra-pindai: nama bebas di fungsi bersarang mana pun (callback
     queueMicrotask/then/catch/finally, closure, async fn yang membaca
     global) harus jadi heap cell. Over-approx per nama: binding lain
     bernama sama ikut cell, tetap benar secara semantik. */
  scanCellNames(program) {
    const names = new Set();
    const patternNames = (n, out) => {
      if (!n || typeof n !== 'object') return;
      if (n.type === 'Identifier') out.add(n.name);
      else if (n.type === 'ObjectPattern') n.properties.forEach(p => patternNames(p.value || p.argument, out));
      else if (n.type === 'ArrayPattern') n.elements.forEach(e => patternNames(e, out));
      else if (n.type === 'AssignmentPattern') patternNames(n.left, out);
      else if (n.type === 'RestElement') patternNames(n.argument, out);
    };
    const collectDeclared = (n, out) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(x => collectDeclared(x, out)); return; }
      if (n.type === 'VariableDeclarator') patternNames(n.id, out);
      if (n.type === 'FunctionDeclaration' && n.id) out.add(n.id.name);
      if (n.type === 'ClassDeclaration' && n.id) out.add(n.id.name);
      if (n.type === 'CatchClause' && n.param) patternNames(n.param, out);
      Object.keys(n).forEach(k => { if (k !== 'loc') collectDeclared(n[k], out); });
    };
    const collectUsed = (n, out) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(x => collectUsed(x, out)); return; }
      if (n.type === 'Identifier') { out.add(n.name); return; }
      if (n.type === 'MemberExpression') {
        collectUsed(n.object, out);
        if (n.computed) collectUsed(n.property, out);
        return;
      }
      if (n.type === 'Property') {
        if (n.computed) collectUsed(n.key, out);
        collectUsed(n.value, out);
        return;
      }
      if (n.type === 'VariableDeclarator') { collectUsed(n.init, out); return; }
      if (n.type === 'FunctionDeclaration' || n.type === 'FunctionExpression' ||
          n.type === 'ArrowFunctionExpression') {
        (n.params || []).forEach(p => {
          if (p.type === 'AssignmentPattern') collectUsed(p.right, out);
        });
        collectUsed(n.body, out);
        return;
      }
      if (n.type === 'ClassDeclaration' || n.type === 'ClassExpression') {
        if (n.superClass) collectUsed(n.superClass, out);
        collectUsed(n.body, out);
        return;
      }
      if (n.type === 'MethodDefinition') { collectUsed(n.value, out); return; }
      Object.keys(n).forEach(k => { if (k !== 'loc') collectUsed(n[k], out); });
    };
    const visit = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(visit); return; }
      if (n.type === 'FunctionDeclaration' || n.type === 'FunctionExpression' ||
          n.type === 'ArrowFunctionExpression') {
        const declared = new Set();
        (n.params || []).forEach(p => patternNames(p, declared));
        collectDeclared(n.body, declared);
        const used = new Set();
        collectUsed(n.body, used);
        (n.params || []).forEach(p => {
          if (p.type === 'AssignmentPattern') collectUsed(p.right, used);
        });
        for (const nm of used) if (!declared.has(nm)) names.add(nm);
      }
      Object.keys(n).forEach(k => { if (k !== 'loc') visit(n[k]); });
    };
    visit(program);
    this.cellNames = names;
  }

  /* ---------- scope / symbols ---------- */
  pushScope() { this.scopes.push(new Map()); }
  popScope() { this.scopes.pop(); }
  declare(name, sym) {
    const top = this.scopes[this.scopes.length - 1];
    top.set(name, sym);
  }
  lookup(name) {
    for (let i = this.scopes.length - 1; i >= 0; i--) {
      const s = this.scopes[i];
      if (s.has(name)) return s.get(name);
    }
    return null;
  }
  cName(name) {
    // sanitize JS identifier into a valid C identifier
    let out = '';
    for (let i = 0; i < name.length; i++) {
      const c = name[i];
      const ok = (i === 0)
        ? /[A-Za-z_]/.test(c)
        : /[A-Za-z0-9_]/.test(c);
      out += ok ? c : '_';
    }
    if (C_KEYWORDS.has(out)) out = 'm_' + out;
    if (out === 'main') out = 'mochi_user_main'; // user fn main() vs C main
    return out;
  }

  /* ---------- line helpers ---------- */
  line(s) { this.lines.push('    '.repeat(this.ind) + s); }
  flushPre() {
    for (const p of this.pre) this.line(p);
    this.pre = [];
  }
  temp(base) { return '__' + base + '_' + (this.tmp++); }

  /* ---------- type coercion ---------- */
  toNum(code, type) {
    if (type === 'int' || type === 'double') return code;
    // berry37: elemen array tak dikenal di konteks numerik langsung
    // get_num (tanpa copy mochi_val + switch kind); OOB sama-sama 0.
    if (type === 'mochi_val' && code.startsWith('mochi_array_get('))
      return 'mochi_array_get_num(' + code.slice('mochi_array_get('.length);
    if (type === 'mochi_val' || type === 'closure' || type === 'set' || type === 'map' || type === 'gen' || type === 'iterres' || type === 'error') return `mochi_val_num(${code})`;
    if (type === 'null') return '0';
    return `((double)(${code}))`;
  }
  toInt(code, type) {
    if (type === 'int') return code;
    if (type === 'double') return `((int)(${code}))`;
    if (type === 'mochi_val' && code.startsWith('mochi_array_get('))
      return 'mochi_array_get_int(' + code.slice('mochi_array_get('.length);
    if (type === 'mochi_val') return `((int)mochi_val_num(${code}))`;
    return `((int)(${code}))`;
  }
  toStr(code, type) {
    if (type === 'string') return code;
    if (type === 'int' || type === 'double') return `mochi_num_to_str(${this.toNum(code, type)})`;
    if (type === 'bool') return `((${code}) ? "true" : "false")`;
    if (type === 'mochi_val') return `mochi_val_str(${code})`;
    if (type === 'promise') return `mochi_promise_str(${code})`;
    if (type === 'closure' || type === 'set' || type === 'map' || type === 'gen' || type === 'iterres' || type === 'error') return `mochi_val_str(${code})`;
    if (type === 'null') return '"null"';
    return code;
  }
  toBool(code, type) {
    if (type === 'int' || type === 'double') return `((${code}) != 0)`;
    if (type === 'string') return `((${code})[0] != 0)`;
    if (type === 'mochi_val') return `mochi_val_bool(${code})`;
    if (type === 'arr') return `((${code})->len > 0)`;
    if (type === 'promise' || type === 'closure' || type === 'set' || type === 'map' || type === 'gen' || type === 'iterres' || type === 'error') return '1';
    return `((${code}) != 0)`;
  }

  /* coerce an expression of `type` to `target` */
  coerce(code, type, target) {
    if (type === target) return code;
    if (isObj(type) && isObj(target) && type === target) return code;
    if (target === 'double') return this.toNum(code, type);
    if (target === 'int') return this.toInt(code, type);
    if (target === 'string') return this.toStr(code, type);
    if (target === 'bool') return this.toBool(code, type);
    if (target === 'mochi_val') return this.box(code, type);
    if (target === 'promise') return type === 'promise' ? code : `mochi_promise_resolved(${this.box(code, type)})`;
    if (target === 'closure' || target === 'set' || target === 'map' || target === 'gen' || target === 'iterres' || target === 'error') return this.box(code, type);
    return code;
  }
  /* Descriptor shape runtime untuk registry enumerasi dinamis:
     field name + offsetof + kind, di-emit sekali per tipe objek.
     Tanpa ini mochi_val hasil box kehilangan shape-nya. */
  shapeDesc(type, seen) {
    const fields = this.structFields && this.structFields[type];
    if (!fields) return null;
    this.shapeDescs = this.shapeDescs || {};
    if (this.shapeDescs[type]) return this.shapeDescs[type];
    seen = seen || new Set();
    if (seen.has(type)) return null; // shape rekursif: sub tanpa desc
    seen.add(type);
    const structName = isObj(type) ? type.slice(4) : type.slice(6);
    const kindOf = (t) => t === 'int' ? 'MOCHI_F_INT'
      : t === 'double' ? 'MOCHI_F_DOUBLE'
      : t === 'string' ? 'MOCHI_F_STR'
      : t === 'bool' ? 'MOCHI_F_BOOL'
      : t === 'arr' ? 'MOCHI_F_ARR'
      : (isObj(t) || (typeof t === 'string' && t.startsWith('class:')))
        ? 'MOCHI_F_OBJ'
      : t === 'promise' ? 'MOCHI_F_PROMISE'
      : t === 'null' ? 'MOCHI_F_PTR'
      : 'MOCHI_F_VAL'; // mochi_val/closure/set/map/gen/error/unknown
    const keys = Object.keys(fields);
    const entries = keys.map(k => {
      const ft = fields[k].type;
      const sub = (isObj(ft) ||
        (typeof ft === 'string' && ft.startsWith('class:')))
        ? this.shapeDesc(ft, seen) : null;
      return `    { ${cStr(k)}, offsetof(struct ${structName}, ${k}), ` +
        `${kindOf(ft)}, ${sub ? '&' + sub : 'NULL'} }`;
    });
    const name = '__shape_' + structName;
    this.shapeDescs[type] = name;
    this.structDefs.push(
      `static const mochi_field_desc ${name}_fields[] = {\n` +
      (entries.length ? entries.join(',\n') + '\n'
                      : '    { NULL, 0, MOCHI_F_PTR, NULL }\n') +
      `};\nstatic const mochi_shape ${name} = ` +
      `{ ${name}_fields, ${keys.length} };`);
    return name;
  }
  box(code, type) {
    if (type === 'mochi_val') return code;
    if (type === 'int' || type === 'double') return `mochi_num(${this.toNum(code, type)})`;
    if (type === 'string') return `mochi_str(${code})`;
    if (type === 'bool') return `mochi_bool(${code})`;
    if (type === 'null') return 'mochi_null()';
    if (type === 'arr') return `mochi_arr_box(${code})`;
    if (type === 'promise') return `mochi_promise_box(${code})`;
    if (type === 'closure' || type === 'set' || type === 'map' || type === 'gen' || type === 'iterres' || type === 'error') return code;
    if (isObj(type) || (typeof type === 'string' && type.startsWith('class:'))) {
      const desc = this.shapeDesc(type);
      return desc ? `mochi_obj_box_shape(${code}, &${desc})`
                  : `mochi_obj_box(${code})`;
    }
    if (type === 'undefined') return 'mochi_undef()';
    return `mochi_num(${this.toNum(code, type)})`;
  }

  /* ---------- entry ---------- */
  cTypeName(type) {
    switch (type) {
      case 'int': case 'double': case 'string': return type === 'string' ? 'const char *' : type;
      case 'bool': return 'int';
      case 'null': return 'void *';
      case 'arr': return 'mochi_array *';
      case 'mochi_val': return 'mochi_val';
      case 'promise': return 'mochi_promise *';
      case 'closure': case 'set': case 'map': case 'gen': case 'iterres': case 'error': return 'mochi_val';
      case 'void': return 'void';
      default:
        if (isObj(type)) return 'struct ' + type.slice(4) + ' *';
        if (typeof type === 'string' && type.startsWith('class:')) return 'struct ' + type.slice(6) + ' *';
        return 'double';
    }
  }

  /* ---------- expressions ---------- */
  generate(program) {
    const prog = program.type === 'Program' ? program : program;
    this.scanCellNames(prog);
    // hoist function declarations so recursion & forward refs work
    const hoisted = new Map();
    for (const st of prog.body) {
      if (st.type === 'FunctionDeclaration') {
        hoisted.set(st.id.name, st);
      }
    }
    this.pushScope();
    // classes first: register + emit struct/methods/ctor
    this.classArgTypes = {};
    const classParents = {};
    for (const st of prog.body) {
      if (st.type === 'ClassDeclaration' && st.superClass && st.superClass.type === 'Identifier') {
        classParents[st.id.name] = st.superClass.name;
      }
    }
    const scanNew = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(scanNew); return; }
      if (n.type === 'NewExpression' && n.callee.type === 'Identifier') {
        // tipe argumen naik ke ctor leluhur (ctor warisan)
        let cn = n.callee.name;
        while (cn) {
          const arr = this.classArgTypes[cn] = this.classArgTypes[cn] || [];
          n.arguments.forEach((a, i) => {
            const t = a.type === 'Literal' ? (typeof a.value === 'string' ? 'string' : 'int') : null;
            if (t && !arr[i]) arr[i] = t;
          });
          cn = classParents[cn];
        }
      }
      for (const k in n) { if (k !== 'loc' && k !== 'start' && k !== 'end') scanNew(n[k]); }
    };
    scanNew(prog.body);
    // Scan promosi double sebelum class diemit: field class int yang
    // di-assign double di luar ctor (c.n += 0.5) harus naik dulu.
    this.scanDoubleVars(prog);
    const classLines = [];
    for (const st of prog.body) {
      if (st.type === 'ClassDeclaration') classLines.push(...this.emitClassDecl(st));
    }
    for (const [name, fn] of hoisted) {
      const cname = this.cName(name);
      const sym = this.analyzeFunction(fn, cname);
      this.declare(name, sym);
      const pp = sym.params.map(q => this.cTypeName(q.type) + ' ' + this.cName(q.name)).join(', ');
      this.structDefs.push(this.cTypeName(sym.type) + ' ' + cname + '(' + (pp || 'void') + ');');
    }
    // const f = async () => {} dipakai fungsi lain sebelum deklarasinya
    // dievaluasi di main: daftarkan sym-nya dulu (impl dibuat sekali).
    for (const st of prog.body) {
      if (st.type !== 'VariableDeclaration') continue;
      for (const d of st.declarations) {
        if (d.id.type === 'Identifier' && d.init &&
            (d.init.type === 'ArrowFunctionExpression' || d.init.type === 'FunctionExpression')) {
          const sym = this.analyzeFunction(d.init, this.cName(d.id.name) + '_impl');
          sym.preRegisteredNode = d.init;
          this.declare(d.id.name, sym);
          const protoParams = sym.params.map(q =>
            this.cTypeName(q.type) + ' ' + this.cName(q.name)).join(', ');
          this.structDefs.push('static ' + this.cTypeName(sym.type) + ' ' + sym.cname +
            '(' + (protoParams || 'void') + ');');
        }
      }
    }

    // Binding top-level tertangkap: cell global dideklarasikan sebelum
    // fungsi diemit supaya fungsi bisa membaca/menulis binding sama;
    // alokasi+init tetap saat deklarasi dieksekusi di main.
    for (const st of prog.body) {
      if (st.type !== 'VariableDeclaration') continue;
      for (const d of st.declarations) {
        if (d.id.type !== 'Identifier' || !this.isCellName(d.id.name)) continue;
        if (d.init && (d.init.type === 'ArrowFunctionExpression' ||
            d.init.type === 'FunctionExpression')) continue;
        if (this.lookup(d.id.name)) continue;
        let t = d.init ? this.inferExprType(d.init) : 'double';
        if (t === 'int' && this.doubleVars.has(d.id.name)) t = 'double';
        if (d.init && d.init.type === 'ObjectExpression') {
          const fields = [];
          for (const prop of d.init.properties) {
            if (prop.type !== 'Property') continue;
            let ft = this.inferExprType(prop.value);
            if (ft === 'unknown') ft = 'double';
            if (ft === 'int' && this.doubleFields.has(prop.key.name)) ft = 'double';
            fields.push({ key: prop.key.name, type: ft });
          }
          const sig = fields.map(f => f.key + ':' + f.type).join(',');
          this.structs = this.structs || {};
          let sn = this.structs[sig];
          if (!sn) {
            sn = 'obj_' + (this.structCounter++);
            this.structs[sig] = sn;
            const def = ['struct ' + sn + ' {'];
            for (const f of fields) def.push('    ' + this.cTypeName(f.type) + ' ' + f.key + ';');
            def.push('};');
            this.structDefs.push(def.join('\n'));
            this.structFields = this.structFields || {};
            this.structFields[sn] = {};
            for (const f of fields) this.structFields[sn][f.key] = { type: f.type };
            this.structFields['obj:' + sn] = this.structFields[sn];
          }
          t = 'obj:' + sn;
        }
        if (t === 'unknown' || t === 'void') t = 'double';
        if (t === 'null') t = 'string';
        const sym = this.makeCellSym(d.id.name, t, null);
        sym.globalCell = true;
        this.globalCells.push(sym);
        this.declare(d.id.name, sym);
        this.structDefs.push('static ' + this.cellPtrType(t) + ' ' + sym.cell + ';');
      }
    }
    // emit helper funcs (printers) + structs + user functions
    const fnLines = [];
    for (const [name, fn] of hoisted) {
      fnLines.push(...this.emitFunctionDecl(fn));
    }

    // top-level body -> main()
    const mainBody = [];
    // Alokasi cell global sekali di awal main, sebelum pernyataan
    // apa pun menangkap pointer-nya; isi awal nol (undefined-ish).
    for (const sym of this.globalCells) {
      mainBody.push('    ' + sym.cell + ' = (' + this.cellPtrType(sym.type) +
        ')mochi_alloc(sizeof(*' + sym.cell + '));');
      mainBody.push('    memset(' + sym.cell + ', 0, sizeof(*' + sym.cell + '));');
    }
    for (const st of prog.body) {
      if (st.type !== 'FunctionDeclaration' && st.type !== 'ClassDeclaration') {
        mainBody.push(...this.emitStmt(st));
      }
    }
    if (mainBody.length === 0) mainBody.push('    (void)0;');

    const head = this.renderPreamble();
    let out = head;
    if (this.structDefs.length) out += '\n' + this.structDefs.join('\n');
    if (this.fnPtrTypedefs.length) out += '\n' + this.fnPtrTypedefs.join('\n');
    const allFn = [...classLines, ...fnLines, ...(this.fnLines || [])];
    if (allFn.length) out += '\n' + allFn.join('\n');
    out += '\nint main(void) {\n' + mainBody.join('\n') +
      '\n    mochi_run_microtasks();\n    return mochi_unhandled_rejections();\n}\n';
    this.popScope();
    return { code: out, warnings: this.warnings };
  }
  renderPreamble() {
    const h = [...this.headers];
    let out = '/* generated by MochiCC/mcc (JS -> C99) — do not edit by hand */\n';
    for (const x of h) out += '#include <' + x + '>\n';
    if (this.needMath) out += '#include <math.h>\n';
    out += '#include "mochi.h"\n';
    if (this.needMochiRountine) {
      out += '#include "mochirountine_intrinsic.h" /* link: mochirountine.c -pthread */\n';
      for (const tramp of this.mrTrampolines.values()) {
        out += 'static void *' + tramp + '(void *__mr_arg);\n';
      }
    }
    return out;
  }

  /* ---------- function analysis ---------- */
}

module.exports = { CGen };
