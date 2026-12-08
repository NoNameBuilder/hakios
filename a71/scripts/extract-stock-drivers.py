#!/usr/bin/env python3
"""Extract the A71's own DXE drivers from a stock xbl.img.

    scripts/extract-stock-drivers.py artifacts/android/partitions/full-20261202/xbl.img \\
        uefi/Binaries/a71/QcomPkg/Drivers

The stock XBL carries a nested firmware volume: the outer FV holds a GUIDed
section compressed with gzip, and the inner FV is the DXE volume with the
phone's own drivers.  Each driver is written as `<base>.efi` and
`<base>.depex` beside a binary INF generated from its FFS file GUID, so the
build uses the A71's driver instead of a driver from another board.

Read only: the input image is never modified.
"""
import hashlib
import struct
import sys
import uuid
import zlib
from pathlib import Path

PE32, DEPEX, UI = 0x10, 0x13, 0x15

# Stock UI name -> (directory, base name, INF file name).  The directory and
# INF name follow the include paths the board already uses, so only the
# Binaries/<board> prefix changes in the DSC includes.
DRIVERS = {
    'ScmDxe': ('TzDxe', 'ScmDxe', 'ScmDxeLA.inf'),
    'TzDxe': ('TzDxe', 'TzDxe', 'TzDxeLA.inf'),
    'ShmBridgeDxe': ('ShmBridgeDxe', 'ShmBridgeDxe', 'ShmBridgeDxeLA.inf'),
    'EnvDxe': ('EnvDxe', 'EnvDxe', 'EnvDxe.inf'),
    'ChipInfo': ('ChipInfoDxe', 'ChipInfoDxe', 'ChipInfoDxe.inf'),
    'SmemDxe': ('SmemDxe', 'SmemDxe', 'SmemDxe.inf'),
    'ULogDxe': ('ULogDxe', 'ULogDxe', 'ULogDxe.inf'),
    'NpaDxe': ('NpaDxe', 'NpaDxe', 'NpaDxe.inf'),
    'CmdDbDxe': ('CmdDbDxe', 'CmdDbDxe', 'CmdDbDxe.inf'),
    'RpmhDxe': ('RpmhDxe', 'RpmhDxe', 'RpmhDxe.inf'),
    'CPRDxe': ('CPRDxe', 'CPRDxe', 'CPRDxe.inf'),
    'PdcDxe': ('PdcDxe', 'PdcDxe', 'PdcDxe.inf'),
    'DALSys': ('DALSYSDxe', 'DALSYSDxe', 'DALSYSDxe.inf'),
    'ClockDxe': ('ClockDxe', 'ClockDxe', 'ClockDxe.inf'),
    'HALIOMMU': ('HALIOMMUDxe', 'HALIOMMUDxe', 'HALIOMMUDxe.inf'),
    'HWIODxeDriver': ('HWIODxe', 'HWIODxe', 'HWIODxe.inf'),
    'GpiDxe': ('GpiDxe', 'GpiDxe', 'GpiDxe.inf'),
    'I2C': ('I2CDxe', 'I2CDxe', 'I2CDxe.inf'),
    'SPMI': ('SPMIDxe', 'SPMIDxe', 'SPMIDxe.inf'),
    'SdccDxe': ('SdccDxe', 'SdccDxe', 'SdccDxe.inf'),
    'UFSDxe': ('UFSDxe', 'UFSDxe', 'UFSDxe.inf'),
    'DALTLMM': ('TLMMDxe', 'TLMMDxe', 'TLMMDxe.inf'),
    'Vib': ('Vib', 'Vib', 'Vib.inf'),
    'DisplayDxe': ('DisplayDxe', 'DisplayDxe', 'DisplayDxe.inf'),
    'PlatformInfoDxeDriver': ('PlatformInfoDxe', 'PlatformInfoDxe', 'PlatformInfoDxe.inf'),
    'ButtonsDxe': ('ButtonsDxe', 'ButtonsDxe', 'ButtonsDxe.inf'),
    'PmicDxe': ('PmicDxe', 'PmicDxe', 'PmicDxeLa.inf'),
    'ChargerExDxe': ('ChargerExDxe', 'ChargerExDxe', 'ChargerExDxe.inf'),
    'QcomChargerDxeLA': ('QcomChargerDxe', 'QcomChargerDxeLA', 'QcomChargerDxeLA.inf'),
    'UsbPwrCtrlDxe': ('UsbPwrCtrlDxe', 'UsbPwrCtrlDxe', 'UsbPwrCtrlDxe.inf'),
    'AdcDxe': ('AdcDxe', 'AdcDxe', 'AdcDxe.inf'),
    'TsensDxe': ('TsensDxe', 'TsensDxe', 'TsensDxe.inf'),
    'LimitsDxe': ('LimitsDxe', 'LimitsDxe', 'LimitsDxe.inf'),
    'DDRInfoDxe': ('DDRInfoDxe', 'DDRInfoDxe', 'DDRInfoDxe.inf'),
    'UsbfnDwc3Dxe': ('UsbfnDwc3Dxe', 'UsbfnDwc3Dxe', 'UsbfnDwc3Dxe.inf'),
    'UsbMsdDxe': ('UsbMsdDxe', 'UsbMsdDxe', 'UsbMsdDxe.inf'),
    'UsbDeviceDxe': ('UsbDeviceDxe', 'UsbDeviceDxe', 'UsbDeviceDxe.inf'),
    'UsbConfigDxe': ('UsbConfigDxe', 'UsbConfigDxe', 'UsbConfigDxe.inf'),
    'HashDxe': ('HashDxe', 'HashDxe', 'HashDxe.inf'),
    'CipherDxe': ('CipherDxe', 'CipherDxe', 'CipherDxe.inf'),
    'RngDxe': ('RNGDxe', 'RngDxe', 'RngDxe.inf'),
    'PILDxe': ('PILDxe', 'PILDxe', 'PILDxe.inf'),
}

