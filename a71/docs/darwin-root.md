# The Darwin root on the phone's flash

What the A71 needs so the kernel can mount the Darwin root from `userdata`, and what it costs.
Nothing here has been done to the phone.

## The short version

`userdata` is the only partition big enough. Making it the port's `darwin` means three things that
cannot be undone by a reboot:

1. **All Android data on it is destroyed.** The APFS image is written over the start of the
   partition; Android's own file system goes with it.
2. **The GPT entry keeps its stock name `userdata`.** Nothing is renamed: the loader and the kernel
   recognise the port's partition by its GUIDs and LBAs (entry 32, exactly as backed up) and publish
   it under the canonical `darwin` names (`ufs_darwin`, `rufs_darwin`). Android still finds its data
   by that name -- it is the APFS image written over the partition, not the name, that destroys
   Android's `/data`, and that cannot be recovered from the APFS image. Getting Android back takes a
   format again (TWRP "Format Data", or a stock firmware flash), as in point 3.
3. **A stock firmware flash or a full `userdata` format is the way back**, not a settings reset.

Everything else on the phone (boot, system, vendor, the other 58 backed-up partitions) is untouched.
Take the GPT backup below before any write, and do not start unless the phone's `boot` backup is
restorable.

## The facts, as read from the phone

All commands below run from `/home/signalss/a71`, where `hakios/` and `artifacts/` live.

TWRP, 2026-12-02, serial RZ8N71R3BSA:

| | |
| --- | --- |
| block device | `/dev/block/sda32`, `/dev/block/by-name/userdata` |
| first LBA (512 B sectors) | 19,802,112 |
| sectors | 229,947,128 |
| bytes | 117,732,929,536 (109.6 GiB) |
| first 4 KiB block of the partition | 2,475,264 |
| last 4 KiB block of the partition | 31,218,654 |
| block count (4 KiB) | 28,743,391 |

The board file wants the 4 KiB numbers, because that is the block size the loader and the kernel
use for the flash.

## The images

Extracted 2026-12-08 from `/home/signalss/oneios-delivery/OneiOS_iOS16.5_20F66_iPhone10-3.tar.zst`
(its `manifest.json` names each file's IPSW component) into
`/home/signalss/a71/tmp/ios-check/`, and hashed: all three sha256 values below
reproduced exactly on the host (`sha256sum` output recorded on the host).

| File here | IPSW member | Bytes | Blocks of 4096 |
| --- | --- | --- | --- |
| `tmp/ios-check/os.img` | `096-04088-077.dmg` | 5,628,755,968 | 1,374,208 |
| `tmp/ios-check/systemos.img` | `096-04666-078.dmg` | 2,726,297,600 | 665,600 |
| `tmp/ios-check/app.img` | `096-03536-083.dmg` | 10,485,760 | 2,560 |

- iOS 16.5 (20F66) root, APFS container, magic `NXSB` at offset 32, block size 4096.
- Laid out back to back in `darwin` as containers 0, 1 and 2: the Darwin (system)
  volume at block 0, the OS cryptex behind it at block 1,374,208, the App cryptex
  at block 2,039,808. They end at block 2,042,368, which is also
  `darwin/tools/darwin-write.py`'s `SYSTEM_END` and the board file's `write-first`:
  the first block a kernel write may reach. (An earlier draft of this page said
  1,375,000, past the system volume only; that lies inside the OS cryptex and
  would have let a kernel write corrupt it.)

Check again before writing (the magic is the only cheap proof that it is the right file):

```sh
python3 - <<'EOF'
d = open('/home/signalss/a71/tmp/ios-check/os.img', 'rb').read(64)
assert d[32:36] == b'NXSB', d[32:36]
assert int.from_bytes(d[36:40], 'little') == 4096
print('APFS, 4096-byte blocks')
EOF
```

## What the root image is, and what it still needs

Checked on the host with HakiOS's own APFS reader (`hakios/tools/apfs/apfs.py info`
and `ls`), 2026-12-03:

