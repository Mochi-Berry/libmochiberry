"use strict";
// Resolver native terpadu: specifier lama .dll -> kandidat per platform/arch.
const EXT={win32:".dll",darwin:".dylib",linux:".so"};
function arch(a){return a==="arm64"?"arm64":a==="x64"?"x86_64":a;}
function basename(spec){
  let b=String(spec).split(/[\\/]/).pop().replace(/\.(dll|so|dylib)$/,"");
  return b.replace(/_(x86_64|arm64|x86|aarch64)$/,"");
}
function candidates(spec,platform,architecture,dir){
  const ext=EXT[platform]||".so", name=basename(spec), ar=arch(architecture||"x64");
  const sep=platform==="win32"?"\\":"/";
  const files=[`${name}_${ar}${ext}`,`${name}${ext}`];
  return dir?files.map(f=>dir.replace(/[\\/]+$/,"")+sep+f):files;
}
function canonicalSpecifier(spec){
  if(spec.startsWith("@mochi:")) return "@mochi/"+spec.slice(7);
  return spec;
}
module.exports={basename,candidates,canonicalSpecifier,EXT};
