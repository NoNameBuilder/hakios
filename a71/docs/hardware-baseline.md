# Galaxy A71 hardware baseline

Measured and sourced values for `SM-A715F` (`a71`). Every value here has a
source; values that are still guesses are marked **pending**.

## Identity

| Item | Value | Source |
| --- | --- | --- |
| Model | SM-A715F / SM-A715F/DS | `getprop ro.product.model` |
| Codename | `a71` (`a71nsxx`) | `getprop ro.product.device` |
| SoC | SM7150-AA, Snapdragon 730 | `ro.soc.model`, mainline `sm7150.dtsi` |
| CPU | 6x Kryo 470 Silver 1.8 GHz + 2x Kryo 470 Gold 2.2 GHz | mainline `sm7150.dtsi`, `cpu6_opp14` disabled on `a715f` |
| GPU | Adreno 618 | `BoardConfigCommon.mk` (`qcom-adreno618`) |
| Firmware | A715FXXUADWF1 / A715FODMADWF1 (Android 13) captured; bootloader now A715FXXSBDXB1 | firmware package name; live `bootargs` `androidboot.bootloader=` (`live.dts:23938`) |
| Installed OS at capture | LineageOS 23.2, kernel 4.14.336 | `getprop`, `/proc/version` |

## Memory map

The stock bootloader publishes its map in `xbl.elf`. These descriptors are
copied verbatim into `uefi/Platforms/Samsung/a71Pkg/Library/MemoryMapLib`.

| Region | Address | Size |
| --- | --- | --- |
| Kernel reservation | `0x80000000` | `0x22B00000` |
| AOP CMD DB | `0x85F20000` | `0x00020000` |
| SMEM | `0x86000000` | `0x00200000` |
| PIL Reserved | `0x8AB00000` | `0x0CB00000` |
| DXE Heap | `0x97700000` | `0x04500000` |
| Sched Heap | `0x9BC00000` | `0x00400000` |
| Display Reserved | `0x9C000000` | `0x01800000` |
| FV Region | `0x9F800000` | `0x00200000` |
| ABOOT FV | `0x9FA00000` | `0x00200000` |
| UEFI FD | `0x9FC00000` | `0x00300000` |
| SEC Heap | `0x9FF00000` | `0x0008C000` |
| CPU Vectors | `0x9FF8C000` | `0x00001000` |
| MMU PageTables | `0x9FF8D000` | `0x00003000` |
| UEFI Stack | `0x9FF90000` | `0x00040000` |
| DBI Dump | `0x9FFD0000` | `0x00027000` |
| Log Buffer | `0x9FFF7000` | `0x00008000` |
| Info Blk | `0x9FFFF000` | `0x00001000` |

DRAM starts at `0x80000000`. `dts/a71.dts` exports `0xA2B00000` upward to XNU
and keeps the low range as disabled inventory. The live LineageOS FDT's second
bank is `0x140000000`+`0xBCB00000`, so the exported range ends at
`0x1FCB00000` (`0xA2B00000`+`0x15A000000`). `MemoryMapLib` carries that as its
own `DRAM Above Kernel` entry (`0x15A000000` bytes); XBL has no descriptor of
that name, so the entry is derived from the live FDT, not copied from the map.
The mkboot path splits that entry: `Payload` (`0xF0000000`+`0x04000000`,
Reserved) between `DRAM Above Kernel` (`0xA2B00000`+`0x04D500000`) and
`DRAM Above Payload` (`0xF4000000`+`0x0108B00000`). Ends are unchanged
(`0xA2B00000`..`0x1FCB00000`); the values are HakiOS `PAYLOAD_BASE` /
`PAYLOAD_MAX_SIZE` (`hakios/arch/arm64/boot/src/conventions.h`), where
BootShim copies the payload before the FD runs and the loader reads it.
Reserved keeps DXE from allocating over the shim copy.
The 6 GiB address-space end (`0x200000000`) is not usable to the top because
the bootloader carves the last 53 MiB out of it.

The two trees disagree, so the value in the firmware is the stock one:

| Node | stock boot DTB | live LineageOS FDT |
| --- | --- | --- |
| `removed_region` | `0x86200000`+`0x2D00000` | `0x86200000`+`0x5600000` |
| `qseecom_region` | `0x9E400000`+`0x1400000` | `0x9E400000`+`0x2400000` |
| `cdsp_sec_regions` | `0x9F800000`+`0x1E00000` | `0xA4000000`+`0xC00000` |
| `sec_debug_region` | absent | `0xA1400000`+`0x800000` |

`MemoryMapLib` keeps the stock `0x2D00000`: the live `0x5600000` runs into
`PIL Reserved` at `0x8AB00000`, and `MemoryInitPei` aborts on the overlap.

The live tree places two DSP regions around the XBL map's holes: CDSP is
`0x96100000`+`0x1E00000` (it starts inside `PIL Reserved`, which ends
`0x97600000`), and ADSP is `0x97F00000`+`0x2800000` (it starts inside `DXE
Heap` and ends at `0xA0700000`, also crossing `Display Reserved`, `FV Region`,
`ABOOT FV`, `UEFI FD`, `SEC Heap` and `Log Buffer`). The map is used exactly
as XBL publishes it: the DSPs are not started during UEFI, and HakiOS boots
with `adsp=0`, so nothing reads or writes that memory before the kernel. A boot
that enables either DSP has to carve its region out first.