| File | Bytes | APFS volume | Contents |
| --- | --- | --- | --- |
| `096-04088-077.dmg.raw` | 5,628,755,968 | `SydneyF20F66.D22D221OS` | the system volume: 142,299 files, 5.26 GB used, `/sbin/launchd` and `/usr/lib/dyld` present, 12 blocks read, 0 bad checksums |
| `096-04666-078.dmg` | 2,726,297,600 | `SydneyF20F66.D22D221SystemCryptex` | the system cryptex, 1,094 files: the dyld shared cache |
| `096-03536-083.dmg` | 10,485,760 | `AppCryptex` | the app cryptex, 690 files |

The root volume is not enough by itself: Darwin's binaries are linked against the shared
cache in the system cryptex, which iOS mounts at `/System/Cryptexes/OS`, and that path is
empty in the root image. Whatever mounts the cryptex has to run before `launchd`.
The cache the cryptex holds is `dyld_shared_cache_arm64` and its 30 parts plus
`.dylddata`/`.dyldlinkedit` -- the plain arm64 slice, which is what this SoC needs
(no pointer authentication), not only an arm64e one.

Most of these files are stored with decmpfs (zlib in the resource fork, type 4). The
Python tool reports that instead of decoding it, but the kernel is not affected:
`fs/apfs/apfs_lib.c` decodes zlib, raw and LZBITMAP from either the attribute or the
resource fork, so `launchd` and `dyld` as the kernel sees them are complete.

All three files match the hashes in `inputs.json` (iOS 16.5, build 20F66):

| File | sha256 | Manifest |
| --- | --- | --- |
| `096-04088-077.dmg.raw` | `9f430a582b86dd422bba74b66b16b1e0311af570a533b87e4b17014e996579a3` | `plain_sha256` |
| `096-04666-078.dmg` | `2279bf443856fcb6a3f00b1fa06a32ba02a66fdf6ab6b12019462c7498aafdd3` | `sha256` |
| `096-03536-083.dmg` | `6b9d1f09e9b181cd4524df4cebe33be33000cb14bfd06ab4deb50590507a04e5` | `sha256` |

So the downloads are intact. The cryptex images were not readable by `apfs.py` at first: `ls`
stopped with a bad Fletcher-64 checksum on a block with a zeroed object header. The cause is the
image's format: the volume is sealed, the fs tree's root is reached through an object-map value
with `APFS_OMAP_VAL_NOHEADER` (`flags = 8`), and such nodes carry no Fletcher checksum. Their
child entries are not plain oids either: each is an offset from the root's oid, added before the
volume object map is asked (`fs/apfs/apfs_lib.c`, `node_child_addr`). `apfs.py` now handles both,
and on 2026-12-03 listed both cryptexes:

    python3 tools/apfs/apfs.py info <cryptex>.dmg
    python3 tools/apfs/apfs.py ls <cryptex>.dmg /System/Library

That prints `SystemCryptex`'s 1,094 files and `AppCryptex`'s 690, and every child node matched
the SHA-256 its parent names; `cat` on a file stored with decmpfs still needs macOS or
`apfs-fuse` (the embedded compression is not decoded here).

The dyld cache itself is in the image: the bytes `dyld_v1   arm64` appear at many offsets (the
first near 14 MB), so nothing needs downloading again. The root alone can be written and mounted,
but user space will not start without the cache.

## 1. Back up the partition table (phone, TWRP)

```sh
adb shell 'sgdisk --backup=/tmp/sda-gpt.bin /dev/block/sda && sgdisk --print /dev/block/sda'
adb pull /tmp/sda-gpt.bin /home/signalss/a71/artifacts/android/partitions/sda-gpt-$(date +%Y%m%d).bin
```

Keep that file: it restores both GPT copies and both sets of GUIDs. The 2026-12-03 copy, with the
raw head and tail and the partition-32 GUIDs, is in
`artifacts/android/partitions/gpt-20261203/` (`MANIFEST.txt` has the hashes).

