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
p.add_argument('--var-apfs', action='store_true',
               help='flash-root boots only: also append var_apfs=1 ufs_write=1, so stage0 '
                    'mounts /dev/ufs_darwin_var read-write on /private/var (init.c '
                    'mount_var_apfs; the template comes from mk-ramdisk-userdata.py '
                    '--var-apfs-template). Requires root_apfs= in --append; without this '
                    'flag the cmdline is byte-identical to before')
p.add_argument('--loader', default=None, help='replace the loader.efi entry with this file')
p.add_argument('--allow-placeholder-loader', action='store_true',
               help='pack a placeholder-identity loader anyway (a publishable payload: publish takes only those)')
p.add_argument('--hakios-root', default=None, help='HakiOS checkout (for tools/image.py)')
a = p.parse_args()

here = os.path.dirname(os.path.abspath(__file__))
hakios = a.hakios_root or os.path.normpath(os.path.join(here, '..', '..', '..', 'hakios'))
spec = importlib.util.spec_from_file_location('img', os.path.join(hakios, 'tools/image.py'))
img = importlib.util.module_from_spec(spec)
spec.loader.exec_module(img)

if a.var_apfs:
    if not any(t.startswith('root_apfs=') for t in a.append.split()):
        sys.exit('repack-userdata: --var-apfs needs root_apfs= in --append (flash-root boots only)')
    a.append = a.append.strip() + ' var_apfs=1 ufs_write=1'

entries = img.payload_entries(open(a.payload, 'rb').read())
loader = open(a.loader, 'rb').read() if a.loader else dict(entries).get('loader.efi', b'')
loader_from = a.loader or f'{a.payload}:loader.efi'
if loader:
    if img.loader_identity(loader) == 'placeholder' and not a.allow_placeholder_loader:
        sys.exit(f'repack-userdata: {loader_from} is built with a placeholder identity (sha256 {img.sha256(loader)}): '
                 f'a real loader is arch/arm64/boot/build.sh with a real identity.h, passed with --loader; '
                 f'--allow-placeholder-loader packs it anyway, for a payload to publish')
    print(f'loader: {loader_from} sha256 {img.sha256(loader)} identity {img.loader_identity(loader)}')
rd = open(a.ramdisk, 'rb').read()
out_entries, saw_rd, saw_cmd = [], False, False
for n, d in entries:
    if n == 'loader.efi' and a.loader:
        d = loader
    elif n == 'ramdisk':
        d, saw_rd = rd, True
    elif n == 'cmdline':
        saw_cmd = True
        c = d.rstrip(b'\0').decode()
        if a.append:
            add = [t for t in a.append.strip().split() if t not in c.split()]
            if add:
                c = c + ' ' + ' '.join(add)
            a.append = ''  # already present: the endswith check below must not demand it last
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
assert chk['kernel'] == old['kernel']
if a.loader:
    assert chk['loader.efi'] == loader
else:
    assert chk['loader.efi'] == old['loader.efi']
if a.append:
    assert chk['cmdline'].rstrip(b'\0').decode().endswith(a.append.strip())
print(f'{a.out}: {len(out)} bytes, entries {[(n, len(d)) for n, d in chk.items()]}, OK')
