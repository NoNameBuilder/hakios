# Device agent guide

This repository owns the Galaxy A71 board DTS, peripheral wiring, component
selections, firmware inputs, partition layout, and packaging.

## Read first

- `README.md` and `docs/hardware-baseline.md` in this repository.
- UniXNU [porting](https://unixnu.com/porting/), [device repository](https://unixnu.com/porting/device-repository)
  and [component catalog](https://unixnu.com/reference/components).
- UniXNU `components.toml`, the selected OS profile, and `socs/sm7150/`.

## Rules for this board

- Hardware values must come from `docs/hardware-baseline.md` or a new measured
  source recorded there. Do not invent addresses.
- The stock XBL memory map is authoritative. `a71Pkg/Library/MemoryMapLib` must
  match it verbatim; changes need a newer source and a note in the baseline.
- The 6 GiB DRAM range is the only one described. Adding the 8 GiB bank needs a
  measurement from that SKU.
- Keep `example = false`. Keep `porting.toml` areas `planned` until hardware
  evidence exists; do not raise a status without a recorded result.
- `uefi/Platforms/Samsung/a71Pkg` is installed by
  `scripts/install-uefi-platform.py`. Edit the copy here, not the UEFI checkout.
- `board.toml` `bootimg.dtb` points at `scripts/a71-stock-dtb.dtb`: the assembled
  tree copies only the device `scripts/` directory, and `release` has no
  `--dtb` flag.
- Two patch files are load bearing: `socs/sm7150/patches/xnu/sheng-platform-power.patch`
  (the OS profile's `zzz-boot-progress.patch` calls `sheng_pmgr_run`) and
  `patches/xnu/a71-platform-sleep-hook.patch` (ArmCpu takes the address of a
  weak `arm64_platform_sleep_hook` that this XNU revision does not define).

## Checks

From the packaging-tool checkout (`../UniXNU` on disk; this repo is HakiOS's
`a71/` device package):

```sh
./unixnu defconfig a71_defconfig -D ../hakios-devices/a71
./unixnu fetch -D ../hakios-devices/a71
./unixnu status --json -D ../hakios-devices/a71
./unixnu tree -D ../hakios-devices/a71
python3 scripts/porting-record.py check --device ../hakios-devices/a71
./unixnu release --no-deps --uefi ../uefi --unique-chip-id <hex> -D ../hakios-devices/a71
```
