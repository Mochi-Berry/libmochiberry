#!/usr/bin/env node
'use strict';
/*
 * MochiCC (mcc) — migrasi+lebur cmochicode dan cmochicode-aot jadi satu alat.
 *
 *   mcc in.js [-o out.c] [--stdout] [--lib]        mode default (cmochicode)
 *   mcc aot in.js [-o out.c] [--stdout] [--lib]    mode AOT (cmochicode-aot)
 *   mcc --aot in.js ...                            sama seperti di atas
 *
 * JS -> C99 transpiler MochiBerry. File identik kedua alat didedup sekali
 * di lib/default (lihat MANIFEST-LEBUR.json); file beda diangkut verbatim
 * ke lib/default dan lib/aot.
 */
const path = require('path');
const { spawnSync } = require('child_process');

const VERSION = '0.1.0';
let args = process.argv.slice(2);
let mode = 'default';
if (args[0] === 'aot') { mode = 'aot'; args = args.slice(1); }
// Flag gabungan (saran SubQ, diadaptasi Berry): --aot di posisi mana pun,
// --emit-c = hanya emit C99 (alias --stdout kedua mode).
if (args.includes('--aot')) { mode = 'aot'; args = args.filter(a => a !== '--aot'); }
args = args.map(a => a === '--emit-c' ? '--stdout' : a);
if (args[0] === '--help' || args[0] === '-h' || args.length === 0) {
  console.log('MochiCC (mcc) ' + VERSION + ' — JS -> C99 compiler MochiBerry');
  console.log('usage: mcc [aot] <input.js> [-o output.c] [--stdout|--emit-c] [--lib] [--aot]');
  console.log('  mode default : cmochicode');
  console.log('  mode aot     : cmochicode-aot');
  process.exit(args.length === 0 ? 1 : 0);
}
if (args[0] === '--version' || args[0] === '-V') {
  console.log('mcc ' + VERSION + ' (MochiCC, lebur cmochicode + cmochicode-aot)');
  process.exit(0);
}
const entry = path.join(__dirname, '..', 'src', 'index.js');
const r = spawnSync(process.execPath, [entry, ...(mode === 'aot' ? ['--aot'] : []), ...args], { stdio: 'inherit' });
process.exit(r.status === null ? 1 : r.status);
