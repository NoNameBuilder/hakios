#!/usr/bin/env python3
"""Chunked darwin-write for TWRP, where /data cannot be staged (no FBE).

Canonical darwin/tools/darwin-write.py (hakios) pushes the whole image to
/data/local/tmp and dd's it. This TWRP cannot decrypt /data, and its /tmp
tmpfs is 2.4 GiB, smaller than os.img. So this driver transports the image
in 256 MiB chunks to /tmp on the phone, but every safety check is the
canonical tool's own, imported unmodified: prepare/blocks_ok range rule,
identity() (sysfs + GPT CRCs + GUIDs/LBAs) re-read before every dd,
guarded() same-shell node+size check, per-chunk sha256 of the copy on the
phone, and a full read-back sha256 compared to the image at the end.

usage: DARWIN_WRITE=yes python3 darwin-write-twrp.py IMAGE BLOCK
       (BLOCK is in darwin's own 4096-byte blocks, as in darwin-write.py)
"""
import hashlib
import importlib.util
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
os.environ.setdefault('HAKIOS_BOARD', 'a71')
CANON = os.path.join(HERE, '..', '..', '..', 'hakios', 'darwin', 'tools', 'darwin-write.py')
spec = importlib.util.spec_from_file_location('darwin_write', os.path.abspath(CANON))
dw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dw)

CHUNK_BLOCKS = 65536                    # 256 MiB, fits TWRP's 2.4 GiB /tmp with room
DEV_TMP = '/tmp/darwin-chunk.img'
HOST_CHUNK = os.path.join(HERE, '..', '..', '..', 'tmp', 'work', 'chunk.bin')


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    image, block = sys.argv[1], dw.number(sys.argv[2])
    if os.environ.get('DARWIN_WRITE') != 'yes':
        raise dw.Refused('DARWIN_WRITE=yes is not set: nothing written')
    count = dw.prepare(image, block)
    digest = dw.sha256_file(image)
    who = dw.identity()
    dw.log('twrp-write: %s (%d blocks, sha256 %s) at darwin blocks %d..%d; %s' % (
        image, count, digest, block, block + count - 1, who))
    size = os.path.getsize(image)
    try:
        with open(image, 'rb') as f:
            done_blocks = 0
            while done_blocks < count:
                nblocks = min(CHUNK_BLOCKS, count - done_blocks)
                data = f.read(nblocks * dw.BS)
                if len(data) != nblocks * dw.BS:
                    raise dw.Refused('short read on %s at block %d' % (image, done_blocks))
                with open(HOST_CHUNK, 'wb') as g:
                    g.write(data)
                r = subprocess.run(['adb', 'push', HOST_CHUNK, DEV_TMP], capture_output=True, text=True)
                if r.returncode != 0:
                    raise dw.Refused('adb push chunk: ' + r.stderr.strip())
                there = dw.phone('sha256sum %s\n' % DEV_TMP).split()[0]
                if there != sha256_bytes(data):
                    raise dw.Refused('chunk at block %d: phone copy sha256 %s, not %s'
                                     % (block + done_blocks, there, sha256_bytes(data)))
                dw.identity()    # once more, right before this chunk's dd
                dd = 'dd if=%s of=%s bs=%d seek=%d count=%d conv=notrunc,fsync' % (
                    DEV_TMP, dw.DEV, dw.BS, block + done_blocks, nblocks)
                out = dw.phone(dw.guarded(dd))
                dw.log('twrp-write: blocks %d..%d done; dd: %s' % (
                    block + done_blocks, block + done_blocks + nblocks - 1, ' '.join(out.split())))
                done_blocks += nblocks
    finally:
        try:
            dw.phone('rm -f %s\n' % DEV_TMP)
        except dw.Refused:
            pass
    back = dw.phone_sum(block, count)
    dw.log('twrp-write: read back blocks %d..%d: sha256 %s -- %s' % (
        block, block + count - 1, back, 'the same' if back == digest else 'DIFFERENT'))
    if back != digest:
        raise dw.Refused('what was read back is not what was written')
    dw.log('twrp-write: done, blocks %d..%d verified' % (block, block + count - 1))


if __name__ == '__main__':
    try:
        main()
    except dw.Refused as e:
        dw.log('REFUSED twrp-write: %s' % e)
        sys.exit(2)
