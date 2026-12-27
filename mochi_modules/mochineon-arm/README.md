# mochineon-arm

JS-only NEON-style intrinsics plus a small C/asm-like kernel dialect for
BerryBot/QwenMochi. No native addon, no Vulkan, no OpenCL, no OpenGL.
Optimization stays in JavaScript: typed arrays act as 64/128-bit registers and
the kernel text reads like C with ARM mnemonics.

## Install

Copy this folder into `mochi_modules/mochineon-arm`, or use it as a standalone
ES module.

```bash
node test.js
```

## Direct intrinsics

```js
import { dotI8, scoreI8, vdupq_n_s32, vld1_s8, vmovl_s8, vmulq_s16, vpadalq_s16, vaddvq_s32 } from './index.js';

const q0 = vpadalq_s16(vdupq_n_s32(0), vmulq_s16(vmovl_s8(vld1_s8(a, 0)), vmovl_s8(vld1_s8(b, 0))));
const total = vaddvq_s32(q0);
const dot = dotI8(a, b, 64);
const score = scoreI8(a, b, 64);
```

## C/asm-like dialect

`compile()` accepts a compact kernel body. Registers are ordinary variables;
ops use `op.type` names; C-style `for` loops and `return` are supported.
`//` comments are stripped. Compilation uses `new Function`, so only feed it
trusted kernel text.

```js
import { compile } from './index.js';

const kernel = compile(`
q = dup.i32(0)
for (i = 0; i + 16 <= n; i += 16) {
  a0 = ld1.s8(a, i)
  b0 = ld1.s8(b, i)
  p0 = mul.q16(movl.s8(a0), movl.s8(b0))
  q = padal.q16(q, p0)
}
return addv.q32(q)
`);

kernel(a, b, 64);
```

`DOT_ASM` is the built-in 16-lane dot kernel used by `dotAsm()`.

## Ops

| Dialect | JS intrinsic | Meaning |
|---|---|---|
| `dup.i32(x)` | `vdupq_n_s32` | broadcast 4×i32 |
| `ld1.s8(a, i)` | `vld1_s8` | load 8×i8 |
| `movl.s8(v)` | `vmovl_s8` | widen 8×i8 → 8×i16 |
| `mul.q16(a, b)` | `vmulq_s16` | 8×i16 multiply |
| `padal.q16(acc, v)` | `vpadalq_s16` | pairwise add into 4×i32 |
| `addv.q32(v)` | `vaddvq_s32` | horizontal sum |
| `dot.i8(a, b, n)` | `dotI8` | direct dot product |
| `score.i8(a, b, n)` | `scoreI8` | cosine score |

## QwenMochi kernels

`qwenmochi.js` is the model-specific layer built on those intrinsics. It keeps
all math in JS with typed-array registers and 16-lane unrolling.

```js
import {
  qwenLatentVector, qwenLatentScore, qwenAttentionScore, qwenSoftmaxF32,
  qwenRmsNormF32, qwenRopeF32, qwenSwiGLUF32,
} from 'mochineon-arm/qwenmochi';

const latent = qwenLatentVector(null, 'tolong cek kernel neon');
const score = qwenLatentScore(latent, otherLatent, 0.05);
const attn = qwenSoftmaxF32([qwenAttentionScore(q, k, invSqrtDim)]);
const norm = qwenRmsNormF32(hidden, weight);
const rotated = qwenRopeF32(query, pos, headDim);
const fed = qwenSwiGLUF32(gate, up);
```

| Kernel | Purpose |
|---|---|
| `qwenLatentVector` | 64-lane deterministic latent fold, normalization without `Math.max(...spread)` |
| `qwenLatentScore` | scale-aware int8 cosine via 16-lane `dotI8` |
| `qwenAttentionScore` | int8 Q·K dot scaled by `1/sqrt(d)` |
| `qwenSoftmaxF32` | numerically stable softmax |
| `qwenRmsNormF32` | RMSNorm with f32 typed-array lanes |
| `qwenRopeF32` | rotary embedding with cached sin/cos factors |
| `qwenSwiGLUF32` | gated SiLU feed-forward activation |

## BerryBot integration

`mochiberry/qwenmochi-diary.js` uses `qwenLatentVector` and `qwenLatentScore`
for diary write/seek. `mochiberry/qwenmochi-kernel.js` reports the six
QwenMochi kernels. Full LLM inference still goes through the local llama.cpp
HTTP endpoint.

## Why

On the target Termux device (Unisoc T618 / Mali-G52) the measured CPU NEON
path was `pp32 27.23 t/s`, `tg32 7.80 t/s`. Vulkan `llvmpipe` was ~31–39x
slower, and llama.cpp OpenCL rejected Mali as unsupported. NEON on CPU is the
optimal backend here, so this library keeps the optimization surface in JS.
