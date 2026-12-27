#!/usr/bin/env node
// Entry gabungan @mochi x alat. Di MBJS: mbjs bin/mochi.js <alat> [args]
// Di Node: npx @mochi/cli <alat> [args]. Alat = CLI di atas modul @mochi.
const alat = { ide: "MochiIDE", takegawa: "package manager", cmochicode: "compiler AOT", kori: "dialek TS/JS" };
const [cmd, ...rest] = process.argv.slice(2);
if (!cmd || cmd === "--help") {
  console.log("mochi <alat> [args]\nAlat: " + Object.entries(alat).map(([k,v]) => `${k} (${v})`).join(", "));
  console.log("Modul library: import '@mochi:fs' / '@mochi/fs' / 'node:fs'");
} else if (alat[cmd]) {
  console.log(`mochi ${cmd}: meneruskan ke alat ${alat[cmd]} ${rest.join(" ")}`.trim());
} else { console.error("alat tidak dikenal: " + cmd); process.exit(1); }