`scripts/verify.py map --xbl <xbl.elf> --dtb <live.dtb>` re-checks every
descriptor in `MemoryMapLib` against the `xbl.elf` table and the live FDT: it
must match the 64 non-Kernel XBL entries exactly. The regions added
afterwards (`SEC DEBUG/LOG`, `Removed Region`, `Kernel High`, `Kernel Top`,
`DRAM Above Kernel`, `Payload`, `DRAM Above Payload`) are checked against
their own sources; `Removed Region`
is expected to differ from the live tree and is only a warning.

The `Kernel` reservation is dropped by the table above and re-added in the two
places UEFI has to read from. `MemoryInitPei` maps only the descriptors, so an
unlisted address has no page table entry and the first access aborts. The
bootloader top-aligns what it loads into that reservation: the live tree's
`/chosen` has `linux,initrd-end = 0xA2AFE40A` and `linux,initrd-start =
0xA29B3000`, a `0x14B40A`-byte ramdisk, so
the device tree and the packed ramdisk sit against `0xA2B00000`. `Kernel High`
(`0xA0000000`+`0x1400000`) and `Kernel Top` (`0xA1C01000`+`0xEFF000`) cover
that tail as `Reserv`, stopping exactly at `sec_debug_region` and
`sec_debug_autocomment`. This is the only deviation from the verbatim table,
and its source is the live device tree listed above.

**Pending:** 6 GiB is described. The 8 GiB SKU (`0x27CB00000` usable end, after
the same 53 MiB carve from `0x280000000`) needs a measurement before its bank is
added.

### Configuration map

`ConfigurationMapLib.c` is read by the closed ShimLoader, so its values are
copied from the phone's own XBL, not from another Samsung port. The source is
the config text in `artifacts/android/BL/xbl.elf` (`strings -a` and the
`key = value` lines); it has one value per key, not per platform variant.

On 2026-12-03 the map still differed from the A71's XBL in four ways, three of
them values from other phones: `TzAppsRegnSize` was `0x02200000` (the
LG/Lenovo/OnePlus value; stock is `0x04B00000`), `DDRInfoNotifyFlag` was `1`
(stock `0`), and `EnableSecurityHoleForSplashPartition` does not exist in the
A71's XBL at all. Those three are now the stock values or gone. The fourth,
`SpecialLogPartition = "LOGFS:"`, is in the stock text but cannot be
represented in the numeric descriptor. **Pending:** no `logfs` entry
exists in the `sda` GPT (32 populated entries, idx 1–32; see Partitions
below), so whether that name resolves on another LUN, or not at all on
this phone, is unverified.

Two entries deliberately differ from stock: `EnableLogFsSyncInRetail` is `1`
(stock `0`), intended so the bootloader's log also lands on `logfs`; with
no `logfs` in the `sda` GPT that destination is **pending** verification
on another LUN; and `EnableUfsIOC`
and `UfsSmmuConfigForOtherBootDev` are both `0` although the A71's XBL has
neither key, because Samsung's TZ owns the UFS SMMU contexts and reprogramming
them faults. A boot image built after these corrections is still to be run.


## Peripherals

| Block | Address | Interrupt | Notes |
| --- | --- | --- | --- |
| GIC-500 | `0x17A00000` (GICD), `0x17A60000` (GICR) | PPI 9 | `arm,gic-v3` |
| Generic timer | system registers | `interrupts = <1 1>`, `<1 2>`, `<1 3>`, `<1 0>` (the live tree; architected PPIs 13/14/11/10) | 19.2 MHz |
| APSS shared / watchdog | `0x17C00000`, `0x17C10000` | SPI 0 | |
| UFS host | `0x1D84000` (PHY `0x1D87000`) | SPI 265 | HS-G3, 1 lane (a 2.1-class link, not 3.0: the vendor tree has no G4 rate) |
| Debug UART (`ttyHS8`) | `0x00A88000` | SPI 355 | GENI, `androidboot.sec_atd.tty=/dev/ttyHS8` |
| USB3 DRD | `0x0A600000` | | `androidboot.usbcontroller=a600000.dwc3` |
| MDSS | `0x0AE00000` | | 1080x2400 panel |
| SMMU | `0x15000000` | | apps-smmu |

### SMMU users

The bootloader's device tree lists `iommus` for many blocks -- multimedia and
DSP (video, camera, fastrpc, KGSL) as well as USB3, GPI DMA, Slimbus, WLAN,
IPA, QUPv3, display, rotation, coresight and NPU (`/sys/firmware/fdt` on
LineageOS 23.2, same set in the stock boot DTB). UFS and SDCC are the ones with
no `iommus` property, so the bootloader leaves UFS outside the apps SMMU, which
is the only claim the port needs. Linux supports that: `CONFIG_SCSI_UFS_QCOM=y`,
`CONFIG_ARM_SMMU=y`, and the vendor UFS driver has no IOMMU calls. (The DT has
no stream-match table, so no SID can be attributed to UFS from it either way;
the USB3 controller, by contrast, does name one.)

