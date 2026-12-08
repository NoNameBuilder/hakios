#!/usr/bin/env python3
"""Repack a HakiOS payload (hakios/build/images/a71/a71.payload) with a new
ramdisk entry and extra boot arguments appended to the cmdline entry.

  repack-userdata.py --payload IN --out OUT --ramdisk ramdisk-userdata.apfs \
      --append "ufs=2 root_apfs=ufs_darwin"

kernel and loader.efi entries pass through byte-identical (asserted).
"""
import argparse, importlib.util, os, sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--payload', required=True, help='input .payload file')
p.add_argument('--out', required=True, help='output .payload file')
p.add_argument('--ramdisk', required=True, help='APFS ramdisk to put in the ramdisk entry')
p.add_argument('--append', default='', help='boot arguments appended to the cmdline entry')
p.add_argument('--hakios-root', default=None, help='HakiOS checkout (for tools/image.py)')
a = p.parse_args()

here = os.path.dirname(os.path.abspath(__file__))
hakios = a.hakios_root or os.path.normpath(os.path.join(here, '..', '..', '..', 'hakios'))
spec = importlib.util.spec_from_file_location('img', os.path.join(hakios, 'tools/image.py'))
img = importlib.util.module_from_spec(spec)
spec.loader.exec_module(img)

entries = img.payload_entries(open(a.payload, 'rb').read())
rd = open(a.ramdisk, 'rb').read()
out_entries, saw_rd, saw_cmd = [], False, False
for n, d in entries:
    if n == 'ramdisk':
        d, saw_rd = rd, True
    elif n == 'cmdline':
        saw_cmd = True
        c = d.rstrip(b'\0').decode()
        if a.append:
            assert a.append.strip() not in c, f'cmdline already has it: {c}'
            c = c + ' ' + a.append.strip()
        assert len(c) < 900, len(c)  # loader BOOT_LINE_LENGTH is 1024, incl. its own additions
        d = c.encode() + b'\0'
        print(f'cmdline ({len(c)}): {c}')
    out_entries.append((n, d))
assert saw_cmd
if not saw_rd:
    out_entries.append(('ramdisk', rd))

out = img.payload_pack(out_entries)
open(a.out, 'wb').write(out)
chk = dict(img.payload_entries(out))
old = dict(entries)
assert chk['ramdisk'] == rd
assert chk['kernel'] == old['kernel'] and chk['loader.efi'] == old['loader.efi']
if a.append:
    assert chk['cmdline'].rstrip(b'\0').decode().endswith(a.append.strip())
print(f'{a.out}: {len(out)} bytes, entries {[(n, len(d)) for n, d in chk.items()]}, OK')
