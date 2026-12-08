#!/usr/bin/env python3
"""Convert a -no_pie ld64 MH_EXECUTE from LC_MAIN+LC_LOAD_DYLINKER to
LC_UNIXTHREAD static exec (kernel runs it directly, no /usr/lib/dyld needed).
Usage: unixthread.py IN OUT"""
import struct, sys

src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
magic, cputype, cpusub, filetype, ncmds, sizeofcmds, flags, res = struct.unpack_from('<IIIIIIII', d, 0)
assert magic == 0xfeedfacf and filetype == 2, (hex(magic), filetype)
assert cputype == 0x0100000C, hex(cputype)
# ld64.lld forces MH_PIE on arm64 (-no_pie ignored); we clear it below.
# Safe: kernel loads segments at their vmaddr (slide 0), so refs baked
# for the link base are already correct.

cmds = []
off = 32
for _ in range(ncmds):
    cmd, cmdsize = struct.unpack_from('<II', d, off)
    assert cmdsize >= 8 and off + cmdsize <= 32 + sizeofcmds, (hex(cmd), cmdsize)
    cmds.append((cmd, bytes(d[off:off + cmdsize])))
    off += cmdsize
assert off == 32 + sizeofcmds

text_vmaddr = entryoff = None
for cmd, raw in cmds:
    if cmd == 0x19 and raw[8:24].rstrip(b'\0') == b'__TEXT':
        text_vmaddr = struct.unpack_from('<Q', raw, 24)[0]
    if cmd == 0x80000028:
        entryoff = struct.unpack_from('<Q', raw, 8)[0]
    if cmd == 0x2C:  # LC_ENCRYPTION_INFO_64: cryptid must be 0
        assert struct.unpack_from('<I', raw, 16)[0] == 0
assert text_vmaddr is not None and entryoff is not None
pc = text_vmaddr + entryoff

state = [0] * 68                     # ARM_THREAD_STATE64: x[29],fp,lr,sp,pc,cpsr,flags
state[64] = pc & 0xFFFFFFFF
state[65] = pc >> 32
unixthread = struct.pack('<IIII', 0x5, 16 + 68 * 4, 6, 68) + struct.pack('<68I', *state)

new, dropped = [], 0
for cmd, raw in cmds:
    if cmd == 0x80000028:
        new.append((0x5, unixthread))
    elif cmd == 0xE:                 # LC_LOAD_DYLINKER
        dropped += 1
    else:
        new.append((cmd, raw))
assert dropped == 1 and any(c == 0x5 for c, _ in new)

# capacity: first section's file offset bounds the header area (-headerpad)
secoffs = []
for cmd, raw in cmds:
    if cmd == 0x19:
        nsec = struct.unpack_from('<I', raw, 64)[0]
        for s in range(nsec):
            fo = struct.unpack_from('<I', raw, 72 + s * 80 + 48)[0]
            if fo:
                secoffs.append(fo)
capacity = min(secoffs) - 32
total = sum(len(r) for _, r in new)
assert total <= capacity, (total, capacity)
new_sizeofcmds = total

out = bytearray(d)
pos = 32
for cmd, raw in new:
    out[pos:pos + len(raw)] = raw
    pos += len(raw)
out[pos:32 + sizeofcmds] = b'\0' * (32 + sizeofcmds - pos)
struct.pack_into('<I', out, 16, len(new))          # ncmds
struct.pack_into('<I', out, 20, new_sizeofcmds)    # sizeofcmds
struct.pack_into('<I', out, 24, flags & ~0x4 & ~0x200000)  # clear MH_DYLDLINK|MH_PIE
open(dst, 'wb').write(out)

# self-check: reparse
d2 = open(dst, 'rb').read()
n2, s2, f2 = struct.unpack_from('<III', d2, 16)
assert n2 == len(new) and s2 == new_sizeofcmds and not (f2 & 0x4) and not (f2 & 0x200000)
o = 32
seen = []
for _ in range(n2):
    c, cs = struct.unpack_from('<II', d2, o)
    seen.append(c)
    if c == 0x5:
        w = struct.unpack_from('<70I', d2, o)
        assert w[2] == 6 and w[3] == 68 and (w[68] | (w[69] << 32)) == pc, w[2:5]
    o += cs
assert 0xE not in seen and 0x80000028 not in seen and o == 32 + s2
print(f"{dst}: pc={pc:#x} ncmds {ncmds}->{n2} flags {flags:#x}->{f2:#x} OK")