If `sgdisk` is missing from the recovery, the same two copies can be saved raw, and they are what a
restore would write back (nothing here writes while saving):

```sh
adb shell 'SZ=$(cat /sys/class/block/sda/size); dd if=/dev/block/sda of=/tmp/sda-gpt-head.bin bs=512 count=34; dd if=/dev/block/sda of=/tmp/sda-gpt-tail.bin bs=512 skip=$((SZ-33))'
adb pull /tmp/sda-gpt-head.bin /home/signalss/a71/artifacts/android/partitions/
adb pull /tmp/sda-gpt-tail.bin /home/signalss/a71/artifacts/android/partitions/
```

A restore from those (only if the table is actually broken) is `dd if=sda-gpt-head.bin
of=/dev/block/sda bs=512 count=34 conv=fsync` and the tail at `skip=$((SZ-33))`; the partition
entries inside them already carry the names and GUIDs as of the backup.

The same command prints the **type GUID** and **unique GUID** of partition 32. Both were read on
2026-12-03 and are `1B81E7E6-F50D-419B-A739-2AEEF8DA3335` (the port's A71 uses the same value for
both; `artifacts/android/partitions/gpt-20261203/partition-32.txt`). The `storage { }` node with
those values is now in `a71/board.dts` in this repository (assembled into the HakiOS tree at
build time):

```dts
storage {
    type-guid   = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"; // sgdisk: partition 32, "Partition GUID code"
    unique-guid = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"; // sgdisk: partition 32, "Partition unique GUID"
    first-lba   = <2475264>;    // sgdisk: First sector (4096-byte sectors)
    last-lba    = <31218654>;   // sgdisk: Last sector
    write-first = <2042368>;    // past os.img + systemos.img + app.img (2042368 blocks)
};
```

`write-first` is a block of the partition, and both the loader and the kernel refuse every write
before it. It must stay past the last block of all three images (and of anything else the
computer writes): an earlier draft's 1,375,000 was past the system volume only and would have
allowed writes into the OS cryptex. The matching write tool enforces the same bound:
`hakios/darwin/tools/darwin-write.py` (`SYSTEM_END = 2042368`) refuses any block at or past it,
and `boards_test.py`/`tools_test.py` check the two sides agree.

## 2. Keep the GPT entry named `userdata` (nothing is renamed)

No `sgdisk --change-name` is run, ever: Android finds its `/data` by the name `userdata`
(`docs/darwin-root.md` point 2 above), and the port does not need the name changed. The loader
(`arch/arm64/boot/src/own_partition.c`) and the kernel (`drivers/board/ufs.c`) identify the port's
own partition by identity -- entry 32's type and unique GUIDs and LBAs, on logical unit 0, of its
size -- whether its GPT name is `userdata` or `darwin`, and publish it under the canonical names
`/dev/ufs_darwin` and `/dev/rufs_darwin` (with `ufs_write=1`, also `/dev/ufs_darwin_var`). A
partition named `userdata` anywhere else is not the port's own. The write tool
(`darwin/tools/darwin-write.py`) accepts `by-name/userdata` or `by-name/darwin`, whichever the phone
has, and refuses anything whose GUIDs, LBAs, number or size are not entry 32's as backed up.

Read-only, to confirm the entry before any write:

```sh
adb shell 'sgdisk --print /dev/block/sda | sed -n "1,8p"'
```

## 3. Write the APFS images (phone, Android root shell)

**Destructive and not reversible by a reboot: every byte of Android data in the partition is
destroyed. This step needs an explicit go-ahead for this specific write before it runs.**
Nothing in this step has been run yet.