### WLAN (WCN3990)

| Item | Value | Source |
| --- | --- | --- |
| Chip | WCN3990 (`qca,wcn3990`) | `live.dts:856-857`, `sm7150.dtsi:2300-2302` |
| Bus | SNOC platform bus, reg `0x18800000` | `live.dts:4979` |
| IOMMU | SID `0x240`, `smmu-s1-bypass` | `live.dts:4981,4983` |
| MSA placeholder | `0x100000` | `live.dts:4984` |
| MSA region | `wlan_msa_region@97500000`, size `0x180000` | `live.dts:17807` |
| Regulators | `vdd-0.8-cx-mx` 800000, `vdd-1.8-xo` 1800000, `vdd-1.3-rfa` 1304000, `vdd-3.3-ch0` 3312000 | `ath10k snoc.c:54-57` |
| 3.3ch0 supply | `vdd-3.3-ch0-supply = &pm6150l_l10`; regulator-name `pm6150l_l10`, RPMh `ldoc10`, 3200000-3312000 (ch1 driver-only, no DTS supply) | `sdmmagpie.dtsi:2734-2737`, `sdmmagpie-regulator.dtsi:713-727`, stock `dt.tar` identical |
| XO clock `rfclka1` | Required RPMh VRM entry on sdmmagpie (`sm8150_rf_clk1`, 38.4 MHz, vote `addr+4`: on=1/off=0); missing cmd-db addr fails whole clk-rpmh probe. Numeric address/type in A71 firmware blob: DOC-SILENT host-locally (runtime `cmd_db_get_addr` only). Stock icnss never consumes it (optional `cxo_ref_clk_pin`, no clocks node) — WCN3990 needing the vote is DOC-SILENT, keep fail-closed lookup | `clk-rpmh.c:33-36,143-148,420-422,470-471,522,621-627`; `sdmmagpie.dtsi:890-895,1575-1578`; stock `dt.tar` same |
| Blobs | `wlanmdsp.mbn`, `bdwlan.bin`; host-absent | `proprietary-files.txt:18` |

### GPU (Adreno 618)

| Item | Value | Source |
| --- | --- | --- |
| Chipid | `0x6010800` | `stock-dtb:17081` |
| Regs / IRQ | regs in node; IRQ SPI `0x12c` | `stock-dtb:17076`, `stock-dtb:17078` |
| Region | `gpu_region@97715000`, removed-dma-pool | `stock-dtb:17832-17835` |
| KGSL SMMU | `0x5040000`; `gfx3d_user` CB `0x1c5`, gpu-offset `0x48000` | `stock-dtb:17518-17534` |
| Zap blob | `a630_zap.mbn` vs `a615_zap.mbn` conflict: **UNKNOWN** (**pending**) | conflicting listings |

### The UFS driver

The phoenix (SM8250) `UFSDxe` cannot be used on this phone. The 2026-12-03 test
firmware passed `Loading driver ... UFSDxe.efi` and the next persistent record
is the TZ reset reason `TZBSP_ERR_FATAL_SMMU_FAULT`; the screen stayed black
because `UFSDxe` is in `APRIORI`, before `SimpleFbDxe` and the USB stack. The
phoenix binary's IOMMU create was already stubbed (`mov w0,#0; ret` at RVA
`0x2488`), so the fault is in the UFS DMA/controller bring-up, not that create.
`EnableUfsIOC` and `UfsSmmuConfigForOtherBootDev` are 0 here (the A71's own XBL
values), and the stock driver works with them.

The board now uses the phone's own driver,
`uefi/Binaries/a71/QcomPkg/Drivers/UFSDxe/UFSDxe.efi`, taken from the DXE
volume inside the stock `xbl.img`. Its FFS file GUID is the same
`0D35CD8E-97EA-4F9A-96AF-0F0D89F76567`; its DEPEX is
`gEfiSMEMProtocolGuid`, which `SmemDxe` installs at APRIORI entry 10.
The hash is recorded on the host and `scripts/extract-stock-ufsdxe.py`
rebuilds it from the stock image.

Both UFSDxe builds are SM6150: their embedded build paths are
`Build/SDM7150LA_Core/RELEASE_CLANG40LINUX/...UFSDxe.dll`, from different OEM
trees (`non-hlos-2019-spf21` / `non-hlos-sm6150-spf30` versus the A71's
`P4_1716`). So the swap is not a SoC mismatch. The phoenix `.patched.efi` has
one extra stub the stock build does not have at that offset: RVA `0x2488` is
`mov w0,#0; ret`, immediately before the IOMMU flow at `0x2490`, while the
stock build has an ordinary error-printing function at `0x2458` and the IOMMU
flow at `0x24F0`. The stock entry (`0x2644`) reaches `0x24F0` directly when
shared IMEM says the boot device is UFS.

