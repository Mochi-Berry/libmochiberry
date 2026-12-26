import assert from 'node:assert/strict';
import path from 'node:path';
import test from 'node:test';

import {
  canonicalName,
  nativeFileName,
  NODE_COMPAT,
  resolveMochiSpecifier,
} from '../src/resolver.js';

const ROOT = path.resolve('/srv/mochi-modules');
const resolve = (spec) => resolveMochiSpecifier(spec, { root: ROOT });

test('singleton: @mochi:events, @mochi/events, node:events, alias lama -> path sama', () => {
  const specs = ['@mochi:events', '@mochi/events', 'node:events', '@mochi:mochievents', '@mochi/mochievents'];
  const results = specs.map(resolve);
  const expected = path.join(ROOT, 'mochievents', 'src', 'index.js');
  for (const r of results) {
    assert.equal(r.path, expected);
    assert.equal(r.canonical, 'events');
    assert.equal(r.cacheKey, 'mochi:events');
    assert.equal(r.subpath, '');
  }
});

test('singleton batch C + D lain: buffer, async_hooks, os, process, stream', () => {
  for (const [name, folder] of [
    ['buffer', 'mochibuffer'],
    ['async_hooks', 'mochiasync_hooks'],
    ['diagnostics_channel', 'mochidiagnostics_channel'],
    ['http', 'mochihttp'],
    ['module', 'mochimodule'],
    ['os', 'mochios'],
    ['path', 'mochipath'],
    ['process', 'mochiprocess'],
    ['net', 'mochinet'],
    ['perf_hooks', 'mochiperf_hooks'],
    ['stream', 'mochistream'],
    ['timers', 'mochitimers'],
    ['url', 'mochiurl'],
    ['util', 'mochiutil'],
    ['worker_threads', 'mochiworker_threads'],
  ]) {
    const expected = path.join(ROOT, folder, 'src', 'index.js');
    assert.equal(resolve(`@mochi:${name}`).path, expected, `@mochi:${name}`);
    assert.equal(resolve(`@mochi/${name}`).path, expected, `@mochi/${name}`);
    assert.equal(resolve(`node:${name}`).path, expected, `node:${name}`);
    assert.ok(NODE_COMPAT.includes(name), `${name} di daftar node-compat`);
  }
});

test('fs kanonik fs, mochifs layer primitif terpisah (bukan alias fs)', () => {
  assert.equal(canonicalName('fs'), 'fs');
  assert.equal(canonicalName('mochifs'), 'fs-primitives');
  assert.equal(canonicalName('@mochi:fs-primitives'), 'fs-primitives');
  assert.equal(resolve('@mochi:fs').path, path.join(ROOT, 'fs', 'src', 'index.js'));
  assert.equal(resolve('node:fs').path, resolve('@mochi/fs').path);
  assert.equal(resolve('@mochi:mochifs').path, path.join(ROOT, 'mochifs', 'src', 'index.js'));
  assert.equal(resolve('@mochi:mochifs').path, resolve('@mochi/fs-primitives').path);
  assert.notEqual(resolve('@mochi:mochifs').path, resolve('@mochi:fs').path);
});

test('node:<nama> hanya untuk daftar node-compat', () => {
  for (const spec of ['node:express', 'node:fetch', 'node:globals', 'node:dynalib', 'node:metal', 'node:tidakada', 'node:mochievents']) {
    assert.equal(resolve(spec), null, spec);
    assert.equal(canonicalName(spec), null, spec);
  }
  // Tapi bentuk @mochi-nya tetap jalan.
  assert.equal(resolve('@mochi:express').path, path.join(ROOT, 'express', 'src', 'index.js'));
  assert.equal(resolve('@mochi/fetch').path, path.join(ROOT, 'mochifetch', 'src', 'index.js'));
});

test('colon tidak pernah jadi segmen folder', () => {
  for (const spec of ['@mochi:events', '@mochi:os', 'node:buffer', '@mochi:metal']) {
    const r = resolve(spec);
    assert.ok(path.isAbsolute(r.path), r.path);
    assert.ok(!r.path.slice(ROOT.length).includes(':'), r.path);
  }
});

test('canonicalName: bare, alias lama, specifier, subpath, tidak dikenal', () => {
  assert.equal(canonicalName('events'), 'events');
  assert.equal(canonicalName('mochievents'), 'events');
  assert.equal(canonicalName('mochijsnative_stub'), 'jsnative-stub');
  assert.equal(canonicalName('mochineon-arm'), 'neon-arm');
  assert.equal(canonicalName('@mochi/metal/src/ts.js'), 'metal');
  assert.equal(canonicalName('node:os'), 'os');
  assert.equal(canonicalName('lodash'), null); // bare tidak dikenal
  assert.equal(canonicalName('@mochi:modul-baru'), 'modul-baru'); // generik, tetap singleton
  assert.equal(canonicalName('@mochi:Events'), null); // uppercase ditolak
  assert.equal(canonicalName(''), null);
  assert.equal(canonicalName(null), null);
  assert.equal(canonicalName('./events'), null);
});