Use HakiOS's own writer, which re-reads the phone's GPT and sysfs identity and refuses anything
that is not partition 32 exactly as backed up, writes at 4096-byte seeks, and reads every block
back comparing sha256 (`hakios/darwin/tools/darwin-write.py`; its identity file
`hakios/firmware/a71/darwin.json` — lun 0, partition 32, first 2475264, last 31218654, the two
GUIDs above, node `/dev/block/sda32` — was created 2026-12-08 from
`artifacts/android/partitions/gpt-20261203/partition-32.txt`; the arithmetic checks:
2475264*8 = 19,802,112 start sectors, 28,743,391*8 = 229,947,128 sectors,
117,732,929,536 bytes). The phone must be in Android with root adb for this tool (`su`), which
TWRP is not. First, read-only:

```sh
cd /home/signalss/a71/hakios && python3 darwin/tools/darwin-write.py check
python3 darwin/tools/darwin-write.py plan /home/signalss/a71/tmp/ios-check/os.img 0
```

Then, with `DARWIN_WRITE=yes` in the environment, one image at a time — block 0 (system,
1,374,208 blocks), block 1,374,208 (OS cryptex, 665,600 blocks), block 2,039,808 (App cryptex,
2,560 blocks):

```sh
python3 darwin/tools/darwin-write.py write /home/signalss/a71/tmp/ios-check/os.img 0
python3 darwin/tools/darwin-write.py write /home/signalss/a71/tmp/ios-check/systemos.img 1374208
python3 darwin/tools/darwin-write.py write /home/signalss/a71/tmp/ios-check/app.img 2039808
```

`write` stages a checked copy on the phone, writes, and reads back; the sha256 it compares
against is the image file's. Expected values:
`9f430a582b86dd422bba74b66b16b1e0311af570a533b87e4b17014e996579a3` (os),
`2279bf443856fcb6a3f00b1fa06a32ba02a66fdf6ab6b12019462c7498aafdd3` (systemos),
`6b9d1f09e9b181cd4524df4cebe33be33000cb14bfd06ab4deb50590507a04e5` (app).
Do not boot until all three readbacks match.

## 4. Boot arguments

The designed HakiOS path is not a direct `rootdev=` mount. The kernel still starts from the
RAM boot volume (`rd=md0`, added by the loader for the payload ramdisk), and pid 1 (`init`,
`flash_root` in `hakios/init/init.c`) mounts the Darwin volume from the flash, grafts this
port's launchd jobs/Audio HAL/binaries onto it read-only, switches it in as the root, moves the
RAM boot volume to `/private/preboot`, and mounts the two cryptexes from containers 1 and 2 of
the same flash device onto `/private/preboot/Cryptexes/OS` and `/App` — where the Darwin
volume's `/System/Cryptexes/OS` and `/App` point and from where the kernel takes the dyld
shared cache. Its `/etc/rc` then `exec`s the volume's own `/sbin/launchd` (rewritten from
`/sbin/launchd.darwin` under `flash_root_mode`), so real Apple launchd becomes pid 1.

```
ufs=2 root_apfs=ufs_darwin -v
```

- `ufs=2` makes the loader read the flash for the kernel and hand it the shared page
  (`ufs_shared_pa=` is added by the loader itself); the kernel publishes every GPT partition
  as `/dev/ufs_NAME` (`drivers/board/ufs.c`); the port's own partition keeps its stock GPT name
  `userdata` and is published as `ufs_darwin`, recognised by GUIDs and LBAs (section 2).
- `root_apfs=ufs_darwin` is read by pid 1 (`boot_arg("root_apfs")` → `flash_root(dev)`); it is
  a device name under `/dev/`, not an IOMedia. The `disk0` IOMedia the kernel also publishes
  for `darwin` is for MobileGestalt's disk capacity, not the root mount.

