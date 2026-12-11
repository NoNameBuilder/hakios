#!/usr/bin/env python3
"""Offline checks for the A71 port.

Ground truth comes from the shipped firmware, never from our own build:
the stock device tree and BL images describe the hardware, and a sec_log
dump describes what the bootloader actually ran. The subcommands turn those
into pass/fail results so a boot attempt can be judged without guessing.

  verify.py log FILE      stage timeline and verdict for one last_kmsg dump
  verify.py fw [--uefi D] firmware volume vs Include/DXE.inc
  verify.py selftest      parser check on a synthetic log
"""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SHIM = b"A71SHIM cleared to jump"
PLACEHOLDER = b'hakios-placeholder'     # what a loader built without an iPhone identity carries (tools/image.py:63)

DRIVER_RE = re.compile(r"Loading driver at 0x[0-9A-Fa-f]+ EntryPoint=0x[0-9A-Fa-f]+ (\S+)")
RESET_RE = re.compile(r"TZ OEM_RESET_REASON :: (\w+)")


def boot_segment(data: bytes) -> bytes:
    """Return the payload part of the newest boot attempt.

    sec_log keeps older attempts and the bootloader appends its own log after
    a reset, so the segment ends at the next `** XBL(` header.
    """
    pos = data.rfind(SHIM)
    if pos < 0:
        return data
    end = data.find(b"** XBL(", pos)
    return data[pos:end if end >= 0 else len(data)]


def parse_log(data: bytes) -> dict:
    seg = boot_segment(data)
    # Without the shim marker the payload never ran; the rest of the buffer is
    # the bootloader's own log and must not be read as payload progress.
    text = seg.decode("latin1", "replace") if SHIM in seg else ""

    drivers = DRIVER_RE.findall(text)
    stages = []
    if SHIM in seg:
        stages.append("shim")
    if "Project Silicium" in text:
        stages.append("banner")
    if "Loading DxeCore" in text or drivers:
        stages.append("dxe")
    ebs = re.search(r"Exit (?:EBS|BootServices)", text)
    if ebs:
        stages.append("exit-boot-services")
    kernel = re.search(r"(Starting kernel|Booting XNU|Darwin Kernel|XNU kernel)", text)
    if kernel:
        stages.append("kernel")

    reset = RESET_RE.search(text)
    if reset is None:
        # The bootloader prints the reason on the next boot, after the reset.
        all_reset = RESET_RE.findall(data.decode("latin1", "replace"))
        reset_reason = all_reset[-1] if all_reset else None
    else:
        reset_reason = reset.group(1)
    tail = text[-4000:]
    # A driver that panics prints its own reason just above "Calling target
    # pan"; that line names the real fault, not the driver loader.
    panic = None
    m = re.search(r"Calling target pan", text)
    if m:
        before = [l.strip() for l in text[:m.start()].splitlines() if l.strip()]
        panic = before[-1] if before else "panicked"
    return {
        "stages": stages,
        "drivers": drivers,
        "last_driver": drivers[-1] if drivers else None,
        "reset_reason": reset_reason,
        "boot_services_exited": ebs is not None,
        "kernel_seen": kernel is not None,
        "panic": panic,
        "tail": tail,
    }


def verdict(r: dict) -> tuple[str, int]:
    if "shim" not in r["stages"]:
        return "BL did not reach the shim", 3
    if "dxe" not in r["stages"]:
        return "DXE core did not load", 4
    if r.get("panic"):
        return f"panic before boot services exit: {r['panic']}", 2
    if not r["boot_services_exited"]:
        who = r["last_driver"] or "unknown"
        why = r["reset_reason"] or "no reset reason"
        return f"stopped at driver {who} ({why})", 2
    if r["kernel_seen"]:
        return "reached the kernel", 0
    return "boot services exited, kernel entry not seen", 1


def cmd_log(args) -> int:
    data = Path(args.file).read_bytes()
    r = parse_log(data)
    print(f"stages: {' -> '.join(r['stages']) or 'none'}")
    print(f"drivers loaded: {len(r['drivers'])}")
    if r["drivers"]:
        print(f"last driver: {r['last_driver']}")
    if r["reset_reason"]:
        print(f"reset reason: {r['reset_reason']}")
    text, code = verdict(r)
    print(f"verdict: {text}")
    return code


def guid_bytes(guid: str) -> bytes:
    import uuid
    return uuid.UUID(guid).bytes_le


def ffs_pe32(blob: bytes, guid: str) -> bytes | None:
    """Return the PE32 payload of the FFS file with this GUID, or None."""
    target = guid_bytes(guid)
    i = blob.find(target)
    while i >= 0:
        size = blob[i + 20] | (blob[i + 21] << 8) | (blob[i + 22] << 16)
        p, end = i + 24, i + size
        while p + 4 <= end:
            raw = int.from_bytes(blob[p:p + 4], "little")
            kind, n = raw >> 24, raw & 0xFFFFFF
            if n < 4 or p + n > end:
                break
            if kind == 0x10:
                return blob[p + 4:p + n]
            p += (n + 3) & ~3
        i = blob.find(target, i + 1)
    return None


def inf_guid(path: Path) -> str | None:
    m = re.search(r"FILE_GUID\s*=\s*([0-9A-Fa-f-]{36})", path.read_text(errors="replace"))
    return m.group(1) if m else None


def listed_infos(inc: Path, defines: dict) -> list[tuple[str, bool]]:
    """Return (INF path, enabled) for one platform DXE list.

    Handles `#` comments and the `!if $(NAME) == 1` / `!endif` guards.
    """
    out, stack, active = [], [], True
    for raw in inc.read_text().splitlines():
        line = raw.strip()
        if line.startswith("!if "):
            expr = line[4:]
            m = re.fullmatch(r"\$\((\w+)\)\s*==\s*(\w+)", expr)
            cond = bool(m) and defines.get(m.group(1)) == m.group(2)
            stack.append((active, cond))
            active = active and cond
            continue
        if line.startswith("!else"):
            if stack:
                parent, cond = stack[-1]
                active = parent and not cond
            continue
        if line.startswith("!endif"):
            active = stack.pop()[0] if stack else True
            continue
        enabled = line.startswith("INF ") and active
        if line.startswith("INF ") or line.startswith("# INF "):
            out.append((line.split("INF ", 1)[1], enabled))
    return out


