#!/usr/bin/env python3
"""Minimal Mach-O 64 reader: cpu, load dylibs, defined external symbols.
zig objdump says 'TODO dump macho file'; GNU nm/objdump reject Mach-O here."""
import struct, sys
CPU = {0x0100000C: "arm64", 0x01000007: "x86_64"}
LC = {0x0C: "LOAD_DYLIB", 0x0D: "ID_DYLIB", 0x02: "SYMTAB", 0x18: "LOAD_WEAK_DYLIB"}
for path in sys.argv[1:]:
    d = open(path, "rb").read()
    if len(d) < 32 or d[:4] not in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe"):
        print(f"{path}: not Mach-O64 LE ({len(d)} B)"); continue
    magic, cpu, _sub, ftype, ncmds, sizeofcmds, flags, _res = struct.unpack_from("<IIIIIIII", d)
    print(f"{path}: Mach-O64 cpu={CPU.get(cpu, hex(cpu))} filetype={ftype} ncmds={ncmds} flags={flags:#x} {len(d)} B")
    off, symtab = 32, None
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", d, off)
        if cmd in (0x0C, 0x0D, 0x18):
            nameoff = struct.unpack_from("<I", d, off + 8)[0]
            name = d[off + nameoff:off + cmdsize].split(b"\0")[0].decode(errors="replace")
            print(f"  {LC[cmd]} {name}")
        elif cmd == 0x02:
            symtab = struct.unpack_from("<IIII", d, off + 8)
        off += cmdsize
    if symtab:
        symoff, nsyms, stroff, strsize = symtab
        ext = []
        for i in range(nsyms):
            n_strx, n_type, n_sect, n_desc, n_value = struct.unpack_from("<IBBH Q".replace(" ", ""), d, symoff + i * 16)
            if n_type & 0x01 and n_sect != 0 and n_strx:  # N_EXT, defined
                name = d[stroff + n_strx:stroff + strsize].split(b"\0")[0].decode(errors="replace")
                ext.append(name)
        ext=sorted(ext); print(f"  defined external symbols ({len(ext)}): {', '.join(ext[:10])}{' ...' if len(ext)>10 else ''}")
