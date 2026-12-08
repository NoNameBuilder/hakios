#!/usr/bin/env python3
"""Pull the A71's own UFSDxe out of a stock xbl.img.

    scripts/extract-stock-ufsdxe.py artifacts/android/partitions/full-20261202/xbl.img \\
        uefi/Binaries/a71/QcomPkg/Drivers/UFSDxe

The stock XBL carries a nested firmware volume: the outer FV holds a GUIDed
section compressed with gzip or LZMA, and the inner FV is the DXE volume with
DxeCore, UFSDxe, the display driver and so on. The UFSDxe file is found by its
UI section, so a change of file offset does not matter. Read only.
"""
import hashlib
import struct
import sys
import zlib
from pathlib import Path

PE32, DEPEX, UI = 0x10, 0x13, 0x15


def sections(d, start, end):
    p = start
    while p + 4 <= end:
        raw = struct.unpack_from('<I', d, p)[0]
        kind, size = raw >> 24, raw & 0xFFFFFF
        if size < 4 or p + size > end:
            return
        yield p, kind, size
        p += (size + 3) & ~3


def volumes(image):
    """Every gzip stream that decompresses to a firmware volume."""
    magic = b'\x1f\x8b\x08'
    i = image.find(magic)
    while i >= 0:
        try:
            out = zlib.decompressobj(31).decompress(image[i:])
            if b'_FVH' in out[:64]:
                yield out
        except Exception:
            pass
        i = image.find(magic, i + 1)


def find_file(fv, name):
    needle = name.encode('utf-16-le')
    u = fv.find(needle)
    while u >= 0:
        # The UI section's data starts at u; its header is the four bytes before.
        for header in range(u - 24, max(0, u - 300000), -8):
            kind = fv[header + 18]
            size = fv[header + 20] | (fv[header + 21] << 8) | (fv[header + 22] << 16)
            if not 1 <= kind <= 0x0F or size < 24 or header + size < u or header + size > len(fv):
                continue
            secs = list(sections(fv, header + 24, header + size))
            if any(p == u - 4 and k == UI for p, k, n in secs) and any(k == PE32 for p, k, n in secs):
                return {k: fv[p + 4:p + n] for p, k, n in secs}
        u = fv.find(needle, u + 1)
    return None


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.splitlines()[0])
    image = Path(sys.argv[1]).read_bytes()
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    found = None
    for fv in volumes(image):
        found = find_file(fv, 'UFSDxe')
        if found:
            break
    if not found:
        sys.exit('no UFSDxe file in this image')
    (out / 'UFSDxe.efi').write_bytes(found[PE32])
    if DEPEX in found:
        (out / 'UFSDxe.depex').write_bytes(found[DEPEX])
    for name in ('UFSDxe.efi', 'UFSDxe.depex'):
        p = out / name
        if p.exists():
            print(f'{p}: {len(p.read_bytes())} bytes, sha256 {hashlib.sha256(p.read_bytes()).hexdigest()}')


if __name__ == '__main__':
    main()
