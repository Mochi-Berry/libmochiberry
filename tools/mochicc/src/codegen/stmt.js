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
        if (node.argument) {
          const e = this.emitExpr(node.argument);
          const pre = (e.pre || []).map(p => '    '.repeat(this.ind) + p);
          return [...pre, '    '.repeat(this.ind) + 'return ' + e.code + ';'];
        }
        return ['    '.repeat(this.ind) + 'return;'];
      }
      case 'IfStatement': return this.emitIf(node);
      case 'WhileStatement': {
        const cond = this.emitExpr(node.test);
        const body = this.emitBlockStmts(node.body);
        return ['    '.repeat(this.ind) + 'while (' + this.toBool(cond.code, cond.type) + ') {', ...body, '    '.repeat(this.ind) + '}'];
      }
      case 'DoWhileStatement': {
        const body = this.emitBlockStmts(node.body);
        const cond = this.emitExpr(node.test);
        return ['    '.repeat(this.ind) + 'do {', ...body, '    '.repeat(this.ind) + '} while (' + this.toBool(cond.code, cond.type) + ');'];
      }
      case 'ForStatement': return this.emitFor(node);
      case 'ForOfStatement': return this.emitForOf(node);
      case 'BreakStatement': return ['    '.repeat(this.ind) + 'break;'];
      case 'ContinueStatement': return ['    '.repeat(this.ind) + 'continue;'];
      case 'BlockStatement': return this.emitBlockStmts(node);
      case 'EmptyStatement': return [];
      case 'SwitchStatement': return this.emitSwitch(node);
      case 'TryStatement': return this.emitTry(node);
      case 'ThrowStatement': {
        const e = this.emitExpr(node.argument);
        return ['    '.repeat(this.ind) + 'fprintf(stderr, "Exception: %s\\n", ' + this.toStr(e.code, e.type) + ');'];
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
    const e = this.emitExpr(node.expression);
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
  emitFor(node) {
    const out = [];
    let init = '';
    if (node.init) {
      if (node.init.type === 'VariableDeclaration') {
        const d = this.emitVarDecl(node.init);
        init = d.join(' ').replace(/\s+/g, ' ').replace(/;\s*$/, ';');
        if (d.length > 1) init = d[0];
      } else {
        const e = this.emitExpr(node.init);
        init = e.code;
      }
    }
    let test = '';
    if (node.test) {
      const t = this.emitExpr(node.test);
      test = this.toBool(t.code, t.type);
    }
    let upd = '';
    if (node.update) {
      const u = this.emitExpr(node.update);
      upd = u.code;
    }
    out.push('    '.repeat(this.ind) + 'for (' + init + '; ' + test + '; ' + upd + ') {');
    const body = this.emitBlockStmts(node.body);
    out.push(...body);
    out.push('    '.repeat(this.ind) + '}');
    return out;
  },
  emitForOf(node) {
    const right = this.emitExpr(node.right);
    if (right.type !== 'arr') {
      this.warnings.push('for-of over non-array; treating as array');
    }
    const arr = right.code;
    const idx = this.temp('i');
    const val = this.temp('v');
    // declare loop variable as a real C variable in this scope
    let loopVar;
    if (node.left.type === 'VariableDeclaration') {
      loopVar = node.left.declarations[0].id.name;
      this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
    } else {
      loopVar = node.left.name;
      this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
    }
    const out = [];
    out.push('    '.repeat(this.ind) + `for (size_t ${idx} = 0; ${idx} < (${arr})->len; ${idx}++) {`);
    this.ind++;
    out.push('    '.repeat(this.ind) + `mochi_val ${val} = (${arr})->items[${idx}];`);
    out.push('    '.repeat(this.ind) + `mochi_val ${this.cName(loopVar)} = ${val};`);
    const body = this.emitBlockStmts(node.body);
    out.push(...body);
    this.ind--;
    out.push('    '.repeat(this.ind) + '}');
    return out;
  },
  emitSwitch(node) {
    const disc = this.emitExpr(node.discriminant);
    const out = [];
    let first = true;
    for (const c of node.cases) {
      let cond;
      if (c.test) {
        const t = this.emitExpr(c.test);
        if (disc.type === 'string' || t.type === 'string') {
          cond = `(strcmp(${disc.code}, ${t.code}) == 0)`;
        } else {
          cond = `(${this.toNum(disc.code, disc.type)} == ${this.toNum(t.code, t.type)})`;
        }
      } else {
        cond = null; // default
      }
      if (cond) {
        out.push('    '.repeat(this.ind) + (first ? 'if (' : 'else if (') + cond + ') {');
      } else {
        out.push('    '.repeat(this.ind) + (first ? '' : '} else ') + '{');
      }
      first = false;
      this.ind++;
      for (const st of c.consequent) {
        if (st.type === 'BreakStatement') continue;
        out.push(...this.emitStmt(st));
      }
      this.ind--;
    }
    if (out.length) out.push('    '.repeat(this.ind) + '}');
    return out;
  },
  emitTry(node) {
    this.warnings.push('try/catch is best-effort: catch emits to stderr, no unwinding');
    const out = [];
    const body = this.emitBlockStmts(node.block);
    out.push(...body);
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
        const e = this.emitExpr(d.init);
        if (e.pre) for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
        if (e.sym) { this.declare(name, e.sym); continue; }
        type = e.type;
        elemType = e.elemType;
        if (type === 'void') type = 'int';
        if (type === 'unknown') type = 'double';
        init = e.code;
        if (type === 'null') { type = 'string'; init = 'NULL'; }
      } else {
        type = 'double';
        init = '0';
      }
      this.declare(name, { cname, type, elemType });
      const t = this.cTypeName(type);
      out.push('    '.repeat(this.ind) + `${t} ${cname} = ${this.coerce(init, type, type)};`);
    }
    return out;
  },
  emitPattern(d) {
    const out = [];
    if (d.id.type === 'ObjectPattern') {
      if (!d.init) return out;
      const e = this.emitExpr(d.init);
      if (e.pre) for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
      if (isObj(e.type)) {
        for (const prop of d.id.properties) {
          if (prop.type !== 'Property') continue;
          const key = prop.key.name;
          const target = prop.value.name;
          const tname = this.cName(target);
          const ftype = this.structFields[e.type] && this.structFields[e.type][key]
            ? this.structFields[e.type][key].type : 'double';
          this.declare(target, { cname: tname, type: ftype });
          out.push('    '.repeat(this.ind) + `${this.cTypeName(ftype)} ${tname} = ${e.code}->${key};`);
        }
      } else {
        this.warnings.push('object destructuring from non-object');
      }
    } else if (d.id.type === 'ArrayPattern') {
      if (!d.init) return out;
      const e = this.emitExpr(d.init);
      if (e.pre) for (const p of e.pre) out.push('    '.repeat(this.ind) + p);
      const arr = this.temp('arr');
      out.push('    '.repeat(this.ind) + `mochi_array *${arr} = ${e.code};`);
      d.id.elements.forEach((el, i) => {
        if (!el) return;
        const name = el.name;
        const cname = this.cName(name);
        this.declare(name, { cname, type: 'mochi_val' });
        out.push('    '.repeat(this.ind) + `mochi_val ${cname} = mochi_array_get(${arr}, ${i});`);
      });
    }
    return out;
  },
  /* Await di statement teratas badan async fn: badan dipotong di titik
     await, sisanya diantrekan sebagai microtask (urutan FIFO benar).
     Variabel lokal + param ditangkap by-value ke struct ctx. Await
     bersarang di blok/ekspresi rumit tetap sinkron + warning. */
  stmtAwaitInfo(st) {
    // Satu await di ekspresi teratas statement: var/assign/expr.
    // await 40 + 2 == (await 40) + 2: sisa ekspresi dibangun ulang di
    // continuation dengan nilai await sebagai identifier tangkapan.
    let holder = null, kind = null, name = null;
    if (st.type === 'ExpressionStatement' && st.expression.type === 'AssignmentExpression' &&
        st.expression.operator === '=' && st.expression.left.type === 'Identifier') {
      holder = st.expression.right; kind = 'assign'; name = st.expression.left.name;
    } else if (st.type === 'ExpressionStatement') {
      holder = st.expression; kind = 'expr';
    } else if (st.type === 'VariableDeclaration' && st.declarations.length === 1 &&
        st.declarations[0].init && st.declarations[0].id.type === 'Identifier') {
      holder = st.declarations[0].init; kind = 'var'; name = st.declarations[0].id.name;
    } else return null;
    const awaits = [];
    const collect = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(collect); return; }
      if (n.type === 'AwaitExpression') { awaits.push(n); return; }
      if (n.type === 'ArrowFunctionExpression' || n.type === 'FunctionExpression') return;
      Object.keys(n).forEach(k => { if (k !== 'loc') collect(n[k]); });
    };
    collect(holder);
    if (awaits.length !== 1) return null;
    return { kind, name, arg: awaits[0].argument, holder };
  },
  rebuildAwaitStmt(st, info, fieldName) {
    const clone = JSON.parse(JSON.stringify(st, (k, v) => k === 'loc' ? undefined : v));
    const replace = (n) => {
      if (!n || typeof n !== 'object') return n;
      if (Array.isArray(n)) return n.map(replace);
      if (n.type === 'AwaitExpression') return { type: 'Identifier', name: fieldName };
      for (const k of Object.keys(n)) n[k] = replace(n[k]);
      return n;
    };
    return replace(clone);
  },
  stmtHasAwait(node) {
    if (!node || typeof node !== 'object') return false;
    if (Array.isArray(node)) return node.some(n => this.stmtHasAwait(n));
    if (node.type === 'AwaitExpression') return true;
    if (node.type === 'ArrowFunctionExpression' || node.type === 'FunctionExpression' ||
        node.type === 'FunctionDeclaration') return false;
    return Object.keys(node).some(k => k !== 'loc' && this.stmtHasAwait(node[k]));
  },
  emitAsyncSegment(stmts, sym, capturedIn, segIdx) {
    const norm = (t) => t === 'unknown' || !t ? 'double' : t === 'void' ? 'int' : t === 'null' ? 'string' : t;
    this.pushScope();
    const lines = [];
    for (const c of capturedIn) this.declare(c.name, { cname: c.cname, type: c.type, elemType: c.elemType });
    if (segIdx > 0) {
      for (const c of capturedIn) {
        lines.push('    ' + this.cTypeName(c.type) + ' ' + c.cname + ' = __ctx->' + c.cname + ';');
      }
    }
    const savedInd = this.ind;
    this.ind = 1;
    for (let i = 0; i < stmts.length; i++) {
      const st = stmts[i];
      const info = this.stmtAwaitInfo(st);
      if (!info) {
        if (this.stmtHasAwait(st)) this.warnings.push('await bersarang: dievaluasi sinkron (belum continuation)');
        if (segIdx > 0 && st.type === 'ReturnStatement') {
          if (st.argument) lines.push(...this.emitStmt({ type: 'ExpressionStatement', expression: st.argument }));
          lines.push('    return;');
        } else lines.push(...this.emitStmt(st));
        continue;
      }
      // titik suspend: evaluasi argumen await sekarang (sinkron), antrekan sisa
      const e = this.emitExpr(info.arg);
      for (const l of (e.pre || [])) lines.push('    ' + l);
      const awaitField = { name: '__await_' + (this.tmp++), cname: null, type: norm(e.type), elemType: e.elemType };
      awaitField.cname = awaitField.name;
      lines.push('    ' + this.cTypeName(awaitField.type) + ' ' + awaitField.cname + ' = ' +
        this.coerce(e.code, e.type, awaitField.type) + ';');
      const top = this.scopes[this.scopes.length - 1];
      const captured = [];
      for (const [nm, v] of top.entries()) {
        if (!v || v.params || !v.cname || !v.type) continue;
        if (typeof v.type === 'string' && v.type.startsWith('classref:')) continue;
        captured.push({ name: nm, cname: v.cname, type: norm(v.type), elemType: v.elemType });
      }
      if (awaitField) captured.push(awaitField);
      const ctxName = '__async_ctx_' + (this.tmp++);
      const thunkName = '__async_cont_' + (this.tmp++);
      const fields = captured.map(c => '    ' + this.cTypeName(c.type) + ' ' + c.cname + ';').join('\n');
      this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
      this.structDefs.push('static void ' + thunkName + '(void *__arg);');
      const ctxVar = '__ctx_' + (this.tmp++);
      lines.push('    struct ' + ctxName + ' *' + ctxVar + ' = (struct ' + ctxName +
        ' *)mochi_alloc(sizeof(struct ' + ctxName + '));');
      for (const c of captured) lines.push('    ' + ctxVar + '->' + c.cname + ' = ' + c.cname + ';');
      lines.push('    mochi_queue_microtask(' + thunkName + ', ' + ctxVar + ');');
      lines.push(sym.type === 'void' ? '    return;' :
        '    return ' + this.coerce('0', 'null', sym.type) + ';');
      this.ind = savedInd;
      this.popScope();
      const rebuilt = this.rebuildAwaitStmt(st, info, awaitField.cname);
      const contBody = this.emitAsyncSegment([rebuilt, ...stmts.slice(i + 1)], sym, captured, segIdx + 1);
      this.fnLines = this.fnLines || [];
      this.fnLines.push('static void ' + thunkName + '(void *__arg) {\n' +
        '    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;\n' +
        (contBody.length ? contBody.join('\n') + '\n' : '    (void)__ctx;\n') + '}');
      return lines;
    }
    this.ind = savedInd;
    this.popScope();
    return lines;
  },
  emitFunctionDecl(fn) {
    const name = fn.id.name;
    const sym = this.analyzeFunction(fn, this.cName(name));
    const cname = sym.cname;
    this.declare(name, sym);
    const params = sym.params.map((p, i) => `${this.cTypeName(p.type)} ${this.cName(p.name)}`).join(', ');
    let body;
    if (fn.async && fn.body.type === 'BlockStatement' &&
        fn.body.body.some(st => this.stmtAwaitInfo(st))) {
      const capturedIn = sym.params.map(p => ({ name: p.name, cname: this.cName(p.name), type: p.type }));
      body = this.emitAsyncSegment(fn.body.body, sym, capturedIn, 0);
    } else {
      body = this.emitFunctionBody(fn, sym);
    }
    this.ind = 0;
    const out = [`${this.cTypeName(sym.type)} ${cname}(${params}) {`];
    this.ind = 1;
    for (const l of body) out.push(l);
    out.push('}');
    this.ind = 1;
    return out;
  }
});

module.exports = { CGen };
