// class.js — ClassDeclaration: struct + ctor/init + methods, extends, static.
// Layout: field parent di depan (prefix), cast ke struct parent aman.
const { CGen } = require('./core');

Object.assign(CGen.prototype, {
  classFieldType(expr, params) {
    // this.x = <expr>: tipe dari literal / param ctor / string concat
    if (!expr) return 'double';
    if (expr.type === 'Literal') {
      if (typeof expr.value === 'string') return 'string';
      if (typeof expr.value === 'number') return Number.isInteger(expr.value) ? 'int' : 'double';
      return 'double';
    }
    if (expr.type === 'Identifier') {
      const p = params.find(q => q.name === expr.name);
      return p ? p.type : 'double';
    }
    if (expr.type === 'BinaryExpression' && expr.operator === '+') {
      const l = this.classFieldType(expr.left, params);
      const r = this.classFieldType(expr.right, params);
      if (l === 'string' || r === 'string') return 'string';
      return (l === 'double' || r === 'double') ? 'double' : 'int';
    }
    if (expr.type === 'TemplateLiteral') return 'string';
    return 'double';
  },
  emitClassDecl(node) {
    const name = node.id.name;
    const parent = node.superClass && node.superClass.type === 'Identifier' ? node.superClass.name : null;
    const parentCls = parent ? this.classes[parent] : null;
    const methods = {};   // name -> {node, static, kind, sym}
    let ctor = null;
    for (const m of node.body.body) {
      if (m.type !== 'MethodDefinition') continue;
      const mname = m.key.name;
      if (m.kind === 'constructor') ctor = m;
      else methods[mname] = { node: m.value, static: !!m.static, kind: m.kind };
    }
    const ctorFn = ctor ? ctor.value
      : (parentCls ? { params: parentCls.ctorSym.params.map(p => ({ type: 'Identifier', name: p.name })),
                       body: { type: 'BlockStatement', body: [{ type: 'ExpressionStatement',
                         expression: { type: 'CallExpression', callee: { type: 'Super' },
                           arguments: parentCls.ctorSym.params.map(p => ({ type: 'Identifier', name: p.name })) } }] } }
                   : { params: [], body: { type: 'BlockStatement', body: [] } });
    const ctorSym = this.analyzeFunction(ctorFn, name + '_init');
    const argTypes = (this.classArgTypes || {})[name] || [];
    ctorSym.params.forEach((p, i) => { if (argTypes[i]) p.type = argTypes[i]; });
    // fields: parent dulu, lalu this.x di ctor
    const fields = parentCls ? { ...parentCls.fields } : {};
    const scanThis = (n) => {
      if (!n || typeof n !== 'object') return;
      if (Array.isArray(n)) { n.forEach(scanThis); return; }
      if (n.type === 'AssignmentExpression' && n.left.type === 'MemberExpression' &&
          n.left.object.type === 'ThisExpression' && !n.left.computed) {
        const f = n.left.property.name;
        if (!fields[f]) fields[f] = { type: this.classFieldType(n.right, ctorSym.params) };
      }
      for (const k in n) { if (k !== 'loc' && k !== 'start' && k !== 'end') scanThis(n[k]); }
    };
    scanThis(ctorFn.body);
    for (const f of Object.keys(fields))
      if (fields[f].type === 'int' && this.doubleFields && this.doubleFields.has(f))
        fields[f] = { type: 'double' };
    const cls = { name, parent, fields, methods, ctorSym };
    this.classes[name] = cls;
    this.declare(name, { cname: name, type: 'classref:' + name });
    // struct def
    const def = ['struct ' + name + ' {'];
    const keys = Object.keys(fields);
    if (!keys.length) def.push('    int _dummy;');
    for (const f of keys) def.push('    ' + this.cTypeName(fields[f].type) + ' ' + f + ';');
    def.push('};');
    this.structDefs.push(def.join('\n'));
    this.structFields = this.structFields || {};
    this.structFields['class:' + name] = fields;

    const out = [];
    const emitMethod = (mname, m) => {
      const fn = m.node;
      const cname = name + '_' + mname;
      const prevT = this.currentThis;
      this.currentThis = m.static ? null : { code: 'self', type: 'class:' + name };
      const sym = this.analyzeFunction(fn, cname);
      this.currentThis = prevT;
      m.sym = sym;
      const params = [];
      if (!m.static) params.push('struct ' + name + ' *self');
      for (const p of sym.params) params.push(this.cTypeName(p.type) + ' ' + this.cName(p.name));
      const prevThis = this.currentThis;
      this.currentThis = m.static ? null : { code: 'self', type: 'class:' + name };
      const body = fn.async
        ? this.emitAsyncFunctionBody(fn, sym, m.static ? [] :
            [{ name: 'self', cname: 'self', type: 'class:' + name }])
        : this.emitFunctionBody(fn, sym);
      this.currentThis = prevThis;
      out.push(this.cTypeName(sym.type) + ' ' + cname + '(' + (params.join(', ') || 'void') + ') {');
      out.push(...body);
      out.push('}');
    };
    for (const [mname, m] of Object.entries(methods)) emitMethod(mname, m);
    // init + new
    const cparams = ctorSym.params.map(p => this.cTypeName(p.type) + ' ' + this.cName(p.name)).join(', ');
    const prevThis = this.currentThis;
    this.currentThis = { code: 'self', type: 'class:' + name };
    this.currentClass = cls;
    const ctorBody = this.emitFunctionBody(ctorFn, ctorSym);
    this.currentThis = prevThis;
    this.currentClass = null;
    out.push('void ' + name + '_init(struct ' + name + ' *self' + (cparams ? ', ' + cparams : '') + ') {');
    out.push(...ctorBody);
    out.push('}');
    const argNames = ctorSym.params.map(p => this.cName(p.name)).join(', ');
    out.push('struct ' + name + ' *' + name + '_new(' + (cparams || 'void') + ') {');
    out.push('    struct ' + name + ' *self = (struct ' + name + ' *)mochi_alloc(sizeof(struct ' + name + '));');
    out.push('    ' + name + '_init(self' + (argNames ? ', ' + argNames : '') + ');');
    out.push('    return self;');
    out.push('}');
    return out;
  },
  lookupClassMethod(clsName, mname) {
    let cur = this.classes[clsName];
    while (cur) {
      if (cur.methods[mname]) return { cls: cur, m: cur.methods[mname] };
      cur = cur.parent ? this.classes[cur.parent] : null;
    }
    return null;
  },
});

module.exports = { CGen };