`HALIOMMU` stays the phoenix `.patched.efi`. Its patch is 16 bytes at four
call sites (`0x15b8`, `0x1600`, `0x1648`, `0x1690`), each replacing a call to
the internal SMMU-attribute setter with `mov x0,#0`; the strings at those call
sites are `\_SB_.SDC1`, `\_SB_.SDC2` and `\_SB_.SDC4`. The UFS domain path is
not patched, so it is left alone.

Dispatch order in the built FV's APRIORI file, all before UFSDxe: `SmemDxe`
10, `ChipInfo` 13, `PlatformInfoDxeDriver` 14, `HALIOMMU` 15, `NpaDxe` 18,
`RpmhDxe` 19, `PdcDxe` 20, `ClockDxe` 21, `UFSDxe` 28.

Patched variant naming: `dbins2/a52q/QcomPkg/Drivers/UFSDxe/UFSDxe.patched.efi`
is also a Samsung-patched build (its IOMMU-create stub is at `0x3520`, a
different function layout), so `.patched.efi` is shipped with these binaries,
not a local edit.

## Touch controller (SEC Y771)

Samsung's `sec_ts` driver owns the A71's touch controller. HakiOS has a counterpart
(`hakios/drivers/board/sec_ts.c`, feature `touch-sec-ts`) that reads touches and uploads
nothing. The node is `sec,sec_ts` at `qupv3_se7_i2c`; stock and LineageOS carry the same
one (`sm7150-sec-a71-eur-overlay-r07.dts`).

| Item | Value |
| --- | --- |
| Bus | `qupv3_se7_i2c`, GENI base `0xA84000` |
| I2C address | `0x48` |
| SDA / SCL | TLMM gpio 6 / gpio 7 (`qupv3_se7_i2c_active`, function `qup11`) |
| Interrupt | TLMM gpio 9 (`sec,irq_gpio`), level-low not edge (`sec,irq_type` = `0x2008`: `IRQF_TRIGGER_LOW` `0x08` + `IRQF_ONESHOT` `0x2000`; vendor reads it at `sec_ts.c:2222`, fallback `IRQF_TRIGGER_LOW \| IRQF_ONESHOT` at `:2224`, passes `irq_type` to `request_threaded_irq` at `:2896`), TLMM parent SPI 208 (`pinctrl@3400000`, `interrupts = <0 208 0>` in `sdmmagpie-pinctrl.dtsi:18`) |
| IRQ tile/PDC | gpio9 = NORTH tile (`pinctrl-sdmmagpie.c:1276`): intr_cfg `0x03909008`, status `0x0390900c` (TLMM `0x03400000` + NORTH `0x500000`, no EAST tile, no pin->tile formula — explicit table). PDC `0xb220000`+`0x400` (`sdmmagpie.dtsi:778-784`); pin57->INTID569 = gpio9 (`pdc-sdmmagpie.c:75`); PDC type reg `0xb2201f4` (LEVEL_LOW), enable `0xb220014` bit25 (`pdc.c:78-90,188-199`). spi_cfg base `0x17c000f0`; formula `base+((INTID-32)/32)*4`, bit `(INTID-32)%32` — aggregator INTID240 -> `0x17c00108` set bit; dirconn INTID569 -> `0x17c00130` clear bit (`pinctrl-msm.c:1695-1707,1785-1794`). Aggregator-vs-dirconn route choice for touch still DOC-SILENT |
| AVDD enable | TLMM gpio 56 (`tsp_ldo_avdd`, 3.3 V, active high) |
| DVDD | PM6150 GPIO 4 (`sec,dvdd_gpio`; SPMI slave 0, peripheral `0xC4`) |
| Reset | none |
| Coordinates | 4096 x 4096 (`sec,max_coords`) |
| Firmware | `tsp_sec/y771_a71_1l.bin`, in the chip's own flash; the vendor driver uploads it only on a version mismatch |
| Power off | AVDD's switch low, the vendor's 4 ms, then DVDD's GPIO disabled (`EN_CTL` 0x00, `MODE_CTL` 0x10) |

**Note:** the port does not upload firmware, so the chip must already run its own image; a
chip in boot mode (`0x10`) is reported and not used.

## PIL configuration

`RawFiles/uefipil.cfg` had the phoenix (SM8250) image regions. The A71's live tree
has different ones, and the stock partitions are slotless (`modem`, not
`modem_a`):

| Image | Region | Source |
| --- | --- | --- |
| ADSP | `0x97F00000`+`0x2800000` | `pil_adsp_region`, `live.dts:24093` |
| CDSP | `0x96100000`+`0x1E00000` | `cdsp_regions`, `live.dts:24086` |
| modem | `0x8D000000`+`0x8C00000` | `modem_region`, `live.dts:24072` |

SLPI has no node and no image on SM7150, so its section is removed. None of this
is used today: `[AUTO]` and `[RETAIL]` are empty and HakiOS starts the ADSP from
its own driver, but a stale region is worse than none if PIL is ever asked.

## Partitions (`sda` GPT)

Measured from the device GPT pull (4096-byte LBAs). 36 entries, 32
populated (idx 1–32, contiguous), idx 33–36 empty, A-only/slotless.