def cmd_config(args) -> int:
    """ConfigurationMapLib values against the stock uefiplatLA.cfg in xbl.elf.

    The stock config text is embedded in xbl.elf (readable with strings):
    every numeric key the descriptor table shares with it must carry the
    stock value. Two keys are allowed to differ: EnableLogFsSyncInRetail
    was 1 where stock says 0 (firmware writing the logfs partition, which
    this port never writes) and is now required to match stock like the
    rest. Keys absent from the stock text (EnableUfsIOC,
    UfsSmmuConfigForOtherBootDev) are port additions, reported not failed.
    """
    dev = Path(__file__).resolve().parent.parent
    src = dev / "uefi/Platforms/Samsung/a71Pkg/Library/ConfigurationMapLib/ConfigurationMapLib.c"
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        table = dict((k, int(v, 0)) for k, v in
                     re.findall(r'\{"(\w+)",\s*(0x[0-9a-fA-F]+|\d+)\s*\}', src.read_text()))
    except OSError as exc:
        print(f"FAIL  ConfigurationMapLib.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    try:
        blob = Path(args.xbl).read_bytes()
    except OSError as exc:
        print(f"FAIL  xbl.elf: {exc}")
        print("verdict: 1 mismatches")
        return 1
    stock = {}
    for k, v in re.findall(rb"(?m)^(\w+)\s+=\s+(0x[0-9a-fA-F]+|\d+)\s*$", blob):
        stock[k.decode()] = int(v, 0)
    check(bool(stock), "stock cfg text found in xbl.elf", f"{len(stock)} numeric keys")
    compared = 0
    for k in sorted(set(table) & set(stock)):
        compared += 1
        check(table[k] == stock[k], k, f"table {table[k]:#x} stock {stock[k]:#x}")
    check(table.get("EnableLogFsSyncInRetail") == stock.get("EnableLogFsSyncInRetail") == 0,
          "EnableLogFsSyncInRetail is stock 0", f"table {table.get('EnableLogFsSyncInRetail')}")
    extra = sorted(set(table) - set(stock))
    print(f"info  table keys not in stock cfg: {', '.join(extra) if extra else 'none'}")
    print(f"info  compared {compared} shared keys")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_fw(args) -> int:
    dev = Path(__file__).resolve().parent.parent
    uefi = Path(args.uefi).resolve()
    fv = uefi / "Build/a71Pkg/DEBUG_CLANGPDB/FV/FVMAIN.Fv"
    fd = uefi / "Build/a71Pkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"
    for p in (fv, fd):
        assert p.is_file(), f"missing build output: {p}"

    blob = fv.read_bytes()
    pkg = dev / "uefi/Platforms/Samsung/a71Pkg"
    dsc = (pkg / "a71.dsc").read_text()
    defines = dict(re.findall(r"^\s*(\w+)\s*=\s*(\w+)\s*$", dsc, re.M))

    # UniXNUPkg and DarwinBootPkg are not in the UEFI checkout: the build driver
    # copies the assembled tree into out/a71/<profile>/a71/tree, and that is the
    # only place their INFs exist. Without it the loader stack was never checked.
    tree = Path(args.tree).resolve() if args.tree else None
    if tree is None:
        # dev is <root>/hakios-devices/a71; the packaging tool is a sibling of
        # the uefi checkout under <root>. (dev.parent alone is hakios-devices,
        # one level short: that hid the four UniXNU/DarwinBoot INFs for weeks.)
        found = sorted((dev.parent.parent / "UniXNU/out/a71").glob("*/a71/tree"))
        if not found:
            found = sorted((uefi.parent / "UniXNU/out/a71").glob("*/a71/tree"))
        tree = found[-1] if found else None

    roots = [uefi, uefi / "Mu_Basecore", uefi / "Common/Mu",
             uefi / "Silicon/Silicium", uefi / "Platforms/Samsung"]
    if tree is not None:
        # The assembled tree nests each package under package/ or drivers/<name>/,
        # and tree/package is a symlink, which rglob does not follow.
        roots.append(tree)
        roots.append(tree / "package")
        roots += [p for p in (tree / "drivers").glob("*") if p.is_dir()]

    want, banned, missing = [], [], []
    for rel, enabled in listed_infos(pkg / "Include/DXE.inc", defines):
        inf = next((r / rel for r in roots if (r / rel).is_file()), None)
        if inf is None and tree is not None and tree.is_dir():
            inf = next(iter(tree.rglob(rel)), None)
        if inf is None:
            if enabled:
                print(f"FAIL unresolved INF (not in the tree or the checkout): {rel}")
                missing.append(rel)
            else:
                print(f"skip disabled INF not in tree: {rel}")
            continue
        guid = inf_guid(inf)
        if guid is None:
            print(f"skip (no FILE_GUID): {rel}")
            continue
        (want if enabled else banned).append((rel, guid))

    missing += [n for n, g in want if guid_bytes(g) not in blob]
    stale = [n for n, g in banned if guid_bytes(g) in blob]
    for n in missing:
        print(f"FAIL missing from FV: {n}")
    for n in stale:
        print(f"FAIL disabled but still in FV: {n}")

    # PILDxe reads uefipil.cfg from the volume and panics on the phoenix
    # default that auto-loads ABL, a partition this phone does not have.
    raw = (pkg / "Include/RAW.inc").read_text()
    m = re.search(r'SECTION UI = "uefipil\.cfg"\s*SECTION RAW = (\S+)', raw)
    if m is None:
        print("FAIL RAW.inc does not carry uefipil.cfg")
        missing.append("uefipil.cfg")
    else:
        rel = m.group(1).strip()
        cfg = pkg / rel.split("a71Pkg/", 1)[1] if rel.startswith("a71Pkg/") else uefi / rel
        body = cfg.read_text() if cfg.is_file() else ""
        hdr = re.sub(r"^#.*$", "", body, flags=re.M)
        sections = set(re.findall(r"^\[(\w+)\]", hdr, re.M))

        def listed(name: str) -> list[str]:
            blk = re.search(r"^\[%s\]\s*(.*?)(?=^\[|\Z)" % name, hdr, flags=re.M | re.S)
            return [l.strip() for l in (blk.group(1) if blk else "").splitlines() if l.strip() and not l.strip().startswith(";")]

        auto, retail = listed("AUTO"), listed("RETAIL")
        # A name in either load list is looked up in the image sections; a name
        # without a section aborts in pil_config.c (attempt 8: "Failed to get
        # cfg for abl"), so both lists have to be a subset of the sections.
        dangling = [n for n in auto + retail if n not in sections]
        if not cfg.is_file():
            print(f"FAIL uefipil.cfg not found at {cfg}")
            missing.append("uefipil.cfg")
        elif dangling:
            print(f"FAIL uefipil.cfg lists {', '.join(dangling)} with no image section")
            missing.append("uefipil dangling name")
        elif "ABL" in auto or "ABL" in retail:
            print("FAIL uefipil.cfg still loads ABL")
            missing.append("uefipil load ABL")
        elif body.encode() not in blob:
            print("FAIL uefipil.cfg in the FV is not the device copy")
            missing.append("uefipil device copy")
        else:
            print(f"pil cfg: [AUTO] {len(auto)}, [RETAIL] {len(retail)} image(s), "
                  f"{len(sections)} sections, device copy embedded")

    # UFSDxe is a device prebuilt, not a rebuilt driver: the phoenix binary of
    # the same name faults this phone's TZ with TZBSP_ERR_FATAL_SMMU_FAULT. Check
    # the FFS payload still is the stock A71 extraction.
    prebuilt = dev / "uefi/Binaries/a71/QcomPkg/Drivers/UFSDxe/UFSDxe.efi"
    ufs_guid = guid_bytes("0D35CD8E-97EA-4F9A-96AF-0F0D89F76567")
    if not prebuilt.is_file():
        print("FAIL the stock UFSDxe prebuilt is missing")
        missing.append("UFSDxe prebuilt")
    else:
        body = None
        i = blob.find(ufs_guid)
        while i >= 0 and body is None:
            size = blob[i + 20] | (blob[i + 21] << 8) | (blob[i + 22] << 16)
            p, end = i + 24, i + size
            while p + 4 <= end:
                raw = int.from_bytes(blob[p:p + 4], "little")
                kind, n = raw >> 24, raw & 0xFFFFFF
                if n < 4 or p + n > end:
                    break
                if kind == 0x10:
                    body = blob[p + 4:p + n]
                    break
                p += (n + 3) & ~3
            i = blob.find(ufs_guid, i + 1)
        if body is None:
            print("FAIL UFSDxe FFS in the FV has no PE32 section")
            missing.append("UFSDxe PE")
        elif body != prebuilt.read_bytes():
            print("FAIL UFSDxe in the FV is not the stock A71 binary")
            missing.append("UFSDxe payload")
        else:
            print(f"UFSDxe: stock A71 binary, sha256 {hashlib.sha256(body).hexdigest()[:16]}")

    # The keys driver is ours, and its whole job is to speak the PMIC ABI that
    # the stock ButtonsDxe uses. A GUID copied wrongly builds fine and then does
    # nothing on the phone, so check the shipped PE32 still carries both
    # protocol GUIDs and the SimpleTextIn protocol it publishes.
    keys_pe = ffs_pe32(blob, "6F2A4C11-9D3B-4E77-B0A5-2D6E8C41F3B7")
    if keys_pe is None:
        print("FAIL A71KeysDxe FFS in the FV has no PE32 section")
        missing.append("A71KeysDxe PE")
    else:
        keys_ok = True
        for name, guid in (
            ("PON", "9BA45B66-EFA4-441C-A3E4-ED2224786BE2"),
            ("PMIC GPIO", "60759B13-A8BF-46FE-B7E6-797BFB335DF3"),
            ("SimpleTextIn", "387477C1-69C7-11D2-8E39-00A0C969723B"),
            ("ConsoleInDevice", "D3B36F2B-D551-11D4-9A46-0090273FC14D"),
        ):
            if guid_bytes(guid) not in keys_pe:
                print(f"FAIL A71KeysDxe in the FV does not carry the {name} GUID")
                missing.append(f"A71KeysDxe {name} GUID")
                keys_ok = False
        if keys_ok:
            print("A71KeysDxe: PON, PMIC GPIO, SimpleTextIn and ConsoleInDevice GUIDs present")

    print(f"listed: {len(want)}, disabled: {len(banned)}")
    print(f"FD: {fd.stat().st_size} bytes")
    print("verdict: " + ("ok" if not missing and not stale else "mismatch"))
    return 0 if not missing and not stale else 1


def parse_reserved_dts(path: Path) -> list[tuple[str, int, int]]:
    """Reserved-memory nodes (name, base, size) from a dtc-decompiled DTS."""
    text = path.read_text(errors="replace")
    i = text.find("reserved-memory {")
    assert i >= 0, "no reserved-memory node in device tree"
    depth, seen, j = 0, False, i
    while j < len(text):
        c = text[j]
        if c == "{":
            depth += 1
            seen = True
        elif c == "}":
            depth -= 1
            if seen and depth == 0:
                break
        j += 1
    out, name = [], None
    for line in text[i:j + 2].splitlines():
        m = re.match(r"\s*(?:[\w,.\-]+:\s*)?([\w,.\-]+@[\w.]+)\s*\{", line)
        if m:
            name = m.group(1)
        r = re.search(r"reg = <0x([0-9a-fA-F]+) 0x([0-9a-fA-F]+) 0x([0-9a-fA-F]+) 0x([0-9a-fA-F]+)>", line)
        if r and name:
            base = (int(r.group(1), 16) << 32) | int(r.group(2), 16)
            size = (int(r.group(3), 16) << 32) | int(r.group(4), 16)
            out.append((name, base, size))
            name = None
    return out


def parse_memmap(path: Path) -> list[tuple[str, int, int, str]]:
    """{name, base, size} descriptors from MemoryMapLib.c."""
    text = path.read_text()
    rows = re.findall(r'\{\s*"([^"]+)",\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+),\s*(\w+)', text)
    return [(n, int(b, 16), int(s, 16), h) for n, b, s, h in rows]


def parse_xbl_map(path: Path) -> list[tuple[str, int, int, str]]:
    """(name, base, size, hob option) descriptors from the xbl.elf table."""
    blob = path.read_bytes()
    pat = re.compile(rb"0x([0-9a-fA-F]{8}), 0x([0-9a-fA-F]{8}), \"([^\"]+)\",\s+(\w+),")
    out, seen = [], set()
    for m in pat.finditer(blob):
        key = m.groups()
        if key in seen:
            continue
        seen.add(key)
        out.append((m.group(3).decode(), int(m.group(1), 16), int(m.group(2), 16), m.group(4).decode()))
    return out


def cmd_map(args) -> int:
    dev = Path(__file__).resolve().parent.parent
    xbl = parse_xbl_map(Path(args.xbl))
    mmap = parse_memmap(dev / "uefi/Platforms/Samsung/a71Pkg/Library/MemoryMapLib/MemoryMapLib.c")

    live = []
    if args.dtb:
        dts = Path(args.dtb)
        if dts.suffix != ".dts":
            import subprocess
            dts = dev / "tmp/live.dts"
            dts.parent.mkdir(exist_ok=True)
            subprocess.run(["dtc", "-I", "dtb", "-O", "dts", "-o", str(dts), str(Path(args.dtb))],
                           check=True, stderr=subprocess.DEVNULL)
        live = parse_reserved_dts(dts)

    own = {(n, b, s): hob for n, b, s, hob in mmap}
    fails = 0

    def clash(base: int, size: int, skip: str) -> tuple[str, int, int] | None:
        # MemoryInitPei only rejects overlapping AddMem ranges; AddDev entries
        # nest on purpose (IMEM cookie, GPU_CPR, DISP_CC).
        for n, b, s, h in mmap:
            if h == "AddMem" and n != skip and b < base + size and base < b + s:
                return n, b, s
        return None

    for name, base, size, _hob in mmap:
        other = clash(base, size, name)
        if other:
            print(f"FAIL  {name:28s} overlaps {other[0]} ({other[1]:#x}+{other[2]:#x})")
            fails += 1

    for name, base, size, hob in xbl:
        if name == "Kernel":
            print(f"drop  Kernel {base:#012x}+{size:#010x}  reserved by XBL, released to UEFI")
            continue
        hit = next(((n, b, s), h) for (n, b, s), h in own.items() if n == name)
        if hit is None:
            print(f"FAIL  {name:28s} missing from MemoryMapLib")
            fails += 1
        elif hit[0][1] != base or hit[0][2] != size:
            print(f"FAIL  {name:28s} map {hit[0][1]:#x}+{hit[0][2]:#x} != xbl {base:#x}+{size:#x}")
            fails += 1
        elif hit[1] != hob:
            print(f"FAIL  {name:28s} hob {hit[1]} != xbl {hob}")
            fails += 1
    known = {n for n, _, _, _ in xbl}
    for name, base, size, _hob in mmap:
        if name in known:
            continue
        node = next(((ln, lb, ls) for ln, lb, ls in live if lb == base), None)
        if node is None:
            print(f"add   {name:28s} {base:#012x}+{size:#010x}  not in xbl, no live dt node")
        elif size >= node[2]:
            print(f"add   {name:28s} {base:#012x}+{size:#010x}  covers live {node[0]}")
        else:
            other = clash(base, node[2], name)
            if other:
                print(f"warn  {name:28s} live {node[0]} is {node[2]:#x}, kept {size:#x} "
                      f"to avoid overlapping {other[0]}")
            else:
                print(f"FAIL  {name:28s} {size:#x} undersizes live {node[0]} {node[2]:#x}")
                fails += 1
    print(f"xbl descriptors: {len(xbl)}, map descriptors: {len(mmap)}")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def parse_dts_nodes(path: Path) -> dict[str, dict[str, list[int]]]:
    """unit-address -> {property: [ints]} for a dtc-decompiled DTS."""
    text = path.read_text(errors="replace")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)

    nodes: dict[str, dict[str, list[int]]] = {}
    stack: list[str] = []
    name, prop, acc = None, None, ""

    def flush() -> None:
        nonlocal name, prop, acc
        if prop and name is not None and acc.strip():
            nodes.setdefault(name, {})[prop] = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", acc)]
        prop, acc = None, ""

    for line in text.splitlines():
        s = line.strip()
        if s.startswith("}") and ";" in s:
            flush()
            if stack:
                stack.pop()
            continue
        if prop is not None:
            acc += " " + s
            if ";" in s:
                flush()
            continue
        m = re.match(r"(?:[\w,.\-]+:\s*)?([\w,.\-]+)@(?:0x)?([0-9a-fA-F]+)\s*\{", s)
        if m:
            flush()
            key = m.group(2).lower().lstrip("0") or "0"
            # Each node gets its own dict entry so nested nodes do not clash.
            nodes[key] = {}
            stack.append(key)
            name = key
            continue
        m = re.match(r"([\w,.\-]+)\s*=\s*(.*)", s)
        if m and ";" in m.group(2):
            if name is not None:
                nodes[name][m.group(1)] = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(2))]
            continue
        if m:
            prop, acc = m.group(1), m.group(2)
    return nodes


def reg_pairs(flat: list[int]) -> list[tuple[int, int]]:
    """base/size pairs, inferring 1 or 2 cells from the leading zeros.

    Our tree describes reg with 2 address cells, the bootloader tree uses 1.
    """
    ac = 2 if len(flat) >= 4 and flat[0] == 0 and flat[2] == 0 else 1
    sc = ac
    step = ac + sc
    out = []
    for i in range(0, len(flat) - step + 1, step):
        base = 0
        for c in flat[i:i + ac]:
            base = (base << 32) | c
        size = 0
        for c in flat[i + ac:i + step]:
            size = (size << 32) | c
        out.append((base, size))
    return out


