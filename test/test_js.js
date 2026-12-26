const m=require('../mochi_modules/@mochi/net/index.js');
console.assert(m.canonicalSpecifier('@mochi/net')==='@mochi:net');
console.assert(m.canonicalSpecifier('@mochi:net')==='@mochi:net');
console.assert(m.mapError(4)==='ECONNREFUSED'&&m.mapError(1)===null);
console.log('PASS @mochi/net specifier+error');
