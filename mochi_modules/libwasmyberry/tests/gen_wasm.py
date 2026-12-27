#!/usr/bin/env python3
"""Generate tests/test.wasm — a hand-assembled WebAssembly module for wasmyberry.

Module layout (func index space):
  import  0: wasi_snapshot_preview1.fd_write (i32,i32,i32,i32)->i32 [type 3]
  func    1: add(i32,i32)->i32              [type 0]
  func    2: sub(i32,i32)->i32              [type 0]
  func    3: mul(i32,i32)->i32              [type 0]
  func    4: fact(i32)->i32                 [type 1]  (loop+br_if factorial)
  func    5: fib(i32)->i32                  [type 1]  (loop fib)
  func    6: mem_roundtrip(i32)->i32        [type 1]  (i32.store then i32.load)
  func    7: hello()->()                    [type 2]  (fd_write via WASI shim)
  func    8: bump()->i32                    [type 4]  (global.get/set)
  func    9: abs(i32)->i32                  [type 1]  (if/else)
  func   10: maxi(i32,i32)->i32             [type 0]  (if/else)
  func   11: sel(i32,i32,i32)->i32          [type 5]  (select)
  func   12: drop_t(i32)->i32               [type 1]  (drop)
  func   13: sum(i32)->i32                  [type 1]  (loop sum)
  func   14: fact_rec(i32)->i32             [type 1]  (recursion + call)
  func   15: i64_add()->i64                 [type 6]  (i64 core op)
  func   16: f32_add()->f32                 [type 7]  (f32 core op)
  func   17: f64_div()->f64                 [type 8]  (f64 core op)
  func   18: i64_roundtrip()->i64           [type 6]  (i64 store/load)
  func   19: f64_roundtrip()->f64           [type 8]  (f64 store/load)
  func   20: brtab(i32)->i32                [type 1]  (br_table)

Types:
  0: (i32,i32)->i32      5: (i32,i32,i32)->i32
  1: (i32)->i32          6: ()->i64
  2: ()->()              7: ()->f32
  3: (i32,i32,i32,i32)->i32   8: ()->f64
  4: ()->i32

Exports: add,sub,mul,fact,fib,mem_roundtrip,hello,bump,abs,maxi,sel,drop_t,sum,
         fact_rec,i64_add,f32_add,f64_div,i64_roundtrip,f64_roundtrip,brtab (funcs),
         counter (global 0).

Memory: 1 page. Data: "Hello, WASM!\n" @ 0, iovec {ptr=0,len=13} @ 16.
"""
import struct
import os

out = bytearray(b'\x00\x61\x73\x6d\x01\x00\x00\x00')  # magic \0asm + version 1

def uleb(n):
    r = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            r.append(b | 0x80)
        else:
            r.append(b)
            return bytes(r)

def sleb(n):
    r = bytearray()
    more = True
    while more:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and not (b & 0x40)) or (n == -1 and (b & 0x40)):
            more = False
        else:
            b |= 0x80
        r.append(b)
    return bytes(r)

def vec(items):
    return uleb(len(items)) + b"".join(items)

def section(sid, payload):
    return bytes([sid]) + uleb(len(payload)) + payload

VT = {'i32': 0x7F, 'i64': 0x7E, 'f32': 0x7D, 'f64': 0x7C}
def valtype(t):
    return bytes([VT[t]])

def functype(params, results):
    return b'\x60' + vec([valtype(p) for p in params]) + vec([valtype(r) for r in results])

def f64le(x):
    return struct.pack('<Q', struct.unpack('<Q', struct.pack('<d', x))[0])

def f32le(x):
    return struct.pack('<I', struct.unpack('<I', struct.pack('<f', x))[0])

# ---------------- types ----------------
types = [
    functype(['i32','i32'], ['i32']),              # 0
    functype(['i32'], ['i32']),                    # 1
    functype([], []),                              # 2
    functype(['i32','i32','i32','i32'], ['i32']),  # 3 fd_write
    functype([], ['i32']),                         # 4
    functype(['i32','i32','i32'], ['i32']),        # 5 sel
    functype([], ['i64']),                         # 6
    functype([], ['f32']),                         # 7
    functype([], ['f64']),                         # 8
]
out += section(1, vec(types))

# ---------------- imports ----------------
imp = uleb(1)
imp += uleb(len(b'wasi_snapshot_preview1')) + b'wasi_snapshot_preview1'
imp += uleb(len(b'fd_write')) + b'fd_write'
imp += b'\x00' + uleb(3)
out += section(2, imp)

# ---------------- functions (20 defined) ----------------
func_types = [0,0,0,1,1,1,2,4,          # add..bump
              1,0,5,1,1,1,6,7,8,6,8,1]  # abs..brtab
out += section(3, vec([uleb(t) for t in func_types]))

# ---------------- memory ----------------
out += section(5, vec([b'\x00' + uleb(1)]))

# ---------------- global ----------------
out += section(6, uleb(1) + valtype('i32') + b'\x01' + b'\x41' + sleb(0) + b'\x0b')

# ---------------- exports ----------------
exports = [
    (b'add',0,1),(b'sub',0,2),(b'mul',0,3),(b'fact',0,4),(b'fib',0,5),
    (b'mem_roundtrip',0,6),(b'hello',0,7),(b'bump',0,8),(b'abs',0,9),
    (b'maxi',0,10),(b'sel',0,11),(b'drop_t',0,12),(b'sum',0,13),
    (b'fact_rec',0,14),(b'i64_add',0,15),(b'f32_add',0,16),(b'f64_div',0,17),
    (b'i64_roundtrip',0,18),(b'f64_roundtrip',0,19),(b'brtab',0,20),
    (b'counter',3,0),
]
e = uleb(len(exports))
for name, kind, idx in exports:
    e += uleb(len(name)) + name + bytes([kind]) + uleb(idx)
