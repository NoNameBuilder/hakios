# The Darwin root on the phone's flash

What the A71 needs so the kernel can mount the Darwin root from `userdata`, and what it costs.
Nothing here has been done to the phone.

## The short version

`userdata` is the only partition big enough. Making it the port's `darwin` means three things that
cannot be undone by a reboot:

1. **All Android data on it is destroyed.** The APFS image is written over the start of the
   partition; Android's own file system goes with it.
2. **The GPT entry is renamed `userdata` -> `darwin`.** Android finds its data by that name, so
   Android will not boot normally until the name is put back *and* the partition is formatted again
   (TWRP "Format Data", or a stock firmware flash). Android's `/data` cannot be recovered from the
   APFS image.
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

## The image

`/home/signalss/oneios-s25/OneiOS/inputs/20F66/096-04088-077.dmg.raw`

- iOS 16.5 (20F66) root, APFS container, magic `NXSB` at offset 32, block size 4096.
- 5,628,755,968 bytes = 1,374,208 blocks of 4096, exactly.
- It starts at block 0 of `darwin`; the Darwin data volume and the cryptexes go behind it, so the
  first block a write may reach is at least 1,374,209 of the partition.

Check it again before writing (the magic is the only cheap proof that it is the right file):

```sh
python3 - <<'EOF'
d = open('/home/signalss/oneios-s25/OneiOS/inputs/20F66/096-04088-077.dmg.raw', 'rb').read(64)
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
both; `artifacts/android/partitions/gpt-20261203/partition-32.txt`). The board file has no
`storage { }` node yet; add one at the top level of
`hakios/arch/arm64/boot/dts/a71/board.dts` with those values:

```dts
storage {
    type_guid   = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"; // sgdisk: partition 32, "Partition GUID code"
    unique_guid = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"; // sgdisk: partition 32, "Partition unique GUID"
    first_lba   = <2475264>;    // sgdisk: First sector (4096-byte sectors)
    last_lba    = <31218654>;   // sgdisk: Last sector
    write_first = <1375000>;    // the root image ends at 1374208; keep a margin
};
```

`write_first` is a block of the partition, and the loader refuses every write before it. It must
stay past the last block of the image (and of anything else the computer writes).

## 2. Rename the GPT entry (phone, TWRP)

```sh
adb shell 'sgdisk --change-name=32:darwin /dev/block/sda && sgdisk --print /dev/block/sda | sed -n "1,8p"'
```

From this point Android's `/data` is not found by name. That is expected; it is also why nothing
else may rely on `by-name/userdata` until the name is put back. The `by-name/darwin` link may not
appear until the recovery rescans, so the write below uses `/dev/block/sda32` and confirms what it
is first.

## 3. Write the APFS image (phone, TWRP)

Confirm the device is the userdata partition before writing anything to it:

```sh
adb shell 'cat /sys/class/block/sda/sda32/uevent; blockdev --getsize64 /dev/block/sda32'
```

The name must be `PARTNAME=darwin` (or `userdata` before the rename) and the size must be
117,732,929,536. If either is not, stop.

Stream the image; do not stage it on the phone (TWRP's `/tmp` is RAM):

```sh
adb shell 'dd of=/dev/block/sda32 bs=4M conv=fsync' \
    < /home/signalss/oneios-s25/OneiOS/inputs/20F66/096-04088-077.dmg.raw
```

Then read the whole image back and compare; a prefix is not enough for a write this size:

```sh
adb shell 'dd if=/dev/block/sda32 bs=4096 count=1374208 2>/dev/null' | sha256sum
sha256sum /home/signalss/oneios-s25/OneiOS/inputs/20F66/096-04088-077.dmg.raw
```

Both must print
`9f430a582b86dd422bba74b66b16b1e0311af570a533b87e4b17014e996579a3` before the phone is booted.

## 4. Boot arguments

The loader lists the partitions, then the kernel mounts the container:

```
ufs=2 rootdev=disk0 -v
```

- `ufs=2` makes the loader read the flash for the kernel and hand it the shared page
  (`ufs_shared_pa=` is added by the loader itself).
- `rootdev=disk0` is the IOMedia HakiOS publishes for the partition named `darwin`
  (`drivers/board/ufs.c`, `hakios_media_publish`), so APFS becomes the root.
- `apfs_root_c=0` and `apfs_root_v=N` only if the first container's first volume with a root
  directory is not the one to mount.

`ufs_native=1` can be added once the loader path works: it reads through the kernel's own UFS
driver instead, with the loader only enumerating.

## 5. Putting Android back

```sh
adb shell 'sgdisk --change-name=32:userdata /dev/block/sda'
```

Then format the partition again (TWRP "Format Data", which recreates ext4/f2fs), or flash the stock
firmware. The GPT backup from step 1 restores the table if anything else went wrong.

## Why not the microSD slot

The slot is slower than the phone's UFS, and the user asked not to use it. The root must come from
the phone's own storage.
