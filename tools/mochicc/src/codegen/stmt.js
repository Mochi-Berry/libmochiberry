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
        if (d.init.type === 'ArrowFunctionExpression' || d.init.type === 'FunctionExpression') {
          this.pendingFnName = name;
        }
        const e = this.emitExpr(d.init);
        this.pendingFnName = null;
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
    for (const [nm, v] of top.entries()) {
      if (!v || v.params || !v.cname || !v.type) continue;
      if (typeof v.type === 'string' && (v.type.startsWith('classref:') ||
          v.type === 'promise_resolver' || v.type === 'promise_rejecter')) continue;
      captured.push({ name: nm, cname: v.cname, field: v.baseCname || v.cname,
        cell: v.cell || null, type: this.asyncNormType(v.type), elemType: v.elemType });
    }
    return captured;
  },
  /* Ratakan blok, pecah multi-await & await di kondisi if/init for
     jadi temp var berurutan supaya tiap suspend satu await. */
  expandAsyncStmts(stmts) {
    const out = [];
    for (const st of stmts) {
      if (st.type === 'BlockStatement') { out.push(...this.expandAsyncStmts(st.body)); continue; }
      if (st.type === 'TryStatement') {
        if (st.finalizer) { out.push(st); continue; }
        if (st.handler && (this.stmtHasAwait(st.block) ||
            this.stmtHasControl(st.block, ['ThrowStatement','ReturnStatement']))) {
          out.push(st);
        } else {
          out.push(...this.expandAsyncStmts(st.block.body));
        }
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
            init: { type: 'AwaitExpression', argument: st.test.type === 'AwaitExpression' ? st.test.argument : st.test } }] },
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
        : st.type === 'ReturnStatement' ? st.argument : null;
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
    const lines = [];
    if (st && st.argument) {
      const e = this.emitExpr(st.argument);
      for (const l of (e.pre || [])) lines.push('    ' + l);
      lines.push('    mochi_promise_resolve(__promise, ' + this.box(e.code, e.type) + ');');
    } else {
      lines.push('    mochi_promise_resolve(__promise, mochi_undef());');
    }
    lines.push(opts.returnMode === 'fn' ? '    return __promise;' : '    return;');
    return lines;
  },
  emitAsyncSegment(stmts, sym, capturedIn, segIdx, opts) {
    opts = opts || {};
    const returnMode = opts.returnMode || (segIdx > 0 ? 'void' : 'fn');
    const segOpts = { ...opts, returnMode };
    stmts = this.expandAsyncStmts(stmts);
    this.pushScope();
    const lines = [];
    for (const c of capturedIn) {
      if (segIdx > 0 && opts.declareFromCtx !== false && c.cell) {
        // sel bersama diteruskan sebagai pointer, binding deref sel ctx
        this.declare(c.name, { cname: '(*__ctx->' + (c.field || c.cname) + ')',
          baseCname: c.field || c.cname, cell: '__ctx->' + (c.field || c.cname),
          type: c.type, elemType: c.elemType });
      } else {
        this.declare(c.name, { cname: c.cname, baseCname: c.field,
          cell: c.cell || null, type: c.type, elemType: c.elemType });
      }
    }
    if (segIdx > 0 && opts.declareFromCtx !== false) {
      for (const c of capturedIn) {
        if ((opts.skipCtxDeclare || []).includes(c.name)) continue;
        if (c.cell) continue;
        lines.push('    ' + this.cTypeName(c.type) + ' ' + c.cname + ' = __ctx->' + (c.field || c.cname) + ';');
      }
    }
    const savedInd = this.ind;
    this.ind = 1;
    const finish = (ls) => { this.ind = savedInd; this.popScope(); return ls; };
    for (let i = 0; i < stmts.length; i++) {
      const st = stmts[i];
      const rest = stmts.slice(i + 1);
      if (st.type === '__ClearCatch') { segOpts.catch = null; continue; }
      if (st.type === '__ClearFinally') {
        segOpts.finStack = (segOpts.finStack || []).slice(0, -1); continue;
      }
      if (st.type === 'TryStatement' && (st.handler || st.finalizer)) {
        const fin = st.finalizer ? st.finalizer.body : null;
        const finStack = fin ? [...(segOpts.finStack || []), fin] : segOpts.finStack;
        let catchOpt;
        if (st.handler) {
          const param = st.handler.param && st.handler.param.type === 'Identifier'
            ? st.handler.param.name : null;
          catchOpt = { param, body: fin
            ? [...st.handler.body.body, { type: '__ClearCatch' }, ...fin,
               { type: '__ClearFinally' }, ...rest]
            : [...st.handler.body.body, { type: '__ClearCatch' }, ...rest] };
        } else {
          const param = '__fin_e_' + (this.tmp++);
          catchOpt = { param, body: [{ type: '__ClearCatch' },
            { type: '__ClearFinally' }, ...fin,
            { type: 'ThrowStatement',
              argument: { type: 'Identifier', name: param } }] };
        }
        lines.push(...this.emitAsyncSegment(
          fin ? [...st.block.body, { type: '__ClearCatch' }, ...fin,
                 { type: '__ClearFinally' }, ...rest]
              : [...st.block.body, { type: '__ClearCatch' }, ...rest],
          sym, this.currentCaptured(), segIdx,
          { ...segOpts, finStack, declareFromCtx: false, catch: catchOpt }));
        return finish(lines);
      }
      if (st.type === 'ThrowStatement' && !segOpts.catch &&
          (segOpts.finStack || []).length) {
        const finStack = segOpts.finStack;
        const tmp = '__fin_thr_' + (this.tmp++);
        lines.push(...this.emitAsyncSegment([
          { type: 'VariableDeclaration', kind: 'const', declarations: [{
            type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp },
            init: st.argument }] },
          ...finStack[finStack.length - 1],
          { type: 'ThrowStatement',
            argument: { type: 'Identifier', name: tmp } },
        ], sym, this.currentCaptured(), segIdx,
          { ...segOpts, finStack: finStack.slice(0, -1),
            declareFromCtx: false }));
        return finish(lines);
      }
      if (st.type === 'ThrowStatement') {
        const e = this.emitExpr(st.argument);
        for (const l of (e.pre || [])) lines.push('    ' + l);
        if (segOpts.catch) {
          const param = segOpts.catch.param;
          if (param) {
            lines.push('    mochi_val ' + this.cName(param) + ' = ' + this.box(e.code, e.type) + ';');
            this.declare(param, { cname: this.cName(param), type: 'mochi_val' });
          }
          lines.push(...this.emitAsyncSegment(segOpts.catch.body, sym,
            this.currentCaptured(), segIdx,
            { ...segOpts, catch: null, declareFromCtx: false }));
        } else {
          lines.push('    mochi_promise_reject(__promise, ' + this.box(e.code, e.type) + ');');
          lines.push(returnMode === 'fn' ? '    return __promise;' : '    return;');
        }
        return finish(lines);
      }
      if (st.type === 'ReturnStatement') {
        const finStack = segOpts.finStack || [];
        if (finStack.length) {
          const fin = finStack[finStack.length - 1];
          const seq = [];
          let ret = st;
          if (st.argument) {
            const tmp = '__fin_ret_' + (this.tmp++);
            seq.push({ type: 'VariableDeclaration', kind: 'const', declarations: [{
              type: 'VariableDeclarator', id: { type: 'Identifier', name: tmp },
              init: st.argument }] });
            ret = { type: 'ReturnStatement',
              argument: { type: 'Identifier', name: tmp } };
          }
          lines.push(...this.emitAsyncSegment([...seq, ...fin, ret], sym,
            this.currentCaptured(), segIdx,
            { ...segOpts, finStack: finStack.slice(0, -1),
              catch: null, declareFromCtx: false }));
          return finish(lines);
        }
        lines.push(...this.asyncReturnLines(st, segOpts));
        return finish(lines);
      }
      if ((st.type === 'BreakStatement' || st.type === 'ContinueStatement') &&
          opts.loop && (segOpts.finStack || []).length) {
        const finStack = segOpts.finStack;
        lines.push(...this.emitAsyncSegment(
          [...finStack[finStack.length - 1], st], sym,
          this.currentCaptured(), segIdx,
          { ...segOpts, finStack: finStack.slice(0, -1),
            catch: null, declareFromCtx: false }));
        return finish(lines);
      }
      if ((st.type === 'BreakStatement' || st.type === 'ContinueStatement') && opts.loop) {
        if (st.type === 'BreakStatement') {
          lines.push(...this.emitAsyncSegment(opts.loop.breakStmts, sym,
            this.currentCaptured(), segIdx, { ...segOpts, loop: opts.loop.outerLoop, tailLines: opts.loop.outerTailLines, declareFromCtx: false }));
        } else {
          lines.push(...opts.loop.continueLines.map(l => '    ' + l));
          lines.push('    return;');
        }
        return finish(lines);
      }
      if (st.type === 'IfStatement' &&
          (this.stmtHasAwait(st.consequent) || (st.alternate && this.stmtHasAwait(st.alternate)) ||
           this.stmtHasControl(st.consequent, ['ReturnStatement','BreakStatement','ContinueStatement']) ||
           (st.alternate && this.stmtHasControl(st.alternate, ['ReturnStatement','BreakStatement','ContinueStatement'])))) {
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
        } else if (rest.length || opts.tailLines) {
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
           this.stmtHasControl(st.body, ['ReturnStatement']))) {
        lines.push(...this.emitAsyncLoop(st, rest, sym, segOpts));
        return finish(lines);
      }
      const info = this.stmtAwaitInfo(st);
      if (!info) {
        if (this.stmtHasAwait(st)) this.warnings.push('await bersarang: dievaluasi sinkron (belum continuation)');
        lines.push(...this.emitStmt(st));
        continue;
      }
      // titik suspend
      const e = this.emitExpr(info.arg);
      for (const l of (e.pre || [])) lines.push('    ' + l);
      const isPromise = e.type === 'promise' || e.type === 'mochi_val';
      const awaitField = { name: '__await_' + (this.tmp++), cname: null,
        type: isPromise ? 'mochi_val' : this.asyncNormType(e.type), elemType: e.elemType };
      awaitField.cname = awaitField.name;
      if (!isPromise) {
        lines.push('    ' + this.cTypeName(awaitField.type) + ' ' + awaitField.cname + ' = ' +
          this.coerce(e.code, e.type, awaitField.type) + ';');
      }
      const captured = this.currentCaptured();
      captured.push(awaitField);
      const ctxName = '__async_ctx_' + (this.tmp++);
      const thunkName = '__async_cont_' + (this.tmp++);
      const fields = captured.map(c => '    ' + this.cTypeName(c.type) +
        (c.cell ? ' *' : ' ') + (c.field || c.cname) + ';').join('\n');
      this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
      const ctxVar = '__ctx_' + (this.tmp++);
      lines.push('    struct ' + ctxName + ' *' + ctxVar + ' = (struct ' + ctxName +
        ' *)mochi_alloc(sizeof(struct ' + ctxName + '));');
      for (const c of captured) {
        if (isPromise && c === awaitField) continue;
        lines.push('    ' + ctxVar + '->' + (c.field || c.cname) + ' = ' +
          (c.cell || c.cname) + ';');
      }
      const rebuilt = this.rebuildAwaitStmt(st, awaitField.cname, false);
      const contBody = this.emitAsyncSegment([rebuilt, ...rest], sym, captured, segIdx + 1,
        { ...segOpts, returnMode: 'void', declareFromCtx: true });
      this.fnLines = this.fnLines || [];
      if (isPromise) {
        const promCode = e.type === 'promise' ? e.code : 'mochi_promise_resolved(' + e.code + ')';
        this.structDefs.push('static void ' + thunkName + '(void *__arg, mochi_val __value, int __rejected);');
        lines.push('    mochi_promise_then(' + promCode + ', ' + thunkName + ', ' + ctxVar + ');');
        let catchLines = '    if (__rejected) { mochi_promise_reject(__ctx->__promise, __value); return; }\n';
        if (segOpts.catch) {
          const param = segOpts.catch.param;
          const catchCaptured = [...captured];
          if (param) catchCaptured.push({ name: param, cname: this.cName(param), type: 'mochi_val' });
          const catchBody = this.emitAsyncSegment(segOpts.catch.body, sym, catchCaptured,
            segIdx + 1, { ...segOpts, catch: null, returnMode: 'void',
              declareFromCtx: true, skipCtxDeclare: param ? [param] : [] });
          catchLines = '    if (__rejected) {\n' +
            (param ? '        mochi_val ' + this.cName(param) + ' = __value;\n' : '') +
            catchBody.map(l => '    ' + l).join('\n') + '\n        return;\n    }\n';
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
      lines.push(returnMode === 'fn' ? '    return __promise;' : '    return;');
      return finish(lines);
    }
    if (opts.tailLines) {
      lines.push(...opts.tailLines.map(l => '    ' + l));
    } else {
      lines.push(...this.asyncReturnLines(null, segOpts));
    }
    return finish(lines);
  },
  /* Loop dengan await di badan: fungsi rekursif per iterasi. Ctx loop
     membawa lokal + __promise; selesai loop menjalankan sisa segment. */
  emitAsyncLoop(st, rest, sym, opts) {
    const lines = [];
    let testNode = null, updateNode = null, bodyStmts, headLines = [];
    if (st.type === 'ForStatement') {
      if (st.init) {
        if (st.init.type === 'VariableDeclaration') lines.push(...this.emitVarDecl(st.init));
        else { const e = this.emitExpr(st.init); lines.push('    ' + e.code + ';'); }
      }
      testNode = st.test; updateNode = st.update;
      bodyStmts = st.body.type === 'BlockStatement' ? st.body.body : [st.body];
    } else if (st.type === 'WhileStatement' || st.type === 'DoWhileStatement') {
      testNode = st.test;
      bodyStmts = st.body.type === 'BlockStatement' ? st.body.body : [st.body];
      if (st.type === 'DoWhileStatement') this.warnings.push('do-while await: diperlakukan while (cek dulu)');
    } else { // ForOf
      const right = this.emitExpr(st.right);
      for (const l of (right.pre || [])) lines.push('    ' + l);
      const arrVar = '__forof_arr_' + (this.tmp++);
      const idxVar = '__forof_i_' + (this.tmp++);
      const loopVar = st.left.type === 'VariableDeclaration'
        ? st.left.declarations[0].id.name : st.left.name;
      lines.push('    mochi_array *' + arrVar + ' = ' + right.code + ';');
      lines.push('    int ' + idxVar + ' = 0;');
      lines.push('    mochi_val ' + this.cName(loopVar) + ' = mochi_undef();');
      this.declare(arrVar, { cname: arrVar, type: 'arr' });
      this.declare(idxVar, { cname: idxVar, type: 'int' });
      this.declare(loopVar, { cname: this.cName(loopVar), type: 'mochi_val' });
      testNode = null;
      headLines = [this.cName(loopVar) + ' = mochi_array_get(' + arrVar + ', ' + idxVar + ');'];
      updateNode = { type: 'UpdateExpression', operator: '++', prefix: false,
        argument: { type: 'Identifier', name: idxVar } };
      bodyStmts = st.body.type === 'BlockStatement' ? st.body.body : [st.body];
      st = { ...st, __forofTest: idxVar + ' < (int)' + arrVar + '->len' };
    }
    if ((testNode && this.stmtHasAwait(testNode)) || (updateNode && this.stmtHasAwait(updateNode))) {
      this.warnings.push('await di test/update loop: dievaluasi sinkron');
    }
    const captured = this.currentCaptured();
    const ctxName = '__async_loop_ctx_' + (this.tmp++);
    const loopName = '__async_loop_' + (this.tmp++);
    const fields = captured.map(c => '    ' + this.cTypeName(c.type) +
      (c.cell ? ' *' : ' ') + (c.field || c.cname) + ';').join('\n');
    this.structDefs.push('struct ' + ctxName + ' {\n' + (fields || '    int __pad;') + '\n};');
    this.structDefs.push('static void ' + loopName + '(void *__arg);');
    const buildCall = (inLoop) => {
      const v = '__loop_ctx_' + (this.tmp++);
      const ls = ['struct ' + ctxName + ' *' + v + ' = (struct ' + ctxName +
        ' *)mochi_alloc(sizeof(struct ' + ctxName + '));'];
      for (const c of captured) ls.push(v + '->' + (c.field || c.cname) + ' = ' +
        (c.cell ? (inLoop ? '__ctx->' + (c.field || c.cname) : c.cell) : c.cname) + ';');
      ls.push(loopName + '(' + v + ');');
      return ls;
    };
    // test + update dievaluasi dalam scope captured (di dalam fn loop)
    this.pushScope();
    for (const c of captured) this.declare(c.name, {
      cname: c.cell ? '(*__ctx->' + (c.field || c.cname) + ')' : c.cname,
      baseCname: c.field, cell: c.cell ? '__ctx->' + (c.field || c.cname) : null,
      type: c.type, elemType: c.elemType });
    let testCode = '1'; const testPre = [];
    if (st.__forofTest) testCode = st.__forofTest;
    else if (testNode) {
      const t = this.emitExpr(testNode);
      testPre.push(...(t.pre || []));
      testCode = this.toBool(t.code, t.type);
    }
    const updateLines = [];
    if (updateNode) {
      const u = this.emitExpr(updateNode);
      updateLines.push(...(u.pre || []), u.code + ';');
    }
    this.popScope();
    const tailLines = [...updateLines, ...buildCall(true), 'return;'];
    const loopOpts = { ...opts, returnMode: 'void', declareFromCtx: false,
      loop: { breakStmts: rest, continueLines: tailLines, outerLoop: opts.loop || null,
        outerTailLines: opts.tailLines } };
    const loopCaptured = captured.map(c => c.cell ? { ...c,
      cname: '(*__ctx->' + (c.field || c.cname) + ')',
      cell: '__ctx->' + (c.field || c.cname) } : c);
    const bodyLines = this.emitAsyncSegment(bodyStmts, sym, loopCaptured, 1,
      { ...loopOpts, tailLines });
    const restLines = this.emitAsyncSegment(rest, sym, loopCaptured, 1,
      { ...opts, returnMode: 'void', declareFromCtx: false });
    this.fnLines = this.fnLines || [];
    const fnBody = [];
    fnBody.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;');
    for (const c of captured) {
      if (c.cell) continue;
      fnBody.push('    ' + this.cTypeName(c.type) + ' ' + c.cname + ' = __ctx->' + (c.field || c.cname) + ';');
    }
    for (const l of testPre) fnBody.push('    ' + l);
    fnBody.push('    if (!(' + testCode + ')) {');
    fnBody.push(...restLines.map(l => '    ' + l));
    fnBody.push('        return;');
    fnBody.push('    }');
    for (const l of headLines) fnBody.push('    ' + l);
    fnBody.push(...bodyLines);
    this.fnLines.push('static void ' + loopName + '(void *__arg) {\n' + fnBody.join('\n') + '\n}');
    lines.push(...buildCall().map(l => '    ' + l));
    lines.push(opts.returnMode === 'fn' ? '    return __promise;' : '    return;');
    return lines;
  },
  emitAsyncFunctionBody(fn, sym, extraCaptured) {
    const capturedIn = sym.params.map(p => ({ name: p.name, cname: this.cName(p.name), type: p.type }));
    for (const c of (extraCaptured || [])) capturedIn.push(c);
    capturedIn.push({ name: '__promise', cname: '__promise', type: 'promise' });
    const stmts = fn.body.type === 'BlockStatement' ? fn.body.body
      : [{ type: 'ReturnStatement', argument: fn.body }];
    return ['    mochi_promise *__promise = mochi_promise_new();',
      ...this.emitAsyncSegment(stmts, sym, capturedIn, 0, { returnMode: 'fn' })];
  },
  emitFunctionDecl(fn) {
    const name = fn.id.name;
    const sym = this.analyzeFunction(fn, this.cName(name));
    const cname = sym.cname;
    this.declare(name, sym);
    const params = sym.params.map((p, i) => `${this.cTypeName(p.type)} ${this.cName(p.name)}`).join(', ');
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