out += section(7, e)

# ---------------- code ----------------
def body(local_groups, code_bytes):
    decl = uleb(len(local_groups)) + b''.join(local_groups)
    return uleb(len(decl) + len(code_bytes)) + decl + code_bytes

def i32_locals(n):
    return [uleb(n) + valtype('i32')]

bodies = []
bodies.append(body([], b'\x20\x00\x20\x01\x6a\x0b'))                                  # add
bodies.append(body([], b'\x20\x00\x20\x01\x6b\x0b'))                                  # sub
bodies.append(body([], b'\x20\x00\x20\x01\x6c\x0b'))                                  # mul
fact = (b'\x20\x00\x41\x01\x21\x01'
        b'\x02\x40\x03\x40'
        b'\x20\x00\x41\x01\x48\x0d\x01'
        b'\x20\x01\x20\x00\x6c\x21\x01'
        b'\x20\x00\x41\x01\x6b\x21\x00'
        b'\x0c\x00\x0b\x0b'
        b'\x20\x01\x0b')
bodies.append(body(i32_locals(1), fact))                                              # fact
fib = (b'\x41\x00\x21\x01\x41\x01\x21\x02'
       b'\x02\x40\x03\x40'
       b'\x20\x00\x45\x0d\x01'
       b'\x20\x02\x21\x03'
       b'\x20\x01\x20\x02\x6a\x21\x02'
       b'\x20\x03\x21\x01'
       b'\x20\x00\x41\x01\x6b\x21\x00'
       b'\x0c\x00\x0b\x0b'
       b'\x20\x01\x0b')
bodies.append(body(i32_locals(3), fib))                                              # fib
bodies.append(body([], b'\x20\x00\x20\x00\x36\x00\x00\x20\x00\x28\x00\x00\x0b'))     # mem_roundtrip
bodies.append(body([], b'\x41\x01\x41\x10\x41\x01\x41\x18\x10\x00\x1a\x0b'))         # hello
bodies.append(body([], b'\x23\x00\x41\x01\x6a\x24\x00\x23\x00\x0b'))                 # bump
bodies.append(body([], b'\x20\x00\x41\x00\x48\x04\x7f\x41\x00\x20\x00\x6b\x05\x20\x00\x0b\x0b'))  # abs
bodies.append(body([], b'\x20\x00\x20\x01\x4a\x04\x7f\x20\x00\x05\x20\x01\x0b\x0b'))  # maxi
bodies.append(body([], b'\x20\x01\x20\x02\x20\x00\x1b\x0b'))                          # sel
bodies.append(body([], b'\x20\x00\x41\x05\x1a\x20\x00\x0b'))                          # drop_t
sum_ = (b'\x41\x00\x21\x01'
        b'\x02\x40\x03\x40'
        b'\x20\x00\x45\x0d\x01'
        b'\x20\x01\x20\x00\x6a\x21\x01'
        b'\x20\x00\x41\x01\x6b\x21\x00'
        b'\x0c\x00\x0b\x0b'
        b'\x20\x01\x0b')
bodies.append(body(i32_locals(1), sum_))                                              # sum
fact_rec = (b'\x20\x00\x41\x01\x48'
            b'\x04\x7f\x41\x01'
            b'\x05'
            b'\x20\x00\x20\x00\x41\x01\x6b\x10\x0e\x6c'
            b'\x0b\x0b')
bodies.append(body([], fact_rec))                                                     # fact_rec
bodies.append(body([], b'\x42' + sleb(100) + b'\x42' + sleb(23) + b'\x7c\x0b'))       # i64_add
bodies.append(body([], b'\x43' + f32le(1.5) + b'\x43' + f32le(2.25) + b'\x92\x0b'))   # f32_add
bodies.append(body([], b'\x44' + f64le(10.0) + b'\x44' + f64le(4.0) + b'\xa3\x0b'))   # f64_div
bodies.append(body([], b'\x41\x00\x42' + sleb(0x1122334455667788) + b'\x37\x00\x00\x41\x00\x29\x00\x00\x0b'))  # i64_roundtrip
bodies.append(body([], b'\x41\x08\x44' + f64le(3.14159) + b'\x39\x00\x00\x41\x08\x2b\x00\x00\x0b'))  # f64_roundtrip
brtab = (b'\x02\x40'
         b'\x02\x40'
         b'\x02\x40'
         b'\x20\x00'
         b'\x0e\x02\x00\x01\x02'  # br_table: count=2 targets[0,1], default 2
         b'\x0b'
         b'\x41\x0a\x0f'
         b'\x0b'
         b'\x41\x14\x0f'
         b'\x0b'
         b'\x41\x1e'
         b'\x0b')
bodies.append(body([], brtab))                                                        # brtab

out += section(10, vec(bodies))

# ---------------- data ----------------
MSG = b'Hello, WASM!\n'
d = uleb(2)
d += uleb(0) + b'\x41\x00\x0b' + uleb(len(MSG)) + MSG
iov = struct.pack('<II', 0, len(MSG))
d += uleb(0) + b'\x41\x10\x0b' + uleb(len(iov)) + iov
out += section(11, d)

out_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'test.wasm')
with open(out_path, 'wb') as f:
    f.write(out)
print('module bytes:', len(out))
