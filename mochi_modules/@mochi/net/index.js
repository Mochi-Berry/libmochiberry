// @mochi/net paket JS -> kanonik ke builtin @mochi:net (satu instance).
// Resolver: tolak @mochi:... dari disk, alias @mochi/net -> @mochi:net.
const ERR = {1:null,2:'EINPROGRESS',3:'EINVAL',4:'ECONNREFUSED',5:'ECONNRESET',6:'ETIMEDOUT',7:'EADDRINUSE',8:'EIO'};
function canonicalSpecifier(spec){
  if(spec==='@mochi/net'||spec==='@mochi:net') return '@mochi:net';
  if(spec.startsWith('@mochi:')) throw Object.assign(new Error('unknown builtin '+spec),{code:'ERR_UNKNOWN_BUILTIN'});
  return spec;
}
function mapError(code){ return ERR[code]===undefined?'EIO':ERR[code]; }
module.exports={canonicalSpecifier,mapError,abiVersion:1};
