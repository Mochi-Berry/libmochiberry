/* Native-subset vectors: only mbjs:mochiossil, so the same file runs as
 * source and as mbjsc bytecode (parity subset). Full shim: tests/test_crypto_shim.js */
import * as n from 'mbjs:mochiossil';
let pass = 0, fail = 0;
const check = (name, got, want) => {
    const ok = got === want;
    console.log((ok ? 'PASS ' : 'FAIL ') + name);
    ok ? pass++ : fail++;
};
const key = '00112233445566778899aabbccddeeff';
const iv12 = '000102030405060708090a0b', iv16 = '000102030405060708090a0b0c0d0e0f';
const pt = '68656c6c6f206d6f636869203132333435'; /* "hello mochi 12345" */
check('sha224', n.sha224Hex('616263'), '23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7');
check('sha256', n.sha256Hex('616263'), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
check('hmacSha384', n.hmacSha384Hex(key, '616263'),
      '67bf47cd4b410564245d335985b5dd404d085e2db88f2a35b0782c7fa4aef3407d489d66ea8914e74752cd1913963139');
check('pbkdf2Hex password hex-decoded', n.pbkdf2Hex('70617373776f7264',
      '7065707065722d73616c742d30313233343536373839', 4096, 32, 2),
      'cc8fec6385b4977baf9e7178550aa6614cbd5702343088c37082b8f3d96d4460');
const g = JSON.parse(n.aesGcmEncryptHex(key, iv12, '6161642d64617461', pt));
check('aesGcmEncryptHex ct', g.data, '43b05ba8c1b7e20ffc5040bf21bf72d938');
check('aesGcmEncryptHex tag', g.tag, '3aa8ad66893b1d9c5847036cff6b72fc');
check('aesGcmDecryptHex2 roundtrip',
      JSON.parse(n.aesGcmDecryptHex2(key, iv12, '6161642d64617461', g.data, g.tag)).data, pt);
check('aesGcmDecryptHex2 tamper ok=0',
      JSON.parse(n.aesGcmDecryptHex2(key, iv12, '6161642d64617461', g.data,
          '00' + g.tag.slice(2))).ok, 0);
check('aesCbcEncryptHex', n.aesCbcEncryptHex(key, iv16, pt),
      '6b2a0928d7d4906e9a1b1fd748ea4c78b5820e95f0ce199174addec0444658df');
check('aesCbcCryptHex no-pad roundtrip',
      n.aesCbcCryptHex(key, iv16, n.aesCbcCryptHex(key, iv16, pt + '00'.repeat(15), 0, 0), 1, 0),
      pt + '00'.repeat(15));
check('x25519PublicHex RFC7748',
      n.x25519PublicHex('77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a'),
      '8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a');
check('x25519DeriveHex RFC7748',
      n.x25519DeriveHex('77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a',
                        'de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f'),
      '4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742');
const edSeed = '9d61b19deffebc3a4c5d1d4e5a6b7c8d9e0f1a2b3c4d5e6f7a8b9c0d1e2f3a4b';
check('ed25519SignHex (Node oracle)', n.ed25519SignHex(edSeed, ''),
      'acc44690640f2ab43d44a94e1940dcdc31f26feaae64f9f029e419fcb39c0819e3a546a41b7aa1863eb61bb51b092cc59104a9776154741cf9e8b48e07843e0e');
check('ed25519VerifyHex', n.ed25519VerifyHex(n.ed25519PublicHex(edSeed), '',
      n.ed25519SignHex(edSeed, '')), 1);
console.log(`---\n${pass} passed, ${fail} failed`);
if (fail) throw new Error('mochiossil xcheck failed');