test('modul @mochi baru yang belum terdaftar tetap singleton lintas bentuk', () => {
  assert.equal(resolve('@mochi:modul-baru').path, resolve('@mochi/modul-baru').path);
  assert.equal(
    resolve('@mochi:modul-baru').path,
    path.join(ROOT, 'modul-baru', 'src', 'index.js'),
  );
});

test('subpath: metal src/ts.js, mmtool, node:fs/promises', () => {
  const expectedMetal = path.join(ROOT, 'mochimetal', 'src', 'ts.js');
  assert.equal(resolve('@mochi:metal/src/ts.js').path, expectedMetal);
  assert.equal(resolve('@mochi/metal/src/ts.js').path, expectedMetal);
  assert.equal(resolve('@mochi:metal').path, path.join(ROOT, 'mochimetal', 'index.js'));
  assert.equal(
    resolve('@mochi:mmtool').path,
    path.join(ROOT, 'mochimetal', 'mochi_modules', 'mmtool', 'index.js'),
  );
  assert.equal(resolve('node:fs/promises').path, resolve('@mochi/fs/promises').path);
  assert.equal(resolve('node:fs/promises').subpath, '/promises');
});

test('bukan specifier kita -> null (loader fall-through)', () => {
  for (const spec of ['./index.js', '../mochievents/index.js', 'express', 'lodash', '/abs/path.js', '', '@scope/pkg']) {
    assert.equal(resolve(spec), null, JSON.stringify(spec));
  }
});

test('subpath traversal/colon/backslash -> throw fail-closed', () => {
  for (const spec of ['@mochi:events/../secret.js', '@mochi/events/../../etc/passwd', 'node:fs/../secret', '@mochi:events/a:b.js', '@mochi:events\\secret.js']) {
    assert.throws(() => resolve(spec), TypeError, spec);
    assert.equal(canonicalName(spec), null, spec);
  }
});

test('root default: path absolut berakhiran folder fisik + entry', () => {
  const r = resolveMochiSpecifier('@mochi:events');
  assert.ok(path.isAbsolute(r.path));
  assert.ok(r.path.endsWith(path.join('mochievents', 'src', 'index.js')), r.path);
});

test('nativeFileName: ekstensi per platform + token arch', () => {
  assert.equal(nativeFileName('mochinode_net', 'win32', 'x64'), 'mochinode_net-x86_64.dll');
  assert.equal(nativeFileName('mochinode_net', 'linux', 'x64'), 'mochinode_net-x86_64.so');
  assert.equal(nativeFileName('mochinode_net', 'linux', 'amd64'), 'mochinode_net-x86_64.so');
  assert.equal(nativeFileName('mochinode_net', 'linux', 'arm64'), 'mochinode_net-aarch64.so');
  assert.equal(nativeFileName('mochinode_net', 'linux', 'aarch64'), 'mochinode_net-aarch64.so');
  assert.equal(nativeFileName('mochinode_net', 'darwin', 'arm64'), 'mochinode_net-arm64.dylib');
  assert.equal(nativeFileName('mochinode_net', 'darwin', 'aarch64'), 'mochinode_net-arm64.dylib');
  assert.equal(nativeFileName('mochinode_net', 'darwin', 'x64'), 'mochinode_net-x86_64.dylib');
  assert.equal(nativeFileName('mochinode_net', 'win32', 'arm64'), 'mochinode_net-arm64.dll');
  assert.equal(nativeFileName('mochinode_net', 'ios', 'arm64'), 'mochinode_net-arm64.dylib');
});

test('nativeFileName: strip ekstensi + suffix arch hardcode', () => {
  assert.equal(nativeFileName('kernel32.dll', 'linux', 'x64'), 'kernel32-x86_64.so');
  assert.equal(nativeFileName('libfoo.so', 'win32', 'x64'), 'libfoo-x86_64.dll');
  assert.equal(nativeFileName('libfoo.so.1.2', 'darwin', 'arm64'), 'libfoo-arm64.dylib');
  assert.equal(nativeFileName('foo.dylib', 'linux', 'arm64'), 'foo-aarch64.so');
  assert.equal(nativeFileName('foo-x86_64.dll', 'linux', 'arm64'), 'foo-aarch64.so');
  assert.equal(nativeFileName('mbjs.exe', 'linux', 'x64'), 'mbjs-x86_64.so');
});

test('nativeFileName: input tidak dikenal -> throw, tidak menebak Windows', () => {
  assert.throws(() => nativeFileName('foo', 'plan9', 'x64'), RangeError);
  assert.throws(() => nativeFileName('foo', 'linux', 'sparc'), RangeError);
  assert.throws(() => nativeFileName('a/b.dll', 'linux', 'x64'), TypeError);
  assert.throws(() => nativeFileName('C:foo.dll', 'linux', 'x64'), TypeError);
  assert.throws(() => nativeFileName('', 'linux', 'x64'), TypeError);
});