No APFS volume publish stands between this path and the root. `flash_root` calls
`mount("apfs", "/flash", MNT_RDONLY, devpath)` directly (`hakios/init/init.c:217`); the native
APFS VFS (`hakios/fs/apfs/apfs_vfsops.c`) resolves that device path itself, and
`apfs_mount_common`'s success path sets only statfs/fsprivate -- it publishes no IOService.
The kernel's loader-ramdisk root is the same code by another door: `apfs_mountroot` calls
`apfs_mount_common` on the md0 vnode. The one IOService storage object the kernel does publish
is BoardMedia's bare whole-disk `IOMedia` named `disk0` (`hakios/drivers/iokit/BoardMedia.cpp`),
for MobileGestalt's capacity reading; no `AppleAPFSVolume` or container object exists, and
nothing in this tree matches that class. Stock `mount_apfs`, spawned by Apple's launchd for
the Data volume, does match `AppleAPFSVolume` -- and on the phone it stalls in that match
(after dyld init, no `mount(2)`; `tmp/mount83/report.md`), because the class is never created.
A draft shim that publishes a bare `AppleAPFSVolume` IOService from `apfs_mount_common`
exists in `tmp/apfsstall/`; it is not landed and is not needed for the root: its BSD names
(`diskN`) are not `/dev` nodes here (the nodes are `ufs_darwin`/`ufs_darwin_var`), and stock
`mount_apfs` may demand a real block-storage provider, in which case the shim fails fast
instead of mounting. The Data volume's deterministic path is stage0's own native mount,
which bypasses IOKit matching entirely -- and its blockers are not publish-shaped:
`var_apfs=1|format` plus `ufs_write=1` on the cmdline (no generator emits the `var_apfs`
token yet), and `/etc/var-apfs.tmpl` in the live root for a fresh var slice (the cand-S
flash root and the ramdisk images do not carry it; `tools/apfs/mkvarapfs.py` makes it
host-side). Until those land, `/private/var` falls back to ramfs.

The flash Data volume rides the same gate: packing with `repack-userdata.py --var-apfs`
appends `var_apfs=1 ufs_write=1` next to `root_apfs=ufs_darwin` (it refuses without
`root_apfs=` in `--append`, and without the flag the cmdline is unchanged), and
`mk-ramdisk-userdata.py --var-apfs-template FILE` puts the empty-Data template
(`tools/apfs/mkvarapfs.py` output) at `/etc/var-apfs.tmpl` in the small image stage0
mounts. With both, stage0 mounts `/dev/ufs_darwin_var` read-write on `/private/var`
(instead of ramfs) and writes the template into the var slice on first boot when no
container is there yet; `var_apfs=format` (rewrites it over an existing container) is
never emitted by the packing scripts. Without the template the token alone still
falls back to ramfs, fail-closed.

Both build pieces for this path now exist on the host (2026-12-08, not yet run on the phone):

1. The payload ramdisk is a Boot volume whose `/sbin/launchd` is `stage0`, with the small image
   (init, jobs, `xpc/`, `hal/`, `empty/`) as its second container:
   `scripts/mk-ramdisk-userdata.py` builds both containers and concatenates them
   (8 MiB total). The binaries are the dyld-less statics (`scripts/unixthread.py` converts the
   `ld64` output); neither image carries a dyld or a libraries tree.
2. `stage0` tries `/dev/md1` first, then falls back to `/dev/md0,c=1` (hakios `fb20d62`): this
   loader only publishes `md1` when a resident image exists (fastboot/QEMU), which the A71 has
   no channel for, so here the small image rides as the payload ramdisk's second container —
   the same `,c=N` form `mount_cryptex` uses for a device's later containers.

`scripts/repack-userdata.py` puts that ramdisk into `a71.payload` and appends
`ufs=2 root_apfs=ufs_darwin` to its cmdline; `scripts/boot-test.sh build` then packs and
verifies the boot image. If `ufs_darwin` is not there yet, `flash_root` fails soft: it prints
the mount error, init's own checks still run on the RAM root, and `/etc/rc`'s
`exec /sbin/launchd.darwin` fails and halts — so this image is also a safe incremental test
of the stage0/init path before the images are written. A direct `rootdev=disk0` boot remains
unproven and would bypass the cryptex grafts, so the shared cache would not be found.

`ufs_native=1` can be added once the loader path works: it reads through the kernel's own UFS
driver instead, with the loader only enumerating. `ufs_write=1` stays off until the data
volume work needs it; with it, `/dev/rufs_darwin` writes are confined to blocks from
`write-first` (2,042,368) on by both loader and kernel.

