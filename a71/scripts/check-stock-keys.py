#!/usr/bin/env python3
"""Check that A71KeysDxe still follows the stock A71 firmware.

Two facts are easy to get subtly wrong and impossible to see at runtime until
the phone is in front of you:

  * the PMIC PON and PMIC GPIO protocol GUIDs, and
  * the protocol method offsets and argument counts that ButtonsDxe uses.

This reads the extracted stock ButtonsDxe/PmicDxe binaries and fails when the
instruction sequence or a GUID that the driver copied is no longer there.  If
--efi is given, the built A71KeysDxe.efi must carry those same GUID bytes.
"""
import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent

PON_GUID = "9ba45b66-efa4-441c-a3e4-ed2224786be2"
GPIO_GUID = "60759b13-a8bf-46fe-b7e6-797bfb335df3"
TEXTIN_GUID = "387477c1-69c7-11d2-8e39-00a0c969723b"

# ButtonsDxe, ReadRealTimeIRQStatus: ldr x10,[x10,#24]; mov w0,wzr;
# mov w1,w9; mov x2,x8; blr x10.  (PmicDeviceIndex=0, Key, UINT8 *Out.)
PON_CALL = bytes.fromhex("4a0d40f9e0031f2ae103092ae20308aa40013fd6")

# ButtonsDxe, ReadGpioStatus: ldr x8,[x8,#56]; and w9,w0,#0xffff;
# sub w1,w9,#1; mov w0,#2; add x3,sp,#0xc; mov w2,wzr; blr x8.
GPIO_CALL = bytes.fromhex("081d40f9093c001221050051e0031f32e3330091e2031f2a00013fd6")


def guid_bytes(guid: str) -> bytes:
    import uuid
    return uuid.UUID(guid).bytes_le


def find_sequence(blob: bytes, seq: bytes) -> int:
    return blob.find(seq)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--uefi", default=str(HERE.parent / "uefi"))
    ap.add_argument("--efi", help="built A71KeysDxe.efi to compare")
    args = ap.parse_args()

    uefi = Path(args.uefi).resolve()
    buttons = uefi / "Binaries/a71/QcomPkg/Drivers/ButtonsDxe/ButtonsDxe.efi"
    pmic = uefi / "Binaries/a71/QcomPkg/Drivers/PmicDxe/PmicDxe.efi"
    for p in (buttons, pmic):
        if not p.is_file():
            print(f"FAIL missing stock binary: {p}")
            return 1

    bd = buttons.read_bytes()
    pd = pmic.read_bytes()
    failed = 0

    for name, blob, guid in (
        ("ButtonsDxe", bd, PON_GUID),
        ("ButtonsDxe", bd, GPIO_GUID),
        ("PmicDxe", pd, PON_GUID),
        ("PmicDxe", pd, GPIO_GUID),
    ):
        at = blob.find(guid_bytes(guid))
        if at < 0:
            print(f"FAIL {name} no longer contains {guid}")
            failed += 1
        else:
            print(f"ok   {name} {guid} at file offset 0x{at:x}")

    at = find_sequence(bd, PON_CALL)
    if at < 0:
        print("FAIL ButtonsDxe no longer calls PON offset 24 with (0, Key, Out)")
        failed += 1
    else:
        print(f"ok   ButtonsDxe PON GetPonRtStatus call at file offset 0x{at:x}")

    at = find_sequence(bd, GPIO_CALL)
    if at < 0:
        print("FAIL ButtonsDxe no longer reads PMIC GPIO offset 56 with (2, key-1, 0, Out)")
        failed += 1
    else:
        print(f"ok   ButtonsDxe PMIC GPIO status call at file offset 0x{at:x}")

    if args.efi:
        efi = Path(args.efi).read_bytes()
        for name, guid in (("PON", PON_GUID), ("GPIO", GPIO_GUID), ("SimpleTextIn", TEXTIN_GUID)):
            if efi.find(guid_bytes(guid)) < 0:
                print(f"FAIL built A71KeysDxe.efi does not contain the {name} GUID")
                failed += 1
            else:
                print(f"ok   built A71KeysDxe.efi carries the {name} GUID")

    print("verdict: " + ("ok" if failed == 0 else "mismatch"))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