INF = """[Defines]
  INF_VERSION                    = 0x0001001B
  BASE_NAME                      = {base}
  FILE_GUID                      = {guid}
  MODULE_TYPE                    = DXE_DRIVER
  VERSION_STRING                 = 1.0
  ENTRY_POINT                    = EfiEntry

[Binaries.AARCH64]
{deps}  PE32|{base}.efi|*

[Depex]
  TRUE
"""

# Data files the stock drivers read from the firmware volume.  The A71's own
# copies replace the phoenix ones: the charger and partition tables describe
# this phone, and the panel XML is the FHD+ AMOLED configuration.
RAWFILES = {
    'SecParti.cfg': 'RawFiles/SecParti.cfg',
    'QcomChargerCfg.cfg': 'RawFiles/QcomChargerCfg.cfg',
    'Panel_boe_amoled_fhd_plus_dsc_cmd.xml': 'RawFiles/Panel_boe_amoled_fhd_plus_dsc_cmd.xml',
}


def sections(d, start, end):
    p = start
    while p + 4 <= end:
        raw = struct.unpack_from('<I', d, p)[0]
        kind, size = raw >> 24, raw & 0xFFFFFF
        if size < 4 or p + size > end:
            return
        yield p, kind, size
        p += (size + 3) & ~3


def inner_fv(image):
    """The decompressed DXE firmware volume inside xbl.img."""
    magic = b'\x1f\x8b\x08'
    i = image.find(magic)
    while i >= 0:
        try:
            out = zlib.decompressobj(31).decompress(image[i:])
        except Exception:
            out = b''
        if out.find(b'_FVH') >= 0:
            base = out.find(b'_FVH') - 0x28
            length = struct.unpack_from('<Q', out, base + 0x20)[0]
            if base >= 0 and length > 0x10000 and base + length <= len(out):
                return out[base:base + length]
        i = image.find(magic, i + 1)
    sys.exit('no DXE firmware volume found in this image')


def files(fv):
    """Every FFS file: (name, guid, type, PE32 bytes, DEPEX bytes)."""
    header_len = struct.unpack_from('<H', fv, 0x30)[0]
    ext = struct.unpack_from('<H', fv, 0x34)[0]
    p = ext + struct.unpack_from('<I', fv, ext + 16)[0] if ext else header_len
    p = (p + 7) & ~7
    end = len(fv)
    while p + 24 <= end:
        g = fv[p:p + 16]
        if g == b'\xff' * 16:
            p += 8
            continue
        kind = fv[p + 0x12]
        size = fv[p + 0x14] | fv[p + 0x15] << 8 | fv[p + 0x16] << 16
        if size < 24 or p + size > end:
            return
        name, pe, dep, raw = '', None, None, None
        for q, k, n in sections(fv, p + 24, p + size):
            if k == UI:
                name = fv[q + 4:q + n].decode('utf-16-le', 'replace').rstrip('\0')
            elif k == PE32:
                pe = fv[q + 4:q + n]
            elif k == DEPEX:
                dep = fv[q + 4:q + n]
            elif k == 0x19:
                raw = fv[q + 4:q + n]
        yield name, g, kind, pe, dep, raw
        p += (size + 7) & ~7


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.splitlines()[0])
    image_path, out_path = Path(sys.argv[1]), Path(sys.argv[2])
    image = image_path.read_bytes()
    out = out_path
    out.mkdir(parents=True, exist_ok=True)

    fv = inner_fv(image)
    found, missing = {}, []
    for name, g, kind, pe, dep, raw in files(fv):
        if name in DRIVERS and kind == 0x07 and pe:
            found[name] = (g, pe, dep)
    for name in DRIVERS:
        if name not in found:
            missing.append(name)

    rows = []
    for name, (directory, base, inf_name) in sorted(DRIVERS.items()):
        if name not in found:
            continue
        g, pe, dep = found[name]
        d = out / directory
        d.mkdir(parents=True, exist_ok=True)
        (d / f'{base}.efi').write_bytes(pe)
        if dep:
            (d / f'{base}.depex').write_bytes(dep)
        deps = f'  DXE_DEPEX|{base}.depex|*\n' if dep else ''
        (d / inf_name).write_text(INF.format(
            base=base, guid=str(uuid.UUID(bytes_le=g)).upper(), deps=deps))
        rows.append((name, directory, base, inf_name, len(pe), len(dep or b''),
                     hashlib.sha256(pe).hexdigest()[:16]))

    print(f'source {image_path} sha256 {hashlib.sha256(image).hexdigest()}')
    for name, directory, base, inf_name, pe, dep, sha in rows:
        print(f'{name:22s} {directory}/{inf_name:22s} PE {pe:6d} depex {dep:3d} {sha}')

    raws = []
    for name, rel in RAWFILES.items():
        for fname, g, kind, pe, dep, raw in files(fv):
            if fname == name and raw is not None:
                target = out.parent / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(raw)
                raws.append((name, rel, len(raw), hashlib.sha256(raw).hexdigest()[:16]))
                break
    for name, rel, size, sha in raws:
        print(f'raw {name:40s} {rel:38s} {size:6d} {sha}')

    print(f'extracted {len(rows)} drivers, missing {len(missing)}: {", ".join(missing) or "none"}')
    if missing:
        sys.exit(1)


if __name__ == '__main__':
    main()