## 5. Putting Android back

The GPT name was never changed (it is still `userdata`), so there is no rename to undo. Format the
partition again (TWRP "Format Data", which recreates ext4/f2fs), or flash the stock firmware: the
APFS images overwrote Android's data, and only a format or a stock flash makes `/data` usable
again. The GPT backup from step 1 restores the table if anything else went wrong.

## 6. Formatting the var/Data slice (device visit only -- not yet run)

The var slice is the stretch of the darwin partition from block 3145728 to the partition's end
(`UFS_VAR_FIRST`, `hakios/drivers/board/ufs.c:92`), given out as `/dev/ufs_darwin_var` and
`/dev/rufs_darwin_var`. It is past everything the images above occupy (`write-first` 2042368),
and no template or token for it is in any published image yet: this section is the runbook for
the visit that turns it on. Nothing here has run on the phone.

Generate the template on the host (no binary or template is committed; the generator clones
apfsprogs at the `tools/apfs/check-image.sh` pin into a scratch dir, builds only `mkapfs`,
runs `mkvarapfs.py`, header+FNV-validates the output as init does, prints sha256 and NXSB
fields, and cleans up). The block count is derived, not hardcoded: darwin's blocks
(`last-lba - first-lba + 1` = 31218654 - 2475264 + 1 = 28743391, board.dts `storage { }`,
as `tools/boards.py` emits `.blocks`) minus `UFS_VAR_FIRST` 3145728 = 25597663 blocks
(`--blocks N` overrides). The old hardcoded 2097147 was sized for a 20 GiB darwin
partition; against today's board file it would have left most of the slice unused
(init only refuses a template *larger* than the device, `init.c:1143`):

    hakios/tools/apfs/gen-var-template.sh /tmp/var-apfs.tmpl
    # gen-var-template: blocks derived: 31218654 - 2475264 + 1 - 3145728 = 25597663
    # header ok: blocks 25597663 runs 3 ... fnv ok
    # NXSB: block_size 4096 block_count 25597663 features 0x0 ro_compat 0x0 incompatible 0x2
    # (sha256 varies per run: mkapfs writes a fresh container UUID)

Pack it and arm the tokens (both gates from section 4's flash-root path:
`repack-userdata.py --var-apfs` refuses without `root_apfs=` in `--append`):

    mk-ramdisk-userdata.py ... --var-apfs-template /tmp/var-apfs.tmpl
    repack-userdata.py ... --append "ufs=2 root_apfs=ufs_darwin" --var-apfs
    # cmdline: ufs=2 root_apfs=ufs_darwin -v var_apfs=1 ufs_write=1

Expected first boot with those four tokens (`ufs=2 root_apfs=ufs_darwin var_apfs=1
ufs_write=1`), as quoted from the code that will print them:

- Kernel, writes armed only inside the slice: "Without ufs_write=1 nothing writes at all"
  (`ufs.c:25`); offset below `UFS_WRITE_FIRST` (`storage.write_first`, `ufs.c:82`) is refused
  (`ufs.c:672`), and the var device writes at `UFS_VAR_FIRST * 4096 + offset` (`ufs.c:784`).
- Stage0, template written (fresh slice only; an existing container is kept):
  `the data volume made on the flash: %llu blocks (%llu MB), %u runs of the empty one written`
  (`init/init.c:1186`, in `var_apfs_format`, gated by `var_apfs=1` at `init.c:1200-1203`).
  Every run is bounds-checked against the device before anything is written (`init.c:1143`,
  `:1158-1165`), the FNV is checked (`init.c:1149-1155`), and block 0 must read back `NXSB`
  (`init.c:1185`). Any failure prints and falls back to ramfs -- fail-closed, no partial slice.
- Stage0, mounted: `mount("apfs", "/private/var", 0, "/dev/ufs_darwin_var,rw")`
  (`init.c:1208`); on failure `mount /dev/ufs_darwin_var on /private/var read-write: …
  (memory filesystem instead)` (`init.c:1209`) and boot continues on ramfs.

