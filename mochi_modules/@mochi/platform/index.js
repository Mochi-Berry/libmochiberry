// @mochi/platform - resolver nama native per platform (gap: script hardcode .dll).
// loadNative("mochinode_net.dll") lama -> kandidat file platform ini.
const EXT = { win32: ".dll", darwin: ".dylib", linux: ".so" };
function platform(p) { return p || (typeof process !== "undefined" && process.platform) || "linux"; }
function arch(a) {
  a = a || (typeof process !== "undefined" && process.arch) || "x64";
  return { x64: "x86_64", arm64: "arm64", ia32: "x86" }[a] || a;
}
function basename(spec) {
  let b = String(spec).split(/[\\/]/).pop();
  b = b.replace(/\.(dll|so|dylib)$/, "").replace(/_(x86_64|arm64|x86|aarch64)$/, "");
  return b;
}
function nativeFilename(name, p, a) {
  return `${basename(name)}_${arch(a)}${EXT[platform(p)] || ".so"}`;
}
function nativeCandidates(spec, p, a) {
  const f = nativeFilename(spec, p, a);
  return [f, `lib/${f}`, `mochi_modules/lib/${f}`];
}
module.exports = { EXT, platform, arch, basename, nativeFilename, nativeCandidates,
  sep: platform() === "win32" ? "\\" : "/" };
