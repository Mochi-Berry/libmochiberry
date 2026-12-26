"use strict";
// @mochi:net (builtin) dan @mochi/net (paket) = modul kanonik yang sama.
const platform=require("../platform");
const ERRORS=["ok","would block","in progress","invalid argument","connection refused","connection reset","timed out","address in use","io error","not connected","dns failure","unknown"];
function nativeCandidates(dir,plat,arch){return platform.candidates("mochinode_net.dll",plat,arch,dir);}
module.exports={specifiers:["@mochi:net","@mochi/net"],canonical:"@mochi/net",ERRORS,nativeCandidates,
  strerror:(e)=>ERRORS[e]||ERRORS[11]};