What gets written where: only template runs, only into `/dev/rufs_darwin_var` (`init.c:1085`),
i.e. darwin blocks from 3145728 on. Rollback: the System volume and both cryptexes live in
containers before block 3145728 and are never addressed by the var write path (the device node
itself starts at `UFS_VAR_FIRST`, `ufs.c:737` "the data volume: darwin from UFS_VAR_FIRST
on"), so reformatting the slice -- `var_apfs=format`, manual cmdline only, never emitted by
the packing scripts (`init.c:1106,1205`) -- cannot touch the System root; worst case the
slice is re-templated empty and var_store's archive is restored into it. To abandon the
slice entirely, drop `var_apfs=1` (and `ufs_write=1`) from the cmdline: `/private/var` is
ramfs again and the slice is untouched.

Exact first-boot sequence, token to print (audited against the code, varboot round):
`ufs=2 root_apfs=ufs_darwin var_apfs=1 ufs_write=1` →
1. kernel: `PE_parse_boot_argn("ufs_write", …) == 1` (`ufs.c:2046`) accepts darwin only if
   loader-offered part matches board identity incl. blocks (`ufs.c:2072-2077`), prints
   `/dev/rufs_darwin takes writes, whole blocks from 2042368 on` (`ufs.c:2086`), publishes
   `/dev/ufs_darwin_var` + `/dev/rufs_darwin_var` (`ufs.c:2159-2163`), prints
   `/dev/ufs_darwin_var: the data volume, darwin's blocks 3145728..28743390 (… MB)`
   (`ufs.c:2173`).
2. stage0 `mount_writable` → `mount_var_apfs` (`init.c:1227,1200-1205`): token absent or
   neither `1` nor `format` → ramfs, byte-identical to today; `var_apfs_format(force)`
   opens `/dev/rufs_darwin_var` O_RDWR (`init.c:1121`; missing → `… (ufs_write=1?)`,
   ramfs fallback).
3. fresh slice: template `/hakios/etc/var-apfs.tmpl` (`in_image`, `init.c:1135`) checked
   header (`init.c:1136`) → device fit (`init.c:1141-1143`, via `DKIOCGETBLOCKCOUNT` =
   slice blocks, `ufs.c:913-914`) → FNV (`init.c:1149-1155`) → every run in-bounds
   (`init.c:1158-1165`) — all before the first `pwrite` (`init.c:1177`); block 0 read back
   `NXSB` (`init.c:1185`), print at `init.c:1186`. Existing `NXSB` + `var_apfs=1` skips the
   template entirely (`init.c:1131`); `var_apfs=format` is the only overwrite.
4. `mount("apfs", "/private/var", 0, "/dev/ufs_darwin_var,rw")` (`init.c:1208`): the `,rw`
   option is what makes it read-write (`apfs_vfsops.c:1322-1323` → `apfs_rw_mount`,
   `:1351`); failure prints `… (memory filesystem instead)` (`init.c:1209`) and continues
   on ramfs. Success: var.skel dirs (EEXIST-tolerant, `init.c:1253`), files skipped where
   already on the volume (`init.c:1264`), then `restore_var` moves the store archive in
   once and marks `/private/var/.hakios-var-moved` (`init.c:1586-1593`); later boots see
   the marker and keep the volume as left (`init.c:1548`).

Stock launchd's internal `mount_apfs` job is masked in `flash_root` (maskbind round,
hakios `ba62a8b3`): after the HAL bind and before switch-root, `bind_file` mounts this
image's `etc/motd` (0644) over `/flash/System/Library/Filesystems/apfs.fs/mount_apfs`
(`init.c` `bind_file`, beside `bind_dir` at `init.c:97-107`), expected token
`init: mount_apfs masked`. XNU audit behind it: bindfs builds its root node with the
lower vnode's type (`bsd/miscfs/bindfs/bind_subr.c` `bind_getnewvnode`) and forwards
open/read/pagein (`bind_vnops.c`), mount updates are refused (`bind_vfsops.c:135`), and
`mount_common` imposes no directory requirement on the covered vnode
(`bsd/vfs/vfs_syscalls.c`). The bind runs inside `flash_root`, so it is gated by the
`root_apfs=` token alone and precedes `run_rc` → `exec /sbin/launchd` by construction --
no race with launchd's internal jobs. Fail-soft: a failed bind prints and counts one
failed check; boot continues unmasked, as before. On the `launchd.darwin` system-image
path (`init.c:231-243`) nothing is masked -- that image replaces launchd wholesale.
First device boot with `root_apfs=`: expect `[ ok ] init: mount_apfs masked`; a FAIL
there means the file bind did not take (see `bindfs … on …` line above it) and the old
stall behaviour is unchanged.

