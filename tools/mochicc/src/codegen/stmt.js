// stmt.js — statement emitters.
const { CGen } = require('./core');
const { cStr, promote, isFloatLiteral, isObj, isNumeric } = require('./helpers');

Object.assign(CGen.prototype, {
  emitStmt(node) {
    this.flushPre();
    switch (node.type) {
      case 'ExpressionStatement': return this.emitExprStatement(node);
      case 'VariableDeclaration': return this.emitVarDecl(node);
      case 'FunctionDeclaration': return [];
      case 'ClassDeclaration': return [];
      case 'ReturnStatement': {
        const ind = '    '.repeat(this.ind);
        if (this.inGenerator) {
          if (node.argument) {
            const e = this.emitExpr(node.argument);
            const pre = (e.pre || []).map(p => ind + p);
            return [...pre, ind + 'mochi_gen_finish(' + this.currentGen + ', ' + this.box(e.code, e.type) + ');', ind + 'return;'];
          }
          return [ind + 'mochi_gen_finish(' + this.currentGen + ', mochi_undef());', ind + 'return;'];
        }
        const pop = this.inFrameFn ? [ind + 'mochi_frame_pop();'] : [];
        if (node.argument) {
          const e = this.emitExpr(node.argument);
          const pre = (e.pre || []).map(p => ind + p);
          const code = this.returnBox ? this.box(e.code, e.type) : e.code;
          return [...pre, ...pop, ind + 'return ' + code + ';'];
        }
        return [...pop, ind + (this.returnBox ? 'return mochi_undef();' : 'return;')];
      }
      case 'IfStatement': return this.emitIf(node);
      case 'WhileStatement': return this.emitWhile(node, false);
      case 'DoWhileStatement': return this.emitWhile(node, true);
      case 'ForStatement': return this.emitFor(node);
      case 'ForOfStatement': return this.emitForOf(node);
      case 'BreakStatement': return ['    '.repeat(this.ind) + 'break;'];
      case 'ContinueStatement': {
        const lbl = this.continueLabels[this.continueLabels.length - 1];
        return ['    '.repeat(this.ind) + (lbl ? 'goto ' + lbl + ';' : 'continue;')];
      }
      case 'BlockStatement': return this.emitBlockStmts(node);
      case 'EmptyStatement': return [];
      case 'SwitchStatement': return this.emitSwitch(node);
      case 'TryStatement': return this.emitTry(node);
      case 'ThrowStatement': {
        const e = this.emitExpr(node.argument);
        const pre = (e.pre || []).map(p => '    '.repeat(this.ind) + p);
        return [...pre, '    '.repeat(this.ind) + 'mochi_throw_uncaught(' + this.box(e.code, e.type) + ');'];
      }
      case 'DebuggerStatement': return [];
      default:
        this.warnings.push('unsupported statement: ' + node.type);
        return [];
    }
  },
  emitBlockStmts(node) {
    const body = node.type === 'BlockStatement' ? node.body : [node];
    const out = [];
    this.ind++;
    for (const st of body) {
      const r = this.emitStmt(st);
      for (const l of r) out.push(l);
    }
    this.ind--;
    return out;
  },
  emitExprStatement(node) {
    // Discarded postfix ++/--: no __old temp needed (versi-berry36).
    const ex = node.expression;
    if (ex.type === 'UpdateExpression' && !ex.prefix &&
        ex.argument.type === 'Identifier') {
      const s = this.lookup(ex.argument.name);
      const target = s ? s.cname : this.cName(ex.argument.name);
      const op = ex.operator === '++' ? '+' : '-';
      return ['    '.repeat(this.ind) + target + ' ' + op + '= 1;'];
    }
    const prevDiscarded = this.discarded;
    this.discarded = true;
    const e = this.emitExpr(node.expression);
    this.discarded = prevDiscarded;
    if (e.pre && e.pre.length) {
      const out = [];
      for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
      out.push('    '.repeat(this.ind) + '(void)(' + e.code + ');');
      return out;
    }
    if (e.type === 'void' || e.type === 'null') return ['    '.repeat(this.ind) + e.code + ';'];
    return ['    '.repeat(this.ind) + '(void)(' + e.code + ');'];
  },
  emitIf(node) {
    const cond = this.emitExpr(node.test);
    const out = [];
    out.push('    '.repeat(this.ind) + 'if (' + this.toBool(cond.code, cond.type) + ') {');
    const thenB = this.emitBlockStmts(node.consequent);
    out.push(...thenB);
    if (node.alternate) {
      out.push('    '.repeat(this.ind) + '} else {');
      const elseB = this.emitBlockStmts(node.alternate);
      out.push(...elseB);
    }
    out.push('    '.repeat(this.ind) + '}');
    return out;
  },
  emitWhile(node, isDo) {
    const ind = '    '.repeat(this.ind);
    const label = '__loop_cont_' + (this.tmp++);
    const out = [ind + 'while (1) {'];
    this.ind++;
    const ind2 = '    '.repeat(this.ind);
    const testLines = () => {
      const cond = this.emitExpr(node.test);
      const ls = (cond.pre || []).map(l => ind2 + l);
      ls.push(ind2 + 'if (!(' + this.toBool(cond.code, cond.type) + ')) break;');
      return ls;
    };
    if (!isDo) out.push(...testLines());
    this.continueLabels.push(label);
    out.push(...this.emitBlockStmts(node.body));
    this.continueLabels.pop();
    out.push(ind2 + label + ': ;');
    if (isDo) out.push(...testLines());
    this.ind--;
    out.push(ind + '}');
    return out;
  },
  emitFor(node) {
    const out = [];
    const ind = '    '.repeat(this.ind);
    const wrapBlock = node.init && node.init.type === 'VariableDeclaration' &&
      node.init.kind !== 'var';
    if (wrapBlock) { out.push(ind + '{'); this.ind++; }
    const indIn = '    '.repeat(this.ind);
    const loopCells = []; // let/const tertangkap: cell baru tiap iterasi
    if (node.init) {
      if (node.init.type === 'VariableDeclaration') {
        for (const d of node.init.declarations) {
          if ((node.init.kind === 'let' || node.init.kind === 'const') &&
              d.id.type === 'Identifier' && this.isCellName(d.id.name)) {
            let type = 'double', init = '0', elemType = null;
            if (d.init) {
              const e = this.emitExpr(d.init);
              for (const l of (e.pre || [])) out.push(ind + l);
              type = e.type; elemType = e.elemType; init = e.code;
              if (type === 'void') type = 'int';
              if (type === 'unknown') type = 'double';
              if (type === 'null') { type = 'string'; init = 'NULL'; }
            }
            const outer = this.makeCellSym(d.id.name, type, elemType);
            const iter = this.makeCellSym(d.id.name, type, elemType);
            out.push(ind + this.cellPtrType(type) + ' ' + outer.cell +
              ' = (' + this.cellPtrType(type) + ')mochi_alloc(sizeof(*' + outer.cell + '));');
            out.push(ind + '*' + outer.cell + ' = ' + this.coerce(init, type, type) + ';');
            out.push(ind + this.cellPtrType(type) + ' ' + iter.cell + ';');
            loopCells.push({ name: d.id.name, outer, iter });
            this.declare(d.id.name, outer);
          } else {
            out.push(...this.emitVarDecl({ type: 'VariableDeclaration',
              kind: node.init.kind, declarations: [d] }));
          }
        }
      } else {
        const e = this.emitExpr(node.init);
        for (const l of (e.pre || [])) out.push(ind + l);
        out.push(ind + e.code + ';');
      }
    }
    const label = '__loop_cont_' + (this.tmp++);
    out.push(ind + 'while (1) {');
    this.ind++;
    const ind2 = '    '.repeat(this.ind);
    if (node.test) {
      const t = this.emitExpr(node.test);
      for (const l of (t.pre || [])) out.push(ind2 + l);
      out.push(ind2 + 'if (!(' + this.toBool(t.code, t.type) + ')) break;');
    }
    for (const c of loopCells) {
      out.push(ind2 + c.iter.cell + ' = (' +
        this.cellPtrType(c.iter.type) + ')mochi_alloc(sizeof(*' + c.iter.cell + '));');
      out.push(ind2 + '*' + c.iter.cell + ' = *' + c.outer.cell + ';');
      this.declare(c.name, c.iter);
    }
    this.continueLabels.push(label);
    out.push(...this.emitBlockStmts(node.body));
    this.continueLabels.pop();
    out.push(ind2 + label + ': ;');
    for (const c of loopCells) {
      out.push(ind2 + '*' + c.outer.cell + ' = *' + c.iter.cell + ';');
      this.declare(c.name, c.outer);
    }
    if (node.update) {
      const upd = node.update;
      if (upd.type === 'UpdateExpression' && !upd.prefix &&
          upd.argument.type === 'Identifier') {
        const s = this.lookup(upd.argument.name);
        const target = s ? s.cname : this.cName(upd.argument.name);
        out.push(ind2 + target + ' ' + (upd.operator === '++' ? '+' : '-') + '= 1;');
      } else {
        const u = this.emitExpr(upd);
        for (const l of (u.pre || [])) out.push(ind2 + l);
        out.push(ind2 + '(void)(' + u.code + ');');
      }
    }
    this.ind--;
    out.push(ind + '}');
    if (wrapBlock) { this.ind--; out.push(ind + '}'); }
    return out;
  },
  emitForOf(node) {
    const right = this.emitExpr(node.right);
    const ind0 = '    '.repeat(this.ind);
    if (right.type === 'gen') {
      const out = [];
      for (const l of (right.pre || [])) out.push(ind0 + l);
      const res = this.temp('gres');
      let loopVar, kind = null;
      if (node.left.type === 'VariableDeclaration') { loopVar = node.left.declarations[0].id.name; kind = node.left.kind; }
      else loopVar = node.left.name;
      out.push(ind0 + 'mochi_val __gen_src = ' + right.code + ';');
      out.push(ind0 + 'for (;;) {');
      this.ind++;
      const ind2 = '    '.repeat(this.ind);
      out.push(ind2 + 'mochi_val ' + res + ' = mochi_gen_next((mochi_gen *)(__gen_src).v.obj, mochi_undef());');
      out.push(ind2 + 'if (((mochi_iter_result *)' + res + '.v.obj)->done) break;');
      this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
      out.push(ind2 + 'mochi_val ' + this.cName(loopVar) + ' = ((mochi_iter_result *)' + res + '.v.obj)->value;');
      out.push(...this.emitBlockStmts(node.body));
      this.ind--;
      out.push(ind0 + '}');
      return out;
    }
    let arr = right.code;
    const preArr = [];
    if (right.type !== 'arr') {
      const t = this.temp('iter');
      preArr.push('mochi_array *' + t + ' = mochi_iterable_to_array(' + this.box(right.code, right.type) + ');');
      preArr.push('if (!' + t + ') ' + t + ' = mochi_array_new();');
      arr = t;
    }
    const idx = this.temp('i');
    const val = this.temp('v');
    const ind = '    '.repeat(this.ind);
    const out = [];
    for (const l of (right.pre || [])) out.push(ind + l);
    for (const l of preArr) out.push(ind + l);
    let loopVar, kind = null;
    if (node.left.type === 'VariableDeclaration') {
      loopVar = node.left.declarations[0].id.name;
      kind = node.left.kind;
    } else {
      loopVar = node.left.name;
    }
    const cellified = this.isCellName(loopVar) && kind;
    let sharedSym = null;
    if (cellified && kind === 'var') {
      const decl = this.declareVarLines(loopVar, 'mochi_val', null,
        'mochi_undef()', 'mochi_val', { global: this.scopes.length === 1, reuse: true });
      sharedSym = decl.sym;
      for (const l of decl.lines) out.push(ind + l);
    }
    out.push(ind + `for (size_t ${idx} = 0; ${idx} < (${arr})->len; ${idx}++) {`);
    this.ind++;
    const ind2 = '    '.repeat(this.ind);
    out.push(ind2 + `mochi_val ${val} = (${arr})->items[${idx}];`);
    if (cellified && kind !== 'var') {
      // let/const for-of: binding baru tiap iterasi
      const decl = this.declareVarLines(loopVar, 'mochi_val', null, val, 'mochi_val');
      for (const l of decl.lines) out.push(ind2 + l);
    } else if (sharedSym) {
      this.declare(loopVar, sharedSym);
      out.push(ind2 + `${sharedSym.cname} = ${val};`);
    } else {
      const existing = !kind && this.lookup(loopVar);
      if (existing && existing.cell) {
        out.push(ind2 + `${existing.cname} = ${val};`);
      } else {
        this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
        out.push(ind2 + `mochi_val ${this.cName(loopVar)} = ${val};`);
      }
    }
    out.push(...this.emitBlockStmts(node.body));
    this.ind--;
    out.push(ind + '}');
    return out;
  },
  /* Switch di-lower ke if-chain + flag state: discriminant & case
     test dievaluasi sekali berurutan (===), default di posisi mana
     pun, fallthrough jalan, break = state 999. Bentuk ini bisa
     di-await di dalam case karena segment async menangani If. */
  lowerSwitch(node) {
    const disc = '__sw_disc_' + (this.tmp++);
    const state = '__sw_state_' + (this.tmp++);
    const id = (name) => ({ type: 'Identifier', name });
    const lit = (v) => ({ type: 'Literal', value: v });
    const decl = (name, init) => ({ type: 'VariableDeclaration', kind: 'let',
      declarations: [{ type: 'VariableDeclarator', id: id(name), init }] });
    const assign = (name, v) => ({ type: 'ExpressionStatement', expression: {
      type: 'AssignmentExpression', operator: '=', left: id(name), right: lit(v) } });
    const breakToFlag = (stmts) => stmts.map(st => {
      if (!st || typeof st !== 'object') return st;
      if (st.type === 'BreakStatement' && !st.label) return assign(state, 999);
      if (['ForStatement','WhileStatement','DoWhileStatement','ForOfStatement',
           'SwitchStatement','FunctionDeclaration','FunctionExpression',
           'ArrowFunctionExpression'].includes(st.type)) return st;
      const clone = { ...st };
      for (const k of Object.keys(clone)) {
        if (Array.isArray(clone[k])) clone[k] = breakToFlag(clone[k]);
        else if (clone[k] && typeof clone[k] === 'object' && clone[k].type)
          clone[k] = breakToFlag([clone[k]])[0];
      }
      return clone;
    });
    let defaultIdx = 999;
    node.cases.forEach((c, i) => { if (!c.test) defaultIdx = i; });
    const out = [decl(disc, node.discriminant), decl(state, lit(defaultIdx))];
    let chain = null;
    for (let i = node.cases.length - 1; i >= 0; i--) {
      const c = node.cases[i];
      if (!c.test) continue;
      chain = { type: 'IfStatement',
        test: { type: 'BinaryExpression', operator: '===', left: id(disc), right: c.test },
        consequent: { type: 'BlockStatement', body: [assign(state, i)] },
        alternate: chain ? { type: 'BlockStatement', body: [chain] } : null };
    }
    if (chain) out.push(chain);
    node.cases.forEach((c, i) => {
      out.push({ type: 'IfStatement',
        test: { type: 'BinaryExpression', operator: '<=', left: id(state), right: lit(i) },
        consequent: { type: 'BlockStatement', body: breakToFlag(c.consequent) },
        alternate: null });
    });
    return out;
  },
  emitSwitch(node) {
    const out = [];
    for (const st of this.lowerSwitch(node)) out.push(...this.emitStmt(st));
    return out;
  },
  emitTry(node) {
    if (node.handler) {
      this.warnings.push('try/catch sinkron best-effort: catch tidak di-unwind (async fn penuh)');
    }
    const out = [];
    out.push(...this.emitBlockStmts(node.block));
    if (node.finalizer) out.push(...this.emitBlockStmts(node.finalizer));
    return out;
  },
  emitVarDecl(node) {
    const out = [];
    for (const d of node.declarations) {
      if (d.id.type === 'ObjectPattern' || d.id.type === 'ArrayPattern') {
        out.push(...this.emitPattern(d));
        continue;
      }
      const name = d.id.name;
      const cname = this.cName(name);
      let type, init, elemType;
      if (d.init) {
        if (d.init.type === 'ArrowFunctionExpression' || d.init.type === 'FunctionExpression') {
          this.pendingFnName = name;
        }
        const e = this.emitExpr(d.init);
        this.pendingFnName = null;
        if (e.pre) for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
        if (e.sym) { this.declare(name, e.sym); continue; }
        type = e.type;
        elemType = e.elemType;
        if (type === 'int' && this.doubleVars && this.doubleVars.has(name)) type = 'double';
        if (type === 'void') type = 'int';
        if (type === 'unknown') type = 'double';
        init = e.code;
        if (type === 'null') { type = 'string'; init = 'NULL'; }
      } else {
        type = 'double';
        init = '0';
      }
      const decl = this.declareVarLines(name, type, elemType, init, type,
        { global: this.scopes.length === 1, reuse: node.kind === 'var' });
      for (const l of decl.lines) out.push('    '.repeat(this.ind) + l);
    }
    return out;
  },
  emitPattern(d) {
    const out = [];
    if (!d.init) return out;
    const e = this.emitExpr(d.init);
    if (e.pre) for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
    this.declarePattern(d.id, e.code, e.type, out, this.scopes.length === 1);
    return out;
  },
  /* Deklarasi destructuring rekursif: Identifier / default
     (AssignmentPattern) / nested Array+Object / RestElement.
     Dulu emitPattern cuma membaca prop.value.name / el.name polos:
     let {x=1}=o, let [a,...r]=arr, nested -> name undefined ->
     codegen crash; rest objek diam-diam dilewati -> undeclared.
     Nilai sumber dimaterialkan ke temp dulu (RHS call sekali,
     default boleh merujuk binding sebelumnya: let [a,b=a+1]=[5]). */
  declarePattern(pat, code, type, out, global) {
    const ind = '    '.repeat(this.ind);
    const push = (l) => out.push(ind + l);
    if (pat.type === 'Identifier') {
      let dtype = type;
      // Binding pola dulu bypass promosi: let [s]=[0.5]; s+=0.5 ->
      // mochi_val ditimpa double (gcc error), let {x}={x:0}; x+=0.5
      // -> int truncasi. Nama di doubleVars naik ke double.
      if ((dtype === 'int' || dtype === 'mochi_val' || dtype === 'unknown') &&
          this.doubleVars && this.doubleVars.has(pat.name)) dtype = 'double';
      if (dtype === 'unknown' || dtype === 'void') dtype = 'double';
      if (dtype === 'undefined') { dtype = 'mochi_val'; code = 'mochi_undef()'; type = 'mochi_val'; }
      const decl = this.declareVarLines(pat.name, dtype, null, code, type, { global });
      for (const l of decl.lines) push(l);
      return;
    }
    if (pat.type === 'AssignmentPattern') {
      // Sumber bertipe konkret selalu defined di dunia typed ini:
      // default tidak pernah terpicu dan tidak boleh dievaluasi.
      if (type !== 'mochi_val' && type !== 'unknown' && type !== 'undefined') {
        this.declarePattern(pat.left, code, type, out, global);
        return;
      }
      const tmp = this.temp('dflt');
      push(`mochi_val ${tmp} = ${type === 'undefined' ? 'mochi_undef()' : this.box(code, type)};`);
      const d = this.emitExpr(pat.right);
      if (d.pre) for (const p of d.pre) push(p);
      if (pat.left.type === 'Identifier' && isNumeric(d.type)) {
        // Default numerik -> binding double: nilai hadir bisa double
        // ([x=1]=[0.5] -> 0.5, int akan truncasi), default double
        // tidak hilang ({x=0.5}={} lalu x+=0.5 tetap double).
        const decl = this.declareVarLines(pat.left.name, 'double', null,
          `(${tmp}.kind == MOCHI_UNDEF ? ${this.toNum(d.code, d.type)} : mochi_val_num(${tmp}))`,
          'double', { global });
        for (const l of decl.lines) push(l);
        return;
      }
      const val = `(${tmp}.kind == MOCHI_UNDEF ? ${this.box(d.code, d.type)} : ${tmp})`;
      this.declarePattern(pat.left, val, 'mochi_val', out, global);
      return;
    }
    if (pat.type === 'ArrayPattern') {
      let arr = code;
      if (type === 'mochi_val' || type === 'unknown') {
        const tmp = this.temp('darr');
        push(`mochi_val ${tmp} = ${this.box(code, type)};`);
        arr = this.temp('arr');
        push(`mochi_array *${arr} = (${tmp}.kind == MOCHI_ARR ? ${tmp}.v.arr : mochi_array_new());`);
      } else if (type !== 'arr') {
        this.warnings.push('array destructuring declaration from non-array');
        arr = this.temp('arr');
        push(`mochi_array *${arr} = mochi_array_new();`);
      } else {
        const tmp = this.temp('arr');
        push(`mochi_array *${tmp} = ${code};`);
        arr = tmp;
      }
      pat.elements.forEach((el, i) => {
        if (!el) return;
        if (el.type === 'RestElement') {
          // Rest = array BARU berisi sisa (copy), bukan alias sumber.
          const rest = this.temp('rest');
          const ri = this.temp('ri');
          push(`mochi_array *${rest} = mochi_array_new();`);
          push(`for (size_t ${ri} = ${i}; ${ri} < ${arr}->len; ${ri}++) mochi_array_push(${rest}, ${arr}->items[${ri}]);`);
          if (el.argument.type === 'Identifier') {
            const decl = this.declareVarLines(el.argument.name, 'arr', 'mochi_val',
              rest, 'arr', { global });
            for (const l of decl.lines) push(l);
          } else {
            this.warnings.push('rest element target unsupported in declaration');
          }
          return;
        }
        this.declarePattern(el, `mochi_array_get(${arr}, ${i})`, 'mochi_val', out, global);
      });
      return;
    }
    if (pat.type === 'ObjectPattern') {
      if (isObj(type) || (typeof type === 'string' && type.startsWith('class:'))) {
        const fields = (this.structFields && this.structFields[type]) || {};
        const obj = this.temp('dobj');
        push(`${this.cTypeName(type)} ${obj} = ${code};`);
        const picked = new Set();
        for (const prop of pat.properties) {
          if (prop.type === 'RestElement') {
            // Rest objek: struct baru berisi field yang tidak diambil,
            // disintesis + dedupe per shape seperti emitObject.
            const restFields = Object.keys(fields).filter(k => !picked.has(k));
            const sig = restFields.map(k => k + ':' + fields[k].type).join(',');
            let structName = this.structs[sig];
            if (!structName) {
              structName = 'obj_' + (this.structCounter++);
              this.structs[sig] = structName;
              const def = ['struct ' + structName + ' {'];
              if (!restFields.length) def.push('    int __empty;');
              for (const k of restFields)
                def.push('    ' + this.cTypeName(fields[k].type) + ' ' + k + ';');
              def.push('};');
              this.structDefs.push(def.join('\n'));
              this.structFields = this.structFields || {};
              this.structFields[structName] = {};
              for (const k of restFields)
                this.structFields[structName][k] = { type: fields[k].type };
              this.structFields['obj:' + structName] = this.structFields[structName];
            }
            const rest = this.temp('rest');
            push(`struct ${structName} *${rest} = (struct ${structName} *)mochi_alloc(sizeof(struct ${structName}));`);
            for (const k of restFields) push(`${rest}->${k} = ${obj}->${k};`);
            if (prop.argument.type === 'Identifier') {
              const decl = this.declareVarLines(prop.argument.name,
                'obj:' + structName, null, rest, 'obj:' + structName, { global });
              for (const l of decl.lines) push(l);
            } else {
              this.warnings.push('rest element target unsupported in declaration');
            }
            continue;
          }
          const key = prop.key.name || prop.key.value;
          picked.add(String(key));
          if (fields[key]) {
            this.declarePattern(prop.value, `${obj}->${key}`, fields[key].type, out, global);
          } else {
            // Kunci tidak ada di shape: undefined -> default terpicu.
            this.declarePattern(prop.value, 'mochi_undef()', 'undefined', out, global);
          }
        }
        return;
      }
      if (type === 'mochi_val' || type === 'unknown') {
        const tmp = this.temp('dobj');
        push(`mochi_val ${tmp} = ${this.box(code, type)};`);
        const picked = new Set();
        for (const prop of pat.properties)
          if (prop.type === 'Property')
            picked.add(String(prop.key.name ?? prop.key.value));
        for (const prop of pat.properties) {
          if (prop.type !== 'Property') {
            // Rest deklarasi dari sumber dinamis: binding mochi_val
            // berisi dynobj hasil enumerasi shape registry.
            if (prop.argument.type === 'Identifier') {
              const pickedArr = [...picked].map(k => cStr(k)).join(', ');
              const rest = this.temp('rest');
              push(`static const char *const ${rest}_picked[] = { ${pickedArr || 'NULL'} };`);
              push(`mochi_val ${rest} = mochi_obj_rest(${tmp}, ${rest}_picked, ${picked.size});`);
              const decl = this.declareVarLines(prop.argument.name,
                'mochi_val', null, rest, 'mochi_val', { global });
              for (const l of decl.lines) push(l);
            } else {
              this.warnings.push('rest element target unsupported in declaration');
            }
            continue;
          }
          const key = String(prop.key.name ?? prop.key.value);
          this.declarePattern(prop.value,
            `mochi_val_get(${tmp}, ${cStr(key)})`, 'mochi_val', out, global);
        }
        return;
      }
      this.warnings.push('object destructuring declaration from non-object');
      return;
    }
    this.warnings.push('unsupported destructuring declaration target: ' + pat.type);
  },
  /* Async CPS: badan dipotong di titik await, sisa jadi continuation.
     Blok diratakan, if bercabang menduplikasi sisa, loop jadi fungsi
     rekursif per iterasi, return me-resolve Promise async fn sehingga
     peng-await menerima nilainya. Lokal ditangkap by-value ke ctx. */
  collectAwaits(node, out) {
    out = out || [];
    if (!node || typeof node !== 'object') return out;
    if (Array.isArray(node)) { node.forEach(n => this.collectAwaits(n, out)); return out; }
    if (node.type === 'AwaitExpression') { out.push(node); return out; }
    if (node.type === 'ArrowFunctionExpression' || node.type === 'FunctionExpression' ||
        node.type === 'FunctionDeclaration') return out;
    Object.keys(node).forEach(k => { if (k !== 'loc') this.collectAwaits(node[k], out); });
    return out;
  },
  stmtAwaitInfo(st) {
    let holder = null, kind = null, name = null;
    if (st.type === 'ExpressionStatement' && st.expression.type === 'AssignmentExpression' &&
        st.expression.operator === '=' && st.expression.left.type === 'Identifier') {
      holder = st.expression.right; kind = 'assign'; name = st.expression.left.name;
    } else if (st.type === 'ExpressionStatement') {
      holder = st.expression; kind = 'expr';
    } else if (st.type === 'VariableDeclaration' && st.declarations.length === 1 &&
        st.declarations[0].init && st.declarations[0].id.type === 'Identifier') {
      holder = st.declarations[0].init; kind = 'var'; name = st.declarations[0].id.name;
    } else if (st.type === 'ReturnStatement' && st.argument) {
      holder = st.argument; kind = 'return';
    } else if (st.type === 'ThrowStatement' && st.argument) {
      holder = st.argument; kind = 'throw';
    } else return null;
    const awaits = this.collectAwaits(holder);
    if (awaits.length !== 1) return null;
    return { kind, name, arg: awaits[0].argument, holder };
  },
  rebuildAwaitStmt(st, fieldName, firstOnly) {
    const clone = JSON.parse(JSON.stringify(st, (k, v) => k === 'loc' ? undefined : v));
    let done = false;
    const replace = (n) => {
      if (!n || typeof n !== 'object') return n;
      if (Array.isArray(n)) return n.map(replace);
      if (n.type === 'AwaitExpression' && !(firstOnly && done)) {
        done = true;
        return { type: 'Identifier', name: fieldName };
      }
      if (n.type === 'ArrowFunctionExpression' || n.type === 'FunctionExpression') return n;
      for (const k of Object.keys(n)) n[k] = replace(n[k]);
      return n;
    };
    return replace(clone);
  },
  stmtHasAwait(node) {
    return this.collectAwaits(node).length > 0;
  },
  stmtHasControl(node, kinds, inLoop) {
    if (!node || typeof node !== 'object') return false;
    if (Array.isArray(node)) return node.some(n => this.stmtHasControl(n, kinds, inLoop));
    if (node.type === 'ArrowFunctionExpression' || node.type === 'FunctionExpression' ||
        node.type === 'FunctionDeclaration') return false;
    if (kinds.includes(node.type)) {
      if ((node.type === 'BreakStatement' || node.type === 'ContinueStatement') && inLoop) return false;
      return true;
    }
    const nestedLoop = ['ForStatement','WhileStatement','DoWhileStatement',
      'ForOfStatement','SwitchStatement'].includes(node.type);
    return Object.keys(node).some(k => k !== 'loc' &&
      this.stmtHasControl(node[k], kinds, inLoop || nestedLoop));
  },
  asyncNormType(t) {
    return t === 'unknown' || !t ? 'double' : t === 'void' ? 'int' : t === 'null' ? 'string' : t;
  },
  currentCaptured() {
    const top = this.scopes[this.scopes.length - 1];
    const captured = [];
    const seenFields = new Set();
    for (const [nm, v] of top.entries()) {
      if (!v || v.params || !v.cname || !v.type) continue;
      if (typeof v.type === 'string' && v.type.startsWith('classref:')) continue;
      if (v.type === 'promise_resolver' || v.type === 'promise_rejecter') {
        captured.push({ name: nm, cname: v.cname, type: 'promise',
          cell: null, field: v.cname + '_' + nm, resolver: v.type });
        continue;
      }
      const desc = this.capturedFromSym(nm, v);
      if (seenFields.has(desc.field)) continue;
      seenFields.add(desc.field);
      captured.push(desc);
    }
    return captured;
  },
  /* Ratakan blok, pecah multi-await & await di kondisi if/init for
     jadi temp var berurutan supaya tiap suspend satu await. */
  expandAsyncStmts(stmts) {
    const out = [];
    for (const st of stmts) {
      if (st.type === 'BlockStatement') { out.push(...this.expandAsyncStmts(st.body)); continue; }
      if (st.type === 'SwitchStatement') { out.push(...this.expandAsyncStmts(this.lowerSwitch(st))); continue; }
      if (st.type === 'TryStatement') {
        if (st.finalizer) { out.push(st); continue; }
        if (st.handler && (this.stmtHasAwait(st.block) || this.stmtHasAwait(st.handler.body) ||
            this.stmtHasControl(st.block, ['ThrowStatement', 'ReturnStatement', 'BreakStatement', 'ContinueStatement']))) {
          out.push(st);
        } else {
          out.push(...this.expandAsyncStmts(st.block.body));
        }
        continue;
      }
      if (st.type === 'ForOfStatement' && this.stmtHasAwait(st.right)) {
        const tmp = '__forof_src_' + (this.tmp++);
        out.push(...this.expandAsyncStmts([
          { type: 'VariableDeclaration', kind: 'const', declarations: [{
            type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp }, init: st.right }] },
          { ...st, right: { type: 'Identifier', name: tmp } },
        ]));
        continue;
      }
      if (st.type === 'VariableDeclaration' && st.declarations.length > 1 &&
          st.declarations.some(d => d.init && this.stmtHasAwait(d.init))) {
        for (const d of st.declarations) {
          out.push(...this.expandAsyncStmts([{ type: 'VariableDeclaration', kind: st.kind, declarations: [d] }]));
        }
        continue;
      }
      if (st.type === 'IfStatement' && this.stmtHasAwait(st.test)) {
        const tmp = '__await_cond_' + (this.tmp++);
        out.push(...this.expandAsyncStmts([
          { type: 'VariableDeclaration', kind: 'const', declarations: [{
            type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp },
            init: st.test }] },
          { ...st, test: { type: 'Identifier', name: tmp } },
        ]));
        continue;
      }
      if (st.type === 'ForStatement' && st.init && this.stmtHasAwait(st.init)) {
        const initStmt = st.init.type === 'VariableDeclaration' ? st.init
          : { type: 'ExpressionStatement', expression: st.init };
        out.push(...this.expandAsyncStmts([initStmt, { ...st, init: null }]));
        continue;
      }
      const holder = st.type === 'VariableDeclaration' && st.declarations.length === 1 ? st.declarations[0].init
        : st.type === 'ExpressionStatement' ? st.expression
        : st.type === 'ReturnStatement' ? st.argument
        : st.type === 'ThrowStatement' ? st.argument : null;
      if (holder && this.collectAwaits(holder).length > 1) {
        const first = this.collectAwaits(holder)[0];
        const tmp = '__await_tmp_' + (this.tmp++);
        const rebuilt = this.rebuildAwaitStmt(st, tmp, true);
        out.push(...this.expandAsyncStmts([
          { type: 'VariableDeclaration', kind: 'const', declarations: [{
            type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp },
            init: { type: 'AwaitExpression', argument: first.argument } }] },
          rebuilt,
        ]));
        continue;
      }
      out.push(st);
    }
    return out;
  },
  asyncReturnLines(st, opts) {
    const promiseVar = opts.promiseVar || '__promise';
    const lines = [];
    if (st && st.argument) {
      const e = this.emitExpr(st.argument);
      for (const l of (e.pre || [])) lines.push('    ' + l);
      lines.push('    mochi_promise_resolve(' + promiseVar + ', ' + this.box(e.code, e.type) + ');');
    } else {
      lines.push('    mochi_promise_resolve(' + promiseVar + ', mochi_undef());');
    }
    lines.push(opts.returnMode === 'fn' ? '    return __promise;'
      : opts.returnMode === 'break' ? '    break;' : '    return;');
    return lines;
  },
  stmtHasFinally(node) {
    if (!node || typeof node !== 'object') return false;
    if (Array.isArray(node)) return node.some(n => this.stmtHasFinally(n));
    if (node.type === 'ArrowFunctionExpression' || node.type === 'FunctionExpression' ||
        node.type === 'FunctionDeclaration') return false;
    if (node.type === 'TryStatement' && node.finalizer) return true;
    return Object.keys(node).some(k => k !== 'loc' && this.stmtHasFinally(node[k]));
  },
  /* Segment async CPS. Completion (normal/return/throw/break/continue)
     yang melintasi finally menjalankan badan finally dulu sebagai
     segment sendiri (boleh await), lalu completion asal di-dispatch
     ulang; completion dari finally sendiri menimpa yang asal.
     opts: catch {body,param,outerCatch,finallyStack,loop,tailLines,
     tailStmts}, finallyStack [frame...] frame {stmts,outerCatch,
     outerStack,loop,tailLines,tailStmts,interceptBreak},
     loop {breakStmts,continueStmts,continueTailLines,outerLoop,
     outerTailLines,outerTailStmts,entryFinallyStack}. */
  emitAsyncSegment(stmts, sym, capturedIn, segIdx, opts) {
    opts = opts || {};
    const returnMode = opts.returnMode || (segIdx > 0 ? 'void' : 'fn');
    const segOpts = { ...opts, returnMode, skipCtxDeclare: [],
      catch: opts.catch || null, finallyStack: opts.finallyStack || [] };
    stmts = this.expandAsyncStmts(stmts);
    this.pushScope();
    const lines = [];
    for (const c of capturedIn) this.declareCaptured(c);
    if (segIdx > 0 && opts.declareFromCtx !== false) {
      lines.push(...this.capturedDeclLines(capturedIn, opts.skipCtxDeclare || []));
    }
    const promiseVar = segOpts.promiseVar || '__promise';
    const savedInd = this.ind;
    this.ind = 1;
    const finish = (ls) => { this.ind = savedInd; this.popScope(); return ls; };
    const frameOpts = (frame) => ({ ...segOpts, catch: frame.outerCatch,
      finallyStack: frame.outerStack, loop: frame.loop || null,
      tailLines: null, tailStmts: null, declareFromCtx: false });
    const dispatchCatch = (catchInfo, valueCode, capturedBase, dOpts) => {
      dOpts = dOpts || {};
      const ls = [];
      const captured = [...capturedBase];
      const skip = [];
      if (catchInfo.param) {
        const decl = this.declareVarLines(catchInfo.param, 'mochi_val', null,
          valueCode, 'mochi_val');
        for (const l of decl.lines) ls.push('    ' + l);
        captured.push(this.capturedFromSym(catchInfo.param, decl.sym));
        skip.push(catchInfo.param);
      }
      ls.push(...this.emitAsyncSegment(catchInfo.body, sym, captured,
        dOpts.declareFromCtx ? segIdx + 1 : segIdx,
        { ...segOpts, catch: catchInfo.outerCatch,
          finallyStack: catchInfo.finallyStack || [],
          loop: catchInfo.loop || null,
          tailLines: catchInfo.tailLines, tailStmts: catchInfo.tailStmts,
          returnMode: dOpts.returnMode || returnMode,
          declareFromCtx: !!dOpts.declareFromCtx, skipCtxDeclare: skip }));
      return ls;
    };
    const dispatchFinallyValue = (frame, kind, valueCode, capturedBase, dOpts) => {
      dOpts = dOpts || {};
      const ls = [];
      const temp = '__fin_' + kind + '_' + (this.tmp++);
      const decl = this.declareVarLines(temp, 'mochi_val', null, valueCode, 'mochi_val');
      for (const l of decl.lines) ls.push('    ' + l);
      const captured = [...capturedBase, this.capturedFromSym(temp, decl.sym)];
      const completion = kind === 'return'
        ? { type: 'ReturnStatement', argument: { type: 'Identifier', name: temp } }
        : { type: 'ThrowStatement', argument: { type: 'Identifier', name: temp } };
      ls.push(...this.emitAsyncSegment([...frame.stmts, completion], sym, captured,
        dOpts.declareFromCtx ? segIdx + 1 : segIdx,
        { ...frameOpts(frame), returnMode: dOpts.returnMode || returnMode,
          declareFromCtx: !!dOpts.declareFromCtx, skipCtxDeclare: [temp] }));
      return ls;
    };
    for (let i = 0; i < stmts.length; i++) {
      const st = stmts[i];
      const rest = stmts.slice(i + 1);
      if (st.type === '__RestoreCatch') { segOpts.catch = st.catch || null; continue; }
      if (st.type === '__FinallyNormal') {
        const frame = st.frame;
        lines.push(...this.emitAsyncSegment([...frame.stmts, ...st.rest], sym,
          this.currentCaptured(), segIdx,
          { ...frameOpts(frame), tailLines: frame.tailLines,
            tailStmts: frame.tailStmts }));
        return finish(lines);
      }
      if (st.type === '__LoopBody') {
        segOpts.loop = st.loop;
        segOpts.tailStmts = st.tailStmts;
        segOpts.tailLines = st.tailLines;
        segOpts.finallyStack = st.finallyStack;
        for (const c of (st.iterCells || [])) {
          lines.push('    ' + this.cellPtrType(c.iter.type) + ' ' + c.iter.cell +
            ' = (' + this.cellPtrType(c.iter.type) + ')mochi_alloc(sizeof(*' + c.iter.cell + '));');
          lines.push('    *' + c.iter.cell + ' = *' + c.outer.cell + ';');
          this.declare(c.outerName, c.outer);
          this.declare(c.name, c.iter);
        }
        continue;
      }
      if (st.type === '__LoopUpdate') {
        for (const c of (st.iterCells || [])) {
          lines.push('    *' + c.outer.cell + ' = *' + c.iter.cell + ';');
          const top = this.scopes[this.scopes.length - 1];
          top.delete(c.outerName);
          this.declare(c.name, c.outer);
        }
        continue;
      }
      if (st.type === '__LoopExit') {
        segOpts.loop = st.loop || null;
        segOpts.tailLines = st.tailLines;
        segOpts.tailStmts = st.tailStmts;
        segOpts.finallyStack = st.finallyStack || [];
        continue;
      }
      if (st.type === 'TryStatement' && (st.handler || st.finalizer)) {
        const outerCatch = segOpts.catch;
        const outerStack = segOpts.finallyStack;
        const frame = st.finalizer ? { stmts: st.finalizer.body, outerCatch,
          outerStack, loop: segOpts.loop || null,
          tailLines: segOpts.tailLines, tailStmts: segOpts.tailStmts,
          interceptBreak: true } : null;
        let catchInfo;
        if (st.handler) {
          const catchBody = st.finalizer
            ? [{ type: 'TryStatement', block: st.handler.body, handler: null,
                finalizer: st.finalizer }, ...rest]
            : [...st.handler.body.body,
                { type: '__RestoreCatch', catch: outerCatch }, ...rest];
          catchInfo = { body: catchBody,
            param: st.handler.param && st.handler.param.type === 'Identifier'
              ? st.handler.param.name : null,
            outerCatch, finallyStack: outerStack, loop: segOpts.loop || null,
            tailLines: segOpts.tailLines, tailStmts: segOpts.tailStmts };
        } else {
          const temp = '__fin_exc_' + (this.tmp++);
          catchInfo = { body: [...st.finalizer.body,
              { type: 'ThrowStatement', argument: { type: 'Identifier', name: temp } }],
            param: temp, outerCatch, finallyStack: outerStack,
            loop: segOpts.loop || null, tailLines: null, tailStmts: null };
        }
        const blockStmts = st.finalizer
          ? [...st.block.body, { type: '__FinallyNormal', frame, rest }]
          : [...st.block.body, { type: '__RestoreCatch', catch: outerCatch }, ...rest];
        lines.push(...this.emitAsyncSegment(blockStmts, sym, this.currentCaptured(),
          segIdx, { ...segOpts, catch: catchInfo,
            finallyStack: frame ? [frame, ...outerStack] : outerStack,
            declareFromCtx: false }));
        return finish(lines);
      }
      if (st.type === 'ThrowStatement' && !this.stmtHasAwait(st)) {
        const e = this.emitExpr(st.argument);
        for (const l of (e.pre || [])) lines.push('    ' + l);
        if (segOpts.catch) {
          lines.push(...dispatchCatch(segOpts.catch, this.box(e.code, e.type),
            this.currentCaptured()));
        } else if (segOpts.finallyStack.length) {
          lines.push(...dispatchFinallyValue(segOpts.finallyStack[0], 'throw',
            this.box(e.code, e.type), this.currentCaptured()));
        } else {
          lines.push('    mochi_promise_reject(' + promiseVar + ', ' + this.box(e.code, e.type) + ');');
          lines.push(returnMode === 'fn' ? '    return ' + promiseVar + ';'
            : returnMode === 'break' ? '    break;' : '    return;');
        }
        return finish(lines);
      }
      if (st.type === 'ReturnStatement' && !this.stmtHasAwait(st)) {
        if (segOpts.finallyStack.length) {
          let valueCode = 'mochi_undef()';
          if (st.argument) {
            const e = this.emitExpr(st.argument);
            for (const l of (e.pre || [])) lines.push('    ' + l);
            valueCode = this.box(e.code, e.type);
          }
          lines.push(...dispatchFinallyValue(segOpts.finallyStack[0], 'return',
            valueCode, this.currentCaptured()));
        } else {
          lines.push(...this.asyncReturnLines(st, segOpts));
        }
        return finish(lines);
      }
      if ((st.type === 'BreakStatement' || st.type === 'ContinueStatement') && opts.loop) {
        const stack = segOpts.finallyStack;
        if (stack.length && stack[0].interceptBreak) {
          const frame = stack[0];
          lines.push(...this.emitAsyncSegment([...frame.stmts, st], sym,
            this.currentCaptured(), segIdx, frameOpts(frame)));
        } else if (st.type === 'BreakStatement') {
          lines.push(...this.emitAsyncSegment(opts.loop.breakStmts, sym,
            this.currentCaptured(), segIdx,
            { ...segOpts, loop: opts.loop.outerLoop || null,
              tailLines: opts.loop.outerTailLines,
              tailStmts: opts.loop.outerTailStmts,
              finallyStack: opts.loop.entryFinallyStack || stack,
              declareFromCtx: false }));
        } else {
          lines.push(...this.emitAsyncSegment(opts.loop.continueStmts || [], sym,
            this.currentCaptured(), segIdx,
            { ...segOpts, tailLines: opts.loop.continueTailLines,
              tailStmts: null, declareFromCtx: false }));
        }
        return finish(lines);
      }
      if (st.type === 'IfStatement' &&
          (this.stmtHasAwait(st.consequent) || (st.alternate && this.stmtHasAwait(st.alternate)) ||
           this.stmtHasControl(st.consequent, ['ReturnStatement', 'BreakStatement', 'ContinueStatement', 'ThrowStatement']) ||
           (st.alternate && this.stmtHasControl(st.alternate, ['ReturnStatement', 'BreakStatement', 'ContinueStatement', 'ThrowStatement'])))) {
        const cond = this.emitExpr(st.test);
        for (const l of (cond.pre || [])) lines.push('    ' + l);
        const captured = this.currentCaptured();
        const branch = (b) => this.emitAsyncSegment(
          [...this.expandAsyncStmts(b.type === 'BlockStatement' ? b.body : [b]), ...rest],
          sym, captured, segIdx, { ...segOpts, declareFromCtx: false });
        lines.push('    if (' + this.toBool(cond.code, cond.type) + ') {');
        lines.push(...branch(st.consequent).map(l => '    ' + l));
        if (st.alternate) {
          lines.push('    } else {');
          lines.push(...branch(st.alternate).map(l => '    ' + l));
        } else if (rest.length || segOpts.tailLines || segOpts.tailStmts) {
          lines.push('    } else {');
          lines.push(...this.emitAsyncSegment(rest, sym, captured, segIdx,
            { ...segOpts, declareFromCtx: false }).map(l => '    ' + l));
        }
        lines.push('    }');
        return finish(lines);
      }
      if ((st.type === 'ForStatement' || st.type === 'WhileStatement' ||
           st.type === 'DoWhileStatement' || st.type === 'ForOfStatement') &&
          (this.stmtHasAwait(st.body) ||
           (st.test && this.stmtHasAwait(st.test)) ||
           (st.update && this.stmtHasAwait(st.update)) ||
           this.stmtHasControl(st.body, ['ReturnStatement']) ||
           this.stmtHasFinally(st.body))) {
        lines.push(...this.emitAsyncLoop(st, rest, sym, segOpts));
        return finish(lines);
      }
      const info = this.stmtAwaitInfo(st);
      if (!info) {
        if (this.stmtHasAwait(st)) this.warnings.push('await bersarang: dievaluasi sinkron (belum continuation)');
        lines.push(...this.emitStmt(st));
        continue;
      }
      // titik suspend: await selalu microtask (promise reaction /
      // queueMicrotask), tidak pernah jalan sinkron.
      const e = this.emitExpr(info.arg);
      for (const l of (e.pre || [])) lines.push('    ' + l);
      const thenableFields = isObj(e.type) ? this.structFields[e.type] : null;
      const isThenable = !!(thenableFields && thenableFields.then && thenableFields.then.type === 'closure');
      const isPromise = e.type === 'promise' || e.type === 'mochi_val' || isThenable;
      const awaitField = { name: '__await_' + (this.tmp++), cname: null,
        type: isPromise ? 'mochi_val' : this.asyncNormType(e.type),
        elemType: e.elemType, cell: null, field: null };
      awaitField.cname = awaitField.name;
      awaitField.field = awaitField.name;
      if (!isPromise) {
        lines.push('    ' + this.cTypeName(awaitField.type) + ' ' + awaitField.cname + ' = ' +
          this.coerce(e.code, e.type, awaitField.type) + ';');
      }
      const captured = this.currentCaptured();
      captured.push(awaitField);
      const ctxName = '__async_ctx_' + (this.tmp++);
      const thunkName = '__async_cont_' + (this.tmp++);
      const fields = captured.map(c => this.capturedFieldDecl(c)).join('\n');
      this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
      const ctxVar = '__ctx_' + (this.tmp++);
      lines.push('    struct ' + ctxName + ' *' + ctxVar + ' = (struct ' + ctxName +
        ' *)mochi_alloc(sizeof(struct ' + ctxName + '));');
      for (const c of captured) {
        if (isPromise && c === awaitField) continue;
        lines.push('    ' + this.capturedCopyLine(c, ctxVar));
      }
      const rebuilt = this.rebuildAwaitStmt(st, awaitField.cname, false);
      const contBody = this.emitAsyncSegment([rebuilt, ...rest], sym, captured, segIdx + 1,
        { ...segOpts, returnMode: 'void', declareFromCtx: true });
      this.fnLines = this.fnLines || [];
      if (isPromise) {
        const promCode = e.type === 'promise' ? e.code
          : isThenable ? 'mochi_promise_thenable(' + e.code + '->then)'
          : 'mochi_promise_resolved(' + e.code + ')';
        this.structDefs.push('static void ' + thunkName + '(void *__arg, mochi_val __value, int __rejected);');
        lines.push('    mochi_promise_then(' + promCode + ', ' + thunkName + ', ' + ctxVar + ');');
        let catchLines;
        if (segOpts.catch) {
          const catchBody = dispatchCatch(segOpts.catch, '__value', captured,
            { declareFromCtx: true, returnMode: 'void' });
          catchLines = '    if (__rejected) {\n' +
            catchBody.map(l => '    ' + l).join('\n') + '\n        return;\n    }\n';
        } else if (segOpts.finallyStack.length) {
          const finBody = dispatchFinallyValue(segOpts.finallyStack[0], 'throw',
            '__value', captured, { declareFromCtx: true, returnMode: 'void' });
          catchLines = '    if (__rejected) {\n' +
            finBody.map(l => '    ' + l).join('\n') + '\n        return;\n    }\n';
        } else {
          catchLines = '    if (__rejected) { mochi_promise_reject(__ctx->' + promiseVar + ', __value); return; }\n';
        }
        this.fnLines.push('static void ' + thunkName + '(void *__arg, mochi_val __value, int __rejected) {\n' +
          '    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;\n' +
          catchLines +
          '    __ctx->' + awaitField.cname + ' = __value;\n' +
          (contBody.length ? contBody.join('\n') + '\n' : '    (void)__ctx;\n') + '}');
      } else {
        this.structDefs.push('static void ' + thunkName + '(void *__arg);');
        lines.push('    mochi_queue_microtask(' + thunkName + ', ' + ctxVar + ');');
        this.fnLines.push('static void ' + thunkName + '(void *__arg) {\n' +
          '    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;\n' +
          (contBody.length ? contBody.join('\n') + '\n' : '    (void)__ctx;\n') + '}');
      }
      lines.push(returnMode === 'fn' ? '    return ' + promiseVar + ';'
            : returnMode === 'break' ? '    break;' : '    return;');
      return finish(lines);
    }
    if (segOpts.tailStmts && segOpts.tailStmts.length) {
      lines.push(...this.emitAsyncSegment(segOpts.tailStmts, sym,
        this.currentCaptured(), segIdx,
        { ...segOpts, tailStmts: null, declareFromCtx: false }));
    } else if (segOpts.tailLines) {
      lines.push(...segOpts.tailLines.map(l => '    ' + l));
    } else {
      lines.push(...this.asyncReturnLines(null, segOpts));
    }
    return finish(lines);
  },
  /* Loop async: fase test/body/update sebagai segment (await boleh di
     ketiganya). Loop fn adalah fase masuk (test, atau body untuk
     do-while); selesai body/continue masuk fase update/test, lalu
     loop fn lagi. Break keluar ke sisa segment. let tertangkap dapat
     cell iterasi baru di marker __LoopBody, update di cell luar. */
  emitAsyncLoop(st, rest, sym, opts) {
    const lines = [];
    const entryFinallyStack = opts.finallyStack || [];
    const bodyFinallyStack = entryFinallyStack.map(f => ({ ...f, interceptBreak: false }));
    if (st.type === 'ForOfStatement') {
      const right = this.emitExpr(st.right);
      for (const l of (right.pre || [])) lines.push('    ' + l);
      const arrVar = '__forof_arr_' + (this.tmp++);
      const idxVar = '__forof_i_' + (this.tmp++);
      const loopVar = st.left.type === 'VariableDeclaration'
        ? st.left.declarations[0].id.name : st.left.name;
      const kind = st.left.type === 'VariableDeclaration' ? st.left.kind : null;
      lines.push('    mochi_array *' + arrVar + ' = ' + (right.type === 'mochi_val'
        ? '(' + right.code + '.kind == MOCHI_ARR ? ' + right.code + '.v.arr : mochi_array_new())'
        : right.code) + ';');
      lines.push('    int ' + idxVar + ' = 0;');
      this.declare(arrVar, { cname: arrVar, type: 'arr' });
      this.declare(idxVar, { cname: idxVar, type: 'int' });
      const perIterCell = kind && kind !== 'var' && this.isCellName(loopVar);
      let iterDesc = null;
      if (perIterCell) {
        const iterSym = this.makeCellSym(loopVar, 'mochi_val', null);
        iterDesc = this.capturedFromSym(loopVar, iterSym);
      } else if (kind === 'var' && this.isCellName(loopVar)) {
        const decl = this.declareVarLines(loopVar, 'mochi_val', null,
          'mochi_undef()', 'mochi_val');
        for (const l of decl.lines) lines.push('    ' + l);
      } else if (!kind && this.lookup(loopVar) && this.lookup(loopVar).cell) {
        // assignment ke binding cell yang sudah ada
      } else {
        lines.push('    mochi_val ' + this.cName(loopVar) + ' = mochi_undef();');
        this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
      }
      const captured = this.currentCaptured();
      const ctxName = '__async_loop_ctx_' + (this.tmp++);
      const loopName = '__async_loop_' + (this.tmp++);
      const fields = captured.map(c => this.capturedFieldDecl(c)).join('\n');
      this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
      this.structDefs.push('static void ' + loopName + '(void *__arg);');
      const buildCall = () => {
        const v = '__loop_ctx_' + (this.tmp++);
        const ls = ['struct ' + ctxName + ' *' + v + ' = (struct ' + ctxName +
          ' *)mochi_alloc(sizeof(struct ' + ctxName + '));'];
        for (const c of captured) ls.push(this.capturedCopyLine(c, v));
        ls.push(loopName + '(' + v + ');');
        return ls;
      };
      const tailLines = [idxVar + '++;', ...buildCall(), 'return;'];
      const loopInfo = { breakStmts: rest, continueStmts: [],
        continueTailLines: tailLines, outerLoop: opts.loop || null,
        outerTailLines: opts.tailLines, outerTailStmts: opts.tailStmts,
        entryFinallyStack };
      const bodyStmts = st.body.type === 'BlockStatement' ? st.body.body : [st.body];
      const bodyCaptured = perIterCell ? [...captured, iterDesc] : captured;
      const bodyLines = this.emitAsyncSegment(bodyStmts, sym, bodyCaptured, 1,
        { ...opts, returnMode: 'void', declareFromCtx: false,
          finallyStack: bodyFinallyStack, loop: loopInfo,
          tailLines, tailStmts: null });
      const restLines = this.emitAsyncSegment(rest, sym, captured, 1,
        { ...opts, returnMode: 'void', declareFromCtx: false });
      this.fnLines = this.fnLines || [];
      const fnBody = [];
      fnBody.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;');
      fnBody.push(...this.capturedDeclLines(captured));
      fnBody.push('    if (!(' + idxVar + ' < (int)' + arrVar + '->len)) {');
      fnBody.push(...restLines.map(l => '    ' + l));
      fnBody.push('        return;');
      fnBody.push('    }');
      if (perIterCell) {
        fnBody.push('    mochi_val *' + iterDesc.cell +
          ' = (mochi_val *)mochi_alloc(sizeof(*' + iterDesc.cell + '));');
        fnBody.push('    *' + iterDesc.cell + ' = mochi_array_get(' + arrVar + ', ' + idxVar + ');');
      } else {
        const symNow = this.lookup(loopVar);
        fnBody.push('    ' + (symNow ? symNow.cname : this.cName(loopVar)) +
          ' = mochi_array_get(' + arrVar + ', ' + idxVar + ');');
      }
      fnBody.push(...bodyLines);
      this.fnLines.push('static void ' + loopName + '(void *__arg) {\n' + fnBody.join('\n') + '\n}');
      lines.push(...buildCall().map(l => '    ' + l));
      lines.push(opts.returnMode === 'fn' ? '    return __promise;'
      : opts.returnMode === 'break' ? '    break;' : '    return;');
      return lines;
    }
    // for / while / do-while
    const iterCells = [];
    if (st.type === 'ForStatement' && st.init) {
      if (st.init.type === 'VariableDeclaration') {
        for (const d of st.init.declarations) {
          if ((st.init.kind === 'let' || st.init.kind === 'const') &&
              d.id.type === 'Identifier' && this.isCellName(d.id.name)) {
            let type = 'double', init = '0', elemType = null;
            if (d.init) {
              const e = this.emitExpr(d.init);
              for (const l of (e.pre || [])) lines.push('    ' + l);
              type = e.type; elemType = e.elemType; init = e.code;
              if (type === 'void') type = 'int';
              if (type === 'unknown') type = 'double';
              if (type === 'null') { type = 'string'; init = 'NULL'; }
            }
            const outer = this.makeCellSym(d.id.name, type, elemType);
            const iter = this.makeCellSym(d.id.name, type, elemType);
            lines.push('    ' + this.cellPtrType(type) + ' ' + outer.cell +
              ' = (' + this.cellPtrType(type) + ')mochi_alloc(sizeof(*' + outer.cell + '));');
            lines.push('    *' + outer.cell + ' = ' + this.coerce(init, type, type) + ';');
            iterCells.push({ name: d.id.name, outerName: '__outer_' + d.id.name + '_' + (this.tmp++), outer, iter });
            this.declare(d.id.name, outer);
          } else {
            lines.push(...this.emitVarDecl({ type: 'VariableDeclaration',
              kind: st.init.kind, declarations: [d] }));
          }
        }
      } else {
        const e = this.emitExpr(st.init);
        for (const l of (e.pre || [])) lines.push('    ' + l);
        lines.push('    ' + e.code + ';');
      }
    }
    const captured = this.currentCaptured();
    const ctxName = '__async_loop_ctx_' + (this.tmp++);
    const loopName = '__async_loop_' + (this.tmp++);
    const fields = captured.map(c => this.capturedFieldDecl(c)).join('\n');
    this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
    this.structDefs.push('static void ' + loopName + '(void *__arg);');
    const buildCallTo = (fnName) => {
      const v = '__loop_ctx_' + (this.tmp++);
      const ls = ['struct ' + ctxName + ' *' + v + ' = (struct ' + ctxName +
        ' *)mochi_alloc(sizeof(struct ' + ctxName + '));'];
      for (const c of captured) ls.push(this.capturedCopyLine(c, v));
      ls.push(fnName + '(' + v + ');');
      return ls;
    };
    const buildCall = () => buildCallTo(loopName);
    const loopCallTail = [...buildCall(), 'return;'];
    const bodyStmts = st.body.type === 'BlockStatement' ? st.body.body : [st.body];
    const updateStmts = [];
    if (iterCells.length) updateStmts.push({ type: '__LoopUpdate', iterCells });
    if (st.type === 'ForStatement' && st.update) {
      updateStmts.push({ type: 'ExpressionStatement', expression: st.update });
    }
    const loopInfo = { breakStmts: rest, continueStmts: null,
      continueTailLines: loopCallTail, outerLoop: opts.loop || null,
      outerTailLines: opts.tailLines, outerTailStmts: opts.tailStmts,
      entryFinallyStack };
    const bodyMarker = { type: '__LoopBody', loop: loopInfo,
      tailStmts: null, tailLines: loopCallTail,
      finallyStack: bodyFinallyStack, iterCells };
    const exitMarker = { type: '__LoopExit', loop: opts.loop || null,
      tailLines: opts.tailLines, tailStmts: opts.tailStmts,
      finallyStack: entryFinallyStack };
    const testStmts = () => {
      if (!st.test) return [bodyMarker, ...bodyStmts];
      const tmp = '__loop_test_' + (this.tmp++);
      return [
        { type: 'VariableDeclaration', kind: 'const', declarations: [{
          type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp },
          init: st.test }] },
        { type: 'IfStatement',
          test: { type: 'UnaryExpression', operator: '!', prefix: true,
            argument: { type: 'Identifier', name: tmp } },
          consequent: { type: 'BlockStatement', body: [exitMarker, ...rest] },
          alternate: { type: 'BlockStatement', body: [bodyMarker, ...bodyStmts] } },
      ];
    };
    let entryStmts;
    let testFnName = null;
    if (st.type === 'DoWhileStatement') {
      // Fase test do-while fungsi terpisah: tailStmts inline akan
      // meng-unroll iterasi tanpa batas saat codegen.
      testFnName = '__async_loop_test_' + (this.tmp++);
      this.structDefs.push('static void ' + testFnName + '(void *__arg);');
      const testTail = [...buildCallTo(testFnName), 'return;'];
      bodyMarker.tailStmts = [];
      bodyMarker.tailLines = testTail;
      loopInfo.continueStmts = [];
      loopInfo.continueTailLines = testTail;
      entryStmts = [bodyMarker, ...bodyStmts];
    } else if (st.type === 'ForStatement') {
      bodyMarker.tailStmts = updateStmts;
      loopInfo.continueStmts = updateStmts;
      entryStmts = testStmts();
    } else {
      bodyMarker.tailStmts = [];
      loopInfo.continueStmts = [];
      entryStmts = testStmts();
    }
    const entryLines = this.emitAsyncSegment(entryStmts, sym, captured, 1,
      { ...opts, returnMode: 'void', declareFromCtx: false,
        finallyStack: bodyFinallyStack, tailLines: null, tailStmts: null });
    this.fnLines = this.fnLines || [];
    const fnBody = [];
    fnBody.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;');
    fnBody.push(...this.capturedDeclLines(captured));
    fnBody.push(...entryLines);
    this.fnLines.push('static void ' + loopName + '(void *__arg) {\n' + fnBody.join('\n') + '\n}');
    if (testFnName) {
      const testLines = this.emitAsyncSegment(testStmts(), sym, captured, 1,
        { ...opts, returnMode: 'void', declareFromCtx: false,
          finallyStack: bodyFinallyStack, tailLines: null, tailStmts: null });
      const testBody = [];
      testBody.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;');
      testBody.push(...this.capturedDeclLines(captured));
      testBody.push(...testLines);
      this.fnLines.push('static void ' + testFnName + '(void *__arg) {\n' + testBody.join('\n') + '\n}');
    }
    lines.push(...buildCall().map(l => '    ' + l));
    lines.push(opts.returnMode === 'fn' ? '    return __promise;'
      : opts.returnMode === 'break' ? '    break;' : '    return;');
    return lines;
  },
  emitAsyncFunctionBody(fn, sym, extraCaptured) {
    const capturedIn = [];
    const allocLines = [];
    for (const p of sym.params) {
      if (this.isCellName(p.name)) {
        const cellSym = this.makeCellSym(p.name, p.type, null);
        capturedIn.push(this.capturedFromSym(p.name, cellSym));
        allocLines.push('    ' + this.cellPtrType(p.type) + ' ' + cellSym.cell +
          ' = (' + this.cellPtrType(p.type) + ')mochi_alloc(sizeof(*' + cellSym.cell + '));');
        allocLines.push('    *' + cellSym.cell + ' = ' + this.cName(p.name) + ';');
      } else {
        capturedIn.push({ name: p.name, cname: this.cName(p.name), type: p.type,
          cell: null, field: this.cName(p.name) });
      }
    }
    for (const c of (extraCaptured || [])) {
      capturedIn.push({ ...c, cell: c.cell || null, field: c.field || c.cell || c.cname });
    }
    capturedIn.push({ name: '__promise', cname: '__promise', type: 'promise',
      cell: null, field: '__promise' });
    const stmts = fn.body.type === 'BlockStatement' ? fn.body.body
      : [{ type: 'ReturnStatement', argument: fn.body }];
    this.fnNameStack.push(sym.cname || '<anonymous>');
    const seg = this.emitAsyncSegment(stmts, sym, capturedIn, 0, { returnMode: 'fn' });
    this.fnNameStack.pop();
    return ['    mochi_promise *__promise = mochi_promise_new();',
      ...allocLines, ...seg];
  },
  emitFunctionDecl(fn) {
    const name = fn.id.name;
    const sym = this.analyzeFunction(fn, this.cName(name));
    const cname = sym.cname;
    this.declare(name, sym);
    const params = sym.params.map((p, i) => `${this.cTypeName(p.type)} ${this.cName(p.name)}`).join(', ');
    if (fn.generator) {
      /* Generator lazy stackful: body jalan di fiber ucontext runtime,
         tidak dieksekusi sampai next() pertama; yield suspend di titik
         mana pun (nested/loop/try), local utuh, sent value diteruskan. */
      const ctxName = '__gen_ctx_' + (this.tmp++);
      const bodyName = cname + '_gen_body';
      const fields = ['    mochi_gen *__gen;'];
      for (const prm of sym.params) fields.push('    ' + this.cTypeName(prm.type) + ' ' + this.cName(prm.name) + ';');
      this.structDefs.push('struct ' + ctxName + ' {\n' + fields.join('\n') + '\n};');
      this.structDefs.push('static void ' + bodyName + '(void *__ctx_);');
      this.pushScope(); this.fnDepth++; this.fnNameStack.push(name);
      const savedGen = this.inGenerator; const savedCurrent = this.currentGen;
      const savedFrame = this.inFrameFn; this.inFrameFn = 0;
      this.inGenerator = true; this.currentGen = '__gctx->__gen';
      const body = ['    struct ' + ctxName + ' *__gctx = (struct ' + ctxName + ' *)__ctx_;'];
      for (const prm of sym.params) {
        this.declare(prm.name, { cname: this.cName(prm.name), type: prm.type });
        body.push('    ' + this.cTypeName(prm.type) + ' ' + this.cName(prm.name) + ' = __gctx->' + this.cName(prm.name) + ';');
      }
      this.ind++;
      for (const st of fn.body.body) body.push(...this.emitStmt(st));
      this.ind--;
      body.push('    mochi_gen_finish(__gctx->__gen, mochi_undef());');
      this.inGenerator = savedGen; this.currentGen = savedCurrent; this.inFrameFn = savedFrame;
      this.fnDepth--; this.fnNameStack.pop(); this.popScope();
      const out = ['static void ' + bodyName + '(void *__ctx_) {', ...body, '}'];
      out.push('mochi_val ' + cname + '(' + (params || 'void') + ') {');
      out.push('    struct ' + ctxName + ' *__gctx = (struct ' + ctxName + ' *)mochi_alloc(sizeof(struct ' + ctxName + '));');
      for (const prm of sym.params) out.push('    __gctx->' + this.cName(prm.name) + ' = ' + this.cName(prm.name) + ';');
      out.push('    mochi_val __gen = mochi_gen_new(' + bodyName + ', __gctx);');
      out.push('    __gctx->__gen = (mochi_gen *)__gen.v.obj;');
      out.push('    return __gen;');
      out.push('}');
      this.ind = 1;
      return out;
    }
    const body = fn.async ? this.emitAsyncFunctionBody(fn, sym) : this.emitFunctionBody(fn, sym);
    this.ind = 0;
    const out = [`${this.cTypeName(sym.type)} ${cname}(${params || 'void'}) {`];
    this.ind = 1;
    for (const l of body) out.push(l);
    out.push('}');
    this.ind = 1;
    return out;
  }
});

module.exports = { CGen };
