// expr.js — expression + type-inference methods.
const { CGen } = require('./core');
const { cStr, promote, isFloatLiteral, isNumeric, isObj } = require('./helpers');

Object.assign(CGen.prototype, {
  // Nama parameter: unwrap AssignmentPattern (default) / RestElement,
  // pola destructuring dapat nama argN. Akar error ecma2020.js:
  // (a, b = 10) -> p.name undefined -> cName(undefined).length meledak.
  paramName(p, i) {
    if (!p) return 'arg' + i;
    if (p.type === 'AssignmentPattern') return this.paramName(p.left, i);
    if (p.type === 'RestElement') return this.paramName(p.argument, i);
    return p.name || ('arg' + i);
  },
  paramDefault(p) {
    return (p && p.type === 'AssignmentPattern') ? p.right : null;
  },
  analyzeFunction(fn, cname) {
    // infer param types + return type from body
    const paramTypes = [];
    const uses = new Map();
    for (const [i, p] of fn.params.entries()) {
      uses.set(this.paramName(p, i), { double: 0, string: 0, int: 0, closure: 0 });
    }
    const scan = (node, ctx) => {
      if (!node || typeof node !== 'object') return;
      if (Array.isArray(node)) { node.forEach(n => scan(n, ctx)); return; }
      // record param usage
      if (node.type === 'Identifier' && uses.has(node.name)) {
        const u = uses.get(node.name);
        if (ctx === 'double') u.double++;
        else if (ctx === 'string') u.string++;
        else if (ctx === 'int') u.int++;
      }
      if (node.type === 'BinaryExpression') {
        // "teks" + param -> param string (konteks menyilang ke sisi lain)
        const strConcat = node.operator === '+' &&
          ((node.left.type === 'Literal' && typeof node.left.value === 'string') ||
           (node.right.type === 'Literal' && typeof node.right.value === 'string'));
        const leftCtx = strConcat ? 'string'
          : (node.operator === '/' ? 'double' : (isFloatLiteral(node.right) ? 'double' : 'int'));
        const rightCtx = strConcat ? 'string'
          : (node.operator === '/' ? 'double' : (isFloatLiteral(node.left) ? 'double' : 'int'));
        scan(node.left, leftCtx);
        scan(node.right, rightCtx);
      } else if (node.type === 'MemberExpression') {
        scan(node.object, ctx);
        if (node.computed) scan(node.property, 'int');
      } else if (node.type === 'CallExpression') {
        if (node.callee.type === 'Identifier' && uses.has(node.callee.name))
          uses.get(node.callee.name).closure++;
        scan(node.callee, ctx);
        node.arguments.forEach(a => scan(a, null));
      } else if (node.type === 'ReturnStatement') {
        if (node.argument) scan(node.argument, 'double');
      } else if (node.type === 'VariableDeclarator') {
        if (node.init) scan(node.init, null);
      } else if (node.type === 'AssignmentExpression') {
        scan(node.right, node.operator === '+' ? 'string' : 'double');
        scan(node.left, ctx);
      } else {
        for (const k in node) {
          if (k === 'loc' || k === 'start' || k === 'end' || k === 'range') continue;
          scan(node[k], ctx);
        }
      }
    };
    if (fn.body.type === 'BlockStatement') { for (const st of fn.body.body) scan(st, null); }
    else scan(fn.body, 'double'); // arrow expression body

    for (const [i, p] of fn.params.entries()) {
      const u = uses.get(this.paramName(p, i)) || { double: 0, string: 0, int: 0, closure: 0 };
      let t = 'double';
      if (u.closure > 0) t = 'closure';
      else
      if (u.string > u.double && u.string > u.int) t = 'string';
      else if (u.double === 0 && u.int > 0) t = 'int';
      else if (u.double > 0 && u.int === 0) t = 'double';
      paramTypes.push(t);
    }
    // return type
    let ret = 'void';
    let sawRet = false;
    const collectRet = (node) => {
      if (!node || typeof node !== 'object') return;
      if (Array.isArray(node)) { node.forEach(collectRet); return; }
      if (node.type === 'ReturnStatement' && node.argument) {
        sawRet = true;
        const t = this.inferExprType(node.argument);
        ret = ret === 'void' ? t : promote(ret, t);
      } else {
        for (const k in node) {
          if (k === 'loc' || k === 'start' || k === 'end') continue;
          collectRet(node[k]);
        }
      }
    };
    collectRet(fn.body);
    if (!sawRet && fn.body.type !== 'BlockStatement') { ret = this.inferExprType(fn.body); sawRet = true; }
    if (!sawRet) ret = 'void';
    if (ret === 'unknown') ret = 'double';
    const valueType = ret;
    if (fn.async) ret = 'promise';
    if (fn.generator) ret = 'gen';

    return { cname, type: ret, valueType, async: !!fn.async, params: fn.params.map((p, i) => ({ name: this.paramName(p, i), type: paramTypes[i], def: this.paramDefault(p) })), node: fn };
  },
  inferExprType(node) {
    if (!node) return 'void';
    switch (node.type) {
      case 'Literal':
        if (node.value === null) return 'null';
        if (typeof node.value === 'number') return Number.isInteger(node.value) ? 'int' : 'double';
        if (typeof node.value === 'string') return 'string';
        if (typeof node.value === 'boolean') return 'int';
        return 'unknown';
      case 'Identifier': {
        const s = this.lookup(node.name);
        return s ? s.type : 'unknown';
      }
      case 'UnaryExpression': {
        if (node.operator === 'typeof') return 'string';
        return this.inferExprType(node.argument);
      }
      case 'BinaryExpression': {
        const l = this.inferExprType(node.left);
        const r = this.inferExprType(node.right);
        switch (node.operator) {
          case '+': return promote(l, r);
          case '/': return 'double';
          case '%': return 'int';
          case '==': case '===': case '!=': case '!==':
          case '<': case '<=': case '>': case '>=': return 'int';
          case '&&': case '||': return promote(l, r);
          default: return (isNumeric(l) && isNumeric(r)) ? (l === 'double' || r === 'double' ? 'double' : 'int') : 'unknown';
        }
      }
      case 'ConditionalExpression': {
        const a = this.inferExprType(node.consequent);
        const b = this.inferExprType(node.alternate);
        return promote(a, b);
      }
      case 'CallExpression': return this.inferCallType(node);
      case 'MemberExpression': return this.inferMemberType(node);
      case 'ArrayExpression': return 'arr';
      case 'ObjectExpression': return 'unknown';
      case 'AssignmentExpression': return this.inferExprType(node.right);
      case 'SequenceExpression': return this.inferExprType(node.expressions[node.expressions.length - 1]);
      case 'TemplateLiteral': return 'string';
      case 'NewExpression':
        if (node.callee.type !== 'Identifier') return 'unknown';
        if (node.callee.name === 'Promise') return 'promise';
        if (node.callee.name === 'Set') return 'set';
        if (node.callee.name === 'Map') return 'map';
        if (['Error','TypeError','RangeError','ReferenceError','SyntaxError'].includes(node.callee.name)) return 'error';
        return 'unknown';
      case 'AwaitExpression': return 'mochi_val';
      case 'FunctionExpression': case 'ArrowFunctionExpression': return 'closure';
      case 'ThisExpression': return this.currentThis ? this.currentThis.type : 'unknown';
      default: return 'unknown';
    }
  },
  inferCallType(node) {
    const callee = node.callee;
    if (callee.type === 'Identifier') {
      const name = callee.name;
      if (name === 'parseInt' || name === 'parseFloat' || name === 'Number') return 'double';
      if (name === 'String') return 'string';
      if (name === 'Boolean' || name === 'isNaN') return 'int';
      const s = this.lookup(name);
      if (s && s.type && s.type !== 'unknown') return s.type;
      return 'unknown';
    }
    if (callee.type === 'MemberExpression') {
      const objType = this.inferExprType(callee.object);
      const prop = callee.computed ? null : callee.property.name;
      if (['then','catch','finally'].includes(prop) &&
          (objType === 'promise' || objType === 'unknown')) return 'promise';
      if (callee.object.type === 'Identifier' && callee.object.name === 'Promise' &&
          ['resolve','reject','all','race','any','allSettled'].includes(prop)) return 'promise';
      if (objType === 'arr') {
        if (prop === 'push' || prop === 'pop' || prop === 'join' || prop === 'length') return 'int';
      }
      if (objType === 'gen' && prop === 'next') return 'iterres';
      if ((objType === 'set' || objType === 'map') && ['has','delete'].includes(prop)) return 'int';
      if (objType === 'map' && prop === 'get') return 'mochi_val';
      if (objType === 'string') {
        if (['toUpperCase','toLowerCase','charAt','substring','trim','slice','replace','concat'].includes(prop)) return 'string';
        if (['indexOf','includes','endsWith','startsWith'].includes(prop)) return 'int';
      }
      return 'unknown';
    }
    return 'unknown';
  },
  inferMemberType(node) {
    const objType = this.inferExprType(node.object);
    if (typeof objType === 'string' && objType.startsWith('class:') && !node.computed) {
      const cls = this.classes[objType.slice(6)];
      const f = cls && cls.fields[node.property.name];
      return f ? f.type : 'unknown';
    }
    if (node.computed) {
      if (objType === 'arr') return 'mochi_val';
      return 'unknown';
    }
    const prop = node.property.name;
    if (objType === 'arr' && prop === 'length') return 'int';
    if ((objType === 'set' || objType === 'map') && prop === 'size') return 'int';
    if (objType === 'iterres' && prop === 'value') return 'mochi_val';
    if (objType === 'iterres' && prop === 'done') return 'int';
    if (objType === 'string' && prop === 'length') return 'int';
    if (isObj(objType)) {
      // look up field in the struct def we recorded
      const fields = this.structFields[objType];
      if (fields && fields[prop]) return fields[prop].type;
      return 'unknown';
    }
    if (objType === 'string') return 'unknown';
    return 'unknown';
  }

  /* ---------- statements ---------- */,
  emitExpr(node) {
    switch (node.type) {
      case 'Literal': return this.emitLiteral(node);
      case 'Identifier': return this.emitIdentifier(node);
      case 'UnaryExpression': return this.emitUnary(node);
      case 'BinaryExpression': return this.emitBinary(node);
      case 'LogicalExpression': return this.emitLogical(node);
      case 'AssignmentExpression': return this.emitAssign(node);
      case 'UpdateExpression': return this.emitUpdate(node);
      case 'CallExpression': return this.emitCall(node);
      case 'MemberExpression': return this.emitMember(node);
      case 'ConditionalExpression': return this.emitConditional(node);
      case 'ArrayExpression': return this.emitArray(node);
      case 'ObjectExpression': return this.emitObject(node);
      case 'SequenceExpression': {
        let last = { code: '0', type: 'int', pre: [] };
        for (const e of node.expressions) last = this.emitExpr(e);
        return last;
      }
      case 'TemplateLiteral': return this.emitTemplate(node);
      case 'FunctionExpression': return this.emitFunctionExpr(node);
      case 'ArrowFunctionExpression': return this.emitFunctionExpr(node);
      case 'ThisExpression': {
        if (this.currentThis) return { code: this.currentThis.code, type: this.currentThis.type, pre: [] };
        this.warnings.push('`this` outside class; emitted 0');
        return { code: '0', type: 'int', pre: [] };
      }
      case 'NewExpression': return this.emitNew(node);
      case 'YieldExpression': {
        if (!this.inGenerator) { this.warnings.push('yield di luar generator'); return { code: 'mochi_undef()', type: 'mochi_val', pre: [] }; }
        if (node.delegate) {
          const e = this.emitExpr(node.argument);
          const pre = [...(e.pre || [])];
          const res = this.temp('yres'); const arrT = this.temp('yarr');
          if (e.type === 'gen') {
            pre.push('mochi_val ' + res + ' = mochi_undef();');
            pre.push('mochi_val __ygen = ' + e.code + ';');
            pre.push('for (;;) { mochi_val __r = mochi_gen_next((mochi_gen *)(__ygen).v.obj, mochi_undef());');
            pre.push('  if (((mochi_iter_result *)__r.v.obj)->done) { ' + res + ' = ((mochi_iter_result *)__r.v.obj)->value; break; }');
            pre.push('  (void)mochi_gen_yield(' + this.currentGen + ', ((mochi_iter_result *)__r.v.obj)->value); }');
          } else {
            pre.push('mochi_array *' + arrT + ' = mochi_iterable_to_array(' + this.box(e.code, e.type) + ');');
            pre.push('mochi_val ' + res + ' = mochi_undef();');
            pre.push('if (' + arrT + ') for (size_t __yi = 0; __yi < ' + arrT + '->len; __yi++) (void)mochi_gen_yield(' + this.currentGen + ', ' + arrT + '->items[__yi]);');
          }
          return { code: res, type: 'mochi_val', pre };
        }
        const e = node.argument ? this.emitExpr(node.argument) : { code: '0', type: 'undefined', pre: [] };
        return { code: 'mochi_gen_yield(' + this.currentGen + ', ' + this.box(e.code, e.type) + ')', type: 'mochi_val', pre: e.pre || [] };
      }
      case 'AwaitExpression': {
        this.warnings.push('await di luar segment async: nilai promise saat ini dipakai');
        const a = this.emitExpr(node.argument);
        if (a.type === 'promise') return { code: '(' + a.code + ')->value', type: 'mochi_val', pre: a.pre || [] };
        return a;
      }
      case 'ParenthesizedExpression': return this.emitExpr(node.expression);
      default:
        this.warnings.push('unsupported expression: ' + node.type);
        return { code: '0', type: 'int', pre: [] };
    }
  },
  emitLiteral(node) {
    const v = node.value;
    if (v === null) return { code: '0', type: 'null', pre: [] };
    if (typeof v === 'number') {
      if (Number.isInteger(v) && Math.abs(v) <= 0x7fffffff) return { code: String(v), type: 'int', pre: [] };
      if (Number.isInteger(v) && Math.abs(v) <= 0x1fffffffffffff) return { code: String(v) + '.0', type: 'double', pre: [] };
      return { code: String(v), type: 'double', pre: [] };
    }
    if (typeof v === 'string') return { code: cStr(v), type: 'string', pre: [] };
    if (typeof v === 'boolean') return { code: v ? '1' : '0', type: 'int', pre: [] };
    return { code: '0', type: 'null', pre: [] };
  },
  emitIdentifier(node) {
    const s = this.lookup(node.name);
    if (s) return { code: s.cname, type: s.type, elemType: s.elemType, pre: [] };
    // builtin globals used as values
    if (node.name === 'Math' || node.name === 'console' || node.name === 'JSON' || node.name === 'undefined') {
      return { code: '0', type: node.name === 'undefined' ? 'null' : 'unknown', pre: [] };
    }
    if (node.name === 'NaN' || node.name === 'Infinity') {
      return { code: node.name === 'NaN' ? 'NAN' : 'INFINITY', type: 'double', pre: [] };
    }
    this.warnings.push('unknown identifier: ' + node.name + ' (emitted as-is; C compiler will catch it)');
    return { code: this.cName(node.name), type: 'unknown', pre: [] };
  },
  emitUnary(node) {
    if (node.operator === 'typeof') {
      const a = this.emitExpr(node.argument);
      let t = 'number';
      if (a.type === 'string') t = 'string';
      else if (a.type === 'null') t = 'object';
      else if (a.type === 'arr') t = 'object';
      else if (isObj(a.type)) t = 'object';
      else if (a.type === 'unknown') t = 'undefined';
      return { code: cStr(t), type: 'string', pre: a.pre || [] };
    }
    const a = this.emitExpr(node.argument);
    const pre = a.pre || [];
    switch (node.operator) {
      case '-': return { code: `(-(${this.toNum(a.code, a.type)}))`, type: isNumeric(a.type) ? a.type : 'double', pre };
      case '+': return { code: `(+(${this.toNum(a.code, a.type)}))`, type: isNumeric(a.type) ? a.type : 'double', pre };
      case '!': return { code: `(!(${this.toBool(a.code, a.type)}))`, type: 'int', pre };
      case '~': return { code: `(~(${this.toInt(a.code, a.type)}))`, type: 'int', pre };
      default: return { code: a.code, type: a.type, pre };
    }
  },
  emitBinary(node) {
    const l = this.emitExpr(node.left);
    const r = this.emitExpr(node.right);
    const pre = [...(l.pre || []), ...(r.pre || [])];
    const op = node.operator;
    if (op === '+' && l.type === 'mochi_val' && r.type === 'mochi_val') {
      return { code: `mochi_val_add(${l.code}, ${r.code})`, type: 'mochi_val', pre };
    }
    // string concat
    if (op === '+' && (l.type === 'string' || r.type === 'string')) {
      this.headers.add('string.h');
      const ls = this.toStr(l.code, l.type);
      const rs = this.toStr(r.code, r.type);
      return { code: `mochi_concat(${ls}, ${rs})`, type: 'string', pre };
    }
    // numeric / comparison
    const bothStr = l.type === 'string' && r.type === 'string';
    switch (op) {
      case '+': return { code: `(${this.toNum(l.code, l.type)} + ${this.toNum(r.code, r.type)})`, type: (l.type === 'mochi_val' || r.type === 'mochi_val' || promote(l.type, r.type) === 'string') ? 'double' : promote(l.type, r.type), pre };
      case '-': return { code: `(${this.toNum(l.code, l.type)} - ${this.toNum(r.code, r.type)})`, type: 'double', pre };
      case '*': return { code: `(${this.toNum(l.code, l.type)} * ${this.toNum(r.code, r.type)})`, type: 'double', pre };
      case '/': this.needMath = true; return { code: `(${this.toNum(l.code, l.type)} / ${this.toNum(r.code, r.type)})`, type: 'double', pre };
      case '%': {
        if (l.type === 'int' && r.type === 'int') return { code: `(${l.code} % ${r.code})`, type: 'int', pre };
        this.needMath = true;
        return { code: `fmod(${this.toNum(l.code, l.type)}, ${this.toNum(r.code, r.type)})`, type: 'double', pre };
      }
      case '**': this.needMath = true; return { code: `pow(${this.toNum(l.code, l.type)}, ${this.toNum(r.code, r.type)})`, type: 'double', pre };
      case '<': case '<=': case '>': case '>=': {
        if (bothStr) {
          this.headers.add('string.h');
          return { code: `(strcmp(${l.code}, ${r.code}) ${op} 0)`, type: 'int', pre };
        }
        return { code: `(${this.toNum(l.code, l.type)} ${op} ${this.toNum(r.code, r.type)})`, type: 'int', pre };
      }
      case '==': case '===': case '!=': case '!==': {
        if (l.type === 'mochi_val' || r.type === 'mochi_val') {
          const cmp = `mochi_val_eq(${this.box(l.code, l.type)}, ${this.box(r.code, r.type)})`;
          return { code: op.startsWith('!') ? `(!${cmp})` : cmp, type: 'int', pre };
        }
        if (bothStr) {
          this.headers.add('string.h');
          const cmp = `(strcmp(${l.code}, ${r.code}) == 0)`;
          return { code: op.startsWith('!') ? `(!${cmp})` : cmp, type: 'int', pre };
        }
        const eq = `(${this.toNum(l.code, l.type)} == ${this.toNum(r.code, r.type)})`;
        return { code: op.startsWith('!') ? `(!${eq})` : eq, type: 'int', pre };
      }
      case '&': case '|': case '^':
        return { code: `(${this.toInt(l.code, l.type)} ${op} ${this.toInt(r.code, r.type)})`, type: 'int', pre };
      case '<<': case '>>':
        return { code: `(${this.toInt(l.code, l.type)} ${op} ${this.toInt(r.code, r.type)})`, type: 'int', pre };
      case '>>>':
        return { code: `((unsigned int)${this.toInt(l.code, l.type)} >> ${this.toInt(r.code, r.type)})`, type: 'int', pre };
      default:
        return { code: `(${l.code} ${op} ${r.code})`, type: 'unknown', pre };
    }
  },
  emitLogical(node) {
    const l = this.emitExpr(node.left);
    const r = this.emitExpr(node.right);
    const pre = [...(l.pre || []), ...(r.pre || [])];
    const type = promote(l.type, r.type);
    if (node.operator === '&&') {
      return { code: `((${this.toBool(l.code, l.type)}) ? (${r.code}) : (${l.code}))`, type, pre };
    }
    if (node.operator === '??') {
      const notNull = l.type === 'string' ? `((${l.code}) != NULL)` : `((${l.code}) != 0)`;
      return { code: `(${notNull} ? (${this.coerce(l.code, l.type, type)}) : (${this.coerce(r.code, r.type, type)}))`, type, pre };
    }
    return { code: `((${this.toBool(l.code, l.type)}) ? (${l.code}) : (${r.code}))`, type, pre };
  },
  emitAssign(node) {
    // Elisi alokasi literal: [s] = [expr] / ({v: s} = {v: expr}) di
    // konteks statement (nilai dibuang) tidak perlu membangun
    // mochi_array/objek hanya untuk dibongkar lagi. Nilai tiap elemen
    // dimaterialkan ke temp bertipe dulu (swap aman, call sekali).
    if (this.discarded && node.operator === '=' &&
        ((node.left.type === 'ArrayPattern' && node.right.type === 'ArrayExpression') ||
         (node.left.type === 'ObjectPattern' && node.right.type === 'ObjectExpression'))) {
      const pairs = [];
      let ok = true;
      if (node.left.type === 'ArrayPattern') {
        node.left.elements.forEach((el, i) => {
          if (!el) return;
          if (el.type === 'RestElement' || !node.right.elements[i] ||
              node.right.elements[i].type === 'SpreadElement') ok = false;
          else pairs.push([el, node.right.elements[i]]);
        });
      } else {
        for (const prop of node.left.properties) {
          if (prop.type !== 'Property') { ok = false; break; }
          const key = prop.key.name || prop.key.value;
          const hit = node.right.properties.find(p => p.type === 'Property' &&
            (p.key.name || p.key.value) === key);
          if (!hit) { ok = false; break; }
          pairs.push([prop.value, hit.value]);
        }
      }
      if (ok) {
        const pre = [];
        const vals = pairs.map(([pat, vnode]) => {
          const prev = this.discarded;
          this.discarded = false;
          const v = this.emitExpr(vnode);
          this.discarded = prev;
          pre.push(...(v.pre || []));
          const tmp = this.temp('pel');
          pre.push(`${this.cTypeName(v.type)} ${tmp} = ${v.code};`);
          return [pat, tmp, v.type];
        });
        for (const [pat, tmp, t] of vals) this.emitPatternAssign(pat, tmp, t, pre);
        return { code: '0', type: 'int', pre };
      }
    }
    const r = this.emitExpr(node.right);
    const pre = [...(r.pre || [])];
    if (node.left.type === 'Identifier') {
      const s = this.lookup(node.left.name);
      const target = s ? s.cname : this.cName(node.left.name);
      let type = s ? s.type : r.type;
      if (type === 'unknown') type = r.type === 'unknown' ? 'double' : r.type;
      if (node.operator === '=') {
        const coerced = this.coerce(r.code, r.type, type);
        return { code: `${target} = ${coerced}`, type, pre };
      }
      // logical assignment ||= &&= ??=
      if (node.operator === '||=' || node.operator === '&&=' || node.operator === '??=') {
        const lt = type === 'null' ? r.type : type;
        const cond = node.operator === '??='
          ? (lt === 'string' ? `((${target}) != NULL)` : `((${target}) != 0)`)
          : this.toBool(target, lt);
        const keep = node.operator === '&&=' ? this.coerce(r.code, r.type, lt) : target;
        const take = node.operator === '&&=' ? target : this.coerce(r.code, r.type, lt);
        return { code: `${target} = (${cond} ? ${keep} : ${take})`, type: lt, pre };
      }
      // compound
      const cop = node.operator.slice(0, -1);
      if (type === 'string' && cop === '+') {
        const ls = this.toStr(target, type);
        const rs = this.toStr(r.code, r.type);
        return { code: `${target} = mochi_concat(${ls}, ${rs})`, type: 'string', pre };
      }
      const t = this.toNum(target, type);
      const rt = this.toNum(r.code, r.type);
      let expr;
      if (cop === '/') expr = `(${t} / ${rt})`;
      else if (cop === '%') expr = `fmod(${t}, ${rt})`;
      else expr = `(${t} ${cop} ${rt})`;
      return { code: `${target} = ${expr}`, type: promote(type, r.type), pre };
    }
    if (node.left.type === 'MemberExpression') {
      return this.emitMemberAssign(node, r, pre);
    }
    if ((node.left.type === 'ArrayPattern' || node.left.type === 'ObjectPattern') &&
        node.operator === '=') {
      // Dulu jatuh ke return di bawah: assignment dibuang diam-diam,
      // [s] = [s + 0.5] tidak pernah mengubah s.
      this.emitPatternAssign(node.left, r.code, r.type, pre);
      return { code: r.code, type: r.type, pre };
    }
    return { code: r.code, type: r.type, pre };
  },
  /* Assignment destructuring ke binding yang sudah ada. Nilai RHS
     dimaterialkan ke temp dulu (swap [a,b]=[b,a] aman, call sekali),
     lalu tiap target Identifier/Member di-assign dengan coerce ke
     tipe bindingnya (double hasil promosi scanDoubleVars). */
  emitPatternAssign(pat, code, type, pre) {
    if (pat.type === 'Identifier') {
      const s = this.lookup(pat.name);
      const target = s ? s.cname : this.cName(pat.name);
      const ttype = s ? s.type : type;
      pre.push(`${target} = ${this.coerce(code, type, ttype)};`);
      return;
    }
    if (pat.type === 'MemberExpression') {
      const m = this.emitMemberAssign({ left: pat }, { code, type }, pre);
      pre.push(`${m.code};`);
      return;
    }
    if (pat.type === 'AssignmentPattern') {
      const tmp = this.temp('dflt');
      pre.push(`mochi_val ${tmp} = ${this.box(code, type)};`);
      const d = this.emitExpr(pat.right);
      pre.push(...(d.pre || []));
      const val = `(${tmp}.kind == MOCHI_UNDEF ? ${this.box(d.code, d.type)} : ${tmp})`;
      this.emitPatternAssign(pat.left, val, 'mochi_val', pre);
      return;
    }
    if (pat.type === 'ArrayPattern') {
      let arr = code;
      if (type === 'mochi_val') {
        const tmp = this.temp('darr');
        pre.push(`mochi_val ${tmp} = ${code};`);
        arr = `(${tmp}).v.arr`;
      } else if (type !== 'arr') {
        this.warnings.push('array destructuring assignment from non-array');
        return;
      }
      pat.elements.forEach((el, i) => {
        if (!el) return;
        if (el.type === 'RestElement') {
          // Rest assignment: array baru berisi sisa, lalu assign biasa.
          const rest = this.temp('rest');
          const ri = this.temp('ri');
          pre.push(`mochi_array *${rest} = mochi_array_new();`);
          pre.push(`for (size_t ${ri} = ${i}; ${ri} < ${arr}->len; ${ri}++) mochi_array_push(${rest}, ${arr}->items[${ri}]);`);
          this.emitPatternAssign(el.argument, rest, 'arr', pre);
          return;
        }
        this.emitPatternAssign(el, `mochi_array_get(${arr}, ${i})`, 'mochi_val', pre);
      });
      return;
    }
    if (pat.type === 'ObjectPattern') {
      const picked = new Set();
      for (const prop of pat.properties)
        if (prop.type === 'Property') picked.add(String(prop.key.name ?? prop.key.value));
      if (isObj(type) || (typeof type === 'string' && type.startsWith('class:'))) {
        const fields = (this.structFields && this.structFields[type]) || {};
        // Materialkan sekali: code bisa call/member, jangan dievaluasi
        // ulang per field + rest (deklarasi stmt.js declarePattern sama).
        const obj = this.temp('dobj');
        pre.push(`${this.cTypeName(type)} ${obj} = ${code};`);
        for (const prop of pat.properties) {
          if (prop.type === 'RestElement') {
            this.emitObjectRestAssign(prop.argument, obj, fields, picked, pre);
            continue;
          }
          const key = prop.key.name || prop.key.value;
          if (fields[key]) {
            this.emitPatternAssign(prop.value, `${obj}->${key}`, fields[key].type, pre);
          } else {
            // Kunci tidak ada di shape: undefined -> default terpicu.
            // Dulu emit obj->key buta -> gcc error member tidak ada.
            this.emitPatternAssign(prop.value, 'mochi_undef()', 'mochi_val', pre);
          }
        }
        return;
      }
      if (type === 'mochi_val') {
        const tmp = this.temp('dobj');
        pre.push(`mochi_val ${tmp} = ${code};`);
        for (const prop of pat.properties) {
          if (prop.type === 'RestElement') {
            // Sumber dinamis: enumerasi lewat shape registry runtime
            // (mochi_obj_rest). Target ber-shape: materialisasi per
            // field lewat mochi_val_get yang kini konsultasi registry;
            // kunci ekstra di luar shape target tetap hilang (struct
            // C tidak muat) — itu batas target, bukan sumber.
            this.emitObjectRestAssign(prop.argument, tmp, null, picked, pre);
            continue;
          }
          const key = String(prop.key.name ?? prop.key.value);
          this.emitPatternAssign(prop.value,
            `mochi_val_get(${tmp}, ${cStr(key)})`, 'mochi_val', pre);
        }
        return;
      }
      this.warnings.push('object destructuring assignment from non-object');
      return;
    }
    this.warnings.push('unsupported destructuring assignment target: ' + pat.type);
  },
  /* Rest objek assignment ({x, ...rest} = src): rest = objek BARU
     berisi field yang tidak diambil (copy, bukan alias sumber).
     Dulu warning-unsupported: binding rest diam-diam tetap nilai lama.
     Target sudah terikat tipe sejak deklarasi, jadi dua jalur:
     - shape target diketahui (seed let rest = {y:0,z:0}, member
       holder.rest, class): alokasi struct target, copy per field
       dengan coerce ke tipe field target (int sumber -> double
       target tidak truncasi layout), field target yang tidak ada
       di sisa = default deterministik (typed binding tidak bisa
       undefined; mochi_alloc tidak zero-init, jangan sampah).
     - shape target tidak diketahui: sintesis struct sisa + dedupe
       per shape seperti deklarasi (stmt.js declarePattern), lalu
       assign biasa (mochi_val/null target menerima pointer-nya).
     srcFields null = sumber dinamis mochi_val: hanya jalur shape
     target yang bisa jalan, per field lewat mochi_val_get. */
  emitObjectRestAssign(target, obj, srcFields, picked, pre) {
    let targetType = null;
    if (target.type === 'Identifier') {
      const s = this.lookup(target.name);
      targetType = s ? s.type : null;
    } else if (target.type === 'MemberExpression') {
      targetType = this.inferExprType(target);
    }
    const targetFields = (isObj(targetType) ||
      (typeof targetType === 'string' && targetType.startsWith('class:')))
      ? (this.structFields && this.structFields[targetType]) : null;
    if (targetFields) {
      const structName = isObj(targetType) ? targetType.slice(4) : targetType.slice(6);
      const rest = this.temp('rest');
      pre.push(`struct ${structName} *${rest} = (struct ${structName} *)mochi_alloc(sizeof(struct ${structName}));`);
      for (const k of Object.keys(targetFields)) {
        const ftype = targetFields[k].type;
        let val;
        if (!picked.has(k) && srcFields && srcFields[k]) {
          val = this.coerce(`${obj}->${k}`, srcFields[k].type, ftype);
        } else if (!picked.has(k) && !srcFields &&
            ftype !== 'arr' && !isObj(ftype) &&
            !(typeof ftype === 'string' && ftype.startsWith('class:'))) {
          val = this.coerce(`mochi_val_get(${obj}, ${cStr(k)})`, 'mochi_val', ftype);
        } else if (ftype === 'arr') {
          val = 'mochi_array_new()';
        } else if (isObj(ftype) ||
            (typeof ftype === 'string' && ftype.startsWith('class:')) ||
            ftype === 'promise' || ftype === 'null') {
          val = 'NULL';
        } else {
          // undefined yang ter-coerce: numerik/bool 0, string
          // "undefined", mochi_val tetap undefined persis.
          val = this.coerce('mochi_undef()', 'mochi_val', ftype);
        }
        pre.push(`${rest}->${k} = ${val};`);
      }
      this.emitPatternAssign(target, rest, targetType, pre);
      return;
    }
    if (!srcFields) {
      // Dinamis + shape target tak diketahui: rest = dynobj baru hasil
      // enumerasi registry, assign sebagai mochi_val. Target skalar
      // tidak muat objek: warning jujur, binding tidak disentuh.
      if (targetType && targetType !== 'mochi_val' &&
          targetType !== 'null' && targetType !== 'unknown') {
        this.warnings.push('object rest assignment target has non-object type: ' +
          targetType + ' (seed shape first)');
        return;
      }
      const pickedArr = [...picked].map(k => cStr(k)).join(', ');
      const rest = this.temp('rest');
      pre.push(`static const char *const ${rest}_picked[] = { ${pickedArr || 'NULL'} };`);
      pre.push(`mochi_val ${rest} = mochi_obj_rest(${obj}, ${rest}_picked, ${picked.size});`);
      this.emitPatternAssign(target, rest, 'mochi_val', pre);
      return;
    }
    if (targetType && targetType !== 'mochi_val' && targetType !== 'null' &&
        targetType !== 'unknown') {
      // Binding skalar (let rest = "" / 0 / tanpa init = double):
      // tipe C-nya sudah terkunci, objek sisa tidak muat. Seed
      // shape dulu: let rest = {y: 0, z: 0} (seperti tail = [0]).
      this.warnings.push('object rest assignment target has non-object type: ' +
        targetType + ' (seed shape first)');
    }
    const restFields = Object.keys(srcFields).filter(k => !picked.has(k));
    const sig = restFields.map(k => k + ':' + srcFields[k].type).join(',');
    let structName = this.structs[sig];
    if (!structName) {
      structName = 'obj_' + (this.structCounter++);
      this.structs[sig] = structName;
      const def = ['struct ' + structName + ' {'];
      if (!restFields.length) def.push('    int __empty;');
      for (const k of restFields)
        def.push('    ' + this.cTypeName(srcFields[k].type) + ' ' + k + ';');
      def.push('};');
      this.structDefs.push(def.join('\n'));
      this.structFields = this.structFields || {};
      this.structFields[structName] = {};
      for (const k of restFields)
        this.structFields[structName][k] = { type: srcFields[k].type };
      this.structFields['obj:' + structName] = this.structFields[structName];
    }
    const rest = this.temp('rest');
    pre.push(`struct ${structName} *${rest} = (struct ${structName} *)mochi_alloc(sizeof(struct ${structName}));`);
    for (const k of restFields) pre.push(`${rest}->${k} = ${obj}->${k};`);
    this.emitPatternAssign(target, rest, 'obj:' + structName, pre);
  },
  emitUpdate(node) {
    const a = this.emitExpr(node.argument);
    const pre = a.pre || [];
    if (node.argument.type === 'Identifier') {
      const s = this.lookup(node.argument.name);
      const target = s ? s.cname : this.cName(node.argument.name);
      const type = s ? s.type : 'int';
      const op = node.operator === '++' ? '+' : '-';
      if (node.prefix) return { code: `(${target} ${op}= 1)`, type, pre };
      // postfix: preserve old value
      const tmp = this.temp('old');
      pre.push(`${this.cTypeName(type)} ${tmp} = ${target};`);
      pre.push(`${target} ${op}= 1;`);
      return { code: tmp, type, pre };
    }
    return { code: a.code, type: a.type, pre };
  },
  emitConditional(node) {
    const c = this.emitExpr(node.test);
    const a = this.emitExpr(node.consequent);
    const b = this.emitExpr(node.alternate);
    const pre = [...(c.pre || []), ...(a.pre || []), ...(b.pre || [])];
    const type = promote(a.type, b.type);
    return {
      code: `(${this.toBool(c.code, c.type)} ? ${this.coerce(a.code, a.type, type)} : ${this.coerce(b.code, b.type, type)})`,
      type, pre,
    };
  },
  emitMember(node) {
    const obj = this.emitExpr(node.object);
    const pre = [...(obj.pre || [])];
    if (node.computed) {
      const idx = this.emitExpr(node.property);
      pre.push(...(idx.pre || []));
      const o = obj.code;
      if (obj.type === 'arr') {
        const get = `mochi_array_get(${o}, ${this.toInt(idx.code, idx.type)})`;
        if (obj.elemType === 'string') return { code: `mochi_val_str(${get})`, type: 'string', pre };
        if (isObj(obj.elemType)) return { code: `((struct ${obj.elemType.slice(4)} *)(${get}).v.obj)`, type: obj.elemType, pre };
        if (obj.elemType === 'arr') return { code: `(${get}).v.arr`, type: 'arr', pre };
        if (obj.elemType === 'int') return { code: `mochi_array_get_int(${o}, ${this.toInt(idx.code, idx.type)})`, type: 'int', pre };
        if (obj.elemType === 'double') return { code: `mochi_array_get_num(${o}, ${this.toInt(idx.code, idx.type)})`, type: 'double', pre };
        return { code: get, type: 'mochi_val', pre };
      }
      if (obj.type === 'string') {
        this.headers.add('string.h');
        return { code: `mochi_char_at(${o}, ${this.toInt(idx.code, idx.type)})`, type: 'string', pre };
      }
      if (obj.type === 'mochi_val') {
        if (idx.type === 'string')
          return { code: `mochi_val_get(${o}, ${idx.code})`, type: 'mochi_val', pre };
        return { code: `mochi_val_get_index(${o}, ${this.toInt(idx.code, idx.type)})`, type: 'mochi_val', pre };
      }
      // generic object computed access -> unknown
      this.warnings.push('computed member access on non-array/string');
      return { code: `${o}->__get__`, type: 'unknown', pre };
    }
    const prop = node.property.name;
    const o = obj.code;
    if (obj.type === 'arr' && prop === 'length') return { code: `((int)((${o})->len))`, type: 'int', pre };
    if (obj.type === 'set' && prop === 'size') return { code: `((int)((mochi_set *)(${o}).v.obj)->items->len)`, type: 'int', pre };
    if (obj.type === 'map' && prop === 'size') return { code: `((int)((mochi_map *)(${o}).v.obj)->keys->len)`, type: 'int', pre };
    if (obj.type === 'iterres' && prop === 'value') return { code: `((mochi_iter_result *)(${o}).v.obj)->value`, type: 'mochi_val', pre };
    if (obj.type === 'iterres' && prop === 'done') return { code: `((mochi_iter_result *)(${o}).v.obj)->done`, type: 'int', pre };
    if (obj.type === 'string' && prop === 'length') { this.headers.add('string.h'); return { code: `((int)strlen(${o}))`, type: 'int', pre }; }
    if (obj.type === 'mochi_val' && prop === 'length') return { code: `((int)mochi_val_length(${o}))`, type: 'int', pre };
    if (obj.type === 'error' || obj.type === 'set' || obj.type === 'map' || obj.type === 'gen' || obj.type === 'iterres' || obj.type === 'closure')
      return { code: `mochi_val_get(${o}, ${cStr(prop)})`, type: 'mochi_val', pre };
    if (obj.type === 'mochi_val') return { code: `mochi_val_get(${o}, ${cStr(prop)})`, type: 'mochi_val', pre };
    if (typeof obj.type === 'string' && obj.type.startsWith('class:')) {
      const clsName = obj.type.slice(6);
      const fields = this.classes[clsName] ? this.classes[clsName].fields : {};
      if (fields[prop]) return { code: `${o}->${prop}`, type: fields[prop].type, pre };
      const found = this.lookupClassMethod(clsName, prop);
      if (found && found.m.kind === 'get') {
        return { code: found.cls.name + '_' + prop + '((struct ' + found.cls.name + ' *)' + o + ')', type: found.m.sym ? found.m.sym.type : 'double', pre };
      }
      this.warnings.push('unknown field: ' + prop + ' on ' + obj.type);
      return { code: `${o}->${prop}`, type: 'unknown', pre };
    }
    if (isObj(obj.type)) {
      const fields = this.structFields[obj.type];
      if (fields && fields[prop]) return { code: `${o}->${prop}`, type: fields[prop].type, pre };
      this.warnings.push('unknown field: ' + prop + ' on ' + obj.type);
      return { code: `${o}->${prop}`, type: 'unknown', pre };
    }
    if (obj.type === 'string') {
      // string method access without call -> treat as unknown value
      return { code: `${o}`, type: 'unknown', pre };
    }
    return { code: `${o}->${prop}`, type: 'unknown', pre };
  },
  emitMemberAssign(node, rhs, pre) {
    const op = node.operator || '=';
    const obj = this.emitExpr(node.left.object);
    pre.push(...(obj.pre || []));
    let o = obj.code;
    // Compound/logical membaca target lalu menulis: objek ber-efek
    // samping (call dsb) dimaterialkan sekali, jangan dievaluasi dua kali.
    if (op !== '=' && /[()]/.test(o) && !/^\(\*?[A-Za-z_]\w*\)$/.test(o)) {
      const tmp = this.temp('mobj');
      pre.push(`${this.cTypeName(obj.type)} ${tmp} = ${o};`);
      o = tmp;
    }
    // Nilai baru dari nilai lama + operator; ftype = tipe field/elemen.
    const combine = (curCode, ftype) => {
      if (op === '=') return this.coerce(rhs.code, rhs.type, ftype);
      if (op === '||=' || op === '&&=' || op === '??=') {
        const cond = op === '??='
          ? (ftype === 'string' ? `((${curCode}) != NULL)` : `((${curCode}) != 0)`)
          : this.toBool(curCode, ftype);
        const keep = op === '&&=' ? this.coerce(rhs.code, rhs.type, ftype) : curCode;
        const take = op === '&&=' ? curCode : this.coerce(rhs.code, rhs.type, ftype);
        return `(${cond} ? ${keep} : ${take})`;
      }
      const cop = op.slice(0, -1);
      if (ftype === 'string' && cop === '+')
        return `mochi_concat(${this.toStr(curCode, ftype)}, ${this.toStr(rhs.code, rhs.type)})`;
      const t = this.toNum(curCode, ftype);
      const rt = this.toNum(rhs.code, rhs.type);
      let expr;
      if (cop === '/') expr = `(${t} / ${rt})`;
      else if (cop === '%') { this.needMath = true; expr = `fmod(${t}, ${rt})`; }
      else if (cop === '**') { this.needMath = true; expr = `pow(${t}, ${rt})`; }
      else expr = `(${t} ${cop} ${rt})`;
      return this.coerce(expr, promote(ftype, rhs.type), ftype);
    };
    if (node.left.computed) {
      const idx = this.emitExpr(node.left.property);
      pre.push(...(idx.pre || []));
      let ix = this.toInt(idx.code, idx.type);
      if (op !== '=' && /[()]/.test(ix)) {
        const tmp = this.temp('midx');
        pre.push(`int ${tmp} = ${ix};`);
        ix = tmp;
      }
      if (op === '=') {
        const val = this.box(rhs.code, rhs.type);
        return { code: `mochi_array_set(${o}, ${ix}, ${val})`, type: 'mochi_val', pre };
      }
      // a[i] += v: baca numerik langsung, tulis boxed. Dulu operator
      // diabaikan: a[0] += 0.5 menulis 0.5, bukan menambah.
      const cur = `mochi_array_get_num(${o}, ${ix})`;
      const val = this.box(combine(cur, 'double'), 'double');
      return { code: `mochi_array_set(${o}, ${ix}, ${val})`, type: 'mochi_val', pre };
    }
    const prop = node.left.property.name;
    if (typeof obj.type === 'string' && obj.type.startsWith('class:')) {
      const fields = this.classes[obj.type.slice(6)] ? this.classes[obj.type.slice(6)].fields : {};
      const ftype = fields[prop] ? fields[prop].type : rhs.type;
      return { code: `${o}->${prop} = ${combine(`${o}->${prop}`, ftype)}`, type: ftype, pre };
    }
    if (isObj(obj.type)) {
      const fields = this.structFields[obj.type];
      const ftype = fields && fields[prop] ? fields[prop].type : rhs.type;
      return { code: `${o}->${prop} = ${combine(`${o}->${prop}`, ftype)}`, type: ftype, pre };
    }
    if (obj.type === 'mochi_val') {
      const cur = `mochi_val_get(${o}, ${cStr(prop)})`;
      const val = op === '=' ? this.box(rhs.code, rhs.type)
        : this.box(combine(cur, 'mochi_val'), 'mochi_val');
      return { code: `mochi_val_set(${o}, ${cStr(prop)}, ${val})`,
               type: 'mochi_val', pre };
    }
    if (obj.type === 'arr' && prop === 'push' && op === '=') {
      const val = this.box(rhs.code, rhs.type);
      return { code: `mochi_array_push(${o}, ${val})`, type: 'int', pre };
    }
    return { code: `${o}->${prop} = ${combine(`${o}->${prop}`, rhs.type)}`, type: rhs.type, pre };
  },
  emitArray(node) {
    const arr = this.temp('arr');
    const pre = [`mochi_array *${arr} = mochi_array_new();`];
    let elemType = null;
    for (const el of node.elements) {
      if (!el) continue;
      if (el.type === 'SpreadElement') {
        const e = this.emitExpr(el.argument);
        pre.push(...(e.pre || []));
        const t = this.temp('spread');
        pre.push('mochi_array *' + t + ' = mochi_iterable_to_array(' + this.box(e.code, e.type) + ');');
        pre.push('if (' + t + ') for (size_t __si = 0; __si < ' + t + '->len; __si++) mochi_array_push(' + arr + ', ' + t + '->items[__si]);');
        elemType = 'mochi_val';
        continue;
      }
      const e = this.emitExpr(el);
      pre.push(...(e.pre || []));
      const val = this.box(e.code, e.type);
      pre.push(`mochi_array_push(${arr}, ${val});`);
      if (elemType === null) elemType = e.type;
      else if (elemType !== e.type) elemType = 'mochi_val';
    }
    return { code: arr, type: 'arr', elemType: elemType || 'mochi_val', pre };
  },
  emitObject(node) {
    // Literal ber-spread: hasil dynobj mochi_val (enumerasi registry
    // shape pagi ini), bukan struct — kunci hasil spread baru ketahuan
    // runtime. Tanpa spread jalur struct statis tidak berubah.
    if (node.properties.some(p => p.type === 'SpreadElement'))
      return this.emitObjectSpread(node);
    // determine struct name (dedupe by shape signature)
    const fields = [];
    for (const prop of node.properties) {
      if (prop.type !== 'Property') continue;
      const key = prop.key.name;
      const e = this.emitExpr(prop.value);
      let t = e.type === 'unknown' ? 'double' : e.type;
      if (t === 'int' && this.doubleFields && this.doubleFields.has(key)) t = 'double';
      fields.push({ key, type: t, e });
    }
    const sig = fields.map(f => f.key + ':' + f.type).join(',');
    let structName = this.structs[sig];
    if (!structName) {
      structName = 'obj_' + (this.structCounter++);
      this.structs[sig] = structName;
      const def = ['struct ' + structName + ' {'];
      for (const f of fields) def.push('    ' + this.cTypeName(f.type) + ' ' + f.key + ';');
      def.push('};');
      this.structDefs.push(def.join('\n'));
      this.structFields = this.structFields || {};
      this.structFields[structName] = {};
      for (const f of fields) this.structFields[structName][f.key] = { type: f.type };
      this.structFields['obj:' + structName] = this.structFields[structName]; // lookup pakai obj.type
    }
    const tmp = this.temp('obj');
    const pre = [];
    for (const f of fields) pre.push(...(f.e.pre || []));
    pre.push(`struct ${structName} *${tmp} = (struct ${structName} *)mochi_alloc(sizeof(struct ${structName}));`);
    const curFields = this.structFields[structName];
    for (const f of fields) {
      const coerced = this.coerce(f.e.code, f.e.type, curFields[f.key].type);
      pre.push(`${tmp}->${f.key} = ${coerced};`);
    }
    return { code: tmp, type: 'obj:' + structName, pre };
  },
  /* {...src, k: v, ...lain}: bangun dynobj urut literal persis JS —
     spread menyalin own enumerable string-key sumber (registry shape/
     dynobj/array/string; null/undefined/skalar = no-op), prop biasa
     menimpa. Hasil salinan dangkal, bukan alias sumber. Getter di
     literal belum dipanggil (sisa sama seperti rest pagi). */
  emitObjectSpread(node) {
    const tmp = this.temp('obj');
    const pre = [`mochi_val ${tmp} = mochi_obj_new_dyn();`];
    for (const prop of node.properties) {
      if (prop.type === 'SpreadElement') {
        const e = this.emitExpr(prop.argument);
        pre.push(...(e.pre || []));
        pre.push(`mochi_obj_spread_into(${tmp}, ${this.box(e.code, e.type)});`);
        continue;
      }
      if (prop.kind === 'get' || prop.kind === 'set') {
        this.warnings.push('getter/setter in spread object literal not supported');
        continue;
      }
      const e = this.emitExpr(prop.value);
      pre.push(...(e.pre || []));
      let keyCode;
      if (prop.computed) {
        const k = this.emitExpr(prop.key);
        pre.push(...(k.pre || []));
        keyCode = k.type === 'string' ? k.code
          : k.type === 'mochi_val' ? `mochi_val_str(${k.code})`
          : this.toStr(k.code, k.type);
      } else {
        const key = prop.key.name !== undefined ? prop.key.name
          : String(prop.key.value);
        keyCode = cStr(key);
      }
      pre.push(`mochi_val_set(${tmp}, ${keyCode}, ${this.box(e.code, e.type)});`);
    }
    return { code: tmp, type: 'mochi_val', pre };
  },
  emitTemplate(node) {
    const parts = [];
    let cur = '';
    for (let i = 0; i < node.quasis.length; i++) {
      cur += node.quasis[i].value.cooked;
      if (i < node.expressions.length) {
        const e = this.emitExpr(node.expressions[i]);
        if (e.pre) this.pre.push(...e.pre);
        parts.push(cur, this.toStr(e.code, e.type));
        cur = '';
      }
    }
    parts.push(cur);
    // fold into concat chain
    let code = cStr(parts[0]);
    let type = 'string';
    for (let i = 1; i < parts.length; i += 2) {
      const lhs = code;
      const rhs = cStr(parts[i + 1] === undefined ? '' : parts[i + 1]);
      code = `mochi_concat(${lhs}, ${cStr(parts[i])})`;
      // need to interleave properly: concat(lhs, part_i) then concat with next
      // We'll build sequentially:
      code = `mochi_concat(${lhs}, ${parts[i]})`;
      if (i + 1 < parts.length) code = `mochi_concat(${code}, ${cStr(parts[i + 1])})`;
    }
    return { code, type: 'string', pre: [] };
  },
  emitFunctionExpr(node) {
    if (!node.async && (this.fnDepth > 0 || !this.pendingFnName || this.callbackCaptures([node]).some(c => {
      const v = this.lookup(c.name);
      return v && !v.globalCell && !v.params;
    }))) return this.emitClosureExpr(node);
    const name = node.id ? node.id.name : (this.pendingFnName || ('fn_' + (this.fnCounter++)));
    const cname = this.cName(name);
    const existing = this.lookup(name);
    const sym = existing && existing.preRegisteredNode === node
      ? existing : this.analyzeFunction(node, cname);
    this.declare(name, sym);
    // generate a static function
    const params = sym.params.map((p) => `${this.cTypeName(p.type)} ${this.cName(p.name)}`).join(', ');
    const body = node.async ? this.emitAsyncFunctionBody(node, sym) : this.emitFunctionBody(node, sym);
    const fnName = sym.cname.endsWith('_impl') ? sym.cname : cname + '_impl';
    this.fnLines = this.fnLines || [];
    this.fnLines.push(`static ${this.cTypeName(sym.type)} ${fnName}(${params || 'void'}) {\n${body.join('\n')}\n}`);
    // function pointer typedef
    const tname = 'fnptr_' + (this.fnPtrCounter++);
    this.fnPtrTypedefs.push(`typedef ${this.cTypeName(sym.type)} (*${tname})(${params});`);
    // sym ikut dikembalikan supaya var f = (a,b=10)=>... tidak kehilangan
    // params/default saat emitVarDecl mendeklarasikan ulang nama f.
    return { code: `(${tname})${fnName}`, type: 'unknown', pre: [], sym: { ...sym, cname: fnName } };
  },
  /* Closure umum bersarang: nilai MOCHI_FN {impl, env}; env ctx heap
     berisi pointer cell binding tertangkap sehingga tiap pemanggilan
     make_counter punya env sendiri dan mutasi terlihat by-reference.
     Impl seragam mochi_val impl(env, args array), return dibox. */
  emitClosureExpr(node) {
    const name = node.id ? node.id.name : (this.pendingFnName || ('fn_' + (this.fnCounter++)));
    const implName = this.cName(name) + '_closure_' + (this.fnCounter++);
    const sym = this.analyzeFunction(node, implName);
    const captured = this.callbackCaptures([node])
      .filter(c => !(this.lookup(c.name) && this.lookup(c.name).params));
    const ctxName = '__closure_ctx_' + (this.tmp++);
    const fields = captured.map(c => this.capturedFieldDecl(c));
    this.structDefs.push('struct ' + ctxName + ' {\n' +
      (fields.length ? fields.join('\n') : '    int __pad;') + '\n};');
    this.structDefs.push('static mochi_val ' + implName + '(void *__env, mochi_array *__args);');
    const body = [];
    this.pushScope();
    for (const c of captured) this.declareCaptured(c);
    body.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__env;');
    body.push(...this.capturedDeclLines(captured));
    sym.params.forEach((prm, i) => {
      const argVal = 'mochi_array_get(__args, ' + i + ')';
      if (this.isCellName(prm.name)) {
        const decl = this.declareVarLines(prm.name, prm.type, null,
          this.coerce(argVal, 'mochi_val', prm.type), prm.type);
        for (const l of decl.lines) body.push('    ' + l);
      } else {
        this.declare(prm.name, { cname: this.cName(prm.name), type: prm.type });
        body.push('    ' + this.cTypeName(prm.type) + ' ' + this.cName(prm.name) +
          ' = ' + this.coerce(argVal, 'mochi_val', prm.type) + ';');
      }
    });
    const savedBox = this.returnBox; this.returnBox = true;
    const savedFrame2 = this.inFrameFn; this.inFrameFn = 0;
    this.fnDepth++; this.fnNameStack.push(name);
    this.ind++;
    if (node.body.type === 'BlockStatement') {
      for (const st of node.body.body) body.push(...this.emitStmt(st));
    } else {
      body.push(...this.emitStmt({ type: 'ReturnStatement', argument: node.body }));
    }
    this.ind--; this.fnDepth--; this.fnNameStack.pop();
    this.inFrameFn = savedFrame2;
    this.returnBox = savedBox;
    body.push('    return mochi_undef();');
    this.popScope();
    this.fnLines = this.fnLines || [];
    this.fnLines.push('static mochi_val ' + implName + '(void *__env, mochi_array *__args) {\n' +
      body.join('\n') + '\n}');
    const ctxVar = '__closure_env_' + (this.tmp++);
    const pre = ['struct ' + ctxName + ' *' + ctxVar + ' = (struct ' + ctxName +
      ' *)mochi_alloc(sizeof(struct ' + ctxName + '));'];
    for (const c of captured) pre.push(this.capturedCopyLine(c, ctxVar));
    return { code: 'mochi_closure_box(' + implName + ', ' + ctxVar + ', ' +
      JSON.stringify(name) + ')', type: 'closure', pre };
  },
  emitErrorNew(name, node, args, pre) {
    const msg = args[0] ? this.toStr(args[0].code, args[0].type) : '""';
    const fnName = this.fnNameStack[this.fnNameStack.length - 1] || '<anonymous>';
    const loc = node.loc && node.loc.start
      ? (this.opts.filename || 'input.js') + ':' + node.loc.start.line + ':' + (node.loc.start.column + 1)
      : 'input.js:1:1';
    const stackHead = name + ': ';
    // stack: "Error: <msg>\n    at fn (file:line:col)" — msg runtime,
    // jadi concat; tanpa argumen stack cukup kepala + frame.
    const stack = args[0]
      ? 'mochi_concat(mochi_concat(' + JSON.stringify(stackHead) + ', ' + msg + '), ' +
        JSON.stringify('\n    at ' + fnName + ' (' + loc + ')') + ')'
      : JSON.stringify(name + '\n    at ' + fnName + ' (' + loc + ')');
    return { code: 'mochi_error_new(' + JSON.stringify(name) + ', ' + msg + ', ' + stack + ')',
      type: 'error', pre };
  },
  emitFunctionBody(node, sym) {
    this.pushScope();
    this.fnDepth++;
    this.fnNameStack.push(sym.cname || '<anonymous>');
    const body = ['    mochi_frame_push(' + JSON.stringify(sym.cname || '<anonymous>') + ');'];
    const savedFrame = this.inFrameFn; this.inFrameFn = 1;
    sym.params.forEach((p) => {
      if (this.isCellName(p.name)) {
        const decl = this.declareVarLines(p.name, p.type, null, this.cName(p.name), p.type);
        for (const l of decl.lines) body.push('    ' + l);
      } else {
        this.declare(p.name, { cname: this.cName(p.name), type: p.type });
      }
    });
    this.ind++;
    if (node.body.type === 'BlockStatement') {
      for (const st of node.body.body) {
        const r = this.emitStmt(st);
        for (const l of r) body.push(l);
      }
    } else {
      // arrow expression body: implicit return
      const r = this.emitStmt({ type: 'ReturnStatement', argument: node.body });
      for (const l of r) body.push(l);
    }
    body.push('    mochi_frame_pop();');
    this.inFrameFn = savedFrame;
    this.ind--;
    this.fnDepth--;
    this.fnNameStack.pop();
    this.popScope();
    return body;
  },
  emitNew(node) {
    if (node.callee.type === 'Identifier' && node.callee.name === 'Promise') {
      const promVar = '__prom_' + (this.tmp++);
      const pre = ['mochi_promise *' + promVar + ' = mochi_promise_new();'];
      const exec = node.arguments[0];
      if (exec && (exec.type === 'ArrowFunctionExpression' || exec.type === 'FunctionExpression')) {
        this.pushScope();
        if (exec.params[0]) this.declare(this.paramName(exec.params[0], 0),
          { cname: promVar, type: 'promise_resolver' });
        if (exec.params[1]) this.declare(this.paramName(exec.params[1], 1),
          { cname: promVar, type: 'promise_rejecter' });
        const savedInd = this.ind; this.ind = 1;
        const stmts = exec.body.type === 'BlockStatement' ? exec.body.body
          : [{ type: 'ExpressionStatement', expression: exec.body }];
        if (exec.async) {
          // Executor async = async fn sendiri: throw me-reject promise
          // async-nya (unhandled bila diabaikan), bukan promise ini.
          const execPromise = '__exec_promise_' + (this.tmp++);
          const capturedIn = [{ name: '__promise', cname: execPromise,
            type: 'promise', cell: null, field: execPromise }];
          if (exec.params[0]) capturedIn.push({ name: this.paramName(exec.params[0], 0),
            cname: promVar, type: 'promise', cell: null,
            field: promVar + '_resolve', resolver: 'promise_resolver' });
          if (exec.params[1]) capturedIn.push({ name: this.paramName(exec.params[1], 1),
            cname: promVar, type: 'promise', cell: null,
            field: promVar + '_reject', resolver: 'promise_rejecter' });
          pre.push('mochi_promise *' + execPromise + ' = mochi_promise_new();');
          const segLines = this.emitAsyncSegment(stmts,
            this.analyzeFunction(exec, promVar + '_exec'), capturedIn, 0,
            { returnMode: 'break', declareFromCtx: false, promiseVar: execPromise });
          pre.push('do {');
          for (const l of segLines) pre.push(l.trim());
          pre.push('} while (0);');
          this.ind = savedInd;
          this.popScope();
          return { code: promVar, type: 'promise', pre };
        }
        for (const st of stmts) {
          if (st.type === 'ReturnStatement') continue;
          if (st.type === 'ThrowStatement') {
            const e = this.emitExpr(st.argument);
            for (const l of (e.pre || [])) pre.push(l.trim());
            pre.push('mochi_promise_reject(' + promVar + ', ' + this.box(e.code, e.type) + ');');
            continue;
          }
          for (const l of this.emitStmt(st)) pre.push(l.trim());
        }
        this.ind = savedInd;
        this.popScope();
      } else {
        this.warnings.push('new Promise executor bukan fungsi inline');
      }
      return { code: promVar, type: 'promise', pre };
    }
    if (node.callee.type === 'Identifier' &&
        ['Error','TypeError','RangeError','ReferenceError','SyntaxError'].includes(node.callee.name)) {
      const args = node.arguments.map(a => this.emitExpr(a));
      const pre = args.reduce((acc, a) => acc.concat(a.pre || []), []);
      return this.emitErrorNew(node.callee.name, node, args, pre);
    }
    if (node.callee.type === 'Identifier' && node.callee.name === 'Set') {
      const a0 = node.arguments[0] ? this.emitExpr(node.arguments[0]) : null;
      const pre = a0 ? [...(a0.pre || [])] : [];
      if (!a0) return { code: 'mochi_set_new(NULL)', type: 'set', pre };
      if (a0.type === 'arr') return { code: 'mochi_set_new(' + a0.code + ')', type: 'set', pre };
      const t = this.temp('setarr');
      pre.push('mochi_array *' + t + ' = mochi_iterable_to_array(' + this.box(a0.code, a0.type) + ');');
      return { code: 'mochi_set_new(' + t + ')', type: 'set', pre };
    }
    if (node.callee.type === 'Identifier' && node.callee.name === 'Map') {
      const a0 = node.arguments[0] ? this.emitExpr(node.arguments[0]) : null;
      const pre = a0 ? [...(a0.pre || [])] : [];
      if (!a0) return { code: 'mochi_map_new(NULL)', type: 'map', pre };
      if (a0.type === 'arr') return { code: 'mochi_map_new(' + a0.code + ')', type: 'map', pre };
      const t = this.temp('maparr');
      pre.push('mochi_array *' + t + ' = mochi_iterable_to_array(' + this.box(a0.code, a0.type) + ');');
      return { code: 'mochi_map_new(' + t + ')', type: 'map', pre };
    }
    if (node.callee.type === 'Identifier' && (node.callee.name === 'Array' || node.callee.name === 'Object')) {
      if (node.callee.name === 'Array') {
        const arr = this.temp('arr');
        const pre = [`mochi_array *${arr} = mochi_array_new();`];
        if (node.arguments.length === 1 && node.arguments[0].type === 'Literal' && typeof node.arguments[0].value === 'number') {
          const n = node.arguments[0].value;
          for (let i = 0; i < n; i++) pre.push(`mochi_array_push(${arr}, mochi_undef());`);
        }
        return { code: arr, type: 'arr', pre };
      }
      return { code: '0', type: 'null', pre: [] };
    }
    if (node.callee.type === 'Identifier' && this.classes[node.callee.name]) {
      const cls = this.classes[node.callee.name];
      const args = node.arguments.map(a => this.emitExpr(a));
      const pre = args.reduce((acc, a) => acc.concat(a.pre || []), []);
      const cparams = cls.ctorSym.params.map((p, i) =>
        args[i] ? this.coerce(args[i].code, args[i].type, p.type) : this.coerce('0', 'null', p.type)).join(', ');
      return { code: cls.name + '_new(' + cparams + ')', type: 'class:' + cls.name, pre };
    }
    this.warnings.push('`new` on non-Array/Object not supported');
    const callee = this.emitExpr(node.callee);
    return { code: callee.code, type: callee.type, pre: callee.pre || [] };
  },
  emitCall(node) {
    const callee = node.callee;
    if (callee.type === 'Super' && this.currentClass && this.currentClass.parent) {
      const parent = this.classes[this.currentClass.parent];
      const args = node.arguments.map(a => this.emitExpr(a));
      const pre = args.reduce((acc, a) => acc.concat(a.pre || []), []);
      const cparams = parent.ctorSym.params.map((p, i) =>
        args[i] ? this.coerce(args[i].code, args[i].type, p.type) : this.coerce('0', 'null', p.type)).join(', ');
      return { code: parent.name + '_init((struct ' + parent.name + ' *)self' + (cparams ? ', ' + cparams : '') + ')', type: 'void', pre };
    }
    // direct builtins
    if (callee.type === 'Identifier') {
      const name = callee.name;
      if (name === 'queueMicrotask' && node.arguments[0] &&
          (node.arguments[0].type === 'ArrowFunctionExpression' ||
           node.arguments[0].type === 'FunctionExpression' ||
           node.arguments[0].type === 'Identifier')) {
        return this.emitMicrotaskCallback(node.arguments[0], null);
      }
      // Intrinsic MochiRountine (versi-berry30): mr_* global yang tidak
      // dideklarasi user di-lowering ke fiber stack native asli.
      // Subset numerik (intptr_t); fn harus identifier fungsi user.
      if (name.startsWith('mr_') && !this.lookup(name)) {
        const mr = this.emitMochiRountineCall(name, node);
        if (mr) return mr;
      }
      const resolverSym = this.lookup(name);
      if (resolverSym && (resolverSym.type === 'promise_resolver' ||
          resolverSym.type === 'promise_rejecter')) {
        const a = node.arguments[0] ? this.emitExpr(node.arguments[0])
          : { code: '0', type: 'undefined', pre: [] };
        const fn = resolverSym.type === 'promise_resolver' ? 'mochi_promise_resolve' : 'mochi_promise_reject';
        return { code: '(' + fn + '(' + resolverSym.cname + ', ' +
          this.box(a.code, a.type) + '), 0)', type: 'null', pre: a.pre || [] };
      }
      const args = node.arguments.map(a => this.emitExpr(a));
      const pre = args.reduce((acc, a) => acc.concat(a.pre || []), []);
      const arg = (i) => args[i] ? args[i] : { code: '0', type: 'null', pre: [] };
      switch (name) {
        case 'console': {
          // console(...) without .log — treat as error print
          const parts = args.map(a => this.toStr(a.code, a.type)).join(', ');
          this.headers.add('stdio.h');
          return { code: `(fprintf(stderr, "%s\\n", ${parts || '""'}))`, type: 'null', pre };
        }
        case 'parseInt': {
          const a = arg(0);
          this.headers.add('stdlib.h');
          const radix = arg(1);
          const rs = this.toStr(a.code, a.type);
          if (radix.type === 'int' && radix.code !== '0' && radix.code !== '10') {
            return { code: `((int)strtol(${rs}, NULL, ${radix.code}))`, type: 'int', pre };
          }
          return { code: `((int)atoi(${rs}))`, type: 'int', pre };
        }
        case 'parseFloat': {
          const a = arg(0);
          this.headers.add('stdlib.h');
          return { code: `atof(${this.toStr(a.code, a.type)})`, type: 'double', pre };
        }
        case 'Number': {
          const a = arg(0);
          if (a.type === 'string') { this.headers.add('stdlib.h'); return { code: `atof(${a.code})`, type: 'double', pre }; }
          return { code: this.toNum(a.code, a.type), type: 'double', pre };
        }
        case 'String': {
          const a = arg(0);
          return { code: this.toStr(a.code, a.type), type: 'string', pre };
        }
        case 'Boolean': {
          const a = arg(0);
          return { code: this.toBool(a.code, a.type), type: 'int', pre };
        }
        case 'isNaN': {
          const a = arg(0);
          this.needMath = true;
          return { code: `isnan(${this.toNum(a.code, a.type)})`, type: 'int', pre };
        }
        case 'isFinite': {
          const a = arg(0);
          this.needMath = true;
          return { code: `isfinite(${this.toNum(a.code, a.type)})`, type: 'int', pre };
        }
        case 'alert': {
          const a = arg(0);
          return { code: `(fprintf(stderr, "%s\\n", ${this.toStr(a.code, a.type)}))`, type: 'null', pre };
        }
        case 'Error': case 'TypeError': case 'RangeError':
        case 'ReferenceError': case 'SyntaxError':
          return this.emitErrorNew(name, node, args, pre);
        default: break;
      }
      // user function call
      const s = this.lookup(name);
      if (s && s.cname && s.params) {
        const cparams = s.params.map((p, i) => {
          if (args[i]) return this.coerce(args[i].code, args[i].type, p.type);
          if (p.def) { const d = this.emitExpr(p.def); pre.push(...(d.pre || [])); return this.coerce(d.code, d.type, p.type); }
          return this.coerce('0', 'null', p.type);
        }).join(', ');
        return { code: `${s.cname}(${cparams})`, type: s.type, pre };
      }
      if (s && s.type === 'closure') {
        const arrVar = this.temp('cargs');
        pre.push('mochi_array *' + arrVar + ' = mochi_array_new();');
        for (const a of args) pre.push('mochi_array_push(' + arrVar + ', ' + this.box(a.code, a.type) + ');');
        return { code: 'mochi_closure_call(' + s.cname + ', ' + arrVar + ')', type: 'mochi_val', pre };
      }
      // unknown call
      this.warnings.push('unknown call: ' + name);
      return { code: `${this.cName(name)}(${args.map(a => this.toNum(a.code, a.type)).join(', ')})`, type: 'unknown', pre };
    }

    if (callee.type === 'MemberExpression') {
      return this.emitMemberCall(node);
    }

    const c = this.emitExpr(callee);
    const args = node.arguments.map(a => this.emitExpr(a));
    const pre = [...(c.pre || []), ...args.reduce((acc, a) => acc.concat(a.pre || []), [])];
    if (c.type === 'closure' || c.type === 'mochi_val') {
      const arrVar = this.temp('cargs');
      pre.push('mochi_array *' + arrVar + ' = mochi_array_new();');
      for (const a of args) pre.push('mochi_array_push(' + arrVar + ', ' + this.box(a.code, a.type) + ');');
      return { code: 'mochi_closure_call(' + this.box(c.code, c.type) + ', ' + arrVar + ')',
        type: 'mochi_val', pre };
    }
    return { code: `${c.code}(${args.map(a => this.toNum(a.code, a.type)).join(', ')})`, type: 'unknown', pre };
  },
  emitMemberCall(node) {
    const m = node.callee;
    const isCb = (a) => a && (a.type === 'ArrowFunctionExpression' ||
      a.type === 'FunctionExpression' || a.type === 'Identifier');
    // Promise.resolve/reject/all/race/any/allSettled
    if (!m.computed && m.object.type === 'Identifier' && m.object.name === 'Promise' &&
        ['resolve','reject','all','race','any','allSettled'].includes(m.property.name)) {
      const prop = m.property.name;
      const a0 = node.arguments[0] ? this.emitExpr(node.arguments[0])
        : { code: '0', type: 'undefined', pre: [] };
      const pre = [...(a0.pre || [])];
      if (prop === 'resolve') {
        if (a0.type === 'promise') return { code: a0.code, type: 'promise', pre };
        if (isObj(a0.type)) {
          const fields = this.structFields[a0.type];
          if (fields && fields.then && fields.then.type === 'closure')
            return { code: 'mochi_promise_thenable(' + a0.code + '->then)', type: 'promise', pre };
        }
        return { code: 'mochi_promise_resolved(' + this.box(a0.code, a0.type) + ')', type: 'promise', pre };
      }
      if (prop === 'reject') {
        return { code: 'mochi_promise_rejected(' + this.box(a0.code, a0.type) + ')', type: 'promise', pre };
      }
      if (a0.type === 'arr') {
        return { code: (prop === 'allSettled' ? 'mochi_promise_all_settled' : 'mochi_promise_' + prop) +
          '(' + a0.code + ')', type: 'promise', pre };
      }
      /* Iterable non-array (Set/string/generator-as-array/mochi_val):
         runtime mengiterasi; non-iterable reject TypeError. */
      const fn = prop === 'allSettled' ? 'mochi_promise_all_settled_val'
        : 'mochi_promise_' + prop + '_val';
      return { code: fn + '(' + this.box(a0.code, a0.type) + ')', type: 'promise', pre };
    }
    const obj = this.emitExpr(m.object);
    const pre = [...(obj.pre || [])];
    // promise.then/catch/finally: rantai, capture lokal, return diteruskan
    if (!m.computed && ['then','catch','finally'].includes(m.property.name) &&
        (obj.type === 'promise' || obj.type === 'mochi_val')) {
      const src = obj.type === 'promise' ? obj.code
        : 'mochi_promise_resolved(' + obj.code + ')';
      const cb0 = isCb(node.arguments[0]) ? node.arguments[0] : null;
      const cb1 = isCb(node.arguments[1]) ? node.arguments[1] : null;
      if (m.property.name === 'then') return this.emitPromiseCallback(src, cb0, cb1, 'then', pre);
      if (m.property.name === 'catch') return this.emitPromiseCallback(src, null, cb0, 'then', pre);
      return this.emitPromiseCallback(src, cb0, null, 'finally', pre);
    }
    if (obj.type === 'set' && !m.computed && ['add','has','delete'].includes(m.property.name)) {
      const a = node.arguments[0] ? this.emitExpr(node.arguments[0]) : { code:'0', type:'undefined', pre:[] };
      pre.push(...(a.pre || []));
      const setPtr = '((mochi_set *)(' + obj.code + ').v.obj)';
      if (m.property.name === 'has')
        return { code: 'mochi_set_has(' + setPtr + ', ' + this.box(a.code, a.type) + ')', type: 'int', pre };
      if (m.property.name === 'add') {
        const t = this.temp('setv');
        pre.push('mochi_val ' + t + ' = ' + this.box(a.code, a.type) + ';');
        pre.push('if (!mochi_set_has(' + setPtr + ', ' + t + ')) mochi_array_push(' + setPtr + '->items, ' + t + ');');
        return { code: obj.code, type: 'set', pre };
      }
      if (m.property.name === 'delete')
        return { code: 'mochi_set_delete(' + setPtr + ', ' + this.box(a.code, a.type) + ')', type: 'int', pre };
      return { code: '0', type: 'int', pre };
    }
    if (obj.type === 'set' && !m.computed && m.property.name === 'clear') {
      return { code: '(((mochi_set *)(' + obj.code + ').v.obj)->items->len = 0)', type: 'int', pre };
    }
    if (obj.type === 'map' && !m.computed && ['get','set','has','delete','clear'].includes(m.property.name)) {
      const mapPtr = '((mochi_map *)(' + obj.code + ').v.obj)';
      const a = node.arguments[0] ? this.emitExpr(node.arguments[0]) : { code:'0', type:'undefined', pre:[] };
      pre.push(...(a.pre || []));
      const prop = m.property.name;
      if (prop === 'clear') return { code: '(' + mapPtr + '->keys->len = ' + mapPtr + '->vals->len = 0)', type: 'int', pre };
      if (prop === 'get') return { code: 'mochi_map_get(' + mapPtr + ', ' + this.box(a.code, a.type) + ')', type: 'mochi_val', pre };
      if (prop === 'has') return { code: 'mochi_map_has(' + mapPtr + ', ' + this.box(a.code, a.type) + ')', type: 'int', pre };
      if (prop === 'delete') return { code: 'mochi_map_delete(' + mapPtr + ', ' + this.box(a.code, a.type) + ')', type: 'int', pre };
      const b = node.arguments[1] ? this.emitExpr(node.arguments[1]) : { code:'0', type:'undefined', pre:[] };
      pre.push(...(b.pre || []));
      const t = this.temp('mapset');
      pre.push('mochi_map_set(' + mapPtr + ', ' + this.box(a.code, a.type) + ', ' + this.box(b.code, b.type) + ');');
      return { code: obj.code, type: 'map', pre };
    }
    if (obj.type === 'gen' && !m.computed && m.property.name === 'next') {
      const a = node.arguments[0] ? this.emitExpr(node.arguments[0]) : { code:'0', type:'undefined', pre:[] };
      pre.push(...(a.pre || []));
      return { code: 'mochi_gen_next((mochi_gen *)(' + obj.code + ').v.obj, ' + this.box(a.code, a.type) + ')', type: 'iterres', pre };
    }
    // array methods dengan callback: inline, jangan emit arrow jadi fn dulu
    if (obj.type === 'arr' && !m.computed &&
        ['map','filter','reduce','find','forEach','some','every'].includes(m.property.name) &&
        node.arguments[0] && (node.arguments[0].type === 'ArrowFunctionExpression' || node.arguments[0].type === 'FunctionExpression')) {
      return this.emitArrayMethod(node, obj, pre);
    }
    const args = node.arguments.map(a => this.emitExpr(a));
    for (const a of args) if (a.pre) pre.push(...a.pre);
    const arg = (i) => args[i] ? args[i] : { code: '0', type: 'null', pre: [] };
    const o = obj.code;

    if (m.computed) {
      /* arr[i](...) / obj[k](...): nilai closure di elemen dipanggil. */
      const elem = this.emitExpr(m);
      const epre = [...(elem.pre || []), ...args.reduce((acc, x) => acc.concat(x.pre || []), [])];
      const arrVar = this.temp('cargs');
      epre.push('mochi_array *' + arrVar + ' = mochi_array_new();');
      for (const x of args) epre.push('mochi_array_push(' + arrVar + ', ' + this.box(x.code, x.type) + ');');
      return { code: 'mochi_closure_call(' + this.box(elem.code, elem.type) + ', ' + arrVar + ')',
        type: 'mochi_val', pre: epre };
    }

    const prop = m.property.name;
    // console.log / error / warn / info
    if (obj.type === 'unknown' || (m.object.type === 'Identifier' && m.object.name === 'console')) {
      if (prop === 'log' || prop === 'info' || prop === 'error' || prop === 'warn') {
        return this.emitConsole(m, args, prop === 'error' || prop === 'warn');
      }
    }

    // Math.*
    if (m.object.type === 'Identifier' && m.object.name === 'Math') {
      return this.emitMath(prop, args, pre);
    }

    if (obj.type === 'arr') {
      switch (prop) {
        case 'push': {
          const vals = args.map(a => this.box(a.code, a.type)).join(', ');
          return { code: `mochi_array_push(${o}, ${vals})`, type: 'int', pre };
        }
        case 'pop': return { code: `mochi_array_pop(${o})`, type: 'mochi_val', pre };
        case 'join': return { code: `mochi_array_join(${o}, ${this.toStr(arg(0).code, arg(0).type)})`, type: 'string', pre };
        case 'length': return { code: `((int)((${o})->len))`, type: 'int', pre };
        case 'includes': return { code: `mochi_val_str(${o})[0] ? 1 : 0`, type: 'int', pre };
        default:
          this.warnings.push('array method: ' + prop);
          return { code: '0', type: 'unknown', pre };
      }
    }

    if (obj.type === 'mochi_val' && prop === 'join') {
      return { code: `mochi_array_join((${o}).v.arr, ${this.toStr(arg(0).code, arg(0).type)})`, type: 'string', pre };
    }
    if (obj.type === 'string' || (obj.type === 'mochi_val' &&
        ['toUpperCase','toLowerCase','charAt','substring','substr','indexOf','trim','endsWith','slice','replace','split','includes','startsWith'].includes(prop))) {
      const s = obj.type === 'mochi_val' ? `mochi_val_str(${o})` : o;
      switch (prop) {
        case 'toUpperCase': return { code: `mochi_toupper(${s})`, type: 'string', pre };
        case 'toLowerCase': return { code: `mochi_tolower(${s})`, type: 'string', pre };
        case 'charAt': return { code: `mochi_char_at(${s}, ${this.toInt(arg(0).code, arg(0).type)})`, type: 'string', pre };
        case 'substring': case 'substr': {
          const a = this.toInt(arg(0).code, arg(0).type);
          const b = arg(1).type === 'null' ? '-1' : this.toInt(arg(1).code, arg(1).type);
          return { code: `mochi_substr(${s}, ${a}, ${b})`, type: 'string', pre };
        }
        case 'indexOf': {
          const from = arg(1).type === 'null' ? '0' : this.toInt(arg(1).code, arg(1).type);
          return { code: `mochi_index_of(${s}, ${this.toStr(arg(0).code, arg(0).type)}, ${from})`, type: 'int', pre };
        }
        case 'trim': return { code: `mochi_trim(${s})`, type: 'string', pre };
        case 'endsWith': {
          this.headers.add('string.h');
          const needle = this.toStr(arg(0).code, arg(0).type);
          return { code: `mochi_ends_with(${s}, ${needle})`, type: 'int', pre };
        }
        case 'slice': {
          const a = this.toInt(arg(0).code, arg(0).type);
          const b = arg(1).type === 'null' ? '-1' : this.toInt(arg(1).code, arg(1).type);
          return { code: `mochi_slice(${s}, ${a}, ${b})`, type: 'string', pre };
        }
        case 'replace': {
          return { code: `mochi_replace(${s}, ${this.toStr(arg(0).code, arg(0).type)}, ${this.toStr(arg(1).code, arg(1).type)})`, type: 'string', pre };
        }
        case 'split': {
          return { code: `mochi_split(${s}, ${this.toStr(arg(0).code, arg(0).type)})`, type: 'arr', pre };
        }
        case 'includes': {
          this.headers.add('string.h');
          return { code: `(strstr(${s}, ${this.toStr(arg(0).code, arg(0).type)}) != NULL)`, type: 'int', pre };
        }
        case 'startsWith': {
          this.headers.add('string.h');
          return { code: `(strncmp(${s}, ${this.toStr(arg(0).code, arg(0).type)}, strlen(${this.toStr(arg(0).code, arg(0).type)})) == 0)`, type: 'int', pre };
        }
        default:
          this.warnings.push('string method: ' + prop);
          return { code: s, type: 'string', pre };
      }
    }

    if (typeof obj.type === 'string' && obj.type.startsWith('classref:')) {
      const clsName = obj.type.slice(9);
      const found = this.lookupClassMethod(clsName, prop);
      if (found && found.m.static) {
        const cparams = found.m.sym.params.map((p, i) =>
          args[i] ? this.coerce(args[i].code, args[i].type, p.type) : this.coerce('0', 'null', p.type)).join(', ');
        return { code: found.cls.name + '_' + prop + '(' + cparams + ')', type: found.m.sym.type, pre };
      }
      this.warnings.push('static method tidak ketemu: ' + clsName + '.' + prop);
      return { code: '0', type: 'unknown', pre };
    }
    if (typeof obj.type === 'string' && obj.type.startsWith('class:')) {
      const clsName = obj.type.slice(6);
      const found = this.lookupClassMethod(clsName, prop);
      if (found && !found.m.static) {
        const cparams = found.m.sym.params.map((p, i) =>
          args[i] ? this.coerce(args[i].code, args[i].type, p.type) : this.coerce('0', 'null', p.type)).join(', ');
        return { code: found.cls.name + '_' + prop + '((struct ' + found.cls.name + ' *)' + o + (cparams ? ', ' + cparams : '') + ')', type: found.m.sym.type, pre };
      }
      this.warnings.push('method tidak ketemu: ' + clsName + '.' + prop);
      return { code: '0', type: 'unknown', pre };
    }
    if (isObj(obj.type)) {
      const fields = this.structFields[obj.type];
      const f = fields && fields[prop];
      // method call on object: treat as function pointer field if present
      if (f && f.type.startsWith('fn:')) {
        const t = f.type;
        return { code: `${o}->${prop}(${args.map(a => this.toNum(a.code, a.type)).join(', ')})`, type: 'unknown', pre };
      }
      this.warnings.push('object method call (not a data field): ' + prop);
      return { code: `${o}->${prop}`, type: f ? f.type : 'unknown', pre };
    }

    this.warnings.push('member call on ' + obj.type + ' .' + prop);
    return { code: '0', type: 'unknown', pre };
  }

  /* console.log -> puts() for a lone string, printf() otherwise. */,
  emitConsole(m, args, toStderr) {
    const stream = toStderr ? 'stderr' : 'stdout';
    this.headers.add('stdio.h');
    const pre = args.reduce((acc, a) => acc.concat(a.pre || []), []);

    // Fast path: single string literal -> puts (the shortest output)
    if (args.length === 1 && args[0].type === 'string' && args[0].code.startsWith('"')) {
      const lit = args[0].code;
      if (toStderr) return { code: `(fputs(${lit}, ${stream}))`, type: 'null', pre };
      if (lit.endsWith('\\n"')) return { code: `(fputs(${lit}, ${stream}))`, type: 'null', pre };
      return { code: `(puts(${lit}))`, type: 'null', pre };
    }
    if (args.length === 0) {
      if (toStderr) return { code: `(fputs("\\n", ${stream}))`, type: 'null', pre };
      return { code: '(puts(""))', type: 'null', pre };
    }

    // Urutan evaluasi argumen printf di C tidak ditentukan: argumen dengan
    // panggilan fungsi (efek samping) dievaluasi ke temp dulu, kiri-ke-kanan.
    args = args.map(a => {
      if (/[A-Za-z_]\w*\(/.test(a.code) &&
          !/^mochi_(val_str|val_num|num_to_str|concat)|^strlen|^strcmp/.test(a.code) &&
          ['int','double','string','bool','mochi_val','closure','error','set'].includes(a.type)) {
        const t = this.temp('arg');
        pre.push(this.cTypeName(a.type) + ' ' + t + ' = ' + a.code + ';');
        return { ...a, code: t };
      }
      return a;
    });
    // Build a printf format string; escape '%' inside literal chunks only.
    let fmt = '';
    const fargs = [];
    const lit = (s) => s.replace(/%/g, '%%');
    args.forEach((a, ai) => {
      if (ai > 0) fmt += ' ';
      if (a.type === 'string' && a.code.startsWith('"')) {
        fmt += lit(a.code.slice(1, -1));     // literal text (escape %)
      } else if (a.type === 'string') {
        fmt += '%s'; fargs.push(a.code);
      } else if (a.type === 'bool') {
        fmt += '%s'; fargs.push(`((${a.code}) ? "true" : "false")`);
      } else if (a.type === 'int') {
        fmt += '%d'; fargs.push(a.code);
      } else if (a.type === 'double') {
        fmt += '%g'; fargs.push(a.code);
      } else if (a.type === 'mochi_val') {
        fmt += '%s'; fargs.push(`mochi_val_str(${a.code})`);
      } else if (a.type === 'null') {
        fmt += 'null';
      } else if (a.type === 'undefined') {
        fmt += 'undefined';
      } else if (isObj(a.type)) {
        fmt += '{';
        const fields = this.structFields[a.type] || {};
        const keys = Object.keys(fields);
        keys.forEach((k, i) => {
          if (i) fmt += ', ';
          fmt += k + ': ';
          const ft = fields[k].type;
          if (ft === 'string') { fmt += '"%s"'; fargs.push(`${a.code}->${k}`); }
          else if (ft === 'int') { fmt += '%d'; fargs.push(`${a.code}->${k}`); }
          else if (ft === 'double') { fmt += '%g'; fargs.push(`${a.code}->${k}`); }
          else { fmt += '%s'; fargs.push(`mochi_val_str(${a.code}->${k})`); }
        });
        fmt += '}';
      } else if (a.type === 'arr') {
        const jt = this.temp('js');
        pre.push(`const char *${jt} = mochi_array_join(${a.code}, ", ");`);
        fmt += '%s'; fargs.push(jt);
      } else {
        fmt += '%s';
        fargs.push(this.toStr(a.code, a.type));
      }
    });
    // ?? di literal C adalah trigraph (??= -> #), putus dengan backslash
    const code = `(fprintf(${stream}, ${cStr(fmt + '\n').replace(/\?\?/g, '?\\?')}${fargs.length ? ', ' + fargs.join(', ') : ''}))`;
    return { code, type: 'null', pre };
  },
  /* Capture variabel lokal bebas callback: binding tertangkap adalah
     heap cell, ctx membawa pointer cell yang sama (by-reference);
     mutasi setelah antre terlihat callback dan sebaliknya. */
  callbackCaptures(cbs) {
    const declared = new Set();
    const collectDeclared = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(collectDeclared); return; }
      if (n.type === 'VariableDeclarator' && n.id.type === 'Identifier') declared.add(n.id.name);
      if (n.type === 'FunctionDeclaration' && n.id) declared.add(n.id.name);
      if (n.type === 'ClassDeclaration' && n.id) declared.add(n.id.name);
      if (n.type === 'CatchClause' && n.param && n.param.type === 'Identifier') declared.add(n.param.name);
      Object.keys(n).forEach(k => { if (k !== 'loc') collectDeclared(n[k]); });
    };
    const used = new Set();
    const collectUsed = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(collectUsed); return; }
      if (n.type === 'Identifier') { used.add(n.name); return; }
      if (n.type === 'MemberExpression') {
        collectUsed(n.object);
        if (n.computed) collectUsed(n.property);
        return;
      }
      if (n.type === 'Property') {
        if (n.computed) collectUsed(n.key);
        collectUsed(n.value);
        return;
      }
      if (n.type === 'VariableDeclarator') { collectUsed(n.init); return; }
      if (n.type === 'ArrowFunctionExpression' || n.type === 'FunctionExpression' ||
          n.type === 'FunctionDeclaration') { collectUsed(n.body); return; }
      Object.keys(n).forEach(k => { if (k !== 'loc') collectUsed(n[k]); });
    };
    for (const cb of cbs) {
      if (!cb || (cb.type !== 'ArrowFunctionExpression' && cb.type !== 'FunctionExpression')) continue;
      (cb.params || []).forEach((prm, i) => declared.add(this.paramName(prm, i)));
      collectDeclared(cb.body);
      collectUsed(cb.body);
    }
    const captured = [];
    for (const nm of used) {
      if (declared.has(nm)) continue;
      const v = this.lookup(nm);
      if (!v || v.params || !v.cname || !v.type) continue;
      if (typeof v.type === 'string' && v.type.startsWith('classref:')) continue;
      if (v.type === 'promise_resolver' || v.type === 'promise_rejecter') {
        // resolve/reject dipanggil belakangan dari callback: tangkap
        // pointer promise-nya ke ctx thunk.
        captured.push({ name: nm, cname: this.cName(nm), type: 'promise',
          cell: null, field: this.cName(nm) + '_' + v.cname,
          src: v.cname, resolver: v.type });
        continue;
      }
      captured.push(this.capturedFromSym(nm, v));
    }
    return captured;
  },
  /* Thunk callback Promise/microtask: ctx berisi capture + __out
     (promise hasil rantai). Return cb me-resolve __out (adopsi bila
     promise), tanpa return resolve undefined; finally meneruskan
     state asal. cbFulfilled/cbRejected boleh null (passthrough). */
  emitCallbackThunk(cbF, cbR, mode) {
    const name = '__cb_' + (this.tmp++);
    const captured = this.callbackCaptures([cbF, cbR]);
    const ctxName = '__cb_ctx_' + (this.tmp++);
    const fields = captured.map(c => this.capturedFieldDecl(c));
    fields.push('    mochi_promise *__out;');
    this.structDefs.push('struct ' + ctxName + ' {\n' + fields.join('\n') + '\n};');
    this.structDefs.push('static void ' + name + '(void *__arg, mochi_val __value, int __rejected);');
    const bodyFor = (cb) => {
      const lines = [];
      this.pushScope();
      for (const c of captured) this.declareCaptured(c);
      if (cb.type === 'Identifier') {
        const s = this.lookup(cb.name);
        if (s && s.params) {
          const arg = s.params.length
            ? this.coerce('__value', 'mochi_val', s.params[0].type) : '';
          const call = s.cname + '(' + arg + ')';
          if (mode === 'finally') {
            lines.push('    mochi_finally_ctx *__fin = (mochi_finally_ctx *)mochi_alloc(sizeof(mochi_finally_ctx));');
            lines.push('    __fin->out = __ctx->__out; __fin->value = __value; __fin->rejected = __rejected;');
            lines.push('    mochi_promise_then(mochi_promise_resolved(' +
              this.box(call, s.type) + '), mochi_finally_react, __fin);');
          } else {
            lines.push('    mochi_promise_resolve(__ctx->__out, ' + this.box(call, s.type) + ');');
          }
        } else {
          this.warnings.push('callback bukan fungsi dikenal: ' + cb.name);
          lines.push('    mochi_promise_resolve(__ctx->__out, mochi_undef());');
        }
        this.popScope();
        return lines;
      }
      const param = cb.params && cb.params[0];
      if (param && mode !== 'finally') {
        const nm = this.paramName(param, 0);
        const decl = this.declareVarLines(nm, 'mochi_val', null, '__value', 'mochi_val');
        for (const l of decl.lines) lines.push('    ' + l);
      }
      const savedInd = this.ind;
      this.ind = 1;
      const settleReturn = (argNode) => {
        const ls = [];
        if (mode === 'finally') {
          ls.push('    mochi_finally_ctx *__fin = (mochi_finally_ctx *)mochi_alloc(sizeof(mochi_finally_ctx));');
          ls.push('    __fin->out = __ctx->__out; __fin->value = __value; __fin->rejected = __rejected;');
          if (argNode) {
            const e = this.emitExpr(argNode);
            for (const l of (e.pre || [])) ls.push('    ' + l);
            if (e.type === 'void' || e.type === 'null') ls.push('    ' + e.code + ';');
            ls.push('    mochi_promise_then(mochi_promise_resolved(' +
              (e.type === 'void' || e.type === 'null' ? 'mochi_undef()' : this.box(e.code, e.type)) +
              '), mochi_finally_react, __fin);');
          } else {
            ls.push('    mochi_promise_then(mochi_promise_resolved(mochi_undef()), mochi_finally_react, __fin);');
          }
        } else if (argNode) {
          const e = this.emitExpr(argNode);
          for (const l of (e.pre || [])) ls.push('    ' + l);
          if (e.type === 'void' || e.type === 'null') {
            ls.push('    ' + e.code + ';');
            ls.push('    mochi_promise_resolve(__ctx->__out, mochi_undef());');
          } else {
            ls.push('    mochi_promise_resolve(__ctx->__out, ' + this.box(e.code, e.type) + ');');
          }
        } else {
          ls.push('    mochi_promise_resolve(__ctx->__out, mochi_undef());');
        }
        ls.push('    return;');
        return ls;
      };
      const emitCbStmts = (stmts) => {
        const ls = [];
        for (const st of stmts) {
          if (st.type === 'ReturnStatement') { ls.push(...settleReturn(st.argument)); return ls; }
          if (st.type === 'ThrowStatement') {
            const e = this.emitExpr(st.argument);
            for (const l of (e.pre || [])) ls.push('    ' + l);
            ls.push('    mochi_promise_reject(__ctx->__out, ' + this.box(e.code, e.type) + ');');
            ls.push('    return;');
            return ls;
          }
          if (st.type === 'BlockStatement') { ls.push(...emitCbStmts(st.body)); continue; }
          if (st.type === 'IfStatement' &&
              (JSON.stringify(st).includes('ReturnStatement'))) {
            const cond = this.emitExpr(st.test);
            for (const l of (cond.pre || [])) ls.push('    ' + l);
            ls.push('    if (' + this.toBool(cond.code, cond.type) + ') {');
            ls.push(...emitCbStmts(st.consequent.type === 'BlockStatement' ? st.consequent.body : [st.consequent]).map(l => '    ' + l));
            if (st.alternate) {
              ls.push('    } else {');
              ls.push(...emitCbStmts(st.alternate.type === 'BlockStatement' ? st.alternate.body : [st.alternate]).map(l => '    ' + l));
            }
            ls.push('    }');
            continue;
          }
          ls.push(...this.emitStmt(st));
        }
        return ls;
      };
      if (cb.async) {
        // Callback async: badan segment, __promise dalam diadopsi __out.
        const sym = this.analyzeFunction(cb, name + '_async');
        const capturedIn = captured.map(c => ({ ...c }));
        if (param && mode !== 'finally') {
          const nm = this.paramName(param, 0);
          capturedIn.push(this.capturedFromSym(nm, this.lookup(nm)));
        }
        capturedIn.push({ name: '__promise', cname: '__promise', type: 'promise' });
        const stmts = cb.body.type === 'BlockStatement' ? cb.body.body
          : [{ type: 'ReturnStatement', argument: cb.body }];
        lines.push('    mochi_promise *__promise = mochi_promise_new();');
        if (mode === 'finally') {
          lines.push('    mochi_finally_ctx *__fin = (mochi_finally_ctx *)mochi_alloc(sizeof(mochi_finally_ctx));');
          lines.push('    __fin->out = __ctx->__out; __fin->value = __value; __fin->rejected = __rejected;');
          lines.push('    mochi_promise_then(__promise, mochi_finally_react, __fin);');
        } else {
          lines.push('    mochi_promise_then(__promise, mochi_promise_adopt, __ctx->__out);');
        }
        lines.push(...this.emitAsyncSegment(stmts, sym, capturedIn, 0,
          { returnMode: 'void', declareFromCtx: false }));
      } else if (cb.body.type === 'BlockStatement') {
        lines.push(...emitCbStmts(cb.body.body));
        lines.push(...settleReturn(null));
      } else {
        lines.push(...settleReturn(cb.body));
      }
      this.ind = savedInd;
      this.popScope();
      return lines;
    };
    const lines = [];
    lines.push('    struct ' + ctxName + ' *__ctx = (struct ' + ctxName + ' *)__arg;');
    lines.push(...this.capturedDeclLines(captured));
    if (mode === 'finally') {
      lines.push(...bodyFor(cbF));
    } else if (cbF && cbR) {
      lines.push('    if (__rejected) {');
      lines.push(...bodyFor(cbR).map(l => '    ' + l));
      lines.push('    } else {');
      lines.push(...bodyFor(cbF).map(l => '    ' + l));
      lines.push('    }');
    } else if (cbF) {
      lines.push('    if (__rejected) { mochi_promise_reject(__ctx->__out, __value); return; }');
      lines.push(...bodyFor(cbF));
    } else if (cbR) {
      lines.push('    if (!__rejected) { mochi_promise_resolve(__ctx->__out, __value); return; }');
      lines.push(...bodyFor(cbR));
    } else {
      lines.push('    if (__rejected) mochi_promise_reject(__ctx->__out, __value);');
      lines.push('    else mochi_promise_resolve(__ctx->__out, __value);');
    }
    this.fnLines = this.fnLines || [];
    this.fnLines.push('static void ' + name + '(void *__arg, mochi_val __value, int __rejected) {\n' +
      lines.join('\n') + '\n}');
    return { name, captured, ctxName };
  },
  /* Buat ctx + promise hasil, daftarkan thunk ke promise sumber
     (atau antrekan langsung untuk queueMicrotask). */
  emitPromiseCallback(sourceCode, cbF, cbR, mode, pre) {
    const thunk = this.emitCallbackThunk(cbF, cbR, mode);
    const ctxVar = '__cb_ctxv_' + (this.tmp++);
    const outVar = '__prom_' + (this.tmp++);
    pre = pre || [];
    pre.push('struct ' + thunk.ctxName + ' *' + ctxVar + ' = (struct ' + thunk.ctxName +
      ' *)mochi_alloc(sizeof(struct ' + thunk.ctxName + '));');
    for (const c of thunk.captured) pre.push(this.capturedCopyLine(c, ctxVar));
    pre.push('mochi_promise *' + outVar + ' = mochi_promise_new();');
    pre.push(ctxVar + '->__out = ' + outVar + ';');
    if (sourceCode) pre.push('mochi_promise_then(' + sourceCode + ', ' + thunk.name + ', ' + ctxVar + ');');
    else pre.push('mochi_promise_queue(' + thunk.name + ', ' + ctxVar + ', mochi_undef(), 0);');
    return { code: outVar, type: 'promise', pre };
  },
  /* Trampoline fiber per fungsi user: void*(*)(void*) -> fn(double).
     Dideklarasikan di preamble, didefinisikan sesudah fungsi user
     (fnLines), jadi mr_go di dalam fungsi lain tetap sah C99. */
  mrTrampoline(fnName) {
    if (this.mrTrampolines.has(fnName)) return this.mrTrampolines.get(fnName);
    const tramp = '__mr_tramp_' + this.cName(fnName);
    this.mrTrampolines.set(fnName, tramp);
    if (!this.fnLines) this.fnLines = [];
    this.fnLines.push(
      'static void *' + tramp + '(void *__mr_arg) {\n' +
      '    return (void *)(intptr_t)(long long)' + this.cName(fnName) +
      '((double)(intptr_t)__mr_arg);\n}');
    return tramp;
  },
  emitMochiRountineCall(name, node) {
    const num = (i) => {
      if (!node.arguments[i]) return { code: '0', pre: [] };
      const a = this.emitExpr(node.arguments[i]);
      return { code: '(double)(' + a.code + ')', pre: a.pre || [] };
    };
    const fnArg = () => {
      const f = node.arguments[0];
      if (!f || f.type !== 'Identifier') {
        this.warnings.push(name + ': argumen pertama harus identifier fungsi');
        return null;
      }
      return this.mrTrampoline(f.name);
    };
    let code = null, pre = [];
    switch (name) {
      case 'mr_yield': { const a = num(0); pre = a.pre;
        code = 'mr_yield_num(' + a.code + ')'; break; }
      case 'mr_sleep': { const a = num(0); pre = a.pre;
        code = '(mr_sleep_ms((int)' + a.code + '), 0)'; break; }
      case 'mr_run': code = 'mr_run_num()'; break;
      case 'mr_go': case 'mr_fiber_create': {
        const tramp = fnArg(); if (!tramp) return { code: '0', type: 'int', pre };
        const a = num(1); pre = a.pre;
        code = (name === 'mr_go' ? 'mr_go_num(' : 'mr_fiber_create_num(') +
          tramp + ', ' + a.code + ')';
        break; }
      case 'mr_resume': { const a = num(0), b = num(1);
        pre = a.pre.concat(b.pre);
        code = 'mr_resume_num(' + a.code + ', ' + b.code + ')'; break; }
      case 'mr_fiber_done': { const a = num(0); pre = a.pre;
        code = 'mr_fiber_done_num(' + a.code + ')'; break; }
      case 'mr_join': { const a = num(0); pre = a.pre;
        code = 'mr_join_num(' + a.code + ')'; break; }
      case 'mr_cancel': { const a = num(0); pre = a.pre;
        code = 'mr_cancel_num(' + a.code + ')'; break; }
      default: return null; // mr_* lain: bukan intrinsic, jalur biasa
    }
    this.needMochiRountine = true;
    return { code, type: 'double', pre };
  },
  emitMicrotaskCallback(cb, value) {
    // queueMicrotask / Promise.resolve(v).then(cb) jalur lama
    if (value) {
      const src = 'mochi_promise_resolved(' + this.box(value.code, value.type) + ')';
      return this.emitPromiseCallback(src, cb, null, 'then', [...(value.pre || [])]);
    }
    const r = this.emitPromiseCallback(null, cb, null, 'then', []);
    return { code: '(' + r.code + ', 0)', type: 'null', pre: r.pre };
  },
  emitArrayMethod(node, obj, pre) {
    const prop = node.callee.property.name;
    const cb = node.arguments[0];
    const o = obj.code;
    const idx = this.temp('i');
    const elem = this.temp('el');
    const elemType = obj.elemType || 'mochi_val';
    // deklarasi elemen loop sesuai tipe elemen array, bukan selalu double
    const elemDecl = () => {
      const get = 'mochi_array_get(' + o + ', (int)' + idx + ')';
      if (elemType === 'string') return 'const char *' + elem + ' = mochi_val_str(' + get + ');';
      if (isObj(elemType)) return 'struct ' + elemType.slice(4) + ' *' + elem + ' = (struct ' + elemType.slice(4) + ' *)(' + get + ').v.obj;';
      if (elemType === 'arr') return 'mochi_array *' + elem + ' = (' + get + ').v.arr;';
      if (elemType === 'int' || elemType === 'double') return 'double ' + elem + ' = mochi_array_get_num(' + o + ', (int)' + idx + ');';
      return 'mochi_val ' + elem + ' = ' + get + ';';
    };
    const top = this.scopes[this.scopes.length - 1];
    const saved = [];
    const paramCellLines = [];
    const bind = (paramNode, cname, type) => {
      if (!paramNode) return;
      const nm = this.paramName(paramNode, 0);
      saved.push([nm, top.has(nm) ? top.get(nm) : undefined]);
      if (this.isCellName(nm)) {
        const sym = this.makeCellSym(nm, type, null);
        top.set(nm, sym);
        paramCellLines.push(this.cellPtrType(type) + ' ' + sym.cell +
          ' = (' + this.cellPtrType(type) + ')mochi_alloc(sizeof(*' + sym.cell + '));');
        paramCellLines.push('*' + sym.cell + ' = ' + this.coerce(cname, type, type) + ';');
      } else {
        top.set(nm, { cname, type });
      }
    };
    const unbind = () => { for (const [nm, v] of saved) { if (v === undefined) top.delete(nm); else top.set(nm, v); } };
    // Badan callback dievaluasi di dalam loop: pre-lines + statement block
    // ikut masuk loop, bukan sekali sebelum loop.
    const cbBody = () => {
      if (cb.body.type !== 'BlockStatement') {
        const e = this.emitExpr(cb.body);
        return { lines: e.pre || [], expr: e };
      }
      const lines = [];
      let expr = { code: '0', type: 'int', pre: [] };
      const savedInd = this.ind;
      this.ind = 0;
      for (const st of cb.body.body) {
        if (st.type === 'ReturnStatement') {
          if (st.argument) { expr = this.emitExpr(st.argument); lines.push(...(expr.pre || [])); }
        } else {
          for (const l of this.emitStmt(st)) lines.push(l.replace(/^    /, ''));
        }
      }
      this.ind = savedInd;
      return { lines, expr };
    };
    const loop = (bodyLines) => {
      pre.push('for (size_t ' + idx + ' = 0; ' + idx + ' < (' + o + ')->len; ' + idx + '++) {');
      pre.push('    ' + elemDecl());
      for (const l of paramCellLines) pre.push('    ' + l);
      for (const l of bodyLines) pre.push('    ' + l);
      pre.push('}');
    };
    if (prop === 'reduce') {
      const acc = this.temp('acc');
      const init = node.arguments[1] ? this.emitExpr(node.arguments[1]) : { code: '0', type: 'int', pre: [] };
      pre.push(...(init.pre || []));
      // tipe akumulator mengikuti nilai awal: string tetap string, dst.
      let accType = init.type;
      if (accType === 'int' || accType === 'unknown') accType = 'double';
      if (accType === 'null') accType = 'string';
      pre.push(this.cTypeName(accType) + ' ' + acc + ' = ' + this.coerce(init.code, init.type, accType) + ';');
      bind(cb.params[0], acc, accType);
      bind(cb.params[1], elem, elemType === 'int' ? 'double' : elemType);
      if (cb.params[2]) bind(cb.params[2], idx, 'int');
      const b = cbBody();
      unbind();
      loop([...b.lines, acc + ' = ' + this.coerce(b.expr.code, b.expr.type, accType) + ';']);
      return { code: acc, type: accType, pre };
    }
    bind(cb.params[0], elem, elemType === 'int' ? 'double' : elemType);
    if (cb.params[1]) bind(cb.params[1], idx, 'int');
    const b = cbBody();
    unbind();
    const e = b.expr;
    if (prop === 'map' || prop === 'filter') {
      const res = this.temp('res');
      pre.push('mochi_array *' + res + ' = mochi_array_new();');
      if (prop === 'map') loop([...b.lines, 'mochi_array_push(' + res + ', ' + this.box(e.code, e.type) + ');']);
      else loop([...b.lines, 'if (' + this.toBool(e.code, e.type) + ') mochi_array_push(' + res + ', ' + this.box(elem, elemType) + ');']);
      return { code: res, type: 'arr', elemType: prop === 'map' ? e.type : elemType, pre };
    }
    if (prop === 'find') {
      const res = this.temp('found');
      const foundType = (elemType === 'int') ? 'double' : elemType;
      const initCode = foundType === 'string' ? 'NULL' : foundType === 'mochi_val' ? 'mochi_undef()' : '0';
      pre.push(this.cTypeName(foundType) + ' ' + res + ' = ' + initCode + ';');
      loop([...b.lines, 'if (' + this.toBool(e.code, e.type) + ') { ' + res + ' = ' + this.coerce(elem, elemType, foundType) + '; break; }']);
      return { code: res, type: foundType, pre };
    }
    const flag = this.temp('flag');
    if (prop !== 'forEach') pre.push('int ' + flag + ' = ' + (prop === 'every' ? '1' : '0') + ';');
    if (prop === 'forEach') loop([...b.lines, '(void)(' + e.code + ');']);
    else if (prop === 'some') loop([...b.lines, 'if (' + this.toBool(e.code, e.type) + ') { ' + flag + ' = 1; break; }']);
    else loop([...b.lines, 'if (!(' + this.toBool(e.code, e.type) + ')) { ' + flag + ' = 0; break; }']);
    return { code: prop === 'forEach' ? '0' : flag, type: prop === 'forEach' ? 'null' : 'bool', pre };
  },
  emitMath(prop, args, pre) {
    this.needMath = true;
    const a = (i) => args[i] ? this.toNum(args[i].code, args[i].type) : '0';
    switch (prop) {
      case 'abs': return { code: `fabs(${a(0)})`, type: 'double', pre };
      case 'floor': return { code: `floor(${a(0)})`, type: 'double', pre };
      case 'ceil': return { code: `ceil(${a(0)})`, type: 'double', pre };
      case 'round': return { code: `round(${a(0)})`, type: 'double', pre };
      case 'sqrt': return { code: `sqrt(${a(0)})`, type: 'double', pre };
      case 'pow': return { code: `pow(${a(0)}, ${a(1)})`, type: 'double', pre };
      case 'min': return { code: `fmin(${a(0)}, ${a(1)})`, type: 'double', pre };
      case 'max': return { code: `fmax(${a(0)}, ${a(1)})`, type: 'double', pre };
      case 'random': return { code: `mochi_rand01()`, type: 'double', pre };
      case 'trunc': return { code: `trunc(${a(0)})`, type: 'double', pre };
      case 'sign': return { code: `(((${a(0)}) > 0) - ((${a(0)}) < 0))`, type: 'int', pre };
      default:
        this.warnings.push('Math.' + prop);
        return { code: '0', type: 'unknown', pre };
    }
  }

  /* ---------- function declaration emission ---------- */
});

module.exports = { CGen };