## 7. Next device visit checklist (syncsweep round)

- **Tree sync (host, before packing anything):** still blocked by foreign uncommitted
  work in both trees -- devices: `a71/board.dts`, `a71/soc.dtsi`,
  `drivers/board/board.h`, `tools/boards.py`; hakios: `drivers/board/board.h`,
  `tools/boards.py`, `drivers/board/dwc3.c` among others. Once those land or are
  stashed by their owner: add `ce-irqs = <415 416>;` to the a71 `wifi { }` in this
  tree's `a71/board.dts` (CE1=SPI 415, CE2=SPI 416, level-triggered; schema already
  landed hakios-side, emits `{0,0}` until the value exists), run
  `tools/device.py update a71` from the hakios tree, `boards.py check` in both trees,
  and commit the arch-copy delta only.
- **WiFi CE irqs runtime expectation:** with the value above, first boot should show
  the CE handlers attached (`gic_v3_spi_attach(intid=32+SPI, edge=false)`) instead of
  polling-only (`ce_irqs = {0,0}`); until the sync lands, expect polling -- working,
  just no wake-on-CE-interrupt.
- **MSC backing pick:** USB MSC today is backed by the microSD card only
  (`hakios_sdhci_read_sectors`, `dwc3.c` seam). A persistent eMMC read API now
  exists (`hakios_emmc_read_sectors`, armed at `emmc>=6`) and has its first
  consumer: at `emmc>=6` the GPT parse reads through it -- expect
  `emmc: gpt via api entries <n>` (n = present entries printed; 0 when the parse
  stops before the scan). `emmc=3` is unchanged on the probe reader. That first
  `emmc>=6` boot is also the API's first on-device test; a GPT read failure there
  halts exactly as a probe-reader failure did. The MSC selector itself is still
  not landed (`dwc3.c` foreign at design time). If wanted: gate with a new boot
  arg beside `usb=` (nearest idiom `PE_parse_boot_argn("usb",…)`, `dwc3.c`),
  read-only first (WRITE(10) refused with sense), capacity from
  `hakios_emmc_sector_count()`. Decide on the visit; default stays microSD.
- **cmd-db harvest (still owed):** read the 8-byte locator at `0x0c3f000c` (le32 base,
  le32 size; accept only if bytes `db 30 03 0c` verify at base+4) and dump the blob --
  `soc.dtsi` still carries `cmd-db = <0>` with the TODO, and the fallback table has no
  pm6150l LDO6 entry, which is what still blocks SD CMD11 voltage switching
  (`sdmmc=7` stays a said refusal until the L6 slot address is sourced). The
  matching schema design is ready (optional `io_supply` string in soc `sdhci {}`,
  mirroring the touch/grip precedent; exact sites in `tmp/emmcgpt/report.md`) --
  landing waits for the foreign `board.h`/`boards.py` in both trees to clear and
  for the harvested LDO6 name. Absent field = current behavior; the sdvolt CMD11
  code stays in scratch until both land.

## Why not the microSD slot

The slot is slower than the phone's UFS, and the user asked not to use it. The root must come from
the phone's own storage.
