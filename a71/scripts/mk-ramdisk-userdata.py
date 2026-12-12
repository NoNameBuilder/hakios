#!/usr/bin/env python3
"""Build the two-container payload ramdisk for the flash-root boot (md0):

  container 0 (Boot volume, the kernel root): stage0 as /sbin/launchd, plus
    the empty mount points init's flash_root needs (hakios/, flash/,
    Cryptexes/OS, Cryptexes/App).
  container 1 (small image, mounted on /hakios by stage0): the real init,
    child/var_store test binaries, com.hakios.demo launchd job and
    /etc/rc (hands pid 1 to Darwin's launchd after flash_root). With
    --darwin-jobs-dir / --darwin-xpc-dir it also carries the proven stock
    DARWIN_JOBS LaunchDaemons and xpc/launchd.plist+extensions.plist from
    the Darwin os image: init's flash_root binds this LaunchDaemons/ and
    xpc/ over the Darwin volume's, so without them no stock job (backboardd
    included) can ever spawn.

The A71 loader publishes no /dev/md1 (no resident-image channel), so the
small image rides as container 1 of the payload ramdisk itself and stage0
mounts /dev/md0,c=1 (with /dev/md1 tried first for other loaders).

Inputs are the dyld-less static binaries (link them, convert each with
unixthread.py; see docs/darwin-root.md) and the /private/var template
(--var-skel: darwin/tools/mkvarskel.py over the iOS rootfs listing, or
walked from the APFS system image; init mounts a ramfs on /private/var
and recreates these directories). The Boot volume carries the
/private/var mount point and Darwin's /tmp and /var links, and the
small image carries share/pattern.bin (init verifies it byte for byte
through read, seek and mmap) -- all three were missing here once, and
the phone's init paid for it with seven failed checks (2026-12-09).
Output: two mkapfs containers back to back in one file, each a whole
number of 4096-byte blocks.
"""
import argparse, os, shutil, subprocess, sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--stage0', required=True, help='static stage0 binary (becomes Boot /sbin/launchd)')
p.add_argument('--init', required=True, help='static init binary (small image /sbin/init)')
p.add_argument('--child', required=True, help='static child binary (small image /bin/child)')
p.add_argument('--var-store', required=True, help='static var_store binary (small image /bin/var_store)')
p.add_argument('--var-skel', required=True,
               help='/private/var template for init (small image /etc/var.skel); '
                    'hakios darwin/tools/mkvarskel.py output over the iOS 16.5 rootfs listing')
p.add_argument('--var-apfs-template', default=None,
               help='empty Data-volume template for init (small image /etc/var-apfs.tmpl); '
                    'hakios tools/apfs/mkvarapfs.py output (HKVAPFS1). Optional, like '
                    '--darwin-jobs-dir: without it the var_apfs=1 first-boot format has no '
                    'template and init falls back to ramfs on /private/var')
p.add_argument('--darwin-jobs-dir', default=None,
               help='dir with the stock Darwin LaunchDaemons plists (com.apple.<label>.plist, '
                    'extracted from the os image); the DARWIN_JOBS set below is copied into '
                    'the small image beside com.hakios.demo')
p.add_argument('--darwin-xpc-dir', default=None,
               help='dir with launchd.plist and extensions.plist from the os image '
                    'System/Library/xpc/; copied into the small image xpc/')
p.add_argument('--hakios-root', default=None,
               help='HakiOS checkout (default: ../../../hakios next to this script\'s tree)')
p.add_argument('--out', default='ramdisk-userdata.apfs', help='combined ramdisk output path')
p.add_argument('--workdir', default=None, help='tree/image scratch dir (default: beside --out)')
a = p.parse_args()

here = os.path.dirname(os.path.abspath(__file__))
hakios = a.hakios_root or os.path.normpath(os.path.join(here, '..', '..', '..', 'hakios'))
mkapfs = os.path.join(hakios, 'tools/apfs/mkapfs.py')
demo = os.path.join(hakios, 'userland/userland/launchd/demo.plist')
rc = os.path.join(hakios, 'userland/userland/rc.launchd')
for f in (mkapfs, demo, rc, a.var_skel):
    if not os.path.isfile(f):
        sys.exit(f'not found: {f} (pass --hakios-root / --var-skel)')

# The proven stock Darwin launchd jobs (hakios userland/build.sh DARWIN_JOBS, wifid aside),
# as labels; the plist file for a label is <label>.plist in the os image's LaunchDaemons/.
DARWIN_JOBS = [
    'com.apple.notifyd', 'com.apple.cfprefsd.xpc.daemon', 'com.apple.cfprefsd.xpc.daemon.system',
    'com.apple.logd', 'com.apple.distnoted.xpc.daemon', 'com.apple.diagnosticd',
    'com.apple.fseventsd', 'com.apple.containermanagerd', 'com.apple.containermanagerd.system',
    'com.apple.runningboardd', 'com.apple.backboardd', 'com.apple.mobile.usermanagerd',
    'com.apple.mobilegestalt.xpc', 'com.apple.lsd', 'com.apple.powerd', 'com.apple.analyticsd',
    'com.apple.logd_helper', 'com.apple.iconservices.iconservicesagent', 'com.apple.pluginkit.pkd',
    'com.apple.SpringBoard',
]
for d, names in ((a.darwin_jobs_dir, [x + '.plist' for x in DARWIN_JOBS]),
                 (a.darwin_xpc_dir, ['launchd.plist', 'extensions.plist'])):
    if d:
        for f in names:
            if not os.path.isfile(os.path.join(d, f)):
                sys.exit(f'not found: {os.path.join(d, f)} (pass --darwin-jobs-dir/--darwin-xpc-dir)')