| idx | name | LBA (4 KiB) | Size |
| --- | --- | --- | --- |
| 1–2 | `modemst1`, `modemst2` | 264..775, 776..1287 | 2 MiB each |
| 18 | `modem` | 70923..92682 | 85 MiB (89128960 B) |
| 20 | `dtbo` | 100875..103434 | 10 MiB |
| 21 | `boot` | 103435..119818 | 64 MiB (67108864 B) |
| 22 | `recovery` | 119819..140015 | 82726912 B |
| 23 | `vbmeta_samsung` | 140016..140031 | 65536 B |
| 25 | `super` | 148224..2114303 | 7680 MiB (8053063680 B) |
| 32 | `darwin` (pre-rename `userdata`) | 2475264..31218654 | 117732929536 B |

Partition 32 (`/dev/block/sda32`) type and unique GUID are both
`1B81E7E6-F50D-419B-A739-2AEEF8DA3335`. Current primary and backup
name it `darwin` (post-rename pull, entries CRC `0x737efeab`); the
canonical `artifacts/android/gpt-head.bin` is the pre-rename
(`userdata`, CRC `0xa0eefd56`) copy. The rename changes only that name.
There is no physical `vendor`, `system`, `logfs`, `logdump`, or `abl`
entry in this GPT: `vendor`/`system` are logical, inside `super`, and
the `abl` partition is on `sdd5`, a different LUN. The boot slack
at 48 MiB + 4 MiB fits inside the 64 MiB `boot` partition with 12 MiB
to spare.

## Boot progress

Measured with `scripts/verify.py log` on `/proc/last_kmsg` after each flash:

| Attempt | Stops at | Evidence |
| --- | --- | --- |
| 5 | `UFSDxe.e` | 28 drivers loaded, reset `TZBSP_ERR_FATAL_SMMU_FAULT` |
| 2026-12-03 | `UFSDxe.efi` entry | phoenix binary: `sec_log` ends at its `ProtectUefiImage`, then `TZ OEM_RESET_REASON :: TZBSP_ERR_FATAL_SMMU_FAULT`; black screen, no USB |
| 6 | `MemoryInitPei` | `"Removed Region (QTEE/TZApps)" ... and "PIL Reserved" Overla` |
| 7 | `PILDxe` | 2 MiB log: DxeCore up, drivers ran, `pil-abl Failed to read from partition`, `Auto processing of uefipil.cfg failed. Calling target pan` |

There is an `abl` partition (`/dev/block/sdd5`, GPT GUID
`bd6928a1-4ce0-a038-4f3a-1495e3eddffb`), so the read failure is not a missing
partition: `PILDxe` reads partitions through the UFS block stack, and `UFSDxe`
is disabled here. Loading ABL is also not wanted — it is the bootloader this
payload replaces — so `a71Pkg/RawFiles/uefipil.cfg` leaves both `[RETAIL]` and
`[AUTO]` empty and keeps an `[ABL]` section only so a stray lookup finds a
definition instead of aborting. `RAW.inc` embeds that copy and `verify.py fw`
fails the build if the phoenix default comes back.

Other lines from attempt 7 that are not fatal:
`UsbConfigLibOpenProtocols: gPmicNpaClientSS2 cannot be created`,
`[AW8624Dxe]: AW8624EntryPoint enter` and `fwload - ERR - fail!`.

### Loader stack

Attempt 7 could not have reached a kernel even past `PILDxe`: the volume had no
code that reads the payload. `DXE.inc` now also lists `a71Pkg/Drivers/DecompressDxe`
(the `uefi-chunks` Tiano decompressor), `UniXNURamDiskDxe` (publishes the
ramdisk as Block I/O), `UniXNUDxe` (registers the boot option), the `UniXNU`
application and `DarwinBootPkg/Driver/DarwinBoot` (loads `kernel.macho`).
`verify.py fw` resolves those INFs through the assembled tree and checks each
`FILE_GUID` is in `FVMAIN`; it reports 75 listed modules and `UFSDxe` as the
only disabled one. The flashed image predates this change.

`DecompressDxe` is local because this `MdePkg/Library/BaseUefiDecompressLib`
exposes the legacy three-argument `UefiDecompress (Source, Destination,
Scratch)` — it reads the uncompressed size from the Tiano header, so the EFI
protocol's size arguments are dropped.

The next image is the first one that can reach either outcome, so the log is
expected to say one of: `UNIXNURAMDISK: device tree at 0x...` (the handoff and
the mapping work), `no entry argument HOB` / `not a device tree` (the
bootloader's `x0` is not what SEC assumed), or `no initrd in /chosen` (the tree
is right but ABL did not patch the initrd pair into the copy SEC received).

## Display

The path the port actually boots (HakiOS) does not use the UniXNU display stack:
the loader takes the framebuffer the bootloader set up and draws the text
console on it, and on 2026-12-02 the console filled the 1080x2400 panel. What
follows describes the stock `DisplayDxe` path, now selected by
`USE_CUSTOM_DISPLAY_DRIVER = 1` (candidate built 2026-12-09, not flashed; see
bringup status doc).

