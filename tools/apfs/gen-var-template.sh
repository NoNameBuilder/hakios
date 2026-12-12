#!/bin/bash
# gen-var-template.sh OUT [--blocks N] [--keep-build]
#
# Generate the empty APFS Data-volume template (HKVAPFS1) that init writes into
# /dev/rufs_darwin_var on first boot with var_apfs=1 (init/init.c var_apfs_format),
# and that a71/scripts/mk-ramdisk-userdata.py --var-apfs-template packs into the
# ramdisk's small image as /etc/var-apfs.tmpl. Default BLOCKS is derived, not
# hardcoded: darwin's blocks (last-lba - first-lba + 1, arch/arm64/boot/dts/a71/
# board.dts storage{ }, as tools/boards.py:1331 emits .blocks) minus UFS_VAR_FIRST
# (drivers/board/ufs.c #define). --blocks N overrides the derivation.
#
# apfsprogs' mkapfs is not in this repository (tools/apfs/check-image.sh:6-7), so
# this clones it at the same pinned commit check-image.sh uses
# (APFSPROGS_COMMIT there), builds ONLY mkapfs in a scratch dir, runs
# tools/apfs/mkvarapfs.py with it, header-validates the result the way init does,
# prints its sha256 and NXSB fields, and removes the scratch dir unless
# --keep-build. No binary or template is committed by this script.
set -eu
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
OUT=${1:?usage: gen-var-template.sh OUT [--blocks N] [--keep-build]}
shift
BLOCKS=
KEEP=0
while [ $# -gt 0 ]; do
    case "$1" in
        --blocks) BLOCKS=$2; shift 2 ;;
        --keep-build) KEEP=1; shift ;;
        *) echo "gen-var-template: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$BLOCKS" ]; then
    ROOT=$(cd "$HERE/../.." && pwd)
    DTS=$ROOT/arch/arm64/boot/dts/a71/board.dts
    UFSC=$ROOT/drivers/board/ufs.c
    FIRST=$(grep -o 'first-lba = <[0-9]*>' "$DTS" | grep -o '[0-9]*')
    LAST=$(grep -o 'last-lba = <[0-9]*>' "$DTS" | grep -o '[0-9]*')
    VARFIRST=$(grep -o '#define UFS_VAR_FIRST *[0-9]*' "$UFSC" | grep -o '[0-9]*')
    if [ -z "$FIRST" ] || [ -z "$LAST" ] || [ -z "$VARFIRST" ]; then
        echo "gen-var-template: cannot derive blocks from $DTS / $UFSC; pass --blocks N" >&2
        exit 2
    fi
    BLOCKS=$((LAST - FIRST + 1 - VARFIRST))
    echo "gen-var-template: blocks derived: $LAST - $FIRST + 1 - $VARFIRST = $BLOCKS"
fi
PIN=1bd1c1c2140d13d1b6d2e03379316572bee70aa3   # check-image.sh APFSPROGS_COMMIT
URL=https://github.com/linux-apfs/apfsprogs.git
BUILD=$(mktemp -d "${TMPDIR:-/tmp/opencode}/gen-var-template.XXXXXX")
trap '[ "$KEEP" = 1 ] || rm -rf "$BUILD"' EXIT
echo "gen-var-template: apfsprogs $PIN (check-image.sh pin) into $BUILD"
git clone -q "$URL" "$BUILD/apfsprogs"
git -C "$BUILD/apfsprogs" checkout -q "$PIN"
nice -n 10 make -C "$BUILD/apfsprogs/mkapfs" -j2 --silent --no-print-directory
python3 "$HERE/mkvarapfs.py" "$OUT" "$BLOCKS" "$BUILD/apfsprogs/mkapfs/mkapfs"
# validate as init does (init.c var_apfs_format: HKVAPFS1, version 1, bs 4096,
# FNV-1a of everything after the header) and print NXSB fields
python3 - "$OUT" "$BLOCKS" <<'EOF'
import struct, sys
out, want_blocks = sys.argv[1], int(sys.argv[2])
d = open(out, 'rb').read()
magic, ver, bs, blocks, runs, pad, h = struct.unpack_from('<8sIIQIIQ', d, 0)
assert magic == b'HKVAPFS1' and ver == 1 and bs == 4096, (magic, ver, bs)
assert blocks == want_blocks and 0 < runs <= 4096, (blocks, runs)
fnv = 0xcbf29ce484222325
for b in d[40:]:   # init hashes from just after the header: runs table + run bytes
    fnv = ((fnv ^ b) * 0x100000001b3) & 0xffffffffffffffff
assert fnv == h, 'FNV mismatch'
first, n = struct.unpack_from('<QQ', d, 40)
assert first == 0 and n >= 1, 'run 0 must hold the NXSB at block 0'
nx = d[40 + runs * 16:40 + runs * 16 + 4096]
assert nx[32:36] == b'NXSB', 'no NXSB magic at block 0 offset 32'
nbs, nbc = struct.unpack_from('<IQ', nx, 36)
feat, rocompat, incompat = struct.unpack_from('<QQQ', nx, 48)
print(f'header ok: blocks {blocks} runs {runs} (first run block {first} x {n}) fnv ok')
print(f'NXSB: block_size {nbs} block_count {nbc} features 0x{feat:x} '
      f'ro_compat 0x{rocompat:x} incompatible 0x{incompat:x} '
      f'(stock cand-S os.img: incompatible 0x2, features 0x0)')
EOF
sha256sum "$OUT"
echo "gen-var-template: $OUT ready for mk-ramdisk-userdata.py --var-apfs-template"
