#!/usr/bin/env node
'use strict';
/* Shim kompatibilitas versi-berry20: codegen fisik tunggal ada di
 * tools/mochicc/src (lebur cmochicode + cmochicode-aot). */
const { main } = require('../../../src/index.js');
if (require.main === module) process.exit(main(['default' === 'aot' ? '--aot' : '--default', ...process.argv.slice(2)].filter(a => a !== '--default')));
module.exports = { main };