Panel `S6E3FA9_AMB667UM06_FHD`, 1080x2400, from
`msm_drm.dsi_display0=ss_dsi_panel_S6E3FA9_AMB667UM06_FHD:` and
`lcd_id=0xC14400`. The bootloader tree marks it `dsi_cmd_mode`, so the panel
latches a frame and needs a DSI commit to show a new one.

#### Panel supplies

Panel node `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD` in the `qcom,dsi-display`
container. OVL = `sm7150-sec-a71-eur-overlay-r07.dts`, STK = `stock-dtb.dts`.

| Item | Value | Source |
| --- | --- | --- |
| Panel vendor/model | SDC / AMB667UM06 | OVL:7272-7274,7322-7323 |
| Mode / lanes | `dsi_cmd_mode`, 4 lanes (lane 0-3, `lane_map_0123`) | OVL:7298,7306-7310 |
| Reset / TE | TLMM 11 ACTIVE_HIGH / TLMM 10 | OVL:7418-7419 |
| Backlight | `bl_ctrl_dcs`, min 1, max `0x1a9`, default `0xff` | OVL:7292-7296 |
| `vddio-supply` | `pm6150_l13`, 1696000-1904000 uV (1.696-1.904 V) | OVL:2451,8207; STK:12662-12666 |
| `lab-supply` | `lcdb_ldo_vreg` (`lcdb_ldo`); min 4000000 uV (4.000 V; decompile min malformed, superseded), max `0x5b8d80` (6000000 uV) | OVL:2453,8208; STK:4556-4561; `pm6150l.dtsi:185-190` (linux-android), `qpnp-lcdb-regulator.c:1083-1084` |
| `ibb-supply` | `lcdb_ncp_vreg` (`lcdb_ncp`); min 4000000 uV (4.000 V; decompile min malformed, superseded), max `0x5b8d80` (6000000 uV) | OVL:2454,8209; STK:4564-4569; `pm6150l.dtsi:192-197` (linux-android), `qpnp-lcdb-regulator.c:1083-1084` |
| `vdda-3p3-supply` `<0x21>` | `pm6150_l18`, 2800000-3000000 uV (2.80-3.00 V) | OVL:2452,6739-6746 |
| `vddi-supply` `<0x24>` | `fixed_reg_octa_vddi`, gpio 69 | OVL:2456,7756-7763 |
| `vddr-supply` `<0x25>` | `fixed_reg_octa_vddr`, gpio 64 | OVL:2457,7773-7780 |
| Panel-local supplies | `vddi`/`vddr` only; min/max voltage, enable/disable load, pre-off/post-on sleep all 0 | OVL:7451-7475 |
| Display list | `qcom,dsi-display-list = <0x22 0x23>`; `0x22` = this panel phandle | OVL:2440,2455,7422 |

Stock vote for the S6E panel is **UNKNOWN**, and the stock path does not vote
`vddio`/`lab`/`ibb`/`vdda` at all: the panel child `qcom,panel-supply-entries`
(which `dsi_pwr.c:305-308` prefers over the container phandle) lists `vddi`/`vddr`
only, both min/max `<0x0>` (OVL:7451-7475, row above), so those four rails must
stay firmware-left-on. The mechanism is `dsi_pwr.c:51-63` parse
`qcom,supply-min/max-voltage`, `dsi_pwr.c:196-198`
`regulator_set_voltage(min,max)`, called from `dsi_panel.c:623`;
`CONFIG_DISPLAY_SAMSUNG=y` with `CONFIG_DISPLAY_SAMSUNG_LEGO` unset
(`a71_defconfig:3350,3384`, linux-android) means no `ss_panel_power_ctrl`
(`dsi_panel.c:634-637`). Pool panels prove the mechanism with votes `vddio`
1800-1904 mV, `lab`/`ibb` 4600-6000 mV (`sdmmagpie-sde-display.dtsi:42-64`),
`vdda-3p3` 3000-3000 mV (`:98-100`). Candidate `supply-mv = <1800 4600 4600
3000>` is those pool mins, **not proven for S6E**; `board.dts` keeps `<0 0 0 0>`
until device readback. Host re-audit confirms: generic `lab`/`ibb` supply
node (`sm7150-sec-a71-eur-overlay-r05.dts:2163-2174`, 4600-6000 mV) is
orphaned — no S6E reference, stock `dt.tar` phandle scan finds no consumer —
so even the pool values are generic-only, not an A71 S6E vote. Keep zeros.

`USE_CUSTOM_DISPLAY_DRIVER = 0` selects `SimpleFbDxe`, which only maps the
`Display Reserved` region (`0x9C000000`+`0x1800000`) and exposes GOP; it never
touches DSI. That is why a payload that reaches DXE still shows a black screen:
nothing re-inits or refreshes the panel after the bootloader blanks it.