work = a.workdir or os.path.join(os.path.dirname(os.path.abspath(a.out)), 'userdata-trees')
boot_tree = os.path.join(work, 'boottree')
small_tree = os.path.join(work, 'smalltree')
for d in (boot_tree, small_tree):
    shutil.rmtree(d, ignore_errors=True)

# Boot volume: kernel root (md0 container 0). stage0 as /sbin/launchd.
# private/var is init's ramfs mount point (mount() needs the directory);
# tmp/var are Darwin's own root links ( os.img: tmp -> private/var/tmp).
for d in ['sbin', 'hakios', 'flash', 'dev', 'Cryptexes/OS', 'Cryptexes/App', 'private/var']:
    os.makedirs(os.path.join(boot_tree, d))
os.symlink('private/var/tmp', os.path.join(boot_tree, 'tmp'))
os.symlink('private/var', os.path.join(boot_tree, 'var'))
shutil.copy(a.stage0, os.path.join(boot_tree, 'sbin/launchd'))
os.chmod(os.path.join(boot_tree, 'sbin/launchd'), 0o755)

# Small image (md0 container 1, mounted on /hakios by stage0): init + jobs.
for d in ['sbin', 'bin', 'etc', 'LaunchDaemons', 'xpc', 'hal', 'empty', 'share']:
    os.makedirs(os.path.join(small_tree, d))
shutil.copy(a.init, os.path.join(small_tree, 'sbin/init'))
shutil.copy(a.child, os.path.join(small_tree, 'bin/child'))
shutil.copy(a.var_store, os.path.join(small_tree, 'bin/var_store'))
shutil.copy(demo, os.path.join(small_tree, 'LaunchDaemons/com.hakios.demo.plist'))
if a.darwin_jobs_dir:
    # Stock plists carry no StandardOut/ErrorPath: jobs inherit launchd's fds
    # (= /dev/console) and flood the text console, duplicating kernel lines
    # (device-reported 2026-12-10). Send stdout+stderr to /dev/null like
    # mkjobs.py does -- except backboardd, whose stderr is the first-frame
    # diagnostic trail (headless/opened-by lines) until a frame is proven.
    import plistlib
    for label in DARWIN_JOBS:
        src = os.path.join(a.darwin_jobs_dir, label + '.plist')
        dst = os.path.join(small_tree, 'LaunchDaemons', label + '.plist')
        if label == 'com.apple.backboardd':
            shutil.copy(src, dst)
        else:
            with open(src, 'rb') as f:
                pl = plistlib.load(f)
            pl['StandardOutPath'] = '/dev/null'
            pl['StandardErrorPath'] = '/dev/null'
            with open(dst, 'wb') as f:
                plistlib.dump(pl, f, fmt=plistlib.FMT_BINARY)
if a.darwin_xpc_dir:
    for f in ('launchd.plist', 'extensions.plist'):
        shutil.copy(os.path.join(a.darwin_xpc_dir, f), os.path.join(small_tree, 'xpc', f))
shutil.copy(rc, os.path.join(small_tree, 'etc/rc'))
open(os.path.join(small_tree, 'etc/rc.jobs'), 'w').write(
    "# flash root, seen from user space: what is mounted where\n"
    "/sbin/mount\n/bin/df\n/bin/ps -A\n")
open(os.path.join(small_tree, 'etc/motd'), 'w').write("Darwin with iOS 16.5 (20F66) user space, HakiOS\n")
shutil.copy(a.var_skel, os.path.join(small_tree, 'etc/var.skel'))
if a.var_apfs_template:
    # init re-checks this header (init.c var_apfs_format: HKVAPFS1, version 1, 4096);
    # fail here, at pack time, instead of silently falling back to ramfs on the phone
    with open(a.var_apfs_template, 'rb') as f:
        head = f.read(16)
    if len(head) < 16 or head[:8] != b'HKVAPFS1' or int.from_bytes(head[8:12], 'little') != 1 \
            or int.from_bytes(head[12:16], 'little') != 4096:
        sys.exit(f'not an HKVAPFS1 var-apfs template: {a.var_apfs_template} '
                 '(make one with hakios tools/apfs/mkvarapfs.py)')
    shutil.copy(a.var_apfs_template, os.path.join(small_tree, 'etc/var-apfs.tmpl'))
# 300000 bytes, byte i = (i*31 + (i>>8)) & 0xff -- same formula as
# hakios userland/build.sh and init's pattern(); init verifies every byte.
open(os.path.join(small_tree, 'share/pattern.bin'), 'wb').write(
    bytes((i * 31 + (i >> 8)) & 0xff for i in range(300000)))
for f in ['sbin/init', 'bin/child', 'bin/var_store']:
    os.chmod(os.path.join(small_tree, f), 0o755)

def build(label, tree, fname):
    out = os.path.join(work, fname)
    subprocess.run([sys.executable, mkapfs, '-z', '-o', out, f'{label}={tree}'],
                   check=True, stdout=subprocess.DEVNULL)
    data = open(out, 'rb').read()
    assert len(data) % 4096 == 0, (fname, len(data))
    return data

boot = build('Boot', boot_tree, 'boot.apfs')
small = build('hakios', small_tree, 'small.apfs')
out = os.path.abspath(a.out)
open(out, 'wb').write(boot + small)

# self-check: the combined file is exactly the two containers in order
combined = open(out, 'rb').read()
assert combined[:len(boot)] == boot and combined[len(boot):] == small
assert len(combined) % 4096 == 0
print(f'{out}: {len(combined)} bytes = Boot {len(boot)} + small {len(small)}, OK')