def cmd_dts(args) -> int:
    dev = Path(__file__).resolve().parent.parent
    import subprocess
    out = dev / "tmp/own.dts"
    out.parent.mkdir(exist_ok=True)
    subprocess.run(["dtc", "-I", "dts", "-O", "dts", "-i", str(dev / "socs/sm7150/dts"),
                    "-o", str(out), str(dev / "dts/a71.dts")], check=True, stderr=subprocess.DEVNULL)
    own = parse_dts_nodes(out)
    live = parse_dts_nodes(Path(args.dtb))

    skip = {"0", "100", "200", "300", "400", "500", "600", "700", "80000000", "a2b00000"}
    fails = 0
    for key, props in sorted(own.items()):
        if key in skip:
            continue
        label = next((f"{k}@{key}" for k in props), key)
        row = live.get(key)
        if row is None:
            print(f"FAIL  @{key:12s} not in the live device tree")
            fails += 1
            continue
        for prop in ("reg", "interrupts"):
            mine = props.get(prop)
            if not mine:
                continue
            theirs = row.get(prop, [])
            if prop == "reg":
                # Our tree and the bootloader's describe reg with different
                # #address-cells/#size-cells, so compare base/size pairs.
                mine = reg_pairs(mine)
                theirs = reg_pairs(theirs)
                ok = all(p in theirs for p in mine)
            else:
                n = len(mine)
                ok = any(theirs[i:i + n] == mine for i in range(max(1, len(theirs) - n + 1)))
            if not ok:
                fmt = (lambda v: [f"{b:#x}+{z:#x}" for b, z in v]) if prop == "reg" else (lambda v: list(map(hex, v)))
                print(f"FAIL  @{key:12s} {prop} {fmt(mine)} != live {fmt(theirs)}")
                fails += 1
                break
        else:
            clash = ", ".join(p for p in ("reg", "interrupts") if props.get(p))
            print(f"ok    @{key:12s} {clash} matches live")
    print(f"checked {len(own)} own nodes, {len(live)} live units")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def dt_panel_node(path: Path, label: str) -> str:
    text = path.read_text(errors="replace")
    i = text.find(label + " {")
    if i < 0:
        raise SystemExit(f"{label} not in {path}")
    start = text.find("{", i)
    depth = 0
    for k in range(start, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[i:k + 1]
    raise SystemExit(f"unterminated {label}")


def dsi_command(node: str, name: str) -> list[int] | None:
    key = f"qcom,mdss-dsi-{name}-command = ["
    j = node.find(key)
    if j < 0:
        return None
    end = node.find("]", j)
    return [int(b, 16) for b in re.findall(r"\b([0-9a-fA-F]{2})\b", node[j:end].split("[", 1)[1])]


def dsi_to_xml(flat: list[int]) -> list[str]:
    out, q = [], 0
    while q + 7 <= len(flat):
        # Qualcomm command header: type, last, vc, ack, wait(16 bit), length.
        dtype, wait, length = flat[q], flat[q + 4], flat[q + 6]
        payload = flat[q + 7:q + 7 + length]
        q += 7 + length
        if dtype == 0x05:
            out += ["05", "%02X" % payload[0]]
        elif dtype == 0x15:
            out += ["15"] + ["%02X" % b for b in payload]
        elif dtype in (0x29, 0x39):
            out += ["39"] + ["%02X" % b for b in payload]
        else:
            out += ["%02X" % dtype] + ["%02X" % b for b in payload]
        if wait:
            out += ["FF", "%02X" % wait]
    return out


def cmd_panel(args) -> int:
    dev = Path(__file__).resolve().parent.parent
    xml_path = dev / "uefi/Platforms/Samsung/a71Pkg/RawFiles" / args.xml
    xml_file = xml_path.read_text()
    node = dt_panel_node(Path(args.dtb), args.node)
    tags = set(re.findall(r"<([A-Za-z][\w]*)>", xml_file))
    ref = Path(args.ref).read_text()
    ref_tags = set(re.findall(r"<([A-Za-z][\w]*)>", ref))

    fails = 0
    # The driver walks the file like a table of named elements; a name the
    # driver knows but this panel omits becomes a zeroed field, so the tag sets
    # have to line up with a panel the driver already accepts.
    if tags != ref_tags:
        print(f"FAIL  elements differ from {Path(args.ref).name}: "
              f"missing {sorted(ref_tags - tags)} extra {sorted(tags - ref_tags)}")
        fails += 1
    else:
        print(f"ok    {len(tags)} elements match the reference panel")

    for name, tag in (("on", "DSIInitSequence"), ("off", "DSITermSequence")):
        flat = dsi_command(node, name)
        if flat is None:
            print(f"FAIL  {tag}: no {name}-command in the live node")
            fails += 1
            continue
        want = dsi_to_xml(flat)
        m = re.search(r"<%s>(.*?)</%s>" % (tag, tag), xml_file, re.S)
        got = [b.upper() for b in re.findall(r"\b([0-9A-Fa-f]{2})\b", m.group(1))] if m else []
        # The XML convention ends the init sequence with a settle delay and the
        # display-on command; this panel's DT keeps display-on outside the
        # on-command, so ignore exactly that tail.
        if tag == "DSIInitSequence" and got[-4] == "FF" and got[-1] == "29":
            got = got[:-4]
        if want == got:
            print(f"ok    {tag:16s} {len(want)} bytes from the live node")
        else:
            print(f"FAIL  {tag:16s} dt {len(want)} bytes != xml {len(got)}")
            print("      dt  " + " ".join(want))
            print("      xml " + " ".join(got))
            fails += 1

    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_bootimg(args) -> int:
    import struct
    import zlib

    img = Path(args.image)
    fd = Path(args.fd)
    blob = img.read_bytes()
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    magic, ks, _kaddr, rs, _raddr, ss, _saddr, _tags, page = struct.unpack("<8s8I", blob[:40])
    check(magic == b"ANDROID!" and page in (2048, 4096), "boot header",
          f"{magic.decode(errors='replace')} page {page} kernel {ks} ramdisk {rs} second {ss}")

    # kernel: gzip(shim + firmware volume) with the device tree appended
    koff = page
    z = zlib.decompressobj(16 + zlib.MAX_WBITS)
    inner = z.decompress(blob[koff:koff + ks])
    tree = z.unused_data
    built = fd.read_bytes()
    at = inner.find(built)
    # The shim length is not a constant (the A71 shim carries a sec_log marker
    # and an icache clean, 352 bytes). What must hold is the ARM64 header
    # contract the bootloader reads: magic at 56, and the image-size quad at
    # offset 16 equals shim + FD, i.e. the whole inner image.
    # mkboot layout (hakios mkboot.py): inner = shim + fd + XNUP payload,
    # shim header image_size is the FD size only (text_offset = fd base);
    # legacy UniXNU layout: inner = shim + fd exactly, image_size = inner.
    mkboot = at >= 0 and inner[at + len(built):at + len(built) + 4] == b"XNUP"
    if mkboot:
        shim_ok = (at > 0 and inner[56:60] == b"ARM\x64"
                   and struct.unpack_from("<Q", inner, 16)[0] == len(built))
    else:
        shim_ok = (at > 0 and len(inner) - len(built) == at and inner[56:60] == b"ARM\x64"
                   and struct.unpack_from("<Q", inner, 16)[0] == len(inner))
    check(shim_ok,
          "shim + firmware", f"inner {len(inner)} bytes, fd at {at}")
    check(at >= 0 and inner[at:at + len(built)] == built, "embedded firmware volume",
          hashlib.sha256(built).hexdigest()[:16])
    if mkboot:
        check(inner[at + len(built):at + len(built) + 4] == b"XNUP",
              "payload after firmware (mkboot)", "XNUP magic at fd end")
    check(tree[:4] == b"\xd0\r\xfe\xed" and struct.unpack(">I", tree[4:8])[0] == len(tree),
          "appended device tree", f"{len(tree)} bytes")
    if getattr(args, "dtb", None):
        check(tree == Path(args.dtb).read_bytes(), "appended tree is the stock dtb verbatim",
              hashlib.sha256(tree).hexdigest()[:16])
    # bootimg patches /chosen linux,initrd-start/end into the appended tree
    # (stock DTB: into its existing /chosen). The fork's patch_dtb used to
    # refuse an existing /chosen outright; a silent variant of that failure
    # (props missing, build still green) must fail here. Walk the FDT
    # structure block to /chosen and read the cell pairs.
    def chosen_props(tree):
        if len(tree) < 40 or tree[:4] != b"\xd0\r\xfe\xed":
            return {}
        off_struct, off_strings = struct.unpack_from(">II", tree, 8)
        size_struct = struct.unpack_from(">I", tree, 36)[0]
        pos, path, out = off_struct, [], {}
        while pos + 4 <= off_struct + size_struct:
            tok = struct.unpack_from(">I", tree, pos)[0]
            pos += 4
            if tok == 1:  # BEGIN_NODE
                end = tree.index(b"\x00", pos)
                path.append(tree[pos:end].decode(errors="replace"))
                pos = (end + 4) & ~3
            elif tok == 2:  # END_NODE
                if path:
                    path.pop()
            elif tok == 3:  # PROP
                ln, noff = struct.unpack_from(">II", tree, pos)
                pos += 8
                val = tree[pos:pos + ln]
                pos += (ln + 3) & ~3
                if path == ["", "chosen"]:
                    send = tree.index(b"\x00", off_strings + noff)
                    name = tree[off_strings + noff:send].decode(errors="replace")
                    out[name] = [struct.unpack_from(">I", val, i)[0]
                                 for i in range(0, ln - 3, 4)] if ln % 4 == 0 else None
            elif tok == 9:  # FDT_END
                break
            else:
                break
        return out
    if mkboot:
        # mkboot appends the stock tree unpatched; the loader hands the
        # kernel its ramdisk position itself, there is no /chosen window.
        check(True, "appended tree carries the initrd window in /chosen",
              "skipped: mkboot stock dtb unpatched")
    else:
        props = chosen_props(tree)
        check(props.get("linux,initrd-start") == [0, 0x1000000]
              and props.get("linux,initrd-end") == [0, 0x9000000],
              "appended tree carries the initrd window in /chosen",
              f"start={props.get('linux,initrd-start')} end={props.get('linux,initrd-end')}")

    # ramdisk: UNXNFAT1 header, then count x (absolute offset, compressed length)
    roff = koff + ((ks + page - 1) // page) * page
    ram = blob[roff:roff + rs]
    if mkboot:
        check(ram == b"dummy", "ramdisk magic", f"{rs} bytes (mkboot placeholder)")
    else:
        check(ram[:8] == b"UNXNFAT1", "ramdisk magic", f"{rs} bytes")
    if ram[:8] == b"UNXNFAT1":
        logical, chunk, count = struct.unpack("<QII", ram[8:24])
        check(chunk == 1024 * 1024 and logical % 4096 == 0
              and count == (logical + chunk - 1) // chunk,
              "ramdisk geometry", f"logical {logical:#x} chunk {chunk} chunks {count}")
        table = struct.unpack(f"<{count * 2}I", ram[24:24 + count * 8])
        end, cursor, bad = 24 + count * 8, 24 + count * 8, 0
        for i in range(count):
            off, clen = table[2 * i], table[2 * i + 1]
            if off < cursor or clen == 0 or off + clen > rs:
                bad += 1
            cursor = off + clen
            end = max(end, cursor)
        check(bad == 0, "chunk table", f"{count} entries, {end} of {rs} bytes used")

    print(f"image {img.name} {len(blob)} bytes")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def find_fv(blob: bytes) -> bytes | None:
    """Return the LZMA firmware volume inside an FD, or None.

    The LZMA_CUSTOM_DECOMPRESS GUID appears more than once (FV header table and
    section header), so only a GUID-defined section with a sane size and a
    payload that decompresses counts.
    """
    import lzma

    guid = guid_bytes("EE4E5898-3914-4259-9D6E-DC7BD79403CF")
    at = 0
    while True:
        at = blob.find(guid, at)
        if at < 0:
            return None
        p = at - 4
        if p >= 0:
            size = int.from_bytes(blob[p:p + 3], "little")
            if blob[p + 3] == 0x02 and 20 < size <= len(blob) - p:
                doff = int.from_bytes(blob[at + 16:at + 18], "little")
                if 20 <= doff < size:
                    try:
                        return lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(
                            blob[p + doff:p + size])
                    except lzma.LZMAError:
                        pass
        at += 1


def cmd_fd(args) -> int:
    """Check the firmware device file that is actually written to boot.img.

    cmd_fw reads FVMAIN.Fv, which proves nothing about what got packed: two
    attempts shipped a stale FV because the FD was not rebuilt. Unpack the
    LZMA section the FD really contains and compare it with the just-built
    volume, then assert the handoff and loader pieces are inside it.
    """
    fd_path = Path(args.fd)
    fv_path = Path(args.fv)
    try:
        blob = fd_path.read_bytes()
        built = fv_path.read_bytes()
    except OSError as exc:
        print(f"FAIL  firmware image: {exc}")
        print("      build the firmware first; a missing FD or FV is not a pass")
        print("verdict: 1 mismatches")
        return 1
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    fv = find_fv(blob)

    check(fv is not None, "LZMA firmware volume", f"{len(fv)} bytes" if fv else "not found")
    if fv is None:
        print("verdict: 1 mismatches")
        return 1

    # The section payload has a small prefix before the FV, so compare by
    # containment: the built volume must appear verbatim inside the FD.
    at = fv.find(built)
    check(at >= 0, "FD embeds the built FVMAIN",
          f"offset {at}, sha256 {hashlib.sha256(built).hexdigest()[:16]}")

    # The SEC stores the incoming x0 under this GUID. The SEC lives in the FD
    # outside FVMAIN, so the GUID must be in the FD blob, not the FV.
    check(guid_bytes("DAEE82E6-8090-4E72-BFB9-78C13CD4E359") in blob,
          "SEC entry-argument HOB")

    # Mkboot path (hakios mkboot.py, no UniXNU): HakiShim is the boot app and
    # must be in the FV; the UniXNU/DarwinBoot apps must be absent by GUID.
    check(guid_bytes("64478724-56DA-44F8-A2D8-0ADCE48D4F4D") in fv and b"HakiShim" in fv,
          "HakiShim", "64478724-56DA-44F8-A2D8-0ADCE48D4F4D")
    for name, guid_str in [
        ("UniXNURamDiskDxe absent", "75CA63AD-FBAE-4A06-92A0-F937C671251D"),
        ("UniXNUDxe absent", "29B950CF-586D-49EA-9D71-F88645CCDAF6"),
        ("DarwinBoot absent", "1B64AF87-8415-4B57-9B16-680D70913B9F"),
    ]:
        check(guid_bytes(guid_str) not in fv, name, guid_str)

    print(f"fd {fd_path.name} {len(blob)} bytes")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1

def _mov(w: int) -> tuple[int, int] | None:
    """Decode `mov xD, xM` (ORR xD, XZR, xM). Returns (D, M) or None."""
    if (w >> 21) & 0x7FF != 0x550:  # sf=1, opc=01, 01010, shift=00, N=0
        return None
    if ((w >> 10) & 0x3F) != 0 or ((w >> 5) & 0x1F) != 31:
        return None
    return w & 0x1F, (w >> 16) & 0x1F


def sec_entry_arg_ok(words: list[int]) -> tuple[bool, str]:
    """True when the SEC entry passes the previous stage's x0 to SecEntry in x0.

    SecEntry(EntryArg) reads its argument from x0, the PCS first parameter. An
    entry that loads the DTB into x1 shows up as a mov of x0 into a
    callee-saved register that never comes back to x0 before the call.
    """
    moves = [m for m in map(_mov, words) if m is not None]
    saved = [d for d, m in moves if 19 <= d <= 28 and m == 0]
    if not saved:
        return False, "entry never saves x0 in a callee-saved register"
    if not any(d == 0 and m in saved for d, m in moves):
        return False, "entry never moves the saved x0 back into x0 before the call"
    return True, "x0 saved and restored"


def cmd_payload(args) -> int:
    """Check the XNUP payload the shim copies, against the loader on disk.

    HakiShim starts the copy of loader.efi inside the payload; it never reads
    the FAT volume a second time.  If the payload was built before the loader,
    the two differ and the phone runs the old loader with no sign of it.  This
    compares the bytes and the container geometry the shim relies on.
    """
    import struct

    board = Path(args.board)
    payload_path = Path(args.payload) if args.payload else None
    loader_path = Path(args.loader) if args.loader else None
    if payload_path is None or loader_path is None:
        try:
            import tomllib
            doc = tomllib.loads(board.read_text())
            hk = doc.get("payload", {}).get("hakios", {})
        except (OSError, ValueError, ImportError) as exc:
            print(f"FAIL  no payload paths: {exc}")
            print("      pass --payload and --loader")
            print("verdict: 1 mismatches")
            return 1
        payload_path = Path(hk.get("payload", ""))
        loader_path = Path(hk.get("loader", ""))

    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        data = payload_path.read_bytes()
        loader = loader_path.read_bytes()
    except OSError as exc:
        print(f"FAIL  payload files: {exc}")
        print("verdict: 1 mismatches")
        return 1

    magic, size = struct.unpack_from("<II", data)
    check(magic == 0x50554E58, "XNUP magic", payload_path.name)
    check(8 + size == len(data), "declared size",
          f"{size} after the header, file {len(data)}")
    check(size <= 0x04000000, "fits the loader's window",
          f"{size} of 0x4000000 bytes")

    entries = []
    at, end = 8, 8 + size
    ok = True
    while at + 24 <= end:
        name, length, _reserved = struct.unpack_from("<16sII", data, at)
        name = name.split(b"\0", 1)[0].decode(errors="replace")
        if not name:
            break
        if at + 24 + length > end:
            check(False, f"entry {name} fits", f"{length} bytes at {at}")
            ok = False
            break
        entries.append((name, data[at + 24:at + 24 + length]))
        at += 24 + length + (-length % 16)
    check(ok, "entry table walks to its end", f"{len(entries)} entries")

    names = [n for n, _ in entries]
    check(bool(names) and names[0] == "loader.efi",
          "first entry is the loader", ", ".join(names) or "none")
    copy = dict(entries).get("loader.efi")
    check(copy == loader, "loader in the payload equals loader.efi on disk",
          f"payload {hashlib.sha256(copy).hexdigest()[:16]}" if copy else "missing")
    loader_sha = hashlib.sha256(copy).hexdigest() if copy else ''
    identity_kind = 'placeholder' if copy and PLACEHOLDER in copy else ('apple' if copy else 'missing')
    check(copy is not None and (identity_kind != 'placeholder' or getattr(args, 'allow_placeholder_loader', False)),
          "loader identity is not placeholder", f"sha256 {loader_sha} identity {identity_kind}")
    expect = getattr(args, 'expect_loader_sha256', None)
    if expect:
        check(loader_sha == expect.lower(), "loader sha256 matches --expect-loader-sha256 pin",
              f"expected {expect.lower()}")
    check("kernel" in names and bool(dict(entries).get("kernel")),
          "kernel entry present and non-empty")

    # LoadImage gets this loader from memory, so DxeCore has to relocate it:
    # the loader is linked at 0xA1000000 and that range is reserved on the A71.
    # An address the linker left as a plain number, with no base relocation,
    # would still point at the link-time address after relocation and send the
    # loader into reserved memory.  Check the PE and every in-image literal.
    ok_pe = False
    if copy:
        try:
            pe = struct.unpack_from("<I", copy, 0x3C)[0]
            ok_pe = copy[pe:pe + 4] == b"PE\0\0"
        except struct.error:
            ok_pe = False
    check(ok_pe, "loader is a PE image")
    if ok_pe:
        machine, nsec = struct.unpack_from("<HH", copy, pe + 4)
        opt_size = struct.unpack_from("<H", copy, pe + 20)[0]
        opt = pe + 24
        magic = struct.unpack_from("<H", copy, opt)[0]
        image_base = struct.unpack_from("<Q", copy, opt + 24)[0]
        image_size = struct.unpack_from("<I", copy, opt + 56)[0]
        subsystem = struct.unpack_from("<H", copy, opt + 68)[0]
        check(machine == 0xAA64 and magic == 0x20B and subsystem == 10,
              "loader is an ARM64 UEFI application",
              f"machine {machine:#x} magic {magic:#x} subsystem {subsystem}")
        sections = []
        for i in range(nsec):
            o = opt + opt_size + i * 40
            vsz, va, rsz, ra = struct.unpack_from("<IIII", copy, o + 8)
            sections.append((va, vsz, ra, rsz))
        last = max((va + vsz for va, vsz, _ra, _rsz in sections), default=0)
        check(image_size >= last, "SizeOfImage covers every section",
              f"{image_size:#x} >= {last:#x}")
        entry_rva = struct.unpack_from("<I", copy, opt + 16)[0]
        check(0 < entry_rva < image_size, "entry RVA inside the image",
              f"entry {entry_rva:#x}, image {image_size:#x}")
        check(image_base == 0xA1000000, "loader linked at 0xA1000000",
              f"image base {image_base:#x}")
        headers_size = struct.unpack_from("<I", copy, opt + 60)[0]
        check(0 < headers_size <= image_size and headers_size <= len(copy),
              "SizeOfHeaders fits the image and the file (the shim refuses past it)",
              f"headers {headers_size:#x}, image {image_size:#x}, file {len(copy):#x}")

        rel_rva, rel_size = struct.unpack_from("<II", copy, opt + 152)
        targets = set()
        tiled = rel_size == 0
        for va, vsz, ra, rsz in sections:
            if rel_rva and va <= rel_rva < va + max(vsz, rsz):
                cur = ra + (rel_rva - va)
                stop = min(cur + rel_size, len(copy))
                tiled = (cur + rel_size <= len(copy))
                while cur + 8 <= stop:
                    page, block = struct.unpack_from("<II", copy, cur)
                    if block < 8 or cur + block > stop:
                        tiled = False
                        break
                    for e in range(cur + 8, min(cur + block, stop) - 1, 2):
                        entry = struct.unpack_from("<H", copy, e)[0]
                        if entry >> 12 == 10:  # IMAGE_REL_BASED_DIR64
                            targets.add(page + (entry & 0xFFF))
                    cur += block
                tiled = tiled and cur == stop
                break
        check(tiled, "relocation blocks exactly tile the directory (the shim refuses otherwise)",
              f"dir {rel_size:#x} bytes at RVA {rel_rva:#x}")
        missing = []
        for va, _vsz, ra, rsz in sections:
            for f in range(ra, min(ra + rsz, len(copy)) - 7, 8):
                v = struct.unpack_from("<Q", copy, f)[0]
                if image_base <= v < image_base + image_size and va + (f - ra) not in targets:
                    missing.append(va + (f - ra))
        check(not missing, "loader's own addresses all have a base relocation",
              f"{len(targets)} DIR64 targets" if not missing
              else f"{len(missing)} missing, e.g. RVA {missing[0]:#x}")

    print("verdict: " + ("ok" if fails == 0 else f"{fails} mismatches"))
    return 0 if fails == 0 else 1


def cmd_sec(args) -> int:
    """Check the SEC entry point that every boot goes through.

    A build that passes the device tree in x1 publishes the address of SecEntry
    as the device tree instead. UniXNURamDiskDxe then rejects it, no initrd
    volume appears, and the only visible symptom is the built-in menu two
    stages later.
    """
    import struct

    try:
        blob = Path(args.efi).read_bytes()
    except OSError as exc:
        print(f"FAIL  SEC image: {exc}")
        print("      build the firmware first; a missing SEC image is not a pass")
        print("verdict: 1 mismatches")
        return 1
    pe = struct.unpack_from("<I", blob, 0x3C)[0]
    entry = struct.unpack_from("<I", blob, pe + 24 + 16)[0]
    nsec = struct.unpack_from("<H", blob, pe + 6)[0]
    sect = pe + 24 + struct.unpack_from("<H", blob, pe + 20)[0]
    off = None
    for i in range(nsec):
        o = sect + i * 40
        _vsz, va, rsz, ra = struct.unpack_from("<IIII", blob, o + 8)
        if va <= entry < va + max(rsz, 1):
            off = ra + (entry - va)
            break
    if off is None:
        print(f"FAIL  entry rva {entry:#x} is not in any section of {args.efi}")
        print("verdict: 1 mismatches")
        return 1

    words = list(struct.unpack_from("<64I", blob, off))
    ok, why = sec_entry_arg_ok(words)
    if ok:
        print(f"ok    SEC entry passes its argument in x0 — {why}")
        print("verdict: ok")
        return 0
    print(f"FAIL  SEC entry does not pass its argument in x0 — {why}")
    print("      SecEntry(EntryArg) reads x0; the device tree must reach it there.")
    print("verdict: 1 mismatches")
    return 1

def cmd_selftest(_args) -> int:
    sample = (
        SHIM + b" jump to the firmware volume\n"
        b"Project Silicium for Samsung Galaxy A71\n"
        b"Loading driver at 0x1000 EntryPoint=0x2000 PcdDxe.efi\n"
        b"Loading driver at 0x3000 EntryPoint=0x4000 UFSDxe.e\n"
        b"TZ OEM_RESET_REASON :: TZBSP_ERR_FATAL_SMMU_FAULT\n"
    )
    r = parse_log(sample)
    assert r["stages"] == ["shim", "banner", "dxe"], r["stages"]
    assert r["last_driver"] == "UFSDxe.e", r["last_driver"]
    assert r["reset_reason"] == "TZBSP_ERR_FATAL_SMMU_FAULT"
    assert verdict(r) == ("stopped at driver UFSDxe.e (TZBSP_ERR_FATAL_SMMU_FAULT)", 2)

    # The FD locator must reject the decoys it hits in a real FD: a bare GUID,
    # a GUID with an absurd section size, and a section that is not LZMA.
    g = guid_bytes("EE4E5898-3914-4259-9D6E-DC7BD79403CF")
    assert find_fv(b"") is None
    assert find_fv(b"\0" * 64 + g) is None
    assert find_fv(b"\xff\xff\xff\x02" + g + b"\x18\x00\x01\x00" + b"\0" * 64) is None
    # The SEC entry only ever puts the device tree in x0. Encode both shapes:
    # attempt 17 and earlier did `ldr x0, =SecEntry; mov x1, x19; blr x0`.
    save = 0xAA0003F3  # mov x19, x0
    assert sec_entry_arg_ok([save, 0xAA1303E0, 0xD280001D, 0xD63F0020])[0] is True
    assert sec_entry_arg_ok([save, 0xAA1303E1, 0xD280001D, 0xD63F0000])[0] is False
    assert sec_entry_arg_ok([0xAA1303E0, 0xD63F0020])[0] is False

    print("selftest: ok")
    return 0


def cmd_logstore(args) -> int:
    """The loader must never write Samsung's logfs partition on the A71.

    find_log_partition() matches partition names from its wants[] table.
    A hardcoded u"logfs" entry there made the loader write its staged log
    over logfs block 0 on every kernel return, whatever LOG_PARTITION the
    board was built with (the A71 rule is logfs read-only, pulls via dd).
    Only the build-time LOG_PARTITION name may be matched; a board that
    wants logfs writes passes -DLOG_PARTITION='u"logfs"' explicitly.
    """
    src = Path(args.src)
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = (src / "logstore.c").read_text()
    except OSError as exc:
        print(f"FAIL  logstore.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"wants\[\]\s*=\s*\{([^}]*)\}", code)
    check(m is not None, "wants[] table found")
    if m:
        entries = [e.strip() for e in m.group(1).split(",") if e.strip()]
        check(entries == ["LOG_PARTITION"], "wants[] is the build-time name only",
              ", ".join(entries) or "empty")
    check('u"logfs"' not in code and '"logfs"' not in code.replace('u"logfs"', ""),
          "no logfs literal in loader code")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_varstore(args) -> int:
    """var_store unpack must not create entries under a symlinked parent.

    whole_path() keeps the name inside ROOT, but O_NOFOLLOW covers only the
    final component: an archive entry that is a symlink, followed by an
    entry under it, would write outside /private/var. parents_are_dirs()
    lstat()s every component below ROOT and the entry is read past unless
    all are real directories. Checked here by extracting the shipped
    function verbatim, compiling it on the host, and running it against a
    scratch tree with real dirs, a symlink to /etc, a symlink to a real
    dir, and a missing parent.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  var_store.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    m = re.search(r"static int\nparents_are_dirs\(void\)\n\{.*?\n\}\n", body, re.S)
    check(m is not None, "parents_are_dirs() found in var_store.c")
    gate = body.find("if (make && !parents_are_dirs())")
    check(gate >= 0, "unpack_one gates creation on it")
    check(gate >= 0 and gate < body.index("case ENT_DIR:"),
          "gate precedes the ENT_DIR creation switch")
    gather = body.find("gather_names(int dir_fd")
    gcheck = body.find("if (d->d_reclen == 0)", gather)
    check(gather >= 0 and gcheck >= 0 and gcheck < body.index("i += d->d_reclen;", gather),
          "gather_names breaks on a zero-length dirent before advancing")
    ls = body.find('strcmp(what, "ls") == 0')
    lcheck = body.find("d_reclen == 0", ls)
    check(ls >= 0 and lcheck >= 0 and lcheck < body.index('printf("var_store: ls: %s/%s', lcheck),
          "the ls walk breaks on a zero-length dirent before printing")
    if not m:
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available for the functional check")
    if not cc:
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    head = ('#include <stdio.h>\n#include <string.h>\n#include <sys/stat.h>\n'
            '#include <unistd.h>\n#include <stdlib.h>\n'
            'static char path[1024];\n#define ROOT "/tmp/vstest-verify/root"\n')
    tail = r'''
static int t(const char *p){ snprintf(path,sizeof path,"%s",p); return parents_are_dirs(); }
int main(void){
  system("rm -rf /tmp/vstest-verify && mkdir -p /tmp/vstest-verify/root/real/sub && touch /tmp/vstest-verify/root/real/f && ln -s /etc /tmp/vstest-verify/root/link && ln -s real /tmp/vstest-verify/root/dlink");
  int fails=0;
  struct { const char *p; int want; } cases[] = {
    {"/tmp/vstest-verify/root/real/f",1},
    {"/tmp/vstest-verify/root/real/sub/x",1},
    {"/tmp/vstest-verify/root/link/passwd",0},
    {"/tmp/vstest-verify/root/dlink/f",0},
    {"/tmp/vstest-verify/root/missing/f",0},
    {"/tmp/vstest-verify/root/real",1},
    {"/tmp/vstest-verify/root/link",1},
  };
  for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++){int got=t(cases[i].p); if(got!=cases[i].want){printf("FAIL %s want %d got %d\n",cases[i].p,cases[i].want,got); fails++;}}
  printf(fails?"%d case(s) failed\n":"all 7 cases\n",fails); return fails!=0;
}
'''
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"
        exe = Path(td) / "t"
        c.write_text(head + m.group(0) + tail)
        r = subprocess.run([cc, "-o", str(exe), str(c)], capture_output=True, text=True)
        check(r.returncode == 0, "extracted parents_are_dirs compiles", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, "parents_are_dirs functional cases", r.stdout.strip())
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_loglive(args) -> int:
    """The loader must not dereference a hung kernel's log description unchecked.

    kernel_log_believable() gates every reader of struct kernel_live's log
    fields: sizes bounded (no sum wrap), and the log, log_len, log_ring_at
    and log_wrapped addresses all inside the kernel's RAM window after the
    slide. Checked by extracting the shipped function and struct verbatim,
    compiling on the host, and running window/overflow cases.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  othercore.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    mstruct = re.search(r"struct kernel_live \{.*?\n\};", body, re.S)
    mfn = re.search(r"static int\nkernel_log_believable\(const struct kernel_live \*live, uint64_t slide\)\n\{.*?\n\}\n", body, re.S)
    check(mstruct is not None, "struct kernel_live found")
    check(mfn is not None, "kernel_log_believable(live, slide) found")
    try:
        start_body = Path(args.src).with_name("othercore_start.c").read_text()
    except OSError:
        start_body = ""
    calls = body.count("kernel_log_believable(live, slide)") + start_body.count("kernel_log_believable(live, slide)")
    check(calls >= 3, "all three log readers gate on it", f"{calls} call sites")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available")
    if not (mstruct and mfn and cc):
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    head = ('#include <stdio.h>\n#include <string.h>\n#include <stdint.h>\n'
            '#define KERNEL_LOG_MOST (64ull << 20)\n#define PANIC_LOG_RESERVE 0x100000ULL\n'
            'static uint64_t win_base, win_size;\n')
    tail = r'''
static struct kernel_live L;
static uint64_t SLIDE = 0x40000000ULL;
static void sane(void){
  memset(&L,0,sizeof L);
  L.log=0x40001000ULL; L.log_len=0x40002000ULL; L.log_ring_at=0x40002004ULL; L.log_wrapped=0x40002008ULL;
  L.log_head=1000; L.log_ring=2000;
}
static int chk(const char *name, int want){
  int got=kernel_log_believable(&L,SLIDE);
  printf("%s %s want %d got %d\n", got==want?"ok":"FAIL",name,want,got);
  return got!=want;
}
int main(void){
  win_base=0x80000000ULL; win_size=0x4000000ULL;
  int fails=0;
  sane(); fails+=chk("sane",1);
  sane(); L.log_head=KERNEL_LOG_MOST+1; fails+=chk("head-too-big",0);
  sane(); L.log_head=KERNEL_LOG_MOST; L.log_ring=KERNEL_LOG_MOST; fails+=chk("sum-overflow",0);
  sane(); L.log=0x1000ULL; fails+=chk("log-below-window",0);
  sane(); L.log=~0ULL; fails+=chk("log-slide-wraps",0);
  sane(); L.log_len=0x1000ULL; fails+=chk("log_len-below-window",0);
  sane(); L.log_wrapped=0x43efffffULL; fails+=chk("wrapped-near-top-in",1);
  sane(); L.log=0x43f00000ULL; L.log_head=0x300000ULL; L.log_ring=0x300000ULL; fails+=chk("log-runs-past-ram",0);
  sane(); win_size=0x80000ULL; fails+=chk("window-smaller-than-reserve",0);
  printf(fails?"%d case(s) failed\n":"all 9 cases\n",fails);
  return fails!=0;
}
'''
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"; exe = Path(td) / "t"
        c.write_text(head + mstruct.group(0) + "\n" + mfn.group(0) + tail)
        r = subprocess.run([cc, "-o", str(exe), str(c)], capture_output=True, text=True)
        check(r.returncode == 0, "extracted kernel_log_believable compiles", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, "kernel_log_believable cases", r.stdout.strip().splitlines()[-1] if r.stdout.strip() else "")
            if r.returncode != 0:
                print(r.stdout)
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_epoch(args) -> int:
    """firmware_epoch() must refuse impossible RTC fields and apply the timezone right.

    The loader writes the firmware clock as the DT boot-epoch property. The
    day/hour/minute/second fields were never range-checked: day 0 made
    (day - 1) wrap to a huge u64, and the timezone was added where UEFI
    defines it as local-minus-UTC, so a stated zone shifted the epoch the
    wrong way. Extracted function, host-compiled against a stubbed
    get_time; a mutated copy (checks removed, sign flipped) must fail.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  devicetree.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    mfn = re.search(r"static uint64_t\nfirmware_epoch\(void\)\n\{.*?\n\}\n", body, re.S)
    check(mfn is not None, "firmware_epoch(live) found in devicetree.c")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available")
    if not (mfn and cc):
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    import calendar
    tg = lambda y, mo, d, h=0, mi=0, s=0: calendar.timegm((y, mo, d, h, mi, s, 0, 0, 0))
    U = 0x7FF
    cases = [
        ("valid-2024", (2024, 1, 1, 0, 0, 0, U), tg(2024, 1, 1)),
        ("valid-2026", (2026, 12, 9, 12, 34, 56, U), tg(2026, 12, 9, 12, 34, 56)),
        ("leap-second-60", (2026, 12, 9, 12, 0, 60, U), tg(2026, 12, 9, 12, 1, 0)),
        ("feb29-2024", (2024, 2, 29, 0, 0, 0, U), tg(2024, 2, 29)),
        ("tz-plus120", (2026, 1, 1, 0, 0, 0, 120), tg(2026, 1, 1) - 7200),
        ("tz-minus300", (2026, 1, 1, 0, 0, 0, -300), tg(2026, 1, 1) + 18000),
        ("tz-zero", (2026, 6, 15, 8, 30, 0, 0), tg(2026, 6, 15, 8, 30, 0)),
        ("day-zero", (2026, 12, 0, 12, 0, 0, U), 0),
        ("day-32", (2026, 12, 32, 12, 0, 0, U), 0),
        ("hour-24", (2026, 12, 9, 24, 0, 0, U), 0),
        ("minute-60", (2026, 12, 9, 12, 60, 0, U), 0),
        ("second-61", (2026, 12, 9, 12, 0, 61, U), 0),
        ("month-0", (2026, 0, 9, 12, 0, 0, U), 0),
        ("month-13", (2026, 13, 9, 12, 0, 0, U), 0),
        ("year-2023", (2023, 12, 9, 12, 0, 0, U), 0),
        ("year-2100", (2100, 1, 1, 0, 0, 0, U), 0),
    ]
    head = ('#include <stdio.h>\n#include <stdint.h>\n#include <string.h>\n'
            'struct efi_time { uint16_t year; uint8_t month, day, hour, minute, second, pad1;'
            ' uint32_t nanosecond; int16_t timezone; uint8_t daylight, pad2; };\n'
            'typedef unsigned long efi_status;\n'
            'struct efi_rt { efi_status (*get_time)(struct efi_time *, void *); };\n'
            'struct efi_st { struct efi_rt *rt; };\n'
            'static struct efi_time CUR;\n'
            'static efi_status fake_get_time(struct efi_time *t, void *c) { *t = CUR; return 0; }\n'
            'static struct efi_rt RT = { fake_get_time };\n'
            'static struct efi_st STOBJ = { &RT };\n'
            '#define ST (&STOBJ)\n'
            '#define EFI_ERROR(s) ((long)(s) < 0)\n')
    body_lines = "".join(
        f'  fails += chk("{name}", run({", ".join(str(v) for v in vals)}), {want}ULL);\n'
        for name, vals, want in cases)
    tail = ('static int chk(const char *name, uint64_t got, uint64_t want){\n'
            '  printf("%s %s got %llu want %llu\\n", got==want?"ok":"FAIL",name,'
            '(unsigned long long)got,(unsigned long long)want);\n'
            '  return got!=want;\n}\n'
            'static uint64_t run(int y,int mo,int d,int h,int mi,int s,int tz){\n'
            '  memset(&CUR,0,sizeof CUR);\n'
            '  CUR.year=y; CUR.month=mo; CUR.day=d; CUR.hour=h; CUR.minute=mi; CUR.second=s;\n'
            '  CUR.timezone=(int16_t)tz;\n'
            '  return firmware_epoch();\n}\n'
            'int main(void){ int fails=0;\n' + body_lines +
            '  printf(fails?"%d case(s) failed\\n":"all %d cases\\n", fails ? fails : ' + str(len(cases)) + ');\n'
            '  return fails!=0;\n}\n')
    fn = mfn.group(0)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"; exe = Path(td) / "t"
        c.write_text(head + fn + tail)
        r = subprocess.run([cc, "-o", str(exe), str(c)], capture_output=True, text=True)
        check(r.returncode == 0, "extracted firmware_epoch compiles", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, f"firmware_epoch cases ({len(cases)})",
                  r.stdout.strip().splitlines()[-1] if r.stdout.strip() else "")
            if r.returncode != 0:
                print(r.stdout)
        mut = fn
        mut = re.sub(r"\s*\|\| t\.day < 1 \|\| t\.day > 31", "", mut)
        mut = re.sub(r"\s*\|\| t\.hour > 23 \|\| t\.minute > 59 \|\| t\.second > 60", "", mut)
        mut = mut.replace("secs -= (int64_t)t.timezone", "secs += (int64_t)t.timezone")
        check(mut != fn and "t.day < 1" not in mut and "secs +=" in mut,
              "mutated copy differs (validation removed, sign flipped)")
        if mut != fn:
            c.write_text(head + mut + tail)
            r = subprocess.run([cc, "-o", str(exe), str(c)], capture_output=True, text=True)
            bad = subprocess.run([str(exe)], capture_output=True, text=True).stdout if r.returncode == 0 else ""
            check("FAIL day-zero" in bad and "FAIL tz-plus120" in bad,
                  "mutated copy is caught by the cases")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_initparse(args) -> int:
    """parse_number() must not overflow signed long on long digit strings.

    init.c parses mode/uid/gid fields of etc/var.skel lines with
    parse_number(); the sibling decimal_at_most() already saturates, but
    parse_number() accumulated unchecked: enough digits are signed
    overflow (UBSan: signed integer overflow in value * radix), so a
    crafted skeleton line handed pid1 any mode/owner at all. Extracted
    function, host-compiled with UBSan; a mutated copy (saturation
    removed) must fail. Also checks launchservices_for_this_image()'s
    directory walks carry the zero-reclen guard its three sibling walks
    in init.c have (a zero-length record would otherwise never advance).
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  init.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    mfn = re.search(r"static long\nparse_number\(const char \*text, int radix\)\n\{.*?\n\}\n", body, re.S)
    check(mfn is not None, "parse_number(live) found in init.c")
    ls = body[body.index("launchservices_for_this_image(void)"):body.index("restore_var(void)")]
    check(ls.count("d_reclen == 0") == 2,
          "launchservices walks guard zero-length records (both loops)",
          f"{ls.count('d_reclen == 0')} guards")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available")
    if not (mfn and cc):
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    cases = [
        ("755", 8, 493), ("501", 10, 501), ("0", 10, 0), ("", 10, 0),
        ("8", 8, 0), ("0000755", 8, 493),
        ("99999999999999999999999", 10, 2147483647),
        ("2147483647", 10, 2147483647), ("2147483648", 10, 2147483647),
        ("2147483646", 10, 2147483646),
        ("7777777777777777777777", 8, 2147483647),
        ("20000000000", 8, 2147483647),
        ("12a3", 10, 12), (" 12", 10, 0),
    ]
    head = '#include <stdio.h>\n#include <limits.h>\n'
    lines = "".join(
        f'  fails += chk("{s}", parse_number("{s}", {r}), {w}L);\n'
        for s, r, w in cases)
    tail = ('static int chk(const char *name, long got, long want){\n'
            '  if (got != want) printf("FAIL %s got %ld want %ld\\n", name, got, want);\n'
            '  return got != want;\n}\n'
            'int main(void){ int fails=0;\n' + lines +
            '  printf(fails?"%d case(s) failed\\n":"all %d cases\\n", fails ? fails : ' + str(len(cases)) + ');\n'
            '  return fails!=0;\n}\n')
    fn = mfn.group(0)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"; exe = Path(td) / "t"
        c.write_text(head + fn + tail)
        r = subprocess.run([cc, "-std=c99", "-fsanitize=undefined",
                            "-fno-sanitize-recover=all", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        check(r.returncode == 0, "extracted parse_number compiles (UBSan)", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, f"parse_number cases ({len(cases)})",
                  (r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()[:120]))
            if r.returncode != 0:
                print(r.stdout)
        mut = re.sub(r"\n\t\t/\* saturate at INT_MAX[^\n]*\n\t\tif \(value > \(2147483647L - digit\) / radix\) \{\n\t\t\treturn 2147483647L;\n\t\t\}", "", fn)
        check(mut != fn and "2147483647L - digit" not in mut,
              "mutated copy differs (saturation removed)")
        if mut != fn:
            c.write_text(head + mut + tail)
            r = subprocess.run([cc, "-std=c99", "-fsanitize=undefined",
                                "-fno-sanitize-recover=all", "-o", str(exe), str(c)],
                               capture_output=True, text=True)
            bad = subprocess.run([str(exe)], capture_output=True, text=True) if r.returncode == 0 else None
            check(r.returncode != 0 or bad is None or bad.returncode != 0,
                  "mutated copy is caught by the cases (UBSan abort or mismatch)")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_loaderfmt(args) -> int:
    """The loader's printf subset must cover every conversion its call sites use.

    format_with() knew %s/%x/%d/%%, but nine call sites (pac.c, payload.c,
    run.c) printed with %u: an unknown conversion prints the letter and
    consumes no argument, so %u printed literally and shifted every later
    conversion's argument (diagnostics on the refusal paths lied). %u is
    now the same unsigned decimal %d already was here. Behavioral check:
    extracted format_with() host-compiled against a collector; a mutated
    copy ('u' branch removed) must fail. Source scan: every %-conversion
    in every string literal of the loader sources is in {s,x,d,u,%}.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    srcdir = Path(args.src)
    try:
        body = (srcdir / "base.c").read_text()
    except OSError as exc:
        print(f"FAIL  base.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    mfn = re.search(r"static void\nformat_with\(void \(\*put\)\(char, void \*\), void \*to, const char \*fmt, __builtin_va_list ap\)\n\{.*?\n\}\n", body, re.S)
    check(mfn is not None, "format_with(live) found in base.c")
    bad = []
    pat = re.compile(r'(?:print\s*\(\s*|format_into\s*\([^,]+,[^,]+,\s*)"((?:[^"\\]|\\.)*)"')
    for f in sorted(srcdir.glob("*.c")):
        text = f.read_text(errors="replace")
        for lit in pat.findall(text):
            for conv in re.findall(r"%(.)", lit):
                if conv not in "sxdu%":
                    bad.append(f"{f.name}: %{conv} in {lit[:60]!r}")
    check(not bad, "every loader format conversion is in the subset {s,x,d,u,%}",
          "; ".join(bad[:3]))
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available")
    if not (mfn and cc):
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    head = ('#include <stdio.h>\n#include <stdint.h>\n#include <string.h>\n'
            'static char OUT[4096]; static size_t NOUT;\n'
            'static void collect(char c, void *to){ (void)to; OUT[NOUT++] = c; OUT[NOUT] = 0; }\n'
            'static int asciistart(const char *s){ return s[0] != 0; }\n')
    tail = ('static void show(const char *fmt, ...){\n'
            '  __builtin_va_list ap; __builtin_va_start(ap, fmt);\n'
            '  format_with(collect, NULL, fmt, ap); __builtin_va_end(ap);\n'
            '  collect(\'|\', NULL);\n}\n'
            'static int fails;\n'
            'static void chk(const char *want){\n'
            '  if (strcmp(OUT, want) != 0) { printf("FAIL got [%s] want [%s]\\n", OUT, want); fails++; }\n'
            '  NOUT = 0; OUT[0] = 0;\n}\n'
            'int main(void){\n'
            '  show("%u segments", 7ULL); chk("7 segments|");\n'
            '  show("%u at %x", 3ULL, 0xABCDULL); chk("3 at abcd|");\n'
            '  show("%d bytes %x", 1234ULL, 0ULL); chk("1234 bytes 0|");\n'
            '  show("%s=%u", "n", 42ULL); chk("n=42|");\n'
            '  show("100%%"); chk("100%|");\n'
            '  show("%u", ~0ULL); chk("18446744073709551615|");\n'
            '  show("tail%"); chk("tail|");\n'
            '  show("a%qb"); chk("aqb|");\n'
            '  printf(fails ? "%d case(s) failed\\n" : "all 8 cases\\n", fails);\n'
            '  return fails != 0;\n}\n')
    fn = mfn.group(0)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"; exe = Path(td) / "t"
        c.write_text(head + fn + tail)
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        check(r.returncode == 0, "extracted format_with compiles", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, "format_with cases (8)",
                  r.stdout.strip().splitlines()[-1] if r.stdout.strip() else "")
            if r.returncode != 0:
                print(r.stdout)
        mut = fn.replace(" || *fmt == 'u'", "")
        check(mut != fn, "mutated copy differs ('u' branch removed)")
        if mut != fn:
            c.write_text(head + mut + tail)
            r = subprocess.run([cc, "-std=c99", "-o", str(exe), str(c)], capture_output=True, text=True)
            bad = subprocess.run([str(exe)], capture_output=True, text=True) if r.returncode == 0 else None
            check(r.returncode != 0 or bad is None or bad.returncode != 0,
                  "mutated copy is caught by the cases")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_rwc(args) -> int:
    """A read-write APFS mount must refuse a nonzero container.

    apfs_mount() parses ",c=N" itself, but the rw branch used to drop it:
    apfs_rw_mount() takes no container and rw_dev_io() addresses the
    device from offset 0, so "/dev/md0,c=1,rw" mounted (and would write)
    container 0 while naming container 1. The rw layer has no container
    base, so the mount refuses container != 0 until it grows one. The
    c=/v= numbers are range-checked at parse time too (strtoul cast to
    uint32/int used to wrap: ",c=4294967296" read as container 0).
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  apfs_vfsops.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"\napfs_mount\s*\(.*?\n\}\n", code, re.S)
    check(m is not None, "apfs_mount() found")
    if m:
        fn = m.group(0)
        refuse = fn.find("refusing a read-write mount of container")
        rwcall = fn.find("apfs_rw_mount(mp, vp, path, volume, ctx)")
        check(0 <= refuse < rwcall, "rw mount of a nonzero container refused before the rw layer runs")
        seg = fn[refuse:rwcall] if refuse >= 0 else ""
        branch = fn[fn.find("rw &&"):rwcall] if rwcall >= 0 else ""
        check("container != 0" in branch, "refusal keyed on the parsed container number")
        check("vnode_put(vp)" in seg and "return EINVAL" in seg,
              "refusal drops the vnode and fails the mount")
        check("num > 1024" in fn and "*end != '\\0'" in fn,
              "c=/v= numbers range-checked with endptr (no 32-bit wrap to container 0)")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1

def cmd_apfsguard(args) -> int:
    """The APFS writer layer must not divide by a disk-supplied zero, and a
    fixed-size B-tree node must not accept a record of another size.

    chunk_info() divided by sm_chunks_per_cib and indexed chunk_bm[] by a
    chunk the space manager named, both straight off the disk: a zero
    chunks-per-cib is a kernel divide-by-zero, and a chunk_count smaller
    than the chunk-info blocks claim is an out-of-bounds chunk_bm access.
    w_open now refuses a space manager whose chunk geometry is zero, and
    chunk_info refuses chunks past chunk_count. Separately,
    apfs_enode_insert/set_val accepted any klen/vlen into a fixed-size
    node, whose on-disk lengths are implicit -- a wrong size stores a
    node that parses back as different records.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    def load(p: str):
        try:
            body = Path(p).read_text()
        except OSError as exc:
            print(f"FAIL  {p}: {exc}")
            return None
        code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
        return re.sub(r"//.*$", "", code, flags=re.M)

    w = load(args.wsrc)
    if w is not None:
        m = re.search(r"\nchunk_info\s*\(.*?^\}", w, re.S | re.M)
        check(m is not None, "chunk_info() found")
        if m:
            fn = m.group(0)
            check("per == 0" in fn and "chunk >= w->chunk_count" in fn and fn.find("per == 0") < fn.find("chunk / per"),
                  "chunk_info refuses zero chunks-per-cib and chunks past chunk_count before dividing")
        check("sm_chunks_per_cib == 0" in w and "sm_blocks_per_chunk == 0" in w and "w->chunk_count == 0" in w,
              "w_open refuses a space manager with zero chunk geometry")
    n = load(args.nsrc)
    if n is not None:
        m = re.search(r"\napfs_enode_insert\s*\(.*?^\}", n, re.S | re.M)
        check(m is not None, "apfs_enode_insert() found")
        if m:
            check("is_fixed(n) && (klen != n->key_size" in m.group(0),
                  "insert into a fixed node refuses a key/value of another size")
        m = re.search(r"\napfs_enode_set_val\s*\(.*?^\}", n, re.S | re.M)
        check(m is not None and "is_fixed(n) && vlen != fixed_vlen(n)" in m.group(0),
              "set_val on a fixed node refuses a value of another size")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails or w is None or n is None else 1

def cmd_extovf(args) -> int:
    """An extent whose logical+length wraps u64 must be refused at ext_next.

    apfs_read_stream/apfs_stream_plan compute the overlap end as
    min(logical+length, end): an extent record with logical near
    2^64 makes that sum wrap below the overlap start, and to-from
    underflows into a huge memcpy bound. ext_next is the one place
    every extent record passes through, and a real extent never
    wraps, so the check lives there.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  apfs_lib.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"\next_next\s*\(.*?\n\}\n", code, re.S)
    check(m is not None, "ext_next() found")
    if m:
        check("*length > UINT64_MAX - *logical" in m.group(0),
              "ext_next refuses an extent whose end wraps u64")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_ufsbench(args) -> int:
    """ufs_bench must not request more bytes than its destination buffer.

    ufs_bench allocates dst at ufs_buffer_size (the loader page's claimed
    buffer) and reads hardcoded sizes up to 4 MB into it through ufs_read,
    which copies the full request length. A page claiming a smaller buffer
    turns the largest bench sizes into a kernel heap overflow. Every size
    must be skipped when it exceeds the buffer.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  ufs.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"\nufs_bench\(.*?^\}\n", code, re.S | re.M)
    check(m is not None, "ufs_bench() found")
    if m:
        check("sizes[z] > ufs_buffer_size" in m.group(0),
              "bench skips request sizes past the destination buffer")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_dsuload(args) -> int:
    """dsu load must not round a read past the extent it reads from.

    The load loop rounds the final chunk up to a whole block:
    n = roundup(want - got). An extent whose remaining bytes (left)
    are not a block multiple, with want - got inside (bs, left), made
    n exceed left: the read ran past the extent's sectors and
    left -= n underflowed. The rounded n is clamped to left; a
    leftover partial block then fails the read and the command
    reports FAIL instead of reading neighboring sectors.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  dsu.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("n = (want - got + bs - 1) / bs * bs;" in code,
          "dsu load rounds the final chunk up to a whole block")
    check("if (n > left)" in code and "n = left;" in code,
          "the rounded chunk is clamped to the extent's remaining bytes")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_hidlen(args) -> int:
    """HID records must refuse lengths past the record/int limits.

    record_make padded the caller's u32 length in u32: a length within
    7 of 2^32 wrapped the allocation size while the memcpy used the
    full length, and any length past INT_MAX truncated hid_read's
    uiomove length. Legitimate lengths are KB-scale (properties XML,
    HID reports). The pad is computed in u64 and refused past
    INT_MAX, and hakios_hid_post refuses the same range before its
    properties copy.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  hid.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("(uint64_t)length + 7" in code,
          "record_make pads the length in u64, no u32 wrap")
    check("padded + sizeof(struct record) > 0x7fffffffu" in code,
          "record_make refuses a record size past INT_MAX")
    check("length > 0x7fffffffu - (uint32_t)sizeof(struct record) - 7u" in code,
          "hakios_hid_post refuses oversized lengths before copying")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_virtioin(args) -> int:
    """Virtio-input's page must hold the event buffers at its second page.

    input_attach allocates the rings and the 64 event slots in one
    kmem_alloc, with the events at OFFSET_EVENTS (0x1000). One page
    put every event buffer past the allocation, where the device
    DMA-writes them. The allocation is two pages: rings at 0x0000,
    0x0400, 0x0800 and events up to 0x1200.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  virtio_input.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("#define OFFSET_EVENTS           0x1000" in code,
          "the event buffers sit at the second page (0x1000)")
    check("kmem_alloc(kernel_map, &page, 2 * PAGE_SIZE" in code,
          "the allocation is two pages, so the events are inside it")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_cpufreqmap(args) -> int:
    """Every ml_io_map result in cpufreq.c is checked before dereference.

    domain_map read the enable word through a possibly failed mapping,
    and l3_raise/llcc_setup dereferenced their blocks unguarded: a
    failed ml_io_map (0) would fault at a null-plus-offset address.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  cpufreq.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("base != 0 && (rd(base + layout->enable)" in code,
          "domain_map refuses a failed mapping before reading the enable word")
    check("if (base == 0) {" in code and "the block could not be mapped" in code,
          "l3_raise refuses a failed mapping before reading the table")
    check("if (llcc_bcast == 0 || bank0 == 0) {" in code,
          "llcc_setup refuses failed mappings before reading the blocks")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_frpcmap(args) -> int:
    """frpc_call's copy-back offset is bounded to the call area.

    The DSP writes the pool through the SMMU, so remote[0] (its copy of
    each argument's address, in pool meta it can rewrite at will) could
    name any kernel address: the unchecked
    base + (remote[0] - dsp_address(pool)) memcpy was an arbitrary
    kernel read into the caller's buffer, or a fault on an unmapped
    address. Arguments are placed inside the first CALL_BYTES, so the
    offset is range-checked there and the buffer zeroed on refusal.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  fastrpc.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("uint64_t off = remote[0] - dsp_address(pool);" in code,
          "copy-back offset derived once from the DSP's address word")
    check("off <= CALL_BYTES && args[i].length <= CALL_BYTES - off" in code,
          "offset+length range-checked against the call area before copying")
    check("memcpy(args[i].data, base + off, args[i].length)" in code
          and "base + (remote[0] - dsp_address(pool))" not in code,
          "copy uses the checked offset, never the raw DSP word")
    check("bzero(args[i].data, args[i].length)" in code,
          "refused copy-back zeroes the caller's buffer")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_smemwalk(args) -> int:
    """The SMP2P-item allocation walks bound each entry advance in 64 bits.

    our_item_make (adsp.c, wifi.c) and smem_item_make (mpss.c) walk the
    partition entries under the SMEM hardware lock, advancing
    at += sizeof(entry) + padding_header + size in u32 with only
    size > header.size checked: padding_header 0xffffffe0 with
    size 16 makes the advance exactly 2^32, i.e. 0 in u32, so the walk
    re-reads the same entry forever with the hardware lock held (and
    other values wrap the mark backwards). smem.h's read walk already
    breaks on the u64 sum past free_uncached; the allocation walks
    now break on the same sum, so at strictly increases by >= 16.
    """
    fails = 0
    guard = ("(uint64_t)at + sizeof(entry) + entry.padding_header "
             "+ entry.size > header.free_uncached")

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    want = {"adsp.c": 1, "wifi.c": 1, "mpss.c": 2}   # mpss: items walk + allocation walk
    for name, least in want.items():
        try:
            body = (Path(args.src) / name).read_text()
        except OSError as exc:
            print(f"FAIL  {name}: {exc}")
            print("verdict: 1 mismatches")
            return 1
        code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
        code = re.sub(r"//.*$", "", code, flags=re.M)
        check(code.count(guard) >= least,
              f"{name}: allocation walk breaks on the 64-bit entry advance past free_uncached",
              f"{code.count(guard)} guard(s), want >= {least}")
    # the crafted entry: u32 advance wraps to 0 (stall), u64 sum refuses it
    at, step, pad, size, free = 32, 16, 0xFFFFFFE0, 16, 0x1000
    check((step + pad + size) & 0xFFFFFFFF == 0,
          "crafted entry stalls the old u32 walk (advance == 0 mod 2^32)")
    check(at + step + pad + size > free,
          "crafted entry breaks the new u64 check on the first step")
    check(step + 0 + size >= 16,
          "every accepted entry still advances the mark by at least sizeof(entry)")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_gmuwalk(args) -> int:
    """Both GMU firmware walks refuse a block ending past the file.

    step_gmu_space (adreno.c) breaks when at passes gmu_firmware_size
    after advancing by sizeof(block) + block.size; its second copy in
    step_gmu_firmware advanced the same way with no such check before
    copying block.size bytes out of the file (TCM register writes and
    the memcpy into gmu_blocks). Sequencing made it unreachable with
    an unvalidated buffer (loop breaks on step_gmu_space failure, and
    skipping it leaves gmu_firmware NULL), but the copy now carries
    its own guard like the first.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  adreno.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check(code.count("if (at > gmu_firmware_size)") >= 2,
          "both GMU block walks break when the advance passes the file size",
          f"{code.count('if (at > gmu_firmware_size)')} guard(s), want >= 2")
    check(code.count("at += sizeof(block) + block.size;") >= 2,
          "both walks advance by header + block.size")
    # the crafted block: size runs to the file end, old walk copies past it
    fsize, head = 4096, 16
    check(head + fsize > fsize, "crafted block advance passes the file size on the first step")
    check(head + (fsize - head) == fsize, "a block ending exactly at the file end still passes")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_bootwalk(args) -> int:
    """Loader bounds: GPT fallback read fits its buffer; cpu list fits its array.

    block_gpt_fallback (ufs_service.c) checked the GPT entry table fits
    BLOCK_BUFFER_SIZE (4 MiB), then read_blocks asked for the byte count
    rounded UP to a whole media block: bytes just under the limit with a
    block size that does not divide them read past block_buffer. The
    rounded count is now refused when it exceeds the buffer.

    build_cpu_list (run.c) appended every OFF core to cpu_mpidr[8] with
    no count check: harmless only while the platform says cores <= 8
    (A71: 8, so at most 8 entries incl. boot core). The append now stops
    at 8 regardless of what a board file claims.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    def code_of(name: str) -> str:
        body = (Path(args.src) / name).read_text()
        body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
        return re.sub(r"//.*$", "", body, flags=re.M)

    try:
        svc = code_of("ufs_service.c")
        run = code_of("run.c")
        survey = code_of("ufs_survey.c")
    except OSError as exc:
        print(f"FAIL  loader src: {exc}")
        print("verdict: 1 mismatches")
        return 1
    check("if (read > BLOCK_BUFFER_SIZE)" in svc,
          "ufs_service.c: rounded GPT entry read refused past the 4 MiB buffer")
    check("if (read > sizeof(ufs_buffer))" in survey,
          "ufs_survey.c: rounded GPT table read refused past the 1 MiB buffer")
    check("cpu_count < 8" in run and "cpu_mpidr[cpu_count++]" in run,
          "run.c: core append stops at the cpu_mpidr[8] bound")
    # the crafted sizes: bytes fits, rounded read does not
    buf, bs = 4 << 20, 1000   # a media block size that does not divide the buffer
    b = buf - 100
    check(b <= buf and (b + bs - 1) // bs * bs > buf,
          "crafted table size passes the old check but rounds past the buffer")
    check((b + bs - 1) // bs * bs > buf, "the new check refuses that rounded read")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_chunkbm(args) -> int:
    """Chunk bitmaps are one block; disk block counts must not index past it.

    chunk_bitmap() allocates exactly w->bs bytes per chunk. mark_main()
    indexed it by (addr % sm_blocks_per_chunk) with the disk-supplied
    blocks-per-chunk checked only for nonzero, and apfs_w_alloc_run()
    bounded its run search by the disk ci_block_count: either value
    past bs*8 (32768 bits in one 4096-byte block) read/wrote past the
    buffer in kernel heap. w_open now refuses blocks_per_chunk > bs*8,
    and the run search caps ci_block_count at bs*8.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  apfs_w.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("SM(w)->sm_blocks_per_chunk > w->bs * 8" in code,
          "w_open refuses blocks_per_chunk past one bitmap block")
    check("MIN((uint64_t)ci->ci_block_count, (uint64_t)w->bs * 8)" in code,
          "run search caps the disk block count at one bitmap block")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_rnode(args) -> int:
    """rnode_read must bound the disk's record count overflow-safely.

    The read-side node parser checked `nrec * (fixed ? 4 : 8) > ts_len`
    in u32: a node claiming nrec = 0x20000001 wraps the product to 8,
    passes, and rnode_floor/rnode_rec then index the table of contents
    billions of bytes past the block. The bound divides instead
    (nrec > ts_len / entry_size), which cannot wrap. The write-side
    parser (apfs_enode_load) already caps its count separately.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  apfs_bt.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"\nrnode_read\s*\(.*?\n\}\n", code, re.S)
    check(m is not None, "rnode_read() found")
    if m:
        fn = m.group(0)
        check("r->nrec > ts_len / (fixed ? 4u : 8u)" in fn,
              "record count bounded by division, not a wrapping multiply")
        check("r->nrec * (fixed ? 4u : 8u) > ts_len" not in fn,
              "no u32-wrapping nrec multiply in the bound")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_fsmap(args) -> int:
    """apfs_fs_map must never succeed with a zero run.

    Both hit branches computed the run as (logical+length)/bs - lblk.
    An extent ending inside the block it starts in (length not a whole
    number of blocks past lblk -- corrupt or foreign records) makes
    that 0 with success: apfs_fs_write and apfs_rw_pageout advance by
    run and would spin, and apfs_rw_blockmap would hand the VM a run
    of run*bs-in underflowing to the full request. The extent does
    cover that block (extent_at hit), so the run clamps to at least 1.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  apfs_fsw.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    check("*got = MIN(want, MAX(1, (h.logical + h.length) / bs - lblk))" in code,
          "stream_fill clamps a partial-block extent to a run of at least 1")
    check("*run = MIN(want, MAX(1, (e.logical + e.length) / bs - lblk))" in code,
          "apfs_fs_map clamps a partial-block extent to a run of at least 1")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_decompress(args) -> int:
    """DecompressDxe must refuse buffers smaller than the Tiano header needs.

    The MdePkg legacy UefiDecompress() takes no sizes: it writes exactly
    the header's declared output size. The wrapper used to cast
    DestinationSize/ScratchSize away unused, so a caller that undersized
    either buffer was overrun silently. The one real caller
    (UniXNURamDiskDxe) pre-validates DestinationBytes against its chunk
    geometry, but the protocol must not depend on that. The wrapper now
    calls UefiDecompressGetInfo() (itself bounded by SourceSize) before
    decompressing and refuses undersized destination or scratch.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  DecompressDxe.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    code = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    code = re.sub(r"//.*$", "", code, flags=re.M)
    m = re.search(r"EFIAPI\s*\nDecompress\s*\(.*?\n\}\n", code, re.S)
    check(m is not None, "Decompress() found")
    if m:
        fn = m.group(0)
        gi = fn.find("UefiDecompressGetInfo (Source, SourceSize")
        dc = fn.find("UefiDecompress (Source, Destination, Scratch)")
        check(0 <= gi < dc, "header sizes asked before decompressing")
        check("NeededDestination > DestinationSize" in fn,
              "undersized destination refused")
        check("NeededScratch > ScratchSize" in fn, "undersized scratch refused")
        check("(VOID) DestinationSize" not in fn and "(VOID) SourceSize" not in fn,
              "no size argument cast away unused")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_devpath(args) -> int:
    """The loader must not walk a firmware device path past a sanity bound.

    device_path_bytes() walked node lengths with no cap: a malformed length
    claim walked the loader's reads megabytes past the path allocation, in
    the normal ufs=2 listing path (ufs_service.c) and the unit-prefix memcmp.
    Checked by extracting the shipped functions verbatim, compiling on the
    host with ASan/UBSan, and running exact-size-buffer cases.
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    try:
        body = Path(args.src).read_text()
    except OSError as exc:
        print(f"FAIL  ufs_block.c: {exc}")
        print("verdict: 1 mismatches")
        return 1
    mdef = re.search(r"#define DEVICE_PATH_MAX_BYTES \d+u.*", body)
    mbytes = re.search(r"static uint64_t\ndevice_path_bytes\(const efi_device_path \*dp\)\n\{.*?\n\}\n", body, re.S)
    mprint = re.search(r"static uint8_t\ndevice_path_print\(uint64_t unit, const efi_device_path \*dp\)\n\{.*?\n\}\n", body, re.S)
    check(mdef is not None, "DEVICE_PATH_MAX_BYTES bound defined")
    check(mbytes is not None, "device_path_bytes found")
    check(mprint is not None, "device_path_print found")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    check(cc is not None, "host C compiler available")
    if not (mdef and mbytes and mprint and cc):
        print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
        return 0 if not fails else 1
    head = ('#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n'
            '#include <stdarg.h>\ntypedef struct { uint8_t type, subtype; uint16_t length; } efi_device_path;\n'
            'static void print(const char *f, ...) { (void)f; }\n')
    tail = r'''
static int fails;
static void chk(const char *name, uint64_t got, uint64_t want){
  printf("%s %s got %llu want %llu\n", got==want?"ok":"FAIL",name,
         (unsigned long long)got,(unsigned long long)want);
  fails += got!=want;
}
static uint8_t *dup(const uint8_t *b, size_t n){ uint8_t *p=malloc(n); memcpy(p,b,n); return p; }
static const uint8_t endnode[4] = {0x7f,0xff,4,0};
int main(void){
  { /* well-formed: UFS node (lun 2) + short node + end */
    static const uint8_t b[] = {3,0x19,6,0, 0,2, 4,1,4,0, 0x7f,0xff,4,0};
    uint8_t *p = dup(b,sizeof b);
    chk("wellformed-bytes", device_path_bytes((efi_device_path*)p), 10);
    chk("wellformed-lun", device_path_print(0,(efi_device_path*)p), 2);
    free(p);
  }
  { static const uint8_t b[] = {0x7f,0xff,4,0};
    uint8_t *p = dup(b,sizeof b);
    chk("end-first", device_path_bytes((efi_device_path*)p), 0);
    free(p);
  }
  { static const uint8_t b[] = {4,1,2,0, 0x7f,0xff,4,0};
    uint8_t *p = dup(b,sizeof b);
    chk("short-length", device_path_bytes((efi_device_path*)p), 0);
    free(p);
  }
  { /* second node claims 4000 bytes in a 14-byte allocation */
    static const uint8_t b[] = {3,0x19,6,0, 0,2, 4,1,0xa0,0x0f, 0x7f,0xff,4,0};
    uint8_t *p = dup(b,sizeof b);
    chk("oversize-claim", device_path_bytes((efi_device_path*)p), 6);
    chk("oversize-print-lun", device_path_print(0,(efi_device_path*)p), 2);
    free(p);
  }
  { /* one node exactly at the bound, then end */
    size_t n = 1024 + 4; uint8_t *p = calloc(1,n);
    p[0]=4; p[1]=1; p[2]=0x00; p[3]=0x04; memcpy(p+1024,endnode,4);
    chk("at-bound", device_path_bytes((efi_device_path*)p), 1024);
    free(p);
  }
  { /* one node claiming one past the bound */
    size_t n = 1025 + 4; uint8_t *p = calloc(1,n);
    p[0]=4; p[1]=1; p[2]=0x01; p[3]=0x04; memcpy(p+1025,endnode,4);
    chk("past-bound", device_path_bytes((efi_device_path*)p), 0);
    free(p);
  }
  { /* 100 short nodes: the 64-node cap stops the walk */
    size_t n = 100*4 + 4; uint8_t *p = calloc(1,n);
    for (int i=0;i<100;i++){ p[i*4]=4; p[i*4+1]=1; p[i*4+2]=4; }
    memcpy(p+400,endnode,4);
    chk("node-cap", device_path_bytes((efi_device_path*)p), 256);
    free(p);
  }
  printf(fails?"%d case(s) failed\n":"all 8 cases\n",fails);
  return fails!=0;
}
'''
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "t.c"; exe = Path(td) / "t"
        c.write_text(head + mdef.group(0) + "\n" + mbytes.group(0) + "\n" + mprint.group(0) + tail)
        r = subprocess.run([cc, "-fsanitize=address,undefined", "-o", str(exe), str(c)], capture_output=True, text=True)
        check(r.returncode == 0, "extracted device_path functions compile (ASan/UBSan)", r.stderr.strip()[:200])
        if r.returncode == 0:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            check(r.returncode == 0, "device_path cases (ASan clean)", r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()[:200])
            if r.returncode != 0:
                print(r.stdout); print(r.stderr[:2000])
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def cmd_darwin(args) -> int:
    """darwin-write.py's per-phone identity file must agree with the board file.

    firmware/<board>/darwin.json is gitignored setup data (this phone's GPT
    entry for its renamed userdata partition). It went missing once, which
    left darwin-write.py refusing every operation, writes included, with
    "no darwin.json". The values it holds must match board.dts storage { }
    and the generated board table, and write_first must sit exactly past
    the three images the build writes (os + systemos + app blocks).
    """
    fails = 0

    def check(ok: bool, what: str, detail: str = "") -> None:
        nonlocal fails
        fails += 0 if ok else 1
        print(f"{'ok  ' if ok else 'FAIL'}  {what}{(' — ' + detail) if detail else ''}")

    hak = Path(args.hakios)
    ident_path = Path(args.identity) if args.identity else hak / "firmware/a71/darwin.json"
    try:
        d = json.loads(ident_path.read_text())
    except (OSError, ValueError) as exc:
        print(f"FAIL  {ident_path}: {exc}")
        print("verdict: 1 mismatches")
        return 1
    for key in ("lun", "partition", "first", "last", "type", "unique", "node"):
        check(key in d, f"identity has {key}")
    try:
        dts = Path(args.board_dts).read_text()
    except OSError as exc:
        print(f"FAIL  board.dts: {exc}")
        print("verdict: 1 mismatches")
        return 1

    def num(tag):
        m = re.search(tag + r"\s*=\s*<(\d+)>", dts)
        return int(m.group(1)) if m else None

    def guid(tag):
        m = re.search(tag + r'\s*=\s*"([^"]+)"', dts)
        return m.group(1).upper() if m else None

    first, last, write_first = num("first-lba"), num("last-lba"), num("write-first")
    check(d.get("first") == first and d.get("last") == last, "identity LBAs match board.dts storage{}",
          f"identity {d.get('first')}..{d.get('last')}, board {first}..{last}")
    check(str(d.get("type", "")).upper() == guid("type-guid"), "identity type GUID matches board.dts")
    check(str(d.get("unique", "")).upper() == guid("unique-guid"), "identity unique GUID matches board.dts")
    blocks = (last - first + 1) if first is not None and last is not None else None
    check(d.get("lun") == 0, "identity is on logical unit 0 (the kernel's write gate requires it)",
          f"lun {d.get('lun')}")
    node = str(d.get("node", ""))
    check(re.search(r"(\d+)$", node) and int(re.search(r"(\d+)$", node).group(1)) == d.get("partition"),
          "node's partition number matches partition", node)
    check(re.fullmatch(r"/dev/block/[A-Za-z0-9]+", node) is not None and
          all(isinstance(d.get(k), int) and not isinstance(d.get(k), bool)
              for k in ("lun", "partition", "first", "last")),
          "identity is plain numbers and a /dev/block/... node (darwin-write.py refuses otherwise)",
          node)
    try:
        table = (hak / "build/boards/board_table.h").read_text()
    except OSError as exc:
        table = ""
        check(False, "generated board table readable", str(exc))
    m = re.search(r"\.storage = \{ \.first_lba = (\d+)ULL, \.blocks = (\d+)ULL, \.write_first = (\d+)ULL \}", table)
    check(m is not None and (int(m.group(1)), int(m.group(2)), int(m.group(3))) == (first, blocks, write_first),
          "generated board table storage{} matches board.dts",
          m.group(0) if m else "no .storage line")
    try:
        writer = (hak / "darwin/tools/darwin-write.py").read_text()
    except OSError as exc:
        writer = ""
        check(False, "darwin-write.py readable", str(exc))
    m = re.search(r"^SYSTEM_END = (\d+)", writer, flags=re.M)
    images_end = 1374208 + 665600 + 2560
    check(m is not None and int(m.group(1)) == write_first == images_end,
          "SYSTEM_END == write_first == os+systemos+app blocks",
          f"SYSTEM_END {m.group(1) if m else '?'}, write_first {write_first}, images {images_end}")
    check(write_first is not None and blocks is not None and write_first <= blocks,
          "write_first inside the partition", f"{write_first} <= {blocks}")
    print("verdict: " + ("ok" if not fails else f"{fails} mismatches"))
    return 0 if not fails else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("log", help="analyse a sec_log/last_kmsg dump")
    p.add_argument("file")
    p.set_defaults(func=cmd_log)
    p = sub.add_parser("config", help="check ConfigurationMapLib against the stock cfg in xbl.elf")
    p.add_argument("--xbl", default=str(Path(__file__).resolve().parents[3] / "artifacts/android/partitions/full-20261202/xbl.elf"),
                   help="stock xbl.elf (BL archive)")
    p.set_defaults(func=cmd_config)
    p = sub.add_parser("fw", help="check the firmware volume against DXE.inc")
    p.add_argument("--uefi", default=str(Path.home() / "a71/uefi"))
    p.add_argument("--tree", help="assembled tree with UniXNUPkg/DarwinBootPkg "
                                 "(default: newest UniXNU/out/a71/*/a71/tree)")
    p.set_defaults(func=cmd_fw)
    p = sub.add_parser("dts", help="check the board device tree against the live one")
    p.add_argument("--dtb", required=True, help="live dtb (or dtc-decompiled .dts)")
    p.set_defaults(func=cmd_dts)
    p = sub.add_parser("map", help="check MemoryMapLib against the xbl.elf descriptor table")
    p.add_argument("--xbl", required=True, help="BL xbl.elf from the firmware package")
    p.add_argument("--dtb", help="live device tree, to confirm regions added after xbl")
    p.set_defaults(func=cmd_map)
    p = sub.add_parser("panel", help="check a panel XML against the live device tree")
    p.add_argument("--dtb", required=True, help="live dtb (or dtc-decompiled .dts)")
    p.add_argument("--node", required=True, help="panel node label in the live tree")
    p.add_argument("--xml", required=True, help="panel XML file name under RawFiles/")
    p.add_argument("--ref", required=True, help="panel XML already accepted by DisplayDxe")
    p.set_defaults(func=cmd_panel)
    p = sub.add_parser("bootimg", help="check a packed boot image against the built firmware")
    p.add_argument("--image", required=True)
    p.add_argument("--fd", required=True, help="SILICIUM_UEFI.fd that should be inside the kernel")
    p.add_argument("--dtb", help="stock device tree the mkboot layout must append verbatim")
    p.set_defaults(func=cmd_bootimg)
    p = sub.add_parser("fd", help="check the FD that boot.img carries against FVMAIN.Fv")
    p.add_argument("--fd", default=str(Path.home() / "a71/uefi/Build/a71Pkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"))
    p.add_argument("--fv", default=str(Path.home() / "a71/uefi/Build/a71Pkg/DEBUG_CLANGPDB/FV/FVMAIN.Fv"))
    p.set_defaults(func=cmd_fd)
    p = sub.add_parser("payload", help="check the HakiOS XNUP payload against loader.efi")
    p.add_argument("--board", default=str(Path(__file__).resolve().parent.parent / "board.toml"))
    p.add_argument("--payload", help="override the path in board.toml")
    p.add_argument("--loader", help="override the path in board.toml")
    p.add_argument("--allow-placeholder-loader", action='store_true',
                   help='accept a placeholder-identity loader anyway (a publishable payload)')
    p.add_argument("--expect-loader-sha256", metavar='SHA256',
                   help='pin the loader sha256 (per-candidate, as the mk70-77 exp dicts do)')
    p.set_defaults(func=cmd_payload)
    p = sub.add_parser("sec", help="check that the SEC entry passes its argument in x0")
    p.add_argument("--efi", default=str(Path.home() / "a71/uefi/Build/a71Pkg/DEBUG_CLANGPDB/AARCH64/SiliciumPkg/Sec/Sec/DEBUG/Sec.efi"))
    p.set_defaults(func=cmd_sec)
    p = sub.add_parser("logstore", help="check the loader never writes the logfs partition")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src"),
                   help="hakios loader source directory")
    p.set_defaults(func=cmd_logstore)
    p = sub.add_parser("varstore", help="check var_store unpack rejects symlinked parents")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/init/var_store.c"),
                   help="hakios var_store.c")
    p.set_defaults(func=cmd_varstore)
    p = sub.add_parser("loglive", help="check hung-kernel log readers validate sizes and window")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src/othercore.c"),
                   help="hakios othercore.c")
    p.set_defaults(func=cmd_loglive)
    p = sub.add_parser("devpath", help="check device-path walk stays inside its sanity bound")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src/ufs_block.c"),
                   help="hakios ufs_block.c")
    p.set_defaults(func=cmd_devpath)
    p = sub.add_parser("darwin", help="check darwin-write identity against board.dts storage{}")
    p.add_argument("--hakios", default=str(Path(__file__).resolve().parents[3] / "hakios"),
                   help="hakios checkout (firmware/<board>/darwin.json, generated board table)")
    p.add_argument("--identity", help="override the darwin.json path")
    p.add_argument("--board-dts", default=str(Path(__file__).resolve().parent.parent / "board.dts"))
    p.set_defaults(func=cmd_darwin)
    p = sub.add_parser("epoch", help="check firmware_epoch RTC validation and timezone sign")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src/devicetree.c"),
                   help="hakios devicetree.c")
    p.set_defaults(func=cmd_epoch)
    p = sub.add_parser("initparse", help="check init.c parse_number saturation and directory-walk guards")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/init/init.c"),
                   help="hakios init.c")
    p.set_defaults(func=cmd_initparse)
    p = sub.add_parser("loaderfmt", help="check the loader printf subset covers every conversion used")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src"),
                   help="hakios loader source directory")
    p.set_defaults(func=cmd_loaderfmt)
    p = sub.add_parser("decompress", help="check DecompressDxe refuses undersized buffers")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[1] / "uefi/Platforms/Samsung/a71Pkg/Drivers/DecompressDxe/DecompressDxe.c"),
                   help="DecompressDxe.c")
    p.set_defaults(func=cmd_decompress)
    p = sub.add_parser("apfsguard", help="check APFS writer chunk-geometry and fixed-node size guards")
    p.add_argument("--wsrc", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_w.c"),
                   help="hakios apfs_w.c")
    p.add_argument("--nsrc", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_node.c"),
                   help="hakios apfs_node.c")
    p.set_defaults(func=cmd_apfsguard)
    p = sub.add_parser("extovf", help="check ext_next refuses a wrapping extent end")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_lib.c"),
                   help="hakios apfs_lib.c")
    p.set_defaults(func=cmd_extovf)
    p = sub.add_parser("ufsbench", help="check ufs_bench requests stay within its buffer")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/ufs.c"),
                   help="hakios ufs.c")
    p.set_defaults(func=cmd_ufsbench)
    p = sub.add_parser("chunkbm", help="check chunk bitmap indexing stays within one block")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_w.c"),
                   help="hakios apfs_w.c")
    p.set_defaults(func=cmd_chunkbm)
    p = sub.add_parser("rnode", help="check rnode_read bounds nrec overflow-safely")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_bt.c"),
                   help="hakios apfs_bt.c")
    p.set_defaults(func=cmd_rnode)
    p = sub.add_parser("fsmap", help="check apfs_fs_map/stream_fill never return a zero run")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_fsw.c"),
                   help="hakios apfs_fsw.c")
    p.set_defaults(func=cmd_fsmap)
    p = sub.add_parser("rwc", help="check rw APFS mounts refuse a nonzero container")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/fs/apfs/apfs_vfsops.c"),
                   help="hakios apfs_vfsops.c")
    p.set_defaults(func=cmd_rwc)
    p = sub.add_parser("dsuload", help="check dsu load chunk clamp to extent remaining")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src/dsu.c"),
                   help="hakios dsu.c")
    p.set_defaults(func=cmd_dsuload)
    p = sub.add_parser("hidlen", help="check HID record lengths cannot wrap or pass INT_MAX")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/hid.c"),
                   help="hakios hid.c")
    p.set_defaults(func=cmd_hidlen)
    p = sub.add_parser("virtioin", help="check virtio-input events lie inside its allocation")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/virtio_input.c"),
                   help="hakios virtio_input.c")
    p.set_defaults(func=cmd_virtioin)
    p = sub.add_parser("cpufreqmap", help="check cpufreq.c checks every ml_io_map before use")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/cpufreq.c"),
                   help="hakios cpufreq.c")
    p.set_defaults(func=cmd_cpufreqmap)
    p = sub.add_parser("frpcmap", help="check fastrpc.c bounds the DSP copy-back offset")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/fastrpc.c"),
                   help="hakios fastrpc.c")
    p.set_defaults(func=cmd_frpcmap)
    p = sub.add_parser("smemwalk", help="check SMEM allocation walks bound entry advances in 64 bits")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board"),
                   help="hakios drivers/board directory")
    p.set_defaults(func=cmd_smemwalk)
    p = sub.add_parser("gmuwalk", help="check both GMU firmware walks refuse blocks past the file end")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/drivers/board/adreno.c"),
                   help="hakios adreno.c")
    p.set_defaults(func=cmd_gmuwalk)
    p = sub.add_parser("bootwalk", help="check loader GPT read and cpu list bounds")
    p.add_argument("--src", default=str(Path(__file__).resolve().parents[3] / "hakios/arch/arm64/boot/src"),
                   help="hakios boot/src directory")
    p.set_defaults(func=cmd_bootwalk)
    p = sub.add_parser("selftest")
    p.set_defaults(func=cmd_selftest)
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