Panel selection in the stock binary (`DisplayDxe.efi`, sha256
`d4c6d9b0ee4e5b07300841832ef9a43bdfc3231e18693162d93a2ce336c1dde6`) is hardware
detection, not DT or FV lookup. `MDPDetectPanel` calls platform op0
(GETPANELCONFIG); the case-0 default stores the Virtio XML pointer, then
`FUN_eeec` overwrites it from the per-display context. `FUN_eeec` first runs
`FUN_e908`, which reads the panel `lcd_id` GPIO bits into `ddi_id`, matches
them against each registered panel's expect/mask pattern (up to 6 patterns),
and calls that panel's `check_support` callback; on a match it stores the
panel index (`found supported panel`), otherwise it falls back to the last
registered panel. Registration for this panel is `FUN_27024`: callbacks at
ctx+0x760/+0x7b0/+0x800/+0x850/+0x8a0/+0x940, lcd pattern `0x14400`, and the
embedded XML pointer `0x38291` length `0x12a8` id 42 (duplicated slot for the
second interface) at ctx+0x270. `check_support_panel_S6E3FA9_AMB667UM06` logs
supported/not-supported from the match flag. No FV file is opened by name:
the FV2 protocol GUID does not occur in the binary, and op13 (GETPANELXMLINFO)
is a stub that returns the Virtio XML for ids 0-3 and error 5 above that. The
cfg table filename field (cfg+0x10) holds `Panel_*.xml` names only for the
Qcom reference panels (boe/sharp/truly); Samsung entries (ids 33-46) hold
`Don't Use`. The baked DT-info table (base `0x32260`, stride `0xe0`) entry 22
is `S6E3FA9_AMB667UM06_FHD_cmd` id 42, long name
`ss_dsi_panel_S6E3FA9_AMB667UM06_FHD:` — used only to match the optional
`DisplayPanelOverride` EFI variable (`FUN_c3d8` also publishes
`DisplaySupportedPanelList`/`DisplaySupportedPanelCount`). Nothing presets
that variable on the stock path, and no code parses `msm_drm.dsi_display0=`
out of `/chosen/bootargs` before op0: the driver writes that string into
bootargs (`FUN_bd24`, applied by `FUN_c12c`), it does not read it.

The embedded AMB667UM06 XML (1080x2400, H 120/122/121, V 248/16/2, IF9/PF3,
bitclock 1176500000, lanes 4, refresh 60, TE 2400, DSITrafficMode 2,
AutoRefreshFrameNumDiv 2, DSILP11AtInit True) is authoritative. The hand-made
`uefi/Platforms/Samsung/a71Pkg/RawFiles/Panel_ss_a71_S6E3FA9_fhd_cmd.xml`
(from the live DT node; `verify.py panel` passed against the lost live tree
on the host) is not wired in and differs in init-sequence encoding
and BacklightType. The boe FREEFORM (`Panel_boe_amoled_fhd_plus_dsc_cmd.xml`,
1080x2160) was removed from `RAW.inc`: no loader path consumes it.

GOP Blt: op1 (BufferToVideo) copies with `FUN_25b4` then returns without
`FUN_2098`; op2/op3 also call `FUN_2098`. `FUN_2098` is only a cache flush
(`dc cvac` loop in `FUN_31d4` plus `dsb`/`isb` barriers) gated on
`(DAT_44e64|0x10)==0x12` — no DSI commit. So the op1 skip loses the flush,
not a latch. Whether cmd-mode auto-refresh (MDP commit kickoff in
`FUN_22400`) makes Blt updates appear without an explicit commit is not
proven host-side; first device bootlog is the evidence (`FUN_e908` prints
`found supported panel` or `choose last panel`).

Kernel flipping/scanout pipe (measured 2026-12-10 from the stock DTB's
`qcom,mdss_mdp@ae00000` node, reg base `0xae00000`): `qcom,sde-ctl-off[0]`
`0x2000` = CTL0 `0xae02000` (display-pref "primary"), `qcom,sde-sspp-off[0]`
`0x5000` = VIG0 `0xae05000` (xin-id 0, hence CTL_FLUSH bit 0),
`qcom,sde-intf-off` types "dp","dsi","dsi","dp" so the first DSI interface is
index 1 at `0x6b800` = `0xae6b800`. DSI controller 0 (DSIM0) is `0xae94000` (`stock-dtb:8873-8878`).
The firmware framebuffer reservation is
`cont_splash_region@9c000000` size `0x1700000` (board `screen.flip-region`).
These name the pipe XBL's DisplayDxe session left fetching the framebuffer at
`0x9C000000`; the kernel's flip start verifies that address before trusting
the pipe and falls back to copying into the firmware buffer if it differs.

DT handoff uses the existing BootShim/Sec glue (entry-argument HOB
`DAEE82E6-8090-4E72-BFB9-78C13CD4E359` is produced by our Sec patch; the stock
DisplayDxe binary does not contain that GUID). `FUN_c12c` edits the received
DT in place: appends the display cmdline to `/chosen/bootargs` and rewrites
`/reserved-memory/splash_region`; our stock DTB has no splash_region node and
that error is non-fatal (logged, then `return 0`).

## Power

PM6150 + PM6150L PMICs, `s2mu106` fuel gauge and charger, `pca9468`
direct charger. Battery and USB supplies were read live from
`/sys/class/power_supply`.

## Firmware inputs

The local stock BL package (`artifacts/android/BL/xbl.elf` reports
`A715FXXSBDXB1`; 64.6 MiB uncompressed, 51.7 MiB deflate member of the
archive.org zip) yields `abl.elf`, `xbl.elf`, `tz.mbn`, `hyp.mbn`,
`devcfg.mbn`, `aop.mbn` and the other BL members. `abl.elf` is the UEFI image; its
single firmware volume holds PEIMs, so the DXE drivers for `Binaries/a71` are
not extracted yet. `a71Pkg` currently uses the SM7150 `phoenix` binaries.

The vendor firmware blobs for XNU (ADSP, CDSP, modem, GPU microcode, WLAN) live
on the device under `/vendor/firmware_mnt/image`. `scripts/extract-files.py`
is **pending**; until it exists `proprietary-files.txt` records the list.

## Vendor kernel cross-check (2026-12-03)

The phone's own kernel source was fetched (`LineageOS/android_kernel_samsung_a71`,
`lineage-23.0`; sparse checkout at `a71/reference/sm7150-kernel`) and compared
with the port. It is the SM7150 vendor tree this phone ships, not another
device's tree.

- **Display**: `S6E3FA9_AMB667UM06` is the panel and is enabled in
  `a71_defconfig`; the port's command mode, 1080x2400, 4 lanes, 1.2 GHz and
  0x51/1..425/2-byte backlight match the panel's own dtsi. The port now sends
  the 0x51 payload high byte first: the vendor driver's `TX_GAMMA_MODE2` writes
  high then low (`ss_dsi_panel_S6E3FA9_AMB667UM06.c`), and the DCS 0x51 two-byte
  parameter is big-endian. Two gaps remain: the vendor value is a per-level
  gamma code from `samsung,gamma_mode2_candela_map_table_revA` (level 1 -> 6,
  level 255 -> 1023), not the raw level, so the port's linear 1..425 scale is
  dimmer than the phone's own at the top; and the vendor path switches to its
  HBM command set above level 255. Both need the phone before the table is
  worth encoding. Panel reset GPIO 11 and TE GPIO 10 are not driven by the
  port, which relies on the bootloader's splash state.
- **Touch**: Samsung SEC Y771, compatible `sec,sec_ts`, I2C `0x48` on the
  `qupv3_se7_i2c` controller (`0xA84000`), IRQ TLMM GPIO 9, DVDD PM6150 GPIO 4,
  AVDD 3.3 V enable GPIO 56, 4096x4096 coordinates, firmware
  `tsp_sec/y771_a71_1l.bin`. HakiOS now has a driver for it
  (`hakios/drivers/board/sec_ts.c`, feature `touch-sec-ts`), wired in the board file
  but run against a model only; see the Touch controller subsection above. (The same
  DT also carries an unused `st,fts@49` node; `a71_defconfig` selects only the SEC
  driver.)
- **UFS**: HC `0x1D84000`+0x3000 and PHY `0x1D87000`; HS-G3 x1; no UFS entry in
  the apps SMMU, matching the port's assumption. The vendor kernel powers five
  rails and `ufs_phy_gdsc` and brings up the PHY; the loader does none of that
  and depends on UEFI's `UFSDxe` having left them on. `UTRLCNR` (0x64) is not
  in the vendor header and the vendor driver uses only per-request OCS status;
  the loader writes it to drop the notifications it did not leave and prints the
  value read back, so whether the write takes effect will be visible on the
  phone.

## Display intf flush bit (measured source 2026-12-10)

DSI0 (second stock-DTB sde-intf-off entry, first dsi type,
controller 0) maps to CTL_INTF_FLUSH BIT(1) = 0x2:

- Stock downstream 4.14 Samsung A71 kernel on disk
  (a71-mainline/linux-android, LineageOS
  android_kernel_samsung_a71): sde_hw_mdss.h:234-235
  INTF_0 = 1, INTF_1; sde_hw_catalog.c:1831
  intf->id = INTF_0 + i (DTB index 1 gives INTF_1);
  sde_hw_ctl.c:50 CTL_INTF_FLUSH 0x110; :126
  intf_flush_tbl = {SDE_NONE, 0, 1, 2, 3, 4, 5}, so
  INTF_1 flush index = 1; :66/:484 UPDATE_MASK BIT(idx).
- Corroborated by mainline sm7150 dpu1 catalog on disk
  (a71-mainline/linux-mainline): dpu_hw_ctl.c:341
  BIT(intf - INTF_0); catalog/dpu_5_2_sm7150.h:212-215
  INTF_1, INTF_DSI, controller 0.

Caveat: stock-kernel sources, not a device register write;
device boot is the proof. Driver polls CTL_FLUSH only.

## Sources

- `github.com/sm7150-mainline/linux`, branch `next`: `sm7150.dtsi`,
  `sm7150-samsung-a715f.dts`
- LineageOS `android_device_samsung_a71-common` `BoardConfigCommon.mk`
- `A715FXXSBDXB1` BL package: `xbl.elf` descriptor table, `abl.elf`
- LineageOS `boot.img` for build 20261125: embedded DTB, reserved-memory
- Live `getprop`, `/proc/version`, `/proc/cmdline`, `/sys` inventory
