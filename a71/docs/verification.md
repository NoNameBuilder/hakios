# Verification record

Host-side checks only. The phone was disconnected, so nothing here is a
hardware result; each row says what it proves and what it cannot.

Date: 2026-12-03. Device: SM-A715F, serial RZ8N71R3BSA.

Paths: `hakios/`, `uefi/`, `artifacts/` and `UniXNU-a71/` are siblings under
`/home/signalss/a71`. A row that starts `python3 scripts/` runs inside
`UniXNU-a71/`; rows with `hakios/` or `artifacts/android/` are relative to the
workspace root.

## Checks run

| Check | Command | Result |
| --- | --- | --- |
| Board package | `hakios/tools/boards.py check` | `3 boards, 3 SoCs: ok` |
| Board values vs live tree | `hakios/tools/boards.py compare a71 --dts .../hw/live.dts --panel ss_dsi_panel_S6E3FA9_AMB667UM06_FHD` | `25 values as in the tree, 0 differ`; 6 are not values a tree carries (clock offsets, I/O window, firmware names) |
| Board values vs stock boot DTB | the same, `--dts ../artifacts/android/stock-boot.dts` | `19 values as in the tree, 0 differ`; 12 not in the stock tree |
| UniXNU DTS vs live tree | `python3 scripts/verify.py dts --dtb ../artifacts/android/hw/live.dts` | `checked 13 own nodes, 379 live units`, `verdict: ok` |
| Memory map | `python3 scripts/verify.py map --xbl artifacts/android/BL/xbl.elf --dtb artifacts/android/hw/live.dtb` | `xbl descriptors: 65, map descriptors: 69`, `verdict: ok` |
| Panel XML | `python3 scripts/verify.py panel --dtb artifacts/android/hw/live.dts --node ss_dsi_panel_S6E3FA9_AMB667UM06_FHD --xml Panel_ss_a71_S6E3FA9_fhd_cmd.xml --ref .../Panel_ss_ea_f10_fhd_cmd.xml` | `44 elements match the reference panel`, `verdict: ok` |
| Firmware volume | `python3 scripts/verify.py fw --uefi ../uefi` | `listed: 77, disabled: 0`, `verdict: ok`. The check now also fails unless the FV's `UFSDxe` PE32 byte-for-byte equals `uefi/Binaries/a71/QcomPkg/Drivers/UFSDxe/UFSDxe.efi` (verified to reject the phoenix file by swapping it in: exit 1, `FAIL UFSDxe in the FV is not the stock A71 binary`) |
| A71 keys (host) | `scripts/keys-test.sh` | Decoder: 10 scenarios, `all checks passed` (idle, power edge, both volume keys, three keys at once, held at load, PMIC read error, flush, missing hardware, NULL hardware, queue full). Glue: 8 scenarios, `all checks passed` (timer is `EVT_TIMER|EVT_NOTIFY_SIGNAL` at 200000, `TextIn` first with `TextIn.WaitForKey` set, installs SimpleTextIn + DevicePath + the `EFI_CONSOLE_IN_DEVICE_GUID` mark and calls `ConnectController`, late PON, no GPIO, timer/install/allocation failures, NULL PON method). Why the mark: `ConSplitterSupported` only binds handles carrying it, and `ConPlatformTextInDriverBindingStart` only installs it when the device path is already in the `ConIn` variable, which a driver loaded after BDS never is. Stock evidence: PON/GPIO GUIDs in ButtonsDxe at `0x80b0`/`0x80a0` and PmicDxe at `0x200e0`/`0x20060`; PON offset-24 call at `0x365c`; PMIC GPIO offset-56 call at `0x36cc`; the built `A71KeysDxe.efi` carries the four GUIDs. `verify.py fw` repeats the GUID check on the PE32 inside the FV. Not hardware: the PMIC and boot services are modelled by the harness. |
| HakiOS payload | `python3 scripts/verify.py payload` | `verdict: ok`: XNUP magic, declared size, 3 entries, first is `loader.efi`, its bytes equal `hakios/arch/arm64/boot/loader.efi` (sha256 `d3153a14f19ddf67`), kernel entry non-empty, total 18,513,760 bytes inside the 64 MiB window. Catches a payload built before the loader. |
| HakiShim loader start | `llvm-objdump -d uefi/Build/.../HakiShim/DEBUG/HakiShim.efi`; `verify.py payload` | On the phone `gBS->LoadImage` of the payload loader never returns (sec_log ends at the LoadedImage install, before `CoreLoadPeImage` finishes), so `StartLoaderMapped` maps the PE32+ by hand: allocate `SizeOfImage`, copy headers and sections, apply DIR64 relocations for the delta vs the link base `0xA1000000`, `InvalidateInstructionCacheRange`, call the entry RVA (`0x218c`) with `(ImageHandle, gST)`. The loader uses no LoadedImage/DeviceHandle/FilePath. Each stage is traced to sec_log (`loader: icache flushed, calling entry`). Not hardware-confirmed yet. |
| A71 keys WaitForKey event | `scripts/keys-test.sh` (fake boot services now mirror `CoreCreateEventInternal`) | The DXE core rejects `EVT_NOTIFY_WAIT` with a NULL notify function. The driver shipped that for `TextIn.WaitForKey`, so on hardware every load ended `start failed: Invalid Parameter` and no key protocol was ever installed; the host fake used to accept the call, which is why the harness stayed green. Driver now passes a no-op notify; harness rejects NULL-notify WAIT/SIGNAL events and asserts the WaitForKey notify/type. |
| SEC entry | `python3 scripts/verify.py sec --efi ../uefi/Build/a71Pkg/DEBUG_CLANGPDB/AARCH64/Sec.efi` | `ok SEC entry passes its argument in x0`, `verdict: ok` (the argument is the Sec image, not the FD) |
| Boot image | `scripts/boot-test.sh flash` (firmware, then `./unixnu bootimg --uefi ../uefi -D ../UniXNU-a71`, then `adb shell dd`) | 2026-12-03, `ufsdxe-test`: `boot.img` 8,818,688 bytes, `2000e4ec37938353de8be02d54c93553970090888278cc6295c5e9a385336ea6`; its FD `dcf4ac0c05d1caf2`; `fw`, `sec`, `fd` and `bootimg` all `verdict: ok`; written to `boot` and the readback matched (`7b6eae79becd5fe7cecc6f197eaa9de7`) |
| HakiOS kernel build | `kernel/build.sh -j6` | `built kernel at .../DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837` |
| HakiOS image | `make image DEVICE=a71 DEFCONFIG=phone_ufs` | `build/images/a71/a71.payload`, command line ends `ufs=2` |
| Host test suite | `hakios/workbench/run.sh` | 197 sections ran; the only red is `boards_test.py::test_the_repository_names_no_phone`, because upstream `common` tracks the `redmi-note-10-je` package (not this port's code). One timing-sensitive `touch_ft5x06_test` scenario failed under load; it now waits for two looks and passes 24/24 |
| SEC Y771 touch driver (host) | `hakios/workbench/touch_sec_ts_test.c` (built and run by `hakios/workbench/run.sh`) | 12 scenarios pass against a model of the chip on the fake I2C bus: boot argument absent, look only (nothing powered, and the pins as found after the run's end), ready and one finger, several fingers, a lift that names another type (a palm's release still posts UP; a jig's press posts nothing), an empty stack, an invalid event, an overflow, the pins the other way round (given back as found), a chip that stops answering, the bus and both supplies given back at the end (AVDD's pin as found, DVDD disabled again), and a run's end while the chip is still being brought up (both supplies off, the pin as found). Not hardware: the chip is a model written from the vendor driver's registers. |
| SEC Y771 board check | `hakios/tools/boards.py check` | covers the `touch-sec-ts` feature (refused without `touch-i2c { }`, and without `pins { }` and `spmi { }` in the SoC file) and a `dvdd` whose peripheral is not 0xc0 to 0xcf |
| Mutation checks | the five `workbench/mutate.sh` cases at the end of `run.sh` | 5/5 in the wanted exit codes (the full run stopped at this section, so they were run again by hand) |

## The vendor kernel

`LineageOS/android_kernel_samsung_a71` (`lineage-23.0`) is the SM7150 source
this phone ships. It was fetched on 2026-12-03 into
`a71/reference/sm7150-kernel` (sparse checkout) and used for the second half of
the hardware audit: panel and backlight, SEC Y771 touch wiring, UFS link and
rails. Its DTS is `arch/arm64/boot/dts/samsung/sm7150-sec-a71-eur-overlay-r07.dts`
plus `arch/arm64/boot/dts/qcom/sdmmagpie*.dtsi`; the findings are in
`docs/hardware-baseline.md`, "Vendor kernel cross-check". The only value the
audit changed is the backlight byte order (now MSB first); the other findings
are gaps, not wrong values.

## LineageOS and stock

`boot-lineage-backup.img`, `boot-lineage-current.img`, the stock boot image
`/home/signalss/a71-work/boot-stock-a715f.img`, and `stock-boot.dtb` all carry
the same device tree: extracted DTB
sha256 prefix `451e5946f841fab9` for the three boot images, and `stock-boot.dtb`
decompiles to the same nodes (the file has 173 bytes of trailing pad). The
LineageOS boot image is a locally built `Linux version 4.14.336` kernel. So one
DTS check covers both the stock ROM and LineageOS.

## The UFSDxe binary

The board uses the phone's own driver, extracted from the stock `xbl.img` DXE
firmware volume:

| | |
| --- | --- |
| Source | `artifacts/android/partitions/full-20261202/xbl.img`, gzip GUIDed section, inner DXE FV |
| FFS file | `0D35CD8E-97EA-4F9A-96AF-0F0D89F76567` (`UFSDxe.efi`, `UFSDxe.depex`) |
| PE | 114,688 bytes, sha256 `064d4a6b9c5c28cba54082533be379049261a2a3e3812febd55802c46a038778` |
| DEPEX | `02 d0c7e5f4 39d2 cb47 aacd 7f66ef763238 08`, i.e. `PUSH f4e5c7d0-d239-47cb-aacd-7f66ef763238; END` — `gEfiSMEMProtocolGuid`, not a UFS protocol (the on-disk bytes are little-endian) |

`scripts/extract-stock-ufsdxe.py` reproduces it from the stock image. The
extracted bytes were checked against the built `FVMAIN.Fv` FFS section: same
sha256, and the rebuilt DEPEX section is 22 bytes on disk (18-byte expression
plus header).

The DEPEX is satisfied without a new driver. `SmemDxe` (FFS GUID
`F541D663-4A48-40AA-AABF-FF158CCAE34C`) installs `gEfiSMEMProtocolGuid` with
`InstallMultipleProtocolInterfaces` at PE RVA `0x12b8`-`0x12d4`; its own DEPEX
is `TRUE`. In the built FV's APRIORI file it is entry 10 and UFSDxe entry 28,
so the protocol exists when UFSDxe dispatches. `scripts/verify.py fw` already
fails if `SmemDxe` leaves the list.

The phoenix (SM8250) `UFSDxe.patched.efi` (sha256 `84d07d59...b2d3`) is not
used. Its IOMMU create at RVA `0x2488` is already `mov w0,#0; ret`
(`00008052c0035fd6`), so the attempt-5 `TZBSP_ERR_FATAL_SMMU_FAULT` was not
that create; it is the phoenix SoC configuration running on SM6150. The
2026-12-03 test boot with that file ended at `Loading driver ... UFSDxe.efi`
(two `ProtectUefiImage`/SMMU records in the saved `sec_log`) and then reset.
Full evidence: `artifacts/android/uefdxe-attempt-20261203/`.

### What the factory log proves

`logfs.img` from the same attempt holds one `UEFILOG1.TXT` (32 KiB, no NULs)
and 24 files under `SMD/`. Every timestamp is 2020-06-16 or earlier, and the
text says `UEFI Ver : 5.0.200617`, `Boot Cycle : 1`, `VB2 ... boot state is:
green`, `unlocked 0 times`. The phone is `orange`/`ulcnt=1` now, so this is
pre-unlock factory residue, not a record of the test boot. The 2024 stock ABL
also logs `BDS: LogFs sync skipped, Unsupported`; the factory image never
synced, and the Mu build's `EnableLogFsSyncInRetail=1` did not get far enough
to write. So absence of a test-boot log in `logfs` is expected and does not
contradict the `sec_log` SMMU fault.

| Build | Sha256 |
| --- | --- |
| `FVMAIN.Fv` with the stock driver | `027b58040a9323290a7c5edcf3c1e4829af74f17ec62d5482a236e0b43de4da3` |
| `SILICIUM_UEFI.fd` with the stock driver | `6c99a76d5780bf66d87c2efe9b5a5f986054bf8e944948c5b5f51ed6e289084b` |
| `boot.img` with the stock driver | `ee378706a8beaa501d9eb8c6ccc5178216e8f8f3f5eedd97b16c52c985831821`, 8,814,592 bytes |
| `SILICIUM_UEFI.fd`, main (UFSDxe out) | `8836f6e470c5d0d3ff205f07bad83f930dddcecd2559fa9a5097acc91bbab025` |
| `SILICIUM_UEFI.fd`, phoenix test | `31f920b9fa4dec44c9fd05262cdb256233cd861af662b0d4ad1dd5ceec034515` |
| `FVMAIN.Fv`, phoenix test | `82dd5d86a7786eebd6b0dc2b3bd787685c9e7e3f4e6fcffc4b1e2973b0e1e1b1` |

`fw` reports `listed: 76, disabled: 0`; `sec`, `fd` and `bootimg` all return
`verdict: ok` for this build. The three files are kept with their hashes in
`artifacts/android/ufsdxe-stock-20261203/`.

Flashed on 2026-12-04 to `boot` only (`/dev/block/sda21`, serial
`RZ8N71R3BSA`, `ro.product.device=a71`); the readback sha256 matched the
image. The LineageOS image it replaced was saved first as
`artifacts/android/partitions/boot-lineage-20261204.img` (64 MiB, sha256
`cdacc97177b3b81e20fc6a6a97746be3e37f9dfe6f5053e3d5bb21abdbb9341b`). The
phone was not rebooted by the flash.

A rebuild on 2026-12-04 produced `SILICIUM_UEFI.fd` `5fe2a9ab89cbe290…`
(`FVMAIN.Fv` `ae10a227…`); its decompressed FV differs from the flashed
`6c99a76d…` in one 8-byte PDB GUID only, so the flashed image is current.

## Values audited against the live tree

Matched, nothing to change: `platform { io-base, io-size }`, the SPMI window and
`ee 0`, the two TSENS blocks (`0xc263000`, `0xc265000`), the UFS host base
(`0x1d84000`), and the PON/volume key IDs.

Corrected in the configuration map, from the A71's own XBL config text (see
`docs/hardware-baseline.md`): `TzAppsRegnSize` `0x02200000` -> `0x04B00000`,
`DDRInfoNotifyFlag` `1` -> `0`, and the foreign
`EnableSecurityHoleForSplashPartition` key removed. A boot image built after
this change has not been run yet.

Corrected: the commented `adsp { }` block in `board.dts` carried the stock-boot
region `0x95700000+0x1e00000`, but the bootloader relocates it; the live tree
has `0x97f00000+0x2800000`. The block stays disabled.

Not wired, and why: GPU (HakiOS `adreno.c` is A660; the A71 is Adreno 618),
mic/codec (reset is
LPASS LPI GPIO24, not a TLMM pin), speaker (TAS2562, HakiOS has AW88261), haptic
(PM6150 LDO, HakiOS has AW86927), camera (different PMIC rails and sensors),
Wi-Fi (WCN3990 `icnss`, HakiOS has `icnss2`), CPU frequency (OSM block exists but
is unproven on SM7150). Touch is wired now: the A71's controller is `sec,sec_ts` at i2c
`0x48` and the board lists `touch-sec-ts`; `st,fts`, `synaptics` and `melfas` in the
live tree are unreachable references whose drivers are not built, `ist40xx` is
disabled, and HakiOS's `drivers/board/sec_ts.c` has only run against a model.

One phoenix driver has no part on this board: `AW8624Dxe` logs
`[AW8624Dxe]: AW8624EntryPoint enter` and `fwload - ERR - fail!` on every boot. The A71's haptic is a PM6150
LDO, so the driver has nothing to bind; the error is harmless and the driver is
left in the FV rather than removed untested.

## Values changed in this pass

| File | Value | Source |
| --- | --- | --- |
| `hakios/.../a71/soc.dtsi` | `gcc-disp-ahb-cbcr = <0x00b00c>` | vendor kernel `drivers/clk/qcom/gcc-sdmmagpie.c:1467` (`gcc_disp_ahb_clk`, `.halt_reg` at 1468); the live tree's GCC is `qcom,gcc-sdmmagpie` |
| `hakios/.../a71/soc.dtsi` | `dispcc-mdss-gdscr = <0x003000>` | mainline `dispcc-sm7150.c:893`, same SoC; 4.14 keeps the GDSC in the display driver, so the vendor tree does not corroborate it |
| `hakios/.../a71/soc.dtsi` | `dispcc-mdss-ahb-cbcr = <0x002080>` | vendor kernel `drivers/clk/qcom/dispcc-sdmmagpie.c:577` (`disp_cc_mdss_ahb_clk`, `.halt_reg` at 578); mainline has it too |
| `hakios/.../a71/board.dts` | backlight `dcs`, command, `min 1`, `max 0x1a9`, 2 bytes, msb-first | live `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD`: `bl_ctrl_dcs`, `dsi_cmd_mode`, `bl-min-level 1`, `bl-max-level 0x1a9`; the vendor panel driver writes 0x51 high byte first, and the value it writes is a gamma code, not the raw level (see the cross-check in `hardware-baseline.md`) |
| `UniXNU-a71/dts/a71.dts` | exported DRAM ends at `0x1FCB00000` (`0xA2B00000`+`0x15A000000`) | live second bank `0x140000000`+`0xBCB00000`; XBL `DRAM Above Kernel` length |
| `UniXNU-a71/socs/sm7150/dts/sm7150.dtsi` | timer PPIs `1,2,3,0`; file carries flag `0xff08`, live tree `0xf08` | live tree; the node is `status = "disabled"` and inventory only |
| same | UART compatible `qcom,msm-geni-console` | stock boot DTB |
| same | UFS `reg` also carries `0x1d90000`+`0x8000` `ufs_ice` | stock boot DTB `reg-names = "ufs_mem", "ufs_ice"` |

Two builds of the same tree are not byte-identical: the only bytes that differ
are the 8 varying bytes of the CodeView `RSDS` PDB signature one linked driver
carries (FVMAIN at `0x34966`; the FV itself is otherwise the same, and the outer
FD then differs only because that FV is compressed). The hashes below identify
the archived copy, not a reproducible build; rebuild and compare FVMAIN with
`cmp -l` if that matters.

## Artifacts

| File | Size | sha256 |
| --- | --- | --- |
| HakiOS kernel `mach.development.bcm2837` | 18,421,856 | `6fef737f6e92c768c892dd2d6eea32e5c9532c90600b1e7fbd6b2a79dcee253e` |
| HakiOS payload `a71.payload`, `ufs=2` | 18,513,768 | `c46e24e685f48520011d95ec612293bcaf4f25ea1fe0f28477bebbc2fe10fbf7` |
| HakiOS loader `loader.efi` inside it | 91,648 | `d3153a14f19ddf67f3c5e1252cc06ec11705d362833e1b5e708b11d2e97035dc` |
| HakiOS payload before it | 18,512,552 | `6baa6d8cf1d52570952725994e19e1cf5d81a739d3d3a79758c1ba751d9a0873` (kept at `a71/artifacts/a71-payload-pre-ufs.payload`) |

The payload manifest names the same kernel and loader hashes, so the payload
carries this build. The loader changed after the 2026-12-02 run: the log write
now refuses a length past its staging buffer and a controller whose doorbell
did not clear, and the exception hook cannot re-enter itself. It has not been
flashed.

## Before the UFSDxe flash (done 2026-12-03)

The GPT was saved first (`sgdisk --backup`, plus the raw head and tail and partition 32's type and
unique GUID `1B81E7E6-F50D-419B-A739-2AEEF8DA3335`): `artifacts/android/partitions/gpt-20261203/`
with `MANIFEST.txt` and hashes. The `boot` partition as it was is
`artifacts/android/partitions/boot-current-20261203.img` (64 MiB, md5
`14393dbfc234804086e4a93d4e4639dc`).

## When the phone is back

1. `adb devices` / `fastboot devices`: the serial must be `RZ8N71R3BSA`. If it
   says `RFCYA09Y8GE`, that is the other phone; stop.
2. In TWRP, `sgdisk --backup=/tmp/sda-gpt.bin /dev/block/sda` and pull it, then
   `sgdisk --print` to record partition 32's GUIDs (still missing from
   `docs/darwin-root.md`). Also save the raw head and tail sectors from that
   doc; they restore the table if `sgdisk` is not in the recovery.
3. Back up `boot` again if the image on it changed since
   `artifacts/android/partitions/boot-hakios-old-20261203.img`.
4. The `ufsdxe-test` firmware needs a boot image; build it from that branch
   (`./unixnu bootimg --uefi ../uefi -D ../UniXNU-a71`) only after the user
   confirms the flash. It writes `boot` only.
5. Watch the boot. Success is: the EDK2 log passes `Loading driver ...
   UFSDxe`, prints `ufs: ... partitions of the phone's storage`, and the HakiOS
   loader reports the partition list. Failure is a reset whose last logged line
   is the evidence to save.
6. Once a UFS block device exists, `logfs` becomes writable and later panics
   survive in it; check that before relying on a camera capture.
7. The main firmware now also carries the configuration-map correction
   (`TzAppsRegnSize`, `DDRInfoNotifyFlag`, the removed splash key); it has not
   booted yet. Test it after the UFSDxe result and before any `userdata` write.

## What a normal boot writes

One write path exists on every boot and none of it is a boot partition: the
loader saves its own log, and the last kernel log at `KERNEL_LOG_OFFSET`, to
the partition named `logfs` on this phone (`logdump` on the other boards; both
names are now tried). It is a dedicated 8 MiB partition and it is written from
its first block, inside its own bounds. With both names absent nothing is
written and the kernel log goes to the console instead.

That write is now behind the same check as the main log: the loader looks at
the UFS controller's transfer list first and writes nothing, panic log
included, when the kernel's own list is still in it. Before this pass the
panic-log write came ahead of that check; this pass moved it behind, and the host
test covers it.

Nothing else can write without a deliberate key: with no `storage { }` in the
board file the loader refuses every write from the kernel (`ufs_write=1`), and
the kernel's own driver has no enabled write window either. `userdata` is not
touched by a boot.

### RAM userland, second image (host-verified, not flashed)

`init`/`child` rebuilt from the current `hakios` sources: `libmini`'s
`usleep` now polls `gettimeofday` instead of sleeping in `select()`, and the
fork-child `execve` failure path prints the errno number. Both binaries were
converted to dyld-less `LC_UNIXTHREAD` form, packed into a fresh 4 MiB APFS
ramdisk (`A71RAM`), and the payload and boot image rebuilt from it
(`boot.img` 8876032 bytes, sha256 `a9c0434bf6b18c1ee6c5647370adc8db21bfae412e6ff2f6f6b63286e3bbf0f7`).
The cmdline also carries `wfe_mode=0`: on this development kernel that turns
off the idle loop's proximate-timer WFE wait (a WFE with interrupts masked
may ignore a pending timer interrupt entirely), leaving the plain WFI path
for kernel timeouts.

Host checks on this image: cross-compile, link and conversion clean with
`-Wall`; the `child` and `launchd` bytes read back out of the APFS image are
byte-identical to the staging files; `verify.py payload` and
`verify.py bootimg` verdict ok; `scripts/keys-test.sh` verdict ok.

Still open, both from the first RAM boot's photo: a pure timeout sleep in
pid 1 (`usleep` via `select`) never woke, while event waits (fork/wait,
pipe) worked. The generic GICv3 timer path is present in the built kernel
(`gic_irq_handler`, the `gic: v3 ... virtual timer on PPI` line, and the
`PE_init_cpu` → `pe_init_fiq` chain in source), and the loader device tree
names the SM7150 distributor/redistributor the kernel maps, so delivery of
the decrementer interrupt on the phone is unproven rather than disproven:
the busy-wait sidesteps it for the pid 1 checks until a boot log shows the
`gic:` line and a timeouts section completing. Separately,
`execve("/bin/child")` returned 14 (EFAULT) with the child bytes proven
good; `LOAD_FAILURE` maps to EBADEXEC in the kernel, so the fault is a
pre-commit bad-address copy whose exact site needs a kernel trace on a
future boot. Nothing in this image has been flashed.

### Deep audit: userdata images found, write-first bug, storage node (2026-12-08, host only)

The iOS 16.5 images this port was waiting for are on disk inside
`/home/signalss/oneios-delivery/OneiOS_iOS16.5_20F66_iPhone10-3.tar.zst`. Extracted to
`tmp/ios-check/` and verified on the host:

- `os.img` 5,628,755,968 B sha256 `9f430a582b86dd422bba74b66b16b1e0311af570a533b87e4b17014e996579a3`
  (= IPSW `096-04088-077.dmg`, manifest in the tarball names it so)
- `systemos.img` 2,726,297,600 B sha256 `2279bf443856fcb6a3f00b1fa06a32ba02a66fdf6ab6b12019462c7498aafdd3`
  (= `096-04666-078.dmg`)
- `app.img` 10,485,760 B sha256 `6b9d1f09e9b181cd4524df4cebe33be33000cb14bfd06ab4deb50590507a04e5`
  (= `096-03536-083.dmg`)

All three match `docs/darwin-root.md` exactly. `apfs.py info` reads each container clean
(0 bad checksums): system volume `SydneyF20F66.D22D221OS`, 142,299 files, `/sbin/launchd`
present; system cryptex 1,094 files with `dyld_shared_cache_arm64` + parts under
`System/Library/Caches/com.apple.dyld`; app cryptex 690 files.

Critical bug found and fixed in this pass: `docs/darwin-root.md` specified
`write_first = 1375000`, past the system volume only. The flash layout is three containers
back to back (system 1,374,208 + OS cryptex 665,600 + App cryptex 2,560 = 2,042,368 blocks,
`hakios/tools/darwin-write.py`'s `SYSTEM_END`), so kernel writes from 1,375,000 would have
corrupted the OS cryptex. The `storage { }` node added to `a71/board.dts` (this repo) and its
assembled copy uses `write-first = <2042368>`, the GPT type/unique GUIDs
(`1B81E7E6-F50D-419B-A739-2AEEF8DA3335` both, from
`artifacts/android/partitions/gpt-20261203/partition-32.txt`), first 2475264, last 31218654.
`hakios/firmware/a71/darwin.json` (gitignored, local only) carries the same identity for
`darwin-write.py`; its arithmetic reproduces the backed-up 19,802,112 start sectors,
229,947,128 sectors and 117,732,929,536 bytes.

Host verdicts this pass: `workbench.boards_test` 86 tests OK (after fixing its stale
tracked-board expectation, which omitted the tracked `redmi-note-10-je` package);
`workbench.tools_test` 22 tests OK. A full `make test` was stopped at its QEMU loader-boot
section per the no-QEMU rule; its non-QEMU sections up to that point passed
(device packages, mkboot, boards generation).

Also corrected in `docs/darwin-root.md`: the boot path is the designed stage0/`flash_root`
flow (`ufs=2 root_apfs=ufs_darwin`, kernel root stays the RAM Boot volume, cryptexes grafted
from flash containers 1/2), not a direct `rootdev=disk0` mount. Nothing
has been written to the phone's flash.

### Deep audit: Boot+small ramdisk, stage0 fallback, userdata boot image (2026-12-09, host only)

Both pieces the previous entry recorded as missing are now built and host-verified:

- `stage0` (hakios `fb20d62`) mounts `/dev/md1`, else `/dev/md0,c=1`: the A71 loader
  publishes no `md1` (no resident-image channel), so the small image rides as container 1
  of the payload ramdisk. Error paths print the numeric errno.
- The payload ramdisk is that two-container image: Boot volume (`/sbin/launchd` = stage0,
  the `flash_root` mount points) + small image (init, demo job, `/etc/rc` =
  `exec /sbin/launchd.darwin`), 4 MiB + 4 MiB, built by the now-committed
  `scripts/mk-ramdisk-userdata.py` / `scripts/repack-userdata.py` /
  `scripts/unixthread.py` (hakios-devices `2e03713`). Rerunning the repo scripts
  reproduces the installed `a71.payload` byte-identical (kernel, loader, cmdline and
  ramdisk entries all equal).
- `flash_root`'s failure mode read in source: if `ufs_darwin` is absent it prints the
  mount error and returns; init's checks still run on the RAM root and `/etc/rc`'s exec
  fails and halts. So the userdata image is a safe incremental test of stage0/init before
  the partition is renamed.
- Two `boot-test.sh` bugs found and fixed: it ran `verify.py payload` with a cwd-relative
  path (now cds to its own dir), and its build step omitted the packaging tool's
  `payload` step, so a repacked `a71.payload` silently did not reach the boot image
  (now `build firmware payload`). Only the payload step wraps changed payloads;
  `bootimg` alone reuses the previous `payload.img` — the first packed candidate
  (`f495a7ce…`) still carried the old single-container ramdisk and was discarded on
  that evidence (`strings` on `payload.img` showed no `root_apfs`).
- Final userdata boot image: 8,888,320 bytes, sha256
  `0c4365461ca8f31b0f77f16f291dcce7df812782d6f9470049c29e6db52a11da`.
  `verify.py bootimg` verdict ok (ramdisk 7,440,192 bytes compressed in 128 chunks;
  the old image's was 7,427,944). It is **not flashed**: the earlier RAM image
  (`a9c0434b…`, timer/execve question) goes first, then the partition rename and image
  writes (explicit go-ahead), then this one.

- Loader/UEFI deep audit (2026-12-09, host-only): `ufs=2` without `bootcpu=` put the
  kernel on the loader's own core, where the block service (the loader core's watch
  loop) can never answer it — 20 s timeout, storage off. The loader now picks the
  nearest off core itself; the payload also carries explicit `bootcpu=7`.
  DT writer depth/name/padded bounds and the return-slot/kernel-live scans are
  bounded. HakiShim's manual PE map now bounds headers, sections and relocations
  against the image, reads the payload in a loop, and frees its fixed-address pages
  so a menu retry can re-enter; A71KeysDxe no longer reads an untouched `0xFF`
  sentinel as a press. `verify.py fw` had three harness holes: the assembled-tree
  search was one directory short (4 INFs unresolved, 73 listed instead of 77),
  unresolved enabled INFs did not fail the verdict, and `!else`/inactive `!if`
  branches in `DXE.inc` were never checked (SimpleFbDxe unlisted, the two banned
  drivers unchecked). Now: 78 listed, 2 disabled, verdict ok.
- Superseding userdata boot image: sha256
  `729168f828138af7a8fdefef7c1f6fc436cef81144d62ef256792ae2029cb366` (carries the
  loader and UEFI fixes above; `boot-test.sh build` EXIT=0, all verdicts ok).
  Still not flashed: RAM image `a9c0434b…` first (timer/execve question), then the
  partition rename and writes on explicit go-ahead, then this one.
- Cryptex mount collision (2026-12-09): `init/init.c mount_cryptex` accepted any
  APFS mount from `md0,c=1`; on the A71 that container is the small hakios image
  (no md1), so the OS cryptex would have been the small image and the shared
  cache never found. Fixed: candidate must contain `System/`, else unmount
  (libmini SYS 159) and try flash. Userdata image with fix sha256
  `2eb898704b1b90c27c61fd717a7dfa4c15da48a489a3f919b478c479eb59f877`.
- Storage gate re-verified vs GPT backup (GUIDs, LBA 2475264–31218654,
  write-first 2042368); libmini `usleep` borrow correct by u64 wraparound.
- `thread_userstack` STATE64 cast fixed (`status.c:2386` read sp at offset 52
  instead of 248). `kernel/verify.sh` verdict: `ok: xnu-12377.121.6 + 206
  overlay files + 7 patches assemble and export back unchanged`. Rebuilt kernel
  disassembly: STATE64 branch `ldr x8, [x2, #0xf8]`. Image with fix sha256
  `4852a95418e83a54881cade26dff3636cb5171fdfc221aa0481a4adfc88f5f56`.
- Recovery note (2026-12-09): the whole `a71/` tree was deleted on the host and
  both checkouts re-cloned from GitHub (`common 4e77fac5`, `devices ce1004d1`);
  the four local-only commits above were reapplied by hand (hakios `648380fd`,
  `f8ca4a1`). Lost with the tree: `artifacts/` (partition backups — GPT values
  above survive in `board.dts`/docs), the uefi checkout, xnu tree+deps,
  `tmp/ios-check` images (re-extractable from oneios-delivery tar), built
  payload/boot images. Nothing was flashed from the lost tree unrecorded:
  images `a9c0434b…`, `729168f8…`, `2eb89870…`, `4852a954…` hashes recorded here.
- Recovery rebuild (2026-12-09, after the deletion): checkouts restored
  (`hakios`, `hakios-devices`, `UniXNU`, Mu-Silicium fork `uefi-sheng` +
  submodules Mu/Mu_OEM_Sample/Mu_Basecore/Silicon). iOS 16.5 images
  re-extracted, sha256 match records exactly. Identity blob recovered by
  HTTP range-extraction of `DeviceTree.j120ap.im4p` from iPadOS 17.7.11 IPSW
  (6.8 GB file, zip64 central directory); blob 3972 bytes, exact pre-deletion
  size. Kernel rebuilt (18421856 B, STATE64 disassembly `ldr x8, [x2, #0xf8]`),
  loader rebuilt with real identity (92672 B), init/child/stage0/var_store
  rebuilt to identical pcs (`0x10000bbb4`/`0x1000052d4`/`0x1000052fc`/
  `0x100009330`), ramdisk 8388608 B (Boot 4194304 + small 4194304), payload
  26907464 B with identical entry sizes, `verify.py payload` verdict ok.
  UniXNU submodule `drivers/NativeMetal` pinned commit was force-pushed away
  upstream; repinned locally to HEAD `e6fc480` (external tool checkout only,
  a71 build does not use it). `artifacts/` (xbl.elf, live.dts, partition
  backups) remains lost; GPT values survive in `board.dts`/docs above.

## Boot-image rebuild after tree deletion (2026-12-09, host only)

- Packaging tool is `gta4lunix/UniXNU` `main` (`5bf5fe8d`), not Droid-VM:
  only the fork has `soc` feed kind, schema-2 ADT, and `uefi-chunks` bootimg
  ramdisk encoding. Twelve submodule pins there were force-pushed away
  upstream (ArmCpu, ArmDTPlatform, ArmVirtPlatform, DarwinBoot,
  GopFramebuffer, SoftwareAES, kits/AdrenoFirmware, AdrenoPM4, AirNir,
  ArmSmmu4K, VerifiedRoot, XnuPrelink); repinned to remote HEADs in the local
  UniXNU clone only (staged, uncommitted; pins not recorded upstream).
- Hakios-only payload support was a lost local patch; rewritten minimally in
  the UniXNU clone (`build_hakios_only` in `scripts/unixnu/payload.py`,
  70-line diff saved as `scripts/unixnu-payload-hakios.patch` in this repo).
  Resulting FAT payload verified with mtools: volume `A71ENTRY`,
  `EFI/HakiOS/haki.payload` 26907464 B, `EFI/HakiOS/loader.efi` 92672 B,
  `EFI/UniXNU/unixnu.toml` 435 B with the single `hakios` efi entry
  `fv:64478724-56DA-44F8-A2D8-0ADCE48D4F4D`, `timeout = -1`.
- UEFI checkout is upstream `Project-Silicium/Mu-Silicium` `main`
  (`f00902f7`), whose `BootShim.S` blob `4d20855` matches the preimage of
  `uefi/patches/handoff-and-seclog.patch`. The `SiliciumPkg.dec` hunk context
  was stale (upstream added `gUsbControllerInitGuid`); fixed in the patch.
  `scripts/install-uefi-platform.py` then applies cleanly:
  `applied handoff-and-seclog.patch`.
- Firmware build is BLOCKED on lost stock DXE binaries: `EnvDxe.efi` and the
  other prebuilt PE32 files under `uefi/Binaries/a71/` were untracked
  extracts from the stock `xbl.img` and died with the deleted tree (only
  `.inf`/`.depex` are tracked). Build error verbatim:
  `EnvDxe.efi is not found in packages path`. No copy exists on this host
  (bounded search; the only other `xbl.img` is SM-S931B, wrong device).
  Recovery needs a read-only pull of the `xbl` partition from the phone,
  then `scripts/extract-stock-drivers.py`.
- The appended stock DTB (`scripts/a71-stock-dtb.dtb`, 388050 B from the
  stock boot image) is likewise lost with `artifacts/`. A DTB compiled from
  this repo's own `dts/a71.dts` + `socs/sm7150/dts/sm7150.dtsi` (2.6 KiB,
  `dtc -I dts -O dtb -i socs/sm7150/dts -i dts dts/a71.dts`) is a labelled
  substitute only: the fork bootimg patches `/chosen` initrd nodes into
  whatever DTB is supplied, but this is NOT the hardware-confirmed stock
  DTB and must be replaced by a re-pulled stock DTB before any flash test.
  sm7150-mainline DTS was tried for size and discarded at user direction;
  no mainline values are in the boot path.
- No image was built or flashed this cycle. Next device session must first
  re-pull (read-only): `xbl` partition, stock `boot` DTB, GPT backup,
  live DTS — restoring `artifacts/` — before the firmware rebuild.

## Stock BL archive restores DXE binaries; boot image rebuilt (2026-12-09)

- User supplied
  `BL_A715FXXSBDXB1_A715FXXSBDXB1_MQB77793475_REV00_user_low_ship_MULTI_CERT.tar.md5.zip`
  (48.6 MiB). `xbl.elf.lz4` (2752506 B) decompresses to `xbl.elf`
  sha256 `abd42e71ecc2f73148ded6aa9f17c860f3dd1d3cded9bcd660653510dc8f3500`.
  `scripts/extract-stock-drivers.py` on it: 42 drivers extracted,
  `missing 0`; the 42 `.efi` files under `uefi/Binaries/a71/` are gitignored
  extracts (only `.inf`/`.depex` tracked, 84 files). `xbl.elf` copied to
  `artifacts/android/partitions/full-20261202/xbl.elf` (the `artifacts/`
  dir lives beside the repos; restore the rest from the phone when back).
- Critical bug found+fixed (loader log write): `logstore.c`
  `find_log_partition()` hardcoded `u"logfs"` as a fallback name, so on the
  A71 (log partition `logdump` absent) the loader wrote its staged log over
  Samsung's `logfs` block 0 on every kernel return — direct violation of the
  never-write-logfs rule. Fix: `wants[] = { LOG_PARTITION }` only; boards
  wanting logfs pass `-DLOG_PARTITION='u"logfs"'` at build time
  (hakios commit local). Loader rebuilt 92160 B; UTF-16 `logfs` hits in new
  loader.efi: 0 (old payload loader: 1), `logdump` hits: 1. New harness
  `scripts/verify.py logstore`: verdict ok on fixed source, and on a
  re-broken copy `FAIL wants[]... verdict: 2 mismatches` (exit 1).
- UEFI checkout (upstream Mu-Silicium main) BootShim lacked two uefi-sheng
  behaviours the fork packaging assumes: `_StackSize` was `FD_SIZE`, not
  `FD_SIZE + (_Payload - _Head)`, so `./unixnu bootimg` failed with
  `the ARM64 image header does not describe the shim plus the firmware
  volume`; and `_Entry` had no icache clean after the FD copy loop. Both
  ported into `uefi/patches/handoff-and-seclog.patch` (regenerated, 216
  lines; `git apply --check` clean against the pristine checkout).
  Manual shim compile check: len 352, magic at 56, quads
  `(0x9fc00000, 0x300160)`, match True.
- Two stale harness probes fixed against the fork, contracts re-verified in
  source: `verify.py fd` probed `UNIXNURAMDISK: enter` (fork dropped it);
  new probe `UNIXNURAMDISK: no entry argument HOB` is in
  `UniXNURamDiskDxe.c` and the built `.efi`; FILE_GUID
  `75CA63AD-FBAE-4A06-92A0-F937C671251D` and HOB GUID `DAEE82E6-…` unchanged.
  `verify.py bootimg` hardcoded shim length 272; now checks the ARM64 header
  contract (magic at 56, image-size quad == shim+FD total) instead.
- Boot image rebuilt host-side (firmware via `boot-test.sh build`, then
  `unixnu bootimg` after the probe fix; full `boot-test.sh build` rerun
  still owed once CPU is free): `boot.img` 8478720 B, sha256
  `5ce932b60c8913e59a8c50414013708531478fd0fc117d3d119aa135b8ab6e55`.
  Verdicts verbatim: keys `all checks passed`; fw `listed: 78, disabled: 2`
  `verdict: ok`; payload `verdict: ok` (108 DIR64); sec `verdict: ok`;
  fd `verdict: ok`; bootimg `ok shim + firmware — inner 3146080 bytes, fd at
  352`, `ok ramdisk geometry — logical 0x8000000 chunk 1048576 chunks 128`,
  `verdict: ok`. FAT payload re-read: `haki.payload` 26906952 B,
  `root_apfs=ufs_darwin bootcpu=7` hit 1, UTF-16 `logfs` hits 0.
  Caveat unchanged: appended DTB is 2748 B, compiled from this repo's
  `dts/a71.dts`, NOT the stock 388050 B DTB (lost; BL archive has no boot
  image). Do not flash-test until a stock DTB is pulled (device boot
  partition or AP firmware) and bootimg is rebuilt with it. No device was
  attached (`adb devices` empty); nothing flashed.

## Userdata re-verification + full build rerun (2026-12-09)

- Image hashes re-measured in `tmp/ios-check/`, exact match:
  `os.img` sha256 `9f430a582b86dd422bba74b66b16b1e0311af570a533b87e4b17014e996579a3`,
  `systemos.img` `2279bf443856fcb6a3f00b1fa06a32ba02a66fdf6ab6b12019462c7498aafdd3`,
  `app.img` `6b9d1f09e9b181cd4524df4cebe33be33000cb14bfd06ab4deb50590507a04e5`.
  `apfs.py info`: os 1374208 blocks vol `SydneyF20F66.D22D221OS`;
  systemos 665600 blocks `SydneyF20F66.D22D221SystemCryptex`;
  app 2560 blocks `AppCryptex`. Sum 1374208+665600+2560 = 2042368 =
  `SYSTEM_END` in `darwin-write.py` = `write_first` in `board.dts`
  storage{} = kernel `UFS_WRITE_FIRST` source. Layout arithmetic exact.
- Write-gate source audit (`drivers/board/ufs.c:662-675`,
  `darwin/tools/darwin-write.py`): kernel gate checks write part, whole
  blocks, `offset/nbs >= UFS_WRITE_FIRST`, bounds vs partition bytes with
  short-circuit-safe subtraction; part indexing guarded before use
  (`ufs.c:944`, `ufs_serve`). `darwin-write.py` candidate bugs examined and
  disproven as unreachable on this phone: GPT `hsize` slice is bounded by
  the 4096-byte header buffer, entry table capped at 64x128 by the 3-block
  read, overlap check flags reversed ranges too. No code change.
- `verify.py map` rerun against the restored stock `xbl.elf`
  (`abd42e71…`, from the BL archive): `xbl descriptors: 65, map descriptors:
  69`, `verdict: ok` — same counts as pre-deletion.
- Full canonical `scripts/boot-test.sh build` rerun end to end (previous
  run stopped at the stale fd probe): keys `all checks passed`, fw
  `listed: 78, disabled: 2` `verdict: ok`, payload/sec/fd/bootimg all
  `verdict: ok`, bootimg `inner 3146080 bytes, fd at 352`. Final image
  `boot.img` 8478720 B sha256
  `c494e96ee8c9169c10abcbcbc71595e4b633efbe51862c38209fcb05128b64b9`
  (supersedes `5ce932b6…`; firmware rebuild is not byte-deterministic).
  Saved as `tmp/boot-c494e96e.img`. DTB caveat unchanged: appended DTB
  2748 B repo-compiled substitute, not stock. No device attached; nothing
  flashed.

## Timer/exec host trace, built-kernel disassembly (2026-12-09)

- Timer chain re-read end to end: loader reads `CNTFRQ_EL0` (`run.c:420`)
  into `timebase-frequency`/`fixed-frequency` u64 props (`run.c:669-670`);
  kernel `pe_identify_machine.c:169` flips 19200000 to the 24 MHz emulated
  timebase (`hakios_timebase_24`, `tb24=0` opts out). Conversion math
  verified in source and in the shipped kernel binary (`a71.payload`
  kernel entry, `llvm-objdump`): `_ml_set_decrementer` computes
  `(dec*4+4)/5` (ubfiz #2, +4, umulh magic `0x3334…`, csel on the flag,
  `msr CNTV_TVAL_EL0`); `_ml_get_hwclock` computes `hw + (hw>>2)`.
  Runtime PPI27 delivery still has no host proof — no `gic: v3` line in any
  surviving sec_log; only a device boot settles it.
- Exec EFAULT=14 candidate narrowed by disassembly: `_IS_64BIT_PROCESS`
  in the built kernel is the real P_LP64 test (`ldrb w8,[x0,#0x46c]`,
  `tbnz #0x2`), not the `__arm__` return-0 inline from
  `bsd/sys/proc_private.h:124` (clang arm64 does not define `__arm__`, and
  no build flag adds it). `activate_exec_state` sets P_LP64 and
  `load_machfile` sets `IMGPF_IS_64BIT_ADDR` for cputype `0x0100000C`, so
  the ptr_size=4 truncation theory is disproven in the shipped binary.
  Remaining suspects are runtime-only (user stack copyin in the fork
  child); the numeric errno print (`%d`, current image) on the next device
  boot is the deciding evidence.
- `_thread_userstack` re-verified in the shipped kernel: STATE64 branch
  `ldr x8,[x2,#0xf8]`, STATE32 branch keeps `ldr w8,[x2,#0x34]`.

## ConfigurationMapLib vs stock uefiplatLA.cfg (2026-12-09)

- The stock config text is embedded in the restored `xbl.elf`
  (`ConfigParameterCount = 58`, `PlatConfigFileName = "uefiplatLA.cfg"`).
  Every numeric key in `ConfigurationMapLib.c` was compared against it.
  29 of 31 keys matched stock exactly, including `TzAppsRegnAddr
  0x86d00000`/`Size 0x04B00000`, `SharedIMEMBaseAddr 0x146AA000`,
  `NumCpus 4`, `SecurityFlag 0xC4`.
- Bug confirmed+fixed: `EnableLogFsSyncInRetail` was 1 in the table,
  stock `uefiplatLA.cfg` says `0x0`. The 1 made XBL sync its log into the
  Samsung logfs partition — this port never writes logfs. Set to stock 0
  with comment in `ConfigurationMapLib.c`. Two remaining table keys not in
  the stock text (`EnableUfsIOC`, `UfsSmmuConfigForOtherBootDev`, both 0)
  are documented SMMU-safety additions, kept.
- New harness `scripts/verify.py config` (stock block parsed from
  `xbl.elf`, aligned `key = value` lines included): `compared 30 shared
  keys`, `verdict: ok`; the old value 1 fails the dedicated stock-0 check.
  Note: a PE-level descriptor-byte check inside the built SEC image was
  attempted and abandoned as inconclusive (link-time RVAs); evidence is
  source + harness + rebuilt image.
- Firmware+bootimg rebuilt (`boot-test.sh build`): keys `all checks
  passed`, fw `listed: 78, disabled: 2` `verdict: ok`, payload/sec/fd/
  bootimg `verdict: ok`. New candidate `tmp/boot-2a238481.img` 8478720 B
  sha256 `2a238481fcd757c5d3ba9aa2df39b55815b0a752dbd0f9fc4edb1213b625e74c`
  (supersedes `c494e96e…`). DTB caveat unchanged (2748 B substitute).
  Nothing flashed; no device attached.

## init/libmini bounds audit (2026-12-09)

- `libmini` `vdprintf` (`mini.c:516`): `digits[24]` fits u64 decimal (20)
  plus sign; `%` at end of format handled without reading past NUL;
  unknown conversions echo literally. Width accumulation can overflow int
  only with a hostile format string — all formats here are compile-time.
  No change.
- `init.c` `in_image()`: length-gated, returns empty path on overflow;
  no nested same-expression use (19 call sites checked). `join()` is
  bounds-checked against its 1200-byte static buffer.
- `flash_root`/`mount_cryptex` stack buffers (`spec[200]`, `what[200]`,
  `from[800]`, `to[400]`, `marker[256]`) audited against `join()`'s
  1200-byte result: safe only because `flash_root` first rejects a
  `root_apfs=` device name that does not fit `devpath[96]`, which caps
  every downstream concatenation (worst `what` ≈184 of 200 bytes,
  `from` ≈569 of 800). Fragile but not reachable out of bounds with that
  gate; candidate disproven, no change. The `System/` cryptex validation
  and unmount-on-wrong-volume path re-read and intact.

## var_store unpack symlink-parent escape fixed (2026-12-09)

- Bug confirmed in source (`hakios/init/var_store.c`, `unpack_one`):
  `whole_path()` keeps the entry name inside ROOT and the final component
  is opened with `O_NOFOLLOW`, but nothing stopped an archive whose entry
  N is a symlink followed by entry N+1 under that symlink — open()/mkdir()
  would follow the parent component out of `/private/var`. `pack` cannot
  emit that order from a real tree (the walker does not descend symlinks),
  so this needed a crafted/corrupt archive; the `whole_path` comment
  claimed the stronger property anyway.
- Fix: `parents_are_dirs()` lstat()s every component of the destination
  path below ROOT and requires a real directory; `unpack_one` reads such
  an entry past (`make = 0`) before the ENT_DIR/ENT_FILE creation switch.
  Final-component symlinks are unaffected (still replaced by unlink, as
  before).
- Harness `scripts/verify.py varstore`: extracts the shipped function
  verbatim, compiles it on the host, runs 7 cases (real dirs allow;
  symlink-to-/etc, symlink-to-real-dir, missing parent reject;
  final-component symlink allows). Verbatim: `ok parents_are_dirs()
  functional cases — all 7 cases`, `verdict: ok`. Negative check (gate
  removed in a copy): `verdict: 2 mismatches`, exit 1.
- Candidates examined and disproven this cycle: `out_flush` tail pad
  (BUFFER 4 MiB is a BLOCK multiple, padding cannot pass the buffer);
  `in()` refill cap vs `stream_limit` (want==0 refused);
  `gather_names`/sort (kernel dirent format trusted, arena-bounded);
  `erase` byte rounding (h.bytes already bounded by read_head).
- Binaries rebuilt (pcs unchanged for init/child/stage0: `0x10000bbb4` /
  `0x1000052d4` / `0x1000052fc`; var_store `0x100009394`), ramdisk rebuilt
  8388608 B, new var_store in the small APFS container byte-identical to
  the built binary (`apfs.py cat` cmp OK, new string present, absent in
  the old). Payload repacked (kernel/loader/cmdline byte-identical,
  cmdline 191 chars ending `bootcpu=7`), `verify.py payload` `verdict: ok`
  (108 DIR64).
- Full `boot-test.sh build`: keys `all checks passed`, fw `listed: 78,
  disabled: 2` `verdict: ok`, payload/sec/fd/bootimg `verdict: ok`. New
  candidate `tmp/boot-37a372e1.img` 8478720 B sha256
  `37a372e1a8854a5e6b0cc6f566483c990c079ec0341fd9a7d471e5a694f8dad5`
  (supersedes `2a238481…`). DTB caveat unchanged (2748 B substitute).
  Nothing flashed; no device attached.

## Bootloader hung-kernel log readers (2026-12-09, area 1)

- Confirmed by source: `note_kernel_progress` (othercore_start.c) and
  `compose_live_log` (othercore.c) read a hung kernel's log pointer, sizes
  and field pointers with no validation; only `log_of_hung_kernel` had the
  size check, and that check never verified the addresses lie in the
  kernel's RAM window. A corrupt `struct kernel_live` (stale scan hit,
  half-written by a dying kernel) sent the loader reading arbitrary memory.
- Fix (hakios, local): `kernel_log_believable(live, slide)` extended —
  sizes bounded with no sum wrap, and `log`, `log_len`, `log_ring_at`,
  `log_wrapped` (post-slide, overflow-checked) all inside
  `[win_base, win_base + win_size - PANIC_LOG_RESERVE)`, log extent too.
  All three readers gate on it; `win_base/win_size` declared before use.
- Harness `scripts/verify.py loglive`: extracted function compiled
  host-side, 9 cases. Verbatim: `ok kernel_log_believable cases — all 9
  cases`, `verdict: ok`. Gate-removed copy: `verdict: 1 mismatches`, exit 1.
- Loader rebuilt with real identity (identity.h unchanged): 93184 B
  sha256 `1b42664873e72d91f9635a8fd7784997450381b4693d172822bc34d87fb43bd8`,
  UTF-16 `logfs` hits 0 (logfs fix intact). Payload repacked 26907976 B
  (kernel/cmdline/identity/ramdisk byte-identical, new loader only),
  `verify.py payload` `verdict: ok` (108 DIR64).
- Full `boot-test.sh build` (UNIXNU_DTB = repo-DTS 2748 B substitute):
  keys `all checks passed`, fw `listed: 78, disabled: 2` `verdict: ok`,
  payload/sec/fd/bootimg `verdict: ok`, 0 FAIL lines. New candidate
  `tmp/boot-33ed77f4.img` 8478720 B sha256
  `33ed77f42968eeada2ccc2386a5979ece3ce323dcca61a574b7a2e896b4c7715`
  (supersedes `37a372e1…`). DTB caveat unchanged. Not flashed; no device.

## Bootloader device-path walk + DSU zero block size (2026-12-09, area 1)

- Confirmed bug (`ufs_block.c`, `device_path_bytes`): node lengths walked
  with no bound except 64 nodes — one node claiming 4000 bytes in a 14-byte
  buffer reads 3994 bytes past it (pre-fix ASan verbatim:
  `ERROR: AddressSanitizer: heap-buffer-overflow`, `READ of size 1`,
  `#0 device_path_bytes`, `3994 bytes after 14-byte region`). Reached in
  the normal `ufs=2` listing (`ufs_service.c:127,128,165`) and the
  unit-prefix `memcmp` (`ufs_service.c:168-169`), not only in probe mode.
  Stock DXE paths are well-formed; the bound removes the class anyway.
- Fix (hakios, local): walk capped at `DEVICE_PATH_MAX_BYTES` 1024
  (firmware paths are a few dozen bytes): header read only inside the
  bound, node accepted only if it fits whole; `device_path_print` walks
  only the returned total. Same cycle, zero guards: `dsu_find` refuses
  `block_size == 0` (was `% bs` / `at / bs` div-by-zero), `dsu_read`
  returns `EFI_INVALID_PARAMETER` on `bs == 0` instead of `% bs`.
- Harness `scripts/verify.py devpath`: extracted functions compiled
  host-side ASan/UBSan, exact-size buffers. Verbatim: `ok device_path
  cases (ASan clean) — all 8 cases`, `verdict: ok`. Pre-fix copy:
  `FAIL device_path cases (ASan clean)`, ASan heap-buffer-overflow above.
- Other area-1 candidates re-read and disproven this cycle: `dsu_parse`
  table/extent bounds (u64 casts, `count`/`sector` checked without sum
  wrap, name compare needs the NUL), `dsu_find` copy-compare
  (short-circuited `memcmp`, `first_table` sized `DSU_MAX_EXTENTS`),
  `block_poll` (kept-copies bounds, RAW_GPT `io_lba` wrap guard,
  subtraction short-circuit), `own_partition` gate (name incl. NUL, both
  GUIDs, LBA, unit 0, 4096, block count, not RO; subtraction safe by the
  first clause), `partition_named`/`ufs_name` (NUL within size),
  `board.dts storage{}` vs docs GPT record: first 2475264, last 31218654,
  both GUIDs `1B81E7E6-…3335`, write_first 2042368 — all consistent
  (28743391 blocks). Cosmetic only: `%d` prints u64 LBA/count
  (`own_partition.c:39`, `ufs_service.c:396,425`; values < 2^31).
- Loader rebuilt (identity.h unchanged): 93696 B sha256
  `3e8e99ccdbe2dfaf0315f11c7d9bc4955495dea7c566e6ce2f4b0ead0a209d7c`,
  UTF-16 `logfs` hits 0. Payload repacked 26908488 B (kernel/cmdline/
  identity/ramdisk byte-identical), `verify.py payload` `verdict: ok`
  (108 DIR64). Full `boot-test.sh build`: keys `all checks passed`, fw
  `listed: 78, disabled: 2` `verdict: ok`, payload/sec/fd/bootimg
  `verdict: ok`, 0 FAIL lines. New candidate `tmp/boot-cc6aadae.img`
  8478720 B sha256
  `cc6aadaec54b57d847e6702d8d481ae340cc16b89f787f7f73e086e64008ffa0`
  (supersedes `33ed77f4…`). DTB caveat unchanged (2748 B substitute).
  Not flashed; no device.

## UEFI area-2 audit (2026-12-09)

- Confirmed gap (`HakiShim.c:480`): the manually mapped loader's entry
  point was called with no check that `AddressOfEntryPoint` lies inside
  `SizeOfImage` — a corrupt RVA jumps outside the allocation. Fix
  (hakios-devices, local): refuse `AddressOfEntryPoint == 0` or
  `>= SizeOfImage` with the other header refusals, before mapping.
  Harness `scripts/verify.py payload` extended: `ok entry RVA inside the
  image — entry 0x218c, image 0xf9b000`, `ok loader linked at
  0xA1000000 — image base 0xa1000000`, `verdict: ok`.
- Re-read clean: `SecLogSerialPortLib.c` (index re-read per call, clamped
  `< Capacity` before every byte, magic gate drops writes when the ring
  is uninitialised); `A71KeysDxe.c` + `A71KeysCore.c` (0xFF sentinels,
  error-keeps-state, bounded queue/debounce); `UniXNURamDiskDxe.c`
  (chunk offset/length vs source in u64, destination size pinned to the
  expected chunk remainder before decompress, geometry check mirrors
  `ramdisk.py` encoder exactly: header `<8sQII`, offsets 8/16/20);
  HakiShim section/relocation bounds (raw+virtual vs SizeOfImage,
  DIR64 target +8 inside image).
- `ConfigurationMapLib` vs stock cfg (xbl.elf): 33 stock numeric keys,
  30 shared all match (`verify.py config` `verdict: ok`). Stock-only:
  `MaxMemoryRegions=0x49` plus header meta `Version`/
  `ConfigParameterCount` — no consumer of `MaxMemoryRegions` in the uefi
  source tree or any stock DXE `.efi` (ASCII or UTF-16 strings), so its
  absence is inert; `EnableUfsIOC`/`UfsSmmuConfigForOtherBootDev` are
  likewise consumer-less vestiges (kept, value 0). No duplicates.
- Appended DTB in candidate carries bootimg-patched
  `/chosen/linux,initrd-start=0x1000000`, `end=0x9000000` (128 MiB FAT
  payload), matching `verify.py bootimg` ramdisk geometry.
- Full `boot-test.sh build` (preflight synced the shim fix into the uefi
  tree): keys `all checks passed`, fw `listed: 78, disabled: 2`
  `verdict: ok`, payload/sec/fd/bootimg `verdict: ok`, 0 FAIL lines;
  `verify.py map` `xbl descriptors: 65, map descriptors: 69`,
  `verdict: ok`. New candidate `tmp/boot-277aac89.img` 8478720 B sha256
  `277aac895aa4bf4032cbd9b25738d95fec8e8bd0474a46509eafab4d2323af3d`
  (supersedes `cc6aadae…`; loader/kernel/payload unchanged, firmware
  shim only). DTB caveat unchanged. Not flashed; no device.

## Userdata area-3 audit (2026-12-09)

- Missing setup file found and fixed (local, gitignored):
  `hakios/firmware/a71/darwin.json` was absent (recovery gap), so
  `darwin-write.py` refused every operation including `check`. Recreated
  from the measured GPT values in `board.dts storage{}` (lun 0, partition
  32, 2475264..31218654, GUIDs `1B81E7E6-…3335`, node `/dev/block/sda32`).
  Loads as `identity: 0 32 2475264 31218654 28743391 /dev/block/sda32
  /dev/block/sda`; boundary refusals hold (`2042367+2 REFUSED`,
  `0+2042368 OK`).
- New harness `scripts/verify.py darwin` pins the identity file to
  `board.dts storage{}`, the generated board table and `SYSTEM_END`:
  `ok identity LBAs match board.dts storage{} — identity 2475264..31218654,
  board 2475264..31218654`, `ok generated board table storage{} matches
  board.dts — .storage = { .first_lba = 2475264ULL, .blocks = 28743391ULL,
  .write_first = 2042368ULL }`, `ok SYSTEM_END == write_first ==
  os+systemos+app blocks — SYSTEM_END 2042368, write_first 2042368,
  images 2042368`, `verdict: ok`. Negative (first LBA +8):
  `verdict: 1 mismatches`, exit 1.
- Images re-hashed this cycle, exact: os.img `9f430a58…`, systemos.img
  `2279bf44…`, app.img `6b9d1f09…`. `apfs.py info` block counts
  1374208/665600/2560 sum to 2042368 = `write_first` = `SYSTEM_END`.
  Both cryptex roots contain `System/` (`apfs.py ls`), the basis of
  `mount_cryptex` validation; os.img carries Apple's `/sbin/launchd`
  (no `launchd.darwin`), so `flash_root` takes its second path.
- Kernel write gate re-read: `ufs_write` (`ufs.c:662-675`) requires
  part == write_part, whole blocks, offset >= `UFS_WRITE_FIRST`, no sum
  wrap; `ufs_write_part` is set only after the full identity check
  including `block_size == 4096` (`ufs.c:1976-2002`) against the loader's
  offer; loader generated table (`platforms.h`) carries the same values.
- Candidates disproven: block-size-0 division (loader refuses 0 at
  `ufs_service.c:118,154`; kernel write requires 4096); unterminated
  partition name (`ufs_name` always NUL-terminates within 36,
  `ufs_survey.c:41-44`); APFS container-walk overflow (`bc*bs` checked
  against `UINT64_MAX/bs` and device size, `apfs_vfsops.c:1060-1061`);
  `,c=` strtoul truncation (huge container breaks EINVAL at the device
  bound; volume selection bounded by the `APFS_NX_MAX_FILE_SYSTEMS`
  loop, `:1151`); `darwin-write.py` GPT parse (header slice bounded by
  the 4096 B read, table capped by the length check at line 126,
  interval overlap test at line 143).
- Cryptex path verified end to end: containers lie back to back by
  `nx_block_count` (os 1374208, so `,c=1` = systemos at block 1374208,
  `,c=2` = app at 2039808); on the A71 `md0,c=1` is the small hakios
  image, rejected by the `System/` check (`init.c:185-189`), then the
  flash fallback mounts the real cryptex.
- No kernel/loader/init code change this cycle; boot candidate
  unchanged (`tmp/boot-277aac89.img`). Regression: `verify.py payload`
  `verdict: ok` (108 DIR64), `verify.py selftest` `selftest: ok`.
  Payload cmdline carries no `ufs_write=1`, so the pending device test
  is a read-only flash root with no var device (staged, intended).
  Not flashed; no device.

## Timer area-4 audit (2026-12-09)

- Loader/kernel timebase chain re-verified end to end: loader reads
  `CNTFRQ_EL0` and writes `timebase-frequency`/`fixed-frequency` as u64
  (`run.c:669-670`, `devicetree.c:65` writes 8 bytes);
  `pe_identify_machine.c:174` sets `hakios_timebase_24` when the value is
  19200000 (the sm7150 counter frequency, stored into the 32-bit field at
  `:80` — the value fits, no truncation); `ml_set_decrementer`
  ((dec*4+4)/5, disassembly-verified in the built kernel) and
  `ml_get_hwclock` (`hw + hw>>2`) apply the ×1.25 19.2→24 MHz emulation
  consistently on both directions.
- GIC redistributor frames: loader writes no `redistributor-stride`
  property (`run.c:702-710`; the soc.dtsi's `redistributor-stride =
  <0x0 0x20000>` never reaches the loader platform row), so the kernel's
  TYPER walk (`gic_v3_irq.c:446-449`, `GICR_FRAME_SIZE 0x20000`) applies —
  correct for the sm7150's 8×128 KiB frames inside the 1 MiB region
  (0x17a60000 + 8×0x20000 = 0x17b60000, inside the DT `reg` second entry).
  PPI27 setup compiled in: `mov w10,#0xa0`, priority byte stores,
  `msr ICC_PMR_EL1,#0xff`, `msr ICC_IGRPEN1_EL1,#1`
  (`gic_v3_irq.c:556-584`; disassembly of `_gic_v3_irq_cpu_init` in the
  built kernel shows `strb` 0xa0, `msr ICC_PMR_EL1`, `msr ICC_IGRPEN1_EL1`).
  Runtime PPI27 delivery with guest EL1 on a Gunyah EL2 host remains
  device-provable only; no `gic: v3` line ever appeared in a sec_log.
- Exec `EFAULT=14` chain re-traced, no truncation source found:
  `kern_fork.c:698,719,1046` propagate `P_LP64` to the child;
  `__mac_execve` (`kern_exec.c:6325`) sets `IMGPF_WAS_64BIT_ADDR` from
  `IS_64BIT_PROCESS(p)` and `UIO_USERSPACE64`; `exec_extract_strings`
  (`:7149`) picks `ptr_size` 8 from that flag; `copyinptr` failure there
  is the EFAULT path. The shipped kernel's `_IS_64BIT_PROCESS` is a real
  `P_LP64` test (disassembly, `tbnz` on p_flag bit 2), so the 4-byte
  pointer theory stays disproven. The failing copy (path vs argv vs env
  string) and its user address are only visible on device; init now
  prints the numeric errno. No speculative fix made.
- `thread_userstack` STATE64 fix disassembly-verified in the shipped
  kernel: `ldr x8,[x2,#0xf8]` (arm_thread_state64_t sp at 248), not the
  old 32-bit cast (`ldr w8,[x2,#0x34]`).
- No code change this cycle; boot candidate unchanged
  (`tmp/boot-277aac89.img`). Not flashed; no device.

## Init/libmini area-5 audit (2026-12-09)

- Full fresh read of `lib/libmini/mini.c` (644 lines), `start.S`,
  `init/init.c` parse/IO paths and `child.c`. No confirmed bug; no code
  change.
- Candidates disproven: `run_command` `argv[64]` is refused at 63 words
  (`init.c:2184`, line not run); `configure_inject` `conf[4096]`
  (`init.c:2398`) is bounded by `read_whole` returning at most
  `size-1` (`:920`, `:931`), so `conf[n] = 0` at `:2410` is in bounds;
  `decimal_at_most` (`:630-641`) keeps `value <= max` by construction
  before each multiply; `vdprintf` width overflow needs a hostile
  format (all formats are literals; an overflowing width goes negative
  and `out_field` emits no padding); `digits[24]` holds u64 decimal
  (20 chars) plus sign; trailing `%` backs up one and exits.
- `usleep` busy-wait (`mini.c:184-185`): the `tv_usec` borrow is exact
  under u64 modular arithmetic for any elapsed >= 0.
- var-apfs template arithmetic (`init.c:1128,1145,1151`): the products
  are unchecked, but the template is pid1's own read-only ramdisk file
  and every write is gated by the FNV hash verified at `:1134-1140`
  before the run loop; a wrap needs a crafted template whose hash the
  crafter computed — i.e. our own file. Not a reachable bug.
- Directory walks (`list_tree:388`, `count_entries:2009`): only
  `d_reclen == 0` is guarded; records are generated by our kernel
  (whole records only), so reclen never overruns the buffer from a
  real filesystem. Trusted-kernel assumption, recorded not fixed.
- `struct stat` in `mini.h` matches the arm64 stat64 field order
  (dev32, mode16, nlink16, ino64, uid, gid, rdev32, 4x timespec, size,
  blocks, blksize, flags, gen, spares) and on-device `ls -lR` output
  showed sane modes/sizes/nlink from the same layout.
- Regression: `selftest: ok`, `verify.py payload` `verdict: ok`
  (108 DIR64), `boards_test` `Ran 86 tests in 1.401s` `OK`.
  Boot candidate unchanged (`tmp/boot-277aac89.img`). Not flashed;
  no device.

## Bootloader area-1 audit: firmware_epoch (2026-12-09)

- Confirmed bug fixed (`devicetree.c:78-88`): `firmware_epoch()` range-
  checked year/month only. `t.day == 0` made `(t.day - 1)` wrap to a huge
  u64 in the days sum, feeding a wrapped `boot-epoch` DT property
  (`run.c:489-492`); day 32..255, hour 24..255, minute/second overflows
  silently produced wrong dates. Added day 1..31, hour <= 23,
  minute <= 59, second <= 60 (leap second) refusal.
- Confirmed bug fixed (same function): the timezone was added
  (`secs += tz*60`, comment "local = UTC - timezone"). UEFI defines
  `EFI_TIME.TimeZone` as minutes of local-minus-UTC, so UTC epoch is
  local minus tz — sign flipped. On stock Qualcomm firmware the field
  is expected to read 0x7FF (unspecified, path inert); where a firmware
  does state it, the epoch was shifted twice the offset the wrong way.
- New harness `scripts/verify.py epoch`: extracts `firmware_epoch`
  verbatim, host-compiles against a stubbed `get_time`, 16 cases:
  `ok firmware_epoch cases (16) — all 16 cases`, mutated copy (checks
  removed, sign flipped) `ok mutated copy is caught by the cases`,
  `verdict: ok`.
- Candidates disproven: DT writer length wrap (`dt_room` is u64 and
  the writer always has `end` set, `run.c:419`); logstore compose
  clamp underflow (log_buf is 32768 B, out_buf 2 MiB,
  `2MiB-32767-34344 > 0`); `block_keep_last` parts-1 underflow (all
  four callers in `ufs_service.c` increment parts immediately before,
  with BLOCK_MAX_PARTS headroom reserved).
- Loader rebuilt (93696 B, identity md5 `a5f45a0d…`, UTF-16 logfs
  hits 0), payload repacked (kernel/ramdisk/cmdline byte-identical),
  full `boot-test.sh build` EXIT=0, 0 FAIL lines: keys `all checks
  passed`, glue `all checks passed`, fw `listed: 78, disabled: 2`
  `verdict: ok`, payload/fd/bootimg `verdict: ok`. Regression:
  `verify.py epoch` `verdict: ok`, `verify.py selftest` `selftest: ok`.
  New candidate `tmp/boot-d69f73df.img` 8478720 B sha256
  `d69f73dfa16ad20b06b033fe8035ff35827d0403c277c907927a0c86ccfab040`
  (appended DTB still the 2748 B repo-DTS substitute, not stock).
  Not flashed; no device.

## UEFI area-2 audit: HakiShim header/reloc refusals (2026-12-09)

- Confirmed gaps fixed in `HakiShim.c StartLoaderMapped` (device copy):
  (a) `SizeOfHeaders` was checked against the file size but not against
  `SizeOfImage`; a header claiming more than the image copies past the
  allocation at the header `CopyMem` — the function's own contract is
  that a corrupt header fails there. Added `SizeOfHeaders <=
  SizeOfImage` to the refusal condition (`:363-368`).
  (b) An invalid relocation block (shorter than a block header, or
  running past the directory) silently `break`ed the walk and the
  entry point was called with a partially relocated image. Now refused
  (`EFI_UNSUPPORTED`, pages freed), and at least a block header must
  remain before `SizeOfBlock` is read.
- Harness extended: `verify.py payload` now also checks
  `SizeOfHeaders fits the image and the file — headers 0x400, image
  0xf9b000, file 0x16e00` and `relocation blocks exactly tile the
  directory — dir 0xe8 bytes at RVA 0xf9a000`, `verdict: ok`.
- Full fresh read of `HakiShim.c` (549 lines): `e_lfanew` negative or
  huge is refused by the u64 comparisons; section copies bounds-checked
  both sides (`:402-405`); reloc targets bounds-checked (`:461`);
  XNUP entry walk cannot pass `End` (`:282`).
- Regression: `verify.py fw` `listed: 78, disabled: 2` `verdict: ok`;
  `verify.py map --xbl …/xbl.elf` `xbl descriptors: 65, map
  descriptors: 69`, `verdict: ok`; `verify.py config` `compared 30
  shared keys`, `verdict: ok`; `verify.py sec` `verdict: ok`;
  `verify.py selftest` `selftest: ok`. Full `boot-test.sh build`
  EXIT=0, 0 FAIL lines. New candidate `tmp/boot-9af72479.img` 8478720 B
  sha256 `9af724796e4720d9ea3c811ee5f2a28fba8ff4e1a91d25a451fcd197471b4f9b`
  (appended DTB still the 2748 B repo-DTS substitute, not stock).
  Not flashed; no device.

## Userdata area-3 audit, second pass (2026-12-09)

- Hardening fix (`darwin/tools/darwin-write.py load_identity`): the
  per-phone `darwin.json` was loaded with no type or shape validation,
  and `node` (via `UNIT`/`UNIT_NAME`) is interpolated into shell
  commands run on the phone's root shell. Now refuses (clean exit, no
  phone contact) unless lun/partition/first/last are plain ints, both
  GUIDs are GUID-shaped, and node matches `/dev/block/[A-Za-z0-9]+`.
  Valid identity still loads: `HAKIOS_BOARD=a71 … check` reaches the
  phone stage and refuses with `adb: no devices/emulators found`.
- Harness extended: `verify.py darwin` adds `ok identity is plain
  numbers and a /dev/block/... node (darwin-write.py refuses
  otherwise) — /dev/block/sda32`, `verdict: ok`. Negative (node
  `/dev/block/sda32; reboot`): `verdict: 2 mismatches`.
- Fresh reads clean: APFS container walk (`apfs_vfsops.c:1039-1071`,
  devsize guard skips only when the block-count ioctl failed and reads
  then fail at the device end); `apfs_nx_open` validates block size
  (4096..65536, power of two, `apfs_lib.c:1064`), block count and the
  checkpoint descriptor area (`:1071-1084`, no sum wrap possible);
  volume selection bounded (`:1151`).
- Images re-hashed this cycle, exact: os.img `9f430a58…` (5628755968 B),
  systemos.img `2279bf44…` (2726297600 B), app.img `6b9d1f09…`
  (10485760 B).
- No boot-image change (host tool + harness only); candidate unchanged
  (`tmp/boot-9af72479.img`). Not flashed; no device.

## Timer/exec area-4 audit, second pass (2026-12-09)

- Fresh reads, no confirmed bug, no code change:
  `gic_irq_handler` (`gic_v3_irq.c:330-369`) masks INTID to 24 bits,
  breaks only on 1020-1023, dispatches PPI27 to `rtclock_intr`, EOIRs
  with the acknowledged IAR; `_enable_virtual_timer`
  (`machine_routines.c:2812-2816`) writes `CNTV_CTL_EL0_ENABLE` with
  IMASK clear; `deadline_to_decrementer` (`rtclock.c:373-385`) clamps to
  `DECREMENTER_MIN..MAX` (0xA..0x7FFFFFFF); `ml_set_decrementer` takes
  the 32-bit value and converts (dec*4+4)/5 without overflow at that max.
- Exec `EFAULT=14` re-traced one level deeper: `exec_save_path`
  (`kern_exec.c:563-595`) bounds the path copy by
  `MIN(MAXPATHLEN, ip_strspace)` and `copyinstr` fails only on an
  unmapped user address; the fork-child argv/envp arrays and strings
  live on the inherited stack mapping. No truncation or bounds source
  found in the shipped kernel paths; the failing copy still needs the
  device numeric errno (init prints it) to localize.
- Regression: `verify.py selftest` `selftest: ok`, `verify.py payload`
  `verdict: ok` (108 DIR64). Boot candidate unchanged
  (`tmp/boot-9af72479.img`). Not flashed; no device.

## Init/libmini area-5 audit, second pass (2026-12-09)

- Confirmed bug fixed (`init/init.c parse_number`, was `:618-619`):
  mode/uid/gid fields of `etc/var.skel` lines accumulated with no bound
  (`value = value * radix + digit`), so enough digits are signed long
  overflow — UB, and pid1 then hands mkdir/chown any mode/owner at all.
  The sibling `decimal_at_most` saturates for exactly this reason; its
  callers here just were not using it. Proven pre-fix host-side:
  extraction under UBSan aborts `signed integer overflow:
  999999999999999999 * 10`. Fix saturates at INT_MAX (every caller casts
  to int: mode, uid, gid); normal inputs unchanged.
- Latent hang fixed (same file, `launchservices_for_this_image`): both
  directory walks advanced by `d_reclen` with no zero-length-record
  guard, unlike `own_tree`/`copy_tree`/`graft_tree` which all break on
  `d_reclen == 0` ("the walk would never move on"). A zero record would
  loop pid1 forever in the same entry. Guards added, house pattern.
- New harness `scripts/verify.py initparse`: extracted function under
  UBSan — `ok parse_number cases (14) — all 14 cases`; saturation-removed
  mutated copy `ok mutated copy is caught by the cases`; source check
  `ok launchservices walks guard zero-length records (both loops) — 2
  guards`; `verdict: ok`.
- Fresh reads clean otherwise: bplist parser (`bplist_open` table/count
  bounds, `bplist_count` size checks, value rewrite `delta` cannot
  underflow because the canonical new head never exceeds the old head
  for the decremented count), `read_whole` size-1+drop-partial-line,
  `run_command` argv[64] bound, `boot_arg` value[128] bound, `join`/
  `in_image` length gates, `vdprintf` digits[24] (u64 decimal+sign=21).
- Binaries rebuilt: init pc `0x10000bcd4` (was `0x10000bbb4`), child/
  stage0/var_store pcs identical (`0x1000052d4`/`0x1000052fc`/
  `0x100009394`); ramdisk 8388608 B, APFS-cat init byte-identical to
  built. Payload repacked (loader/kernel/cmdline byte-identical).
  Full `boot-test.sh build` EXIT=0, 0 FAIL lines: keys/glue `all checks
  passed`, fw `listed: 78, disabled: 2` `verdict: ok`, payload/fd/
  bootimg `verdict: ok`. Regression: `verify.py selftest` `selftest: ok`,
  `verify.py varstore` `verdict: ok`, `boards_test` `Ran 86 tests … OK`.
  New candidate `tmp/boot-28b45f2f.img` 8478720 B sha256
  `28b45f2f7b2422b95e0918e64678303f2de9c58d123b4632d46e77a429e2275a`
  (appended DTB still the 2748 B repo-DTS substitute, not stock).
  Not flashed; no device.

## Bootloader area-1 audit, second pass (2026-12-09)

- Confirmed bug fixed (`arch/arm64/boot/src/base.c format_with`): the\n  loader's printf subset knew `%s/%x/%d/%%`, but nine call sites\n  (`pac.c` ×4, `payload.c` ×3, `run.c` ×1, `%u` counts/sizes on the\n  refusal paths) printed with `%u`. An unknown conversion prints the\n  letter and consumes no argument, so `%u` printed literally and every\n  later conversion in the same call shifted by one argument — the\n  diagnostics on exactly the paths that explain a refusal lied (e.g.\n  `--boot-args-too-long` style counts in `run.c` guard). Fix: `%u` is the\n  same unsigned decimal `%d` already was in this subset (values are\n  passed as u64).\n- New harness `scripts/verify.py loaderfmt`: extracted `format_with`\n  host-compiled against a collector — `ok format_with cases (8) — all 8\n  cases` (`%u` decimal, `%u`/`%x` mixing without shift, u64 max\n  `18446744073709551615`, trailing `%`, unknown `%q`); `ok mutated copy\n  is caught by the cases` (`'u'` branch removed); source scan `ok every\n  loader format conversion is in the subset {s,x,d,u,%}` (asm `%0` and\n  comment prose excluded by scanning only `print`/`format_into` args);\n  `verdict: ok`.\n- Fresh reads clean otherwise: `console.c`/`base.c` (log_buf 32768,\n  `vdprintf`-style width bounded by u64 digits, `format_into` guard),\n  `ramfb.c` (QEMU-only, sizes fixed), `return.c` ctx slots fixed count,\n  `charger.c`/`charger_start.c` dead on A71 (`uefi_charger=0` in\n  `platforms.h:17,37`, `charger_start` returns before any protocol use;\n  their `%d` values are u64-cast), `window.c` `set_result` 64 B bound,\n  `block_page.h` layout constants, `identity_given.c` blob checks,\n  `watchdog.c` SMC ids fixed, `exception.c` ctx indices fixed,\n  `payload.c` wrap paths unreachable (packer-written sizes, `u64`\n  compares in `kernel_layout`), `run.c` cmdline `starts_with` indexed\n  reads stay inside the `u\"-v\"`-terminated cmdline string (`c[9]` only\n  reached when the matched prefix fits, NUL/space check beyond is the\n  string's own terminator).\n- Loader rebuilt 93696 B, identity.h md5 `a5f45a0d…` unchanged, UTF-16\n  `logfs` hits 0. Payload repacked (kernel/ramdisk/cmdline byte-identical,\n  191 chars ending `bootcpu=7`). Full `boot-test.sh build` EXIT=0, 0 FAIL:\n  keys/glue `all checks passed`, fw `listed: 78, disabled: 2`,\n  payload/fd/bootimg `verdict: ok`. Regression: `selftest: ok`,\n  `logstore/epoch verdict: ok`, `boards_test Ran 86 tests OK`. New\n  candidate `tmp/boot-dd018ce6.img` 8478720 B sha256\n  `dd018ce637827c82b713ffd97689ef0a526769f72169d9af85e7c109f9b6a36f`\n  (appended DTB still the 2748 B repo-DTS substitute, not stock).\n  Not flashed; no device.\n\n## UEFI area-2 audit, second pass (2026-12-09)

- Confirmed latent overflow fixed (`a71Pkg/Drivers/DecompressDxe/\n  DecompressDxe.c Decompress()`): wrapper cast `DestinationSize` and\n  `ScratchSize` away unused and called legacy `UefiDecompress()`, which\n  writes exactly the Tiano header's declared output size and never sees\n  either buffer size. Any caller undersizing destination or scratch was\n  overrun silently. Sole real caller (`UniXNURamDiskDxe\n  ReadPackedChunk`) pre-validates `DestinationBytes == Expected`\n  (≤1 MiB chunk geometry, `mChunkCache` 1 MiB) and allocates scratch\n  per `GetInfo`, so not reachable today — but the protocol must not\n  depend on every caller. Fix: `UefiDecompressGetInfo()` first\n  (bounded by `SourceSize` in the lib: refuses `<8` and\n  compressed-size past source), refuse `NeededDestination >\n  DestinationSize` or `NeededScratch > ScratchSize`.\n- New harness `scripts/verify.py decompress`: `ok header sizes asked\n  before decompressing`, `ok undersized destination refused`, `ok\n  undersized scratch refused`, `ok no size argument cast away unused`,\n  `verdict: ok`; mutated copy (`NeededDestination > 0xFFFFFFFFu`)\n  `FAIL undersized destination refused`, `verdict: 1 mismatches`, exit 1.\n- Fresh reads clean otherwise: `A71KeysDxe.c` (0xFF sentinels,\n  Fail path closes events before `FreePool`, TPL raise in KeyRead/\n  KeyReset), `A71KeysCore.c` (queue full drops push without counting,\n  debounce counts vs stock 50 ms), `SecLogSerialPortLib.c` (index\n  re-read + clamped `< Capacity` every call, magic gate),\n  `ConfigurationMapLib.c` (62 lines, `verify.py config` 30 shared keys\n  vs stock cfg `verdict: ok`), `MemoryMapLib.c` vs xbl.elf (`verify.py\n  map --xbl …` `xbl descriptors: 65, map descriptors: 69`, `verdict:\n  ok`; nested MMIO overlaps are stock XBL verbatim, kept).\n  `UniXNURamDiskDxe.c` (UniXNU fork, not this repo): chunk table reads\n  bounded by publish-time geometry check, `RamBlockRead` LBA/size\n  bounds vs `LastBlock`, HOB data-size check before `Dtb` read.\n- Full `boot-test.sh build` EXIT=0, 0 FAIL: keys/glue `all checks\n  passed`, fw `listed: 78, disabled: 2` `verdict: ok`, payload/fd/\n  bootimg `verdict: ok`; preflight-synced DecompressDxe copy in `../uefi`\n  carries the fix (`grep -c` = 1). Regression: `selftest: ok`.\n  New candidate `tmp/boot-c355eeea.img` 8478720 B sha256\n  `c355eeea858d07e37b89cbc0592c577317d4cacc8d516f2fdc56165eddac288e`\n  (appended DTB still the 2748 B repo-DTS substitute, not stock).\n  Not flashed; no device.\n\n## Stock DTB restored (2026-12-09)

- The substitute 2748 B repo-DTS DTB is gone from the candidate. Stock\n  DTB recovered from `/home/signalss/a71-work/boot-stock-a715f.img`\n  (Android boot image: header page + pages(kernel 17391320) +\n  pages(ramdisk 1356811); FDT magic `d00dfeed`, totalsize field\n  388050 — the exact size of the pre-deletion stock DTB) →\n  `scripts/a71-stock-dtb.dtb` (gitignored `*.dtb`, sha256\n  `451e5946f841fab9ad8b65b16e328e03560c64001c4d5600bcac3d016a023c14`).\n  Lineage boot image in the same folder carries the identical DTB\n  (same sha256) — it was built with this blob appended. Decompiled:\n  root `compatible \"qcom,sdmmagpie\"`, `qcom,msm-id <0x16d 0x00>`\n  (365), Kryo470 CPUs = SM7150, `memory reg` placeholder (bootloader\n  fills), `/chosen` present with stock bootargs.\n- `verify.py dts --dtb <decompiled stock dts>`: `checked 13 own\n  nodes, 342 live units`, `verdict: ok` — GIC `@17a00000`, UFS\n  `@1d84000`, `@a88000` reg/interrupts all match live. (342 vs the\n  pre-deletion 379: that count was against the bootloader-patched\n  live tree; this blob is the as-appended tree.)\n- Fork bug fixed en route: `UniXNU scripts/unixnu/bootimg.py\n  patch_dtb()` ran `fdtput -c` unconditionally, which refuses the\n  stock DTB's existing `/chosen` (`FDT_ERR_EXISTS`, build exit 1).\n  Now probes with `fdtget -p` and creates only when missing; prop\n  round-trip check unchanged. Diff saved as\n  `scripts/unixnu-bootimg-existing-chosen.patch` (regenerate with\n  `git -C ../UniXNU diff -- scripts/unixnu/bootimg.py`).\n- `verify.py bootimg` extended: walks the appended FDT structure\n  block to `/chosen` and asserts the initrd cell pairs — `ok appended\n  tree carries the initrd window in /chosen — start=[0, 16777216]\n  end=[0, 150994944]`; mutated image (start cell → `0xDEAD000`)\n  `FAIL … verdict: 1 mismatches`.\n- Full `boot-test.sh build` (no `UNIXNU_DTB` override) EXIT=0, 0 FAIL:\n  keys/glue `all checks passed`, fw `listed: 78, disabled: 2`,\n  payload/fd/bootimg `verdict: ok`, appended tree 388126 B\n  (388050 + 76 B of initrd props in existing `/chosen`). Candidate\n  `tmp/boot-62e8d082.img` 8863744 B sha256\n  `62e8d08202108a59cfbaafd5f6ebe7ef7a0d5255609cc9a18e4fc4e26a7849ae`\n  — first candidate with stock DTB since the deletion. Not flashed;\n  no device (phone powered off). `boards_test` OK.\n\n## Userdata area-3 audit, second pass (2026-12-09)

- Confirmed bug fixed (`fs/apfs/apfs_vfsops.c apfs_mount`): `,c=N` was
  parsed, but the `rw` branch called `apfs_rw_mount(mp, vp, path, volume,
  ctx)` with no container, and `rw_dev_io` (`apfs_rw.c`) addresses the
  device from offset 0 with no `dc_base` add (RO path does add it). So
  `/dev/md0,c=1,rw` would mount and write container 0 while naming
  container 1. No in-tree caller does that today (`init.c:1190` mounts
  `/dev/ufs_darwin_var,rw`, container 0; cryptex mounts are RO), so it
  was latent-destructive, not live. Fix: refuse `rw && container != 0`
  with EINVAL before the rw layer runs; also range-check `c=`/`v=`
  numbers (`strtoul` cast to uint32/int wrapped, e.g. `,c=4294967296`
  read as container 0) — non-numeric, trailing junk, or >1024 refused.
- New harness `scripts/verify.py rwc`: `ok rw mount of a nonzero
  container refused before the rw layer runs`, `ok refusal keyed on
  the parsed container number`, `ok refusal drops the vnode and fails
  the mount`, `ok c=/v= numbers range-checked with endptr`, `verdict:
  ok`; mutated copy (`container != 0` → `0`) `FAIL refusal keyed on
  the parsed container number`, `verdict: 1 mismatches`, exit 1.
- Fresh reads clean otherwise: rest of `apfs_vfsops.c` (node vnode/hash
  dedup, synthetic-dir sysctl bounds, parallel-piece pool job lifetime),
  `apfs_vnops.c` readdir/readlink (`name_len > MAXNAMLEN` skipped,
  `d_reclen` from `name_len` only), `apfs_write.c` full (three-deep
  bounds, extent-ref owner/refcnt checks, readback compare per block),
  `apfs_rw_mount` devblock validation (`devblock != 0`, ≤4096, divides
  4096) before `rm_devblock` use in `rw_dev_io`, `init.c`
  `flash_root`/`mount_cryptex` (RO only, `System/` validation, devpath
  length gate). `verify.py darwin` rerun `verdict: ok`.
- Kernel rebuilt (`CC apfs_vfsops.o`, linked `mach.development.bcm2837`
  18421856 B; refusal printf string present in new kernel, absent in
  old). Payload kernel entry swapped byte-exact (loader/cmdline/
  identity/ramdisk unchanged), `verify.py payload` `verdict: ok`.
  Full `boot-test.sh build` EXIT=0, 0 FAIL: keys/glue `all checks
  passed`, fw `listed: 78, disabled: 2` `verdict: ok`, payload/fd/
  bootimg `verdict: ok` (inner 3146080, fd at 352, appended tree
  388126 B, initrd window `[0,16777216]`/`[0,150994944]`). New
  candidate `tmp/boot-2ca70f1e.img` 8863744 B sha256
  `2ca70f1e5d393cc68e6611efddadcc9ab178d7aaf43b729363b73fe9a372a02e`
  (stock DTB appended). Superseded `tmp/boot-62e8d082.img` deleted.
  Not flashed; no device.

## APFS writer guards (2026-12-09, area-3 continuation)

- Confirmed faults fixed (`fs/apfs/apfs_w.c`, `fs/apfs/apfs_node.c`),
  all on disk-supplied values in the read-write layer (not enabled in
  the payload cmdline today; var is memory-backed until `var_apfs=1`):
  `chunk_info()` divided by `sm_chunks_per_cib` unchecked — a space
  manager saying 0 is a kernel divide-by-zero — and indexed
  `chunk_bm[chunk]` where the chunk came from the chunk-info blocks,
  which can claim more chunks than `sm_chunk_count` sizes `chunk_bm`
  by. `w_open` now refuses zero cib/chunk counts, zero
  chunks-per-cib and zero blocks-per-chunk; `chunk_info` refuses
  `per == 0` and `chunk >= chunk_count` before dividing. Separately
  `apfs_enode_insert`/`apfs_enode_set_val` accepted any key/value size
  into a fixed-size node, whose on-disk lengths are implicit
  (`key_size`/`val_size`/`8`), so a wrong size would store a node that
  parses back as different records; both now refuse a mismatched size
  (all in-tree callers pass exact sizes: omap 16/16, index values 8).
- New harness `scripts/verify.py apfsguard`: `ok chunk_info refuses
  zero chunks-per-cib and chunks past chunk_count before dividing`,
  `ok w_open refuses a space manager with zero chunk geometry`, `ok
  insert into a fixed node refuses a key/value of another size`, `ok
  set_val on a fixed node refuses a value of another size`, `verdict:
  ok`; mutated copies FAIL both, `verdict: 2 mismatches`, exit 1.
- Fresh reads clean otherwise: `apfs_node.c` load bounds (ghost vo,
  `keys+ko+kl`, value window `vo`/`vl` vs `end`), `apfs_store.c`
  (slot bounds, generation 0/UINT64_MAX refused), `apfs_bt.c` tail
  (walk bounds, omap floor checks lengths before use), `apfs_w.c`
  open/commit sections, `apfs_fsw.c` inode xfield parse
  (`data+x.size` bounded per field, `num` capped by XF_MAX),
  `drec_key`/`drec_decode` lengths.
- Kernel rebuilt (guard string in binary), payload kernel swapped,
  full `boot-test.sh build` EXIT=0, 0 FAIL: keys `all checks passed`,
  fw `listed: 78, disabled: 2`, payload/fd/bootimg `verdict: ok`.
  New candidate `tmp/boot-a9e8bceb.img` 8863744 B sha256
  `a9e8bceba1164d9b0e4e2af3d5341711a6d09bd78b475296467efe5ad28d5489`.
  Superseded `tmp/boot-2ca70f1e.img` deleted. Not flashed; no device.

## Timer/exec fresh re-read (2026-12-09, same cycle, no change)

- `osfmk/arm/rtclock.c deadline_to_decrementer:373`: past deadline →
  `DECREMENTER_MIN`, delta clamped at `DECREMENTER_MAX`, no wrap on
  `deadline - now` (guarded by `deadline <= now` first). `setPop`
  adds clamped delta to `mach_absolute_time()` — delta ≤
  `DECREMENTER_MAX` (0x7FFFFFFF ticks ≈ 112 s at 19.2 MHz), sum
  cannot wrap a u64 clock. No bug.
- `bsd/kern/mach_loader.c` LC_UNIXTHREAD path (our dyld-less pid1
  binaries): `load_threadstate:3220` validates each flavor/run with
  `os_add_and_mul_overflow` + `os_sub_overflow` before trusting sizes;
  `load_threadstack:3270` checks `size+2` against `UINT32_MAX` and
  `stack_size` against `total_size` before calling
  `thread_userstack`. The execve EFAULT (14) seen on device is in the
  pre-commit copyin (`exec_save_path`/`exec_extract_strings`), not
  here — still needs the on-device numeric errno from the rebuilt
  init. No change.

## Timer/exec deep audit (2026-12-09, area-4 full pass, no change)

- Files read in full this pass: `osfmk/arm/rtclock.c` (534 lines),
  `osfmk/arm64/gic_v3_irq.c` (588), timer sections of
  `osfmk/arm64/machine_routines.c:2535-2934`, `thread_userstack`
  (`osfmk/arm64/status.c:2334-2425`), LC_UNIXTHREAD loaders
  (`bsd/kern/mach_loader.c` `load_threadentry`/`load_threadstack`/
  `load_threadstate` + unixthread case `:3135-3184`),
  `exec_save_path`/`exec_extract_strings` heads, `IS_64BIT_PROCESS`
  decl (`bsd/sys/proc_private.h:122-130`), libmini marshalling
  (`lib/libmini/start.S`, `mini.c` execve). Not read in full:
  `kern_exec.c` (9634 lines — execve entry, string copyin, and
  flag-setting sites read; spawn/posix_spawn paths not, unused by
  this port), `kern_fork.c` beyond prior passes, rest of
  `machine_routines.c`/`status.c`.
- Candidates examined and disproven, with numbers:
  `deadline_to_decrementer` (`rtclock.c:373`) — `deadline <= now`
  checked before subtraction, delta clamped to `DECREMENTER_MAX`
  0x7FFFFFFF, `setPop` sum cannot wrap u64. Time conversions
  (`:296-300`, `:476`): remainder after seconds `< rtclock_sec_divisor`
  (24 MHz emulated), times 1e9 = 2.4e16 and 1e6 = 2.4e13, both
  < 2^64. GIC handler (`gic_v3_irq.c:327`): IAR masked to 24 bits,
  only 1020-1023 break, PPI27 → `rtclock_intr(TRUE)` after
  `cpu_decrementer = -1`, EOIR with the raw IAR every iteration.
  `gic_v3_spi_attach:254` refuses INTIDs past TYPER lines before any
  register write. `ml_set_decrementer` (source `:2571`): `(dec*4+4)/5`
  in u64, dec ≤ 0x7FFFFFFF → max 3435973836, fits u32 CNTV_TVAL.
  `wfe_timeout_configure:2885`: `flsll(ticks_per_event)-1` guarded by
  `bit_index != 0` before decrement; ticks/event = 19200 at defaults.
  LC_UNIXTHREAD loaders: every flavor/size walk checks
  `UINT32_MAX` headroom and `entry_size > total_size` before use.
  libmini `_mini_syscall` (`start.S:22`): x16=number, x0-x5 = six
  args in order; execve lands path/argv/envp in x0/x1/x2. Correct.
- Fresh disassembly of today's built kernel
  (`mach.development.bcm2837.unstripped`, llvm-objdump):
  `_IS_64BIT_PROCESS` @ `0xfffffff007990a10` is the real test —
  `ldrb w8,[x0,#0x46c]`, `tbnz #2` — not the `__arm__` return-0
  inline (ptr_size=8 for pid1; 32-bit truncation theory dead again).
  `_ml_set_decrementer` @ `0xfffffff007579ff0`: `ubfiz x10,x0,#2,#32`,
  `+4`, `umulh` magic `0x3334…`, csel on `hakios_timebase_24`,
  `msr CNTV_TVAL_EL0`. `_thread_userstack` @ `0xfffffff007580ec0`:
  flavor 6 branch `cmp w3,#68` then `ldr x8,[x2,#0xf8]` (STATE64 sp),
  flavor 1 branch `ldr w8,[x2,#0x34]` (STATE32 sp). Fix present in
  binary, not just source.
- Exec EFAULT=14 state after this pass: every host-side copyin site
  is bounded and the marshalling/ptr_size/stack-sp chain is proven
  in the binary. Remaining candidates are runtime-only: fork-child
  VM/stack copy (`kern_fork.c`, child inherits pid1 stack pages) vs
  copyin of argv/env strings on that stack. The rebuilt init prints
  the numeric errno (`init.c:539` child path), so the next device
  boot distinguishes them; no host fix is justified before that data.
- Regression fresh: `boards_test` `Ran 86 tests … OK`, `verify.py
  selftest: ok`, `rwc/apfsguard/darwin/payload verdict: ok`.
  No code changed this pass; candidate image unchanged
  (`tmp/boot-a9e8bceb.img`). No device.

## Init/libmini area-5 pass (2026-12-09)\n\n- Bug fixed (`hakios/init/var_store.c`): both dirent walks missed\n  the reclen==0 guard every `init.c` sibling loop has —\n  `gather_names` (`:1126`) advanced `i += d->d_reclen` unguarded (a\n  zero record re-appended the same name until the arena caps, then\n  dropped the directory as -1) and the `ls` walk (`:2158`) spun\n  forever printing one name. Both now break before advancing;\n  `gather_names` also checks before `strlen(name)`. Kernel-generated\n  dirents always carry a nonzero reclen, so this is the same\n  defensive class as the earlier init.c guards, applied for\n  consistency. Harness `verify.py varstore` extended: `ok\n  gather_names breaks on a zero-length dirent before advancing`,\n  `ok the ls walk breaks on a zero-length dirent before printing`,\n  `verdict: ok`; each mutant (guard disabled) caught, `verdict: 1\n  mismatches` / `2 mismatches`.\n- Fresh full reads: `lib/libmini/mini.c` (644 lines), `start.S`,\n  `init/child.c`, `init/stage0.c`, `init/stage0dsu.c`, `init.c`\n  `in_image`/`join`/`boot_arg`/`read_whole`/`put_preferences`.\n  Syscall numbers: all 54 in `mini.h` plus hardcoded fork=2/pipe=42\n  verified against `bsd/kern/syscalls.master` (8 alias forms are\n  kernel-side `sys_` names / the first of duplicate socket/bind\n  entries — numbers themselves all match).\n- Candidates examined, disproven with numbers: `usleep` tv_usec\n  borrow — `int` diff in [-999999,999999] cast to u64 then added:\n  modulo-2^64 arithmetic gives the correct elapsed (e.g. sec+1 at\n  100000 usec after 900000 → 1e6 + (2^64-800000) mod 2^64 = 200000).\n  `vdprintf`: `digits[24]` holds u64 decimal (20) + sign; width\n  overflow needs a >9-digit literal width — the tree's only widths\n  are `%02`/`%08`; trailing `%` terminates. `in_image`: length-gated\n  empty-on-overflow (256). `join`: sum < 1200 gate before `lc+1`\n  copy. `boot_arg`: sysctl len clamped before NUL write; `p[n]`\n  read only after `strncmp==0`, i.e. at the token's own NUL.\n  `read_whole`: reads at most `size-1`, one probe byte past, backs\n  to line start. `stage0`/`stage0dsu`: unchecked `open` fd feeds\n  `dup2` — on open failure dup2 fails, program prints to a bad\n  stdout and halts; no corruption, unchanged. `child`: `argv[2]`\n  short-circuit-guarded by `argc == 3`.\n- Binaries rebuilt (init pc `0x10000bcd4`, child `0x1000052d4`,\n  stage0 `0x1000052fc` unchanged; var_store `0x10000938c`), ramdisk\n  8388608 B OK, payload repacked (kernel/loader asserted identical),\n  `verify.py payload verdict: ok`, full `boot-test.sh build` EXIT=0:\n  keys `all checks passed`, fw `listed: 78, disabled: 2`,\n  payload/fd/bootimg `verdict: ok`. New candidate\n  `tmp/boot-840b288f.img` 8863744 B sha256\n  `840b288f0f8c4f61891698252a5e00090dffa6a4c3d5ec85ddc2749d2a68d5d7`.\n  Superseded `tmp/boot-a9e8bceb.img` deleted. Not flashed; no device.\n\n## Bootloader area-1 sweep + UEFI fresh rerun (2026-12-09, no change)\n\n- Fresh reads: `othercore_start.c` full (221 lines), `dsu_place.c`\n  full, `dsu.c`, `nvram.c`; cast/division sweep over all boot\n  `src/*.c`. Candidates examined, disproven: `dsu.c:58` divides by\n  `media->block_size` — the handle comes from `dsu_find`, which\n  refuses `block_size == 0` for both partitions first\n  (`dsu_place.c:16`), and `dsu_read` guards itself (`:61`); path is\n  bench-only (`oem dsu`, no USB gadget on A71) regardless.\n  `nvram_chrp_header` `(uint16_t)(bytes/16)`: bytes only ever\n  0x20 or `NVRAM_BANK_SIZE-0x20` = 0x1FE0 (bank 0x2000).\n  `note_kernel_progress` len clamp: gated by\n  `kernel_log_believable` (loglive harness) before the read.\n  Cmdline appends in `run.c` all bounded by `BOOT_LINE_LENGTH - 1`\n  with overflow refused, not truncated.\n- Fresh harness rerun: `fw verdict: ok` (listed 78/disabled 2 in\n  build), `config compared 30 shared keys, verdict: ok`, `map\n  xbl descriptors: 65, map descriptors: 69, verdict: ok`,\n  `payload verdict: ok`, `fd verdict: ok`, `sec verdict: ok`,\n  `logstore verdict: ok`, `bootimg` against `tmp/boot-840b288f.img`\n  `verdict: ok`.\n\n## APFS fsmap zero-run fix (2026-12-09, area-3 continuation)\n\n- Confirmed fault (`fs/apfs/apfs_fsw.c`): `apfs_fs_map` no-alloc hit\n  branch (`:1273`) and `stream_fill` real-extent branch (`:1046`)\n  computed the run as `(logical+length)/bs - lblk`. `extent_at`\n  hit means `lblk*bs < logical+length`, so an extent ending inside\n  its first block (non-block-aligned length — foreign/corrupt\n  record) yields run 0 with success. Consumers advance by run:\n  `apfs_fs_write` loops `b += run` (spin), `apfs_rw_pageout` loops\n  `b += run` under the mount lock (spin holding lock),\n  `apfs_rw_blockmap` computes `MIN(size, run*bs - in)` which\n  underflows to the full request at run 0 (over-read past the\n  extent). Both sites now clamp `MAX(1, ...)` — the extent does\n  cover that block. The alloc/hole path was already safe:\n  `apfs_w_alloc_run` refuses count 0 with EINVAL.\n- New harness `scripts/verify.py fsmap`: `ok stream_fill clamps a\n  partial-block extent to a run of at least 1`, `ok apfs_fs_map\n  clamps…`, `verdict: ok`; clamp-removed copy `FAIL` ×2,\n  `verdict: 2 mismatches`, exit 1.\n- Fresh reads clean otherwise: `extent_at` wrap case fails safe\n  (`at < logical+length` false → ENOENT when the sum wraps);\n  `w->bs` pinned 4096 by `apfs_w_open` refusal, so stream-math\n  divisions cannot divide by zero; `extents_cb` growth bounded by\n  alloc failure; `xattr_key` length range-checked (2..256) before\n  the bounded copy.\n- Kernel rebuilt, payload kernel swapped, full `boot-test.sh\n  build` EXIT=0: keys `all checks passed`, fw `listed: 78,\n  disabled: 2`, payload/fd/bootimg `verdict: ok`. New candidate\n  `tmp/boot-7ae13c7d.img` 8863744 B sha256\n  `7ae13c7da10405155f0fa10d05990f7ee1c214fbdac6e07259be72064968e594`.\n  Superseded `tmp/boot-840b288f.img` deleted.\n\n## APFS fsw inventory completed (2026-12-09, area-3, no further change)\n\n- `apfs_fsw.c` now read in full (2535 lines). Candidates examined,\n  disproven with numbers: `xrec_get` — `4 + len <= vlen` checked\n  before both embedded and stream copies, stream needs\n  `len >= sizeof(xs)` first. `xl_cb` — `klen < 11` refused before\n  the name-length use, `10 + nl <= klen` before the copy, collect\n  mode guarded by `used + nl > room`. `apfs_fs_readlink` NULL-buf\n  deref requires a NULL caller — all three callers pass a real\n  buffer. `ino_store` — `nother` capped at XF_MAX by `ino_parse`,\n  array sized XF_MAX+8 for the five added fields; total size\n  refused before any write when it exceeds one block.\n  `sib_put` name length: every caller passes a drec_key-gated name\n  (≤255), value buffer is 266 bytes. `stream_fill` zero-run via the\n  hole path: `apfs_w_alloc_run(0)` refuses EINVAL, so no zero-run\n  success there (the fsmap clamp covers the real-extent branch).\n\n## APFS rnode_read nrec wrap fix (2026-12-09, area-3 continuation)\n\n- Confirmed fault (`fs/apfs/apfs_bt.c rnode_read`): the read-side\n  node parser bounded the disk-supplied record count with\n  `nrec * (fixed ? 4u : 8u) > ts_len` in u32 arithmetic. A node\n  claiming nrec = 0x20000001 wraps the product to 8, passes the\n  check, and `rnode_floor`/`rnode_rec` then read table-of-contents\n  entries billions of bytes past the block buffer. The write-side\n  parser (`apfs_enode_load`) caps its count separately and was not\n  affected. The bound now divides (`nrec > ts_len / entry_size`),\n  which cannot wrap; with it, every TOC entry lies inside\n  `[toc, keys)` by construction.\n- New harness `scripts/verify.py rnode`: `ok record count bounded\n  by division, not a wrapping multiply`, `ok no u32-wrapping nrec\n  multiply in the bound`, `verdict: ok`; pre-fix form restored in a\n  copy FAILs both, `verdict: 2 mismatches`, exit 1.\n- `apfs_bt.c` inventory now complete (1080 lines read across\n  passes): `split_plan` cut indices bounded by the SPLIT_MAX refuse\n  before increment; `path_write` right/kids arrays sized SPLIT_MAX\n  against parts ≤ SPLIT_MAX; `split_point` totals bounded by the\n  enode record cap. Kernel rebuilt, payload kernel swapped, full\n  `boot-test.sh build` EXIT=0: keys `all checks passed`, fw\n  `listed: 78, disabled: 2`, payload/fd/bootimg `verdict: ok`.\n  New candidate `tmp/boot-723ad0f4.img` 8863744 B sha256\n  `723ad0f437733f90546356620115f390cf1d32cc13c55e2c4e6dfea93caaef78`.\n  Superseded `tmp/boot-7ae13c7d.img` deleted.\n\n## APFS chunk-bitmap bound fix (2026-12-09, area-3 continuation)

- Confirmed fault (`fs/apfs/apfs_w.c`): chunk bitmaps are allocated
  exactly one block (`w->bs` = 4096 B = 32768 bits, `chunk_bitmap`).
  `mark_main` indexed that buffer by `addr % sm_blocks_per_chunk`
  with the disk-supplied blocks-per-chunk validated only for
  nonzero (`apfs_w_open`), and `apfs_w_alloc_run` bounded its run
  search by the disk `ci_block_count`. Either value past 32768
  reads/writes past the buffer in kernel heap. `apfs_w_open` now
  refuses `sm_blocks_per_chunk > w->bs * 8`, and the run search
  caps `ci_block_count` at `w->bs * 8`. Valid containers
  (blocks-per-chunk = 32768, chunk counts ≤ that) unaffected.
- New harness `scripts/verify.py chunkbm`: `ok w_open refuses
  blocks_per_chunk past one bitmap block`, `ok run search caps the
  disk block count at one bitmap block`, `verdict: ok`; pre-fix
  forms FAIL both, `verdict: 2 mismatches`, exit 1.
- Area-3 inventory completed this cycle: `apfs_rw.c` read in full
  (2729 lines), `apfs_w.c` remainder (`:505-1589`), `apfs_vnops.c`
  tail (`:1000-1273`). Candidates examined, disproven: ipbm sizing
  (`n` capped 16 and `sm_ip_block_count ≤ n*bs*8` at open, so
  `ip_alloc`/`fq_flush`/`apfs_w_commit` step 3 stay in bounds);
  checkpoint-ring moduli in commit step 6 unreachable at zero
  (need/desc guards refuse first, neph ≥ 4); `apfs_rw_getxattr`
  re-read under shared lock with `MIN(len, room)`; listxattr retry
  converges (list size fixed under shared lock); mount `f_bused`
  underflow and `alloced - sparse` wrap need a crafted space
  manager and only misreport stats. Not read in full: `apfs_lib.c`
  (read-only layer; only `apfs_xattr_list` spot-checked — name
  buffer 256 B, length ≤256 checked before copy).
- Kernel rebuilt, payload kernel swapped, full `boot-test.sh
  build` EXIT=0: keys `all checks passed`, fw `listed: 78,
  disabled: 2`, payload/fd/bootimg `verdict: ok`. New candidate
  `tmp/boot-030f45af.img` 8863744 B sha256
  `030f45af23246ec90cf17d8e7c1f0b5ce33f62e1823c66f1adcb852e4518bb21`.
  Superseded `tmp/boot-723ad0f4.img` deleted.

## APFS read-only layer audit + extent wrap fix (2026-12-09, area-3)

- Confirmed fault (`fs/apfs/apfs_lib.c`, `ext_next`): an extent record
  with `logical + length` wrapping u64 was accepted (0 return). Both
  consumers compute the overlap end as `min(logical+length, end)` and
  the copy length as `to - from`: a wrapped sum below the overlap
  start underflows `to - from` into a huge memcpy bound.
  `apfs_read_stream` and `apfs_stream_plan` both draw extents only
  through `ext_next`, so the check lives there: `*length >
  UINT64_MAX - *logical` returns EIO. A real extent never wraps.
- New harness `scripts/verify.py extovf`: `ok ext_next() found`, `ok
  ext_next refuses an extent whose end wraps u64`, `verdict: ok`;
  guard-removed copy FAILs, `verdict: 1 mismatches`, exit 1.
- Full reads completed this cycle: `apfs_lib.c` `:698-4145` (4145
  lines total with prior passes), `apfs_vfsops.c` (1517 lines),
  `apfs_write.c` (446 lines). Area-3 file inventory now complete:
  `apfs_lib.c`, `apfs_vfsops.c`, `apfs_vnops.c`, `apfs_rw.c`,
  `apfs_fsw.c`, `apfs_bt.c`, `apfs_w.c`, `apfs_node.c`,
  `apfs_store.c`, `apfs_write.c` all read in full.
- Candidates examined, disproven with numbers: `nx_block_unlocked`
  byte-offset wrap — caller `nx_block` refuses `addr == 0 ||
  addr >= block_count` first, and `block_count * bs` overflow is
  refused at open (`block_count > UINT64_MAX / bs`). `node_parse`
  TOC/level bounds checked with division-form key-count cap.
  `apfs_file_in_place`: phys bounds plus `(length / bs) >
  block_count - phys` in division form, no wrap possible.
  Compressed-piece reads: `src_len == 0` refused; the 0xFF raw-piece
  copy clamps `n` to `dst_len` before memcpy. vfsops container walk:
  `bc * bs` overflow refused, fit against device size checked every
  hop; a `dc_base` wrap needs unknown device size (0) plus a crafted
  extra-container chain, and then reads fail the magic check — no
  write path exists there. `apfs_parallel` item counter is SInt32
  but items are piece batches far below 2^31; `apfs_par` boot-arg
  has no upper cap, yet thread spawn breaks on first start failure
  and nothing allocates by `parallel_max` — trusted operator input.
  `apfs_write.c` `blocks_are_free_ground` checkpoint-ring sums can
  wrap only on a crafted container superblock, and
  `apfs_write_in_place` has no kernel caller (per file header), with
  phys-range and extentref ownership checks gating every block
  regardless. sysctl synthetic path: `newlen < sizeof(path)` before
  SYSCTL_IN, name length `< sizeof(name)` before strlcpy.
- Kernel rebuilt (`18421856` B, sha256
  `19241431f035abfe4a4cae3c86672097745fb57d7e3b21f7917ee67b5ab8def7`),
  swapped into payload (old kernel `0e23a0e4…` replaced, pack
  round-trip asserted, other entries byte-identical), full
  `boot-test.sh build` EXIT=0: keys `all checks passed`, fw
  `listed: 78, disabled: 2`, payload/fd/bootimg `verdict: ok`.
  New candidate `tmp/boot-1a30f424.img` 8863744 B sha256
  `1a30f424619e4af8a237be3433987e0dbc3fb8f67417f8ce8a467a40a362157f`.
  Superseded `tmp/boot-030f45af.img` deleted. Not flashed; no device.

## UFS driver audit + bench bound fix (2026-12-09, area-4 continuation)

- Full fresh reads: `drivers/board/ufs.c` (2144 lines) and
  `drivers/board/ufshc.c` (1770 lines). One latent fault:
  `ufs_bench` allocated its destination at the loader page's claimed
  `buffer_size` but read hardcoded sizes up to 4 MB into it through
  `ufs_read`, which copies the full request length. The in-tree loader
  claims exactly 4 MB (`BLOCK_BUFFER_SIZE`), so the bench fits today,
  but a page claiming less turns the largest sizes into a kernel heap
  overflow. Sizes past `ufs_buffer_size` are now skipped.
- New harness `scripts/verify.py ufsbench`: `ok ufs_bench() found`,
  `ok bench skips request sizes past the destination buffer`,
  `verdict: ok`; guard-removed copy FAILs, `verdict: 1 mismatches`,
  exit 1.
- Candidates examined, disproven with numbers: page `parts >
  BLOCK_MAX_PARTS` refused at init before `ufs_page_wrong` walks the
  table. Request sequence u32 wrap: `answered` always holds the last
  completed seq and every request waits for its own, so a wrapped seq
  cannot match a stale answer. Loader write gate `ufs_write`:
  division-form bounds (`offset/nbs < WRITE_FIRST`, `len > bytes -
  offset`), whole-block alignment, part identity rechecked, loader
  rechecks + readback. Native write window: `hc_write_refusal` per
  command in `hc_place` (judged again on slot readback), WRITE(10)
  zero-length (SCSI 65536-block trap) refused, expected-length ==
  CDB blocks × 4096, window `end ≤ 2^32` at set, LBA32 guard
  `first + blocks > 0xffffffff` in read/write loops, slot buffers
  clamped to `per = slot_buffer/BLOCK` before PRD build, probe
  requires `ucd_size ≥ UCD_PRDT + 16×(slot_buffer/PRD_MAX + 1)`.
  `ufs_serve`/`ufs_var_strategy` offset multiply wraps only on a
  crafted `buf_blkno` from a kernel caller; VFS callers derive blkno
  from in-size file offsets, and the var path re-bounds offset/len
  against the window size before any write, so the worst case is a
  misdirected access inside the allowed window, not past it.
  Loader-side (`arch/arm64/boot/src/ufs_service.c`, 470 lines, now
  read in full): bounds against the loader's own kept table (not the
  shared page), write refused unless part is the write part and
  `lba ≥ BLOCK_WRITE_FIRST`, flush before readback CRC. GPT fallback:
  header/table CRCs verified before any partition is listed,
  entry-count overflow refused in division form, unit slots reserved
  by the `parts + nunits < BLOCK_MAX_PARTS` guards at both entry
  loops; RAW_GPT reads check `io_lba` wrap before adding
  `start_lba`; unknown op touches nothing and answers
  EFI_INVALID_PARAMETER. The fallback's rounded read length can
  exceed the 4 MB buffer only for a non-power-of-two media block
  size with entries near the cap — no such UFS media exists here
  (512/4096), accepted.
- Kernel rebuilt (`18421856` B, sha256
  `44646162e079115c6435f0fd7bef4adf90f77084ea156e27ebdb5a4e0ffba1e5`),
  swapped into payload (round-trip asserted), full
  `boot-test.sh build` EXIT=0: keys `all checks passed`, fw
  `listed: 78, disabled: 2`, payload/fd/bootimg `verdict: ok`.
  New candidate `tmp/boot-e1cfb5ef.img` 8863744 B sha256
  `e1cfb5ef7ee58b227505474140e15d486e2fc364aa6a6b8be647b2a83cc0a57a`.
  Superseded `tmp/boot-1a30f424.img` deleted. Not flashed; no device.

## Loader inventory completion + dsu load clamp (2026-12-09)

- Every file in `hakios/arch/arm64/boot/src/` now read in full:
  remaining this cycle `dsu.c`, `dsu_extents.c`, `dsu_place.c`,
  `dsu_write.c`, `ufs_block.c`, `ufs_survey.c`, `commands.c`,
  `usb.c`, `logstore.c`, `return.c`, `othercore.c`,
  `othercore_start.c`, `pac.c`, `base.c`, `console.c`, `charger.c`,
  `charger_start.c`, `exception.c`, `identity_given.c`, `ramfb.c`,
  `watchdog.c`, `window.c`, `unit.c`, `nvram.c`, `download.c`,
  `own_partition.c`, `partition_named.c`, `block_page.h`
  (31 `.c` files total with the earlier cycle).
- Confirmed fault (`dsu.c` `oem dsu load` loop): the final chunk is
  rounded up to a whole block, `n = roundup(want - got)`. For an
  extent whose remaining bytes `left` are not a block multiple with
  `want - got` inside `(bs, left)`, the rounded `n` exceeded `left`:
  the read ran past the extent's sectors into whatever follows, and
  `left -= n` wrapped. The rounded chunk is now clamped to `left`;
  a partial final block then fails the read and the command reports
  FAIL instead of reading neighboring sectors.
- New harness `scripts/verify.py dsuload`: `ok dsu load rounds the
  final chunk up to a whole block`, `ok the rounded chunk is clamped
  to the extent's remaining bytes`, `verdict: ok`; clamp-removed
  copy FAILs, `verdict: 1 mismatches`, exit 1.
- Candidates examined, disproven with numbers: `partition_named`
  name walk — `ufs_name` always NUL-terminates within the caller's
  40-byte buffer (`ufs_survey.c:41-44`, `i + 1 < size`), so the walk
  stops at the terminator inside the buffer. DSU lp_metadata parse:
  extents validated count/sector against userdata size in
  division-safe form (`sector > userdata_sectors - count`), tables
  bounded by `tables_size`, entry reads within the 52/24-byte
  minimums. `dsu_write` pre-pass alignment-checks every piece before
  any write, bounds offset+n against `dsu_bytes` in subtraction
  form, refuses unless UEFI's list is in the controller.
  `commands.c` download: total ≤ `download_room` limit before any
  byte is received, chunk ≤ 1 MB USB buffer, `oem read` bounds in
  subtraction form into the 4 MB block buffer (≤2 MB request).
  `logstore.c` compose/write: kernel part clamped to leave
  `KERNEL_PART_ROOM`, partition-fit checked before writing, flush
  answer taken before readback compare. `pac.c` chain walk:
  per-step segment bound (`off > vmsize || vmsize - off < 8`),
  fixups data bounds before every read, multi-chain list bounded by
  both the segment's `cs->size` and the fixups data end, keys
  section must lie inside the kernel image. `othercore.c`
  `kernel_log_believable`: head+ring capped at 64 MB before any sum,
  every field PA overflow-checked against the window.
  `identity_given.c`: property lengths bounded against the blob
  remainder before any pointer is kept, `at != size` refused.
  `window.c`/`return.c` ctx offsets: enum indices ×8 match every
  asm offset (216/232/248/264, 280..360). `base.c` `format_with %u`
  already fixed/recorded earlier; `tmp[24]` holds u64 decimal (20
  digits). `charger.c` SOC/voltage ranges bounded before use;
  dead on A71 (`uefi_charger=0`). `ramfb.c` QEMU-only, file count
  capped 256, sizes fixed constants.

## Board diag drivers read (bench/ddr/image, 2026-12-09)

- Full `boot-test.sh build` EXIT=0 with the dsu clamp: keys
  `all checks passed`, fw `listed: 78, disabled: 2`, payload/fd/bootimg
  `verdict: ok`. New candidate `tmp/boot-4b9c79510e34.img` 8863744 B
  sha256 `4b9c79510e344f63a4a94a12ef8bda3ad30d3fa21b14251f1869e9d23b007f80`.
  Superseded `tmp/boot-e1cfb5ef.img` deleted. Not flashed; no device.
- Candidates examined, disproven with numbers: `bench.c`
  `memory_bench` divides by `ns[]` sums unguarded, but each round moves
  32 MB ×4 (≫10^5 ns at any running CNTVCT; counter advances on this
  board) and the path needs `membench=1`; `bench_all` guards anyway.
  `load_thread`: `now-then` ≥ the validated ≥1 ms delay, idle reset
  wraps the diff but takes the busy=0 branch; `at` past the buffer
  only stops appends (`snprintf` still terminates the line).
  `ddr.c`: vote refused unless 1..0x3fff (`:196`), rest clamped
  `MIN(rest, 0x3fff)` (`:227`), send only when `ddr_voted`.
  `cmd_db.h`: entry/data bounds in u64 against the mapped size,
  count capped 512, `size < sizeof(*db)` refused before subtraction.
  `image.c`: `mem_read` subtraction-form bound; in-place check
  `addr <= length / block_size` cannot divide by zero — `apfs_nx_open`
  rejects non-power-of-two/out-of-range block sizes (`apfs_lib.c:1064`)
  before returning; file size capped 256 MB before the cast;
  `got == 0` becomes EIO so the copy loop terminates.

## HID record lengths + virtio-input page, board driver audit (2026-12-09)

- Confirmed fault (`drivers/board/hid.c` `record_make`): the caller's
  u32 `length` was padded in u32 — a length within 7 of 2^32 wrapped
  the allocation size while the `memcpy` used the full length — and
  any length past INT_MAX truncated `hid_read`'s `uiomove` int cast.
  Fix: pad in u64, refuse a record size past `0x7fffffff`; 
  `hakios_hid_post` refuses the same range before its properties
  copy. No small arbitrary cap: legitimate lengths are KB-scale
  (properties XML, HID reports). Harness `verify.py hidlen`:
  `ok record_make pads the length in u64, no u32 wrap`,
  `ok record_make refuses a record size past INT_MAX`,
  `ok hakios_hid_post refuses oversized lengths before copying`,
  `verdict: ok`; guard-removed mutant FAILs `verdict: 2 mismatches`,
  exit 1.
- Confirmed fault (`drivers/board/virtio_input.c`): `input_attach`
  allocated one page but the event buffers sit at `OFFSET_EVENTS`
  0x1000 — every event buffer was past the allocation, in memory
  the device DMA-writes. Rings at 0x0000/0x0400/0x0800, events to
  0x1200. Fix: allocate `2 * PAGE_SIZE`. QEMU-only path, fixed
  anyway. Harness `verify.py virtioin`: both checks `ok`,
  `verdict: ok`; one-page mutant FAILs `verdict: 1 mismatches`,
  exit 1.
- Kernel rebuilt twice (one build at a time): hid-only kernel
  18421856 B sha256 `6be80d61…`; final kernel (hid + virtio-input)
  18421856 B sha256
  `8fcdce19c6bcf60e14759a0e2ea309660099c9f1cde2443a76105c80c2733665`,
  swapped into payload with round-trip asserted (non-kernel entries
  byte-identical). Full `boot-test.sh build` EXIT=0: keys
  `all checks passed`, glue `all checks passed`, fw
  `listed: 78, disabled: 2`, payload/fd/bootimg `verdict: ok`.
  New candidate `tmp/boot-e2ddbc7e55cc.img` 8863744 B sha256
  `e2ddbc7e55cc4139b0561e02c75d1247ffc6b80c3deb3d47071840665c480e02`.
  Superseded `tmp/boot-4b9c79510e34.img` deleted. Not flashed.
- Board drivers read in full this cycle, candidates disproven with
  numbers: `sparse.c` — `off` refused at/after
  `block_count * block_size` in u64 (`:124`), `skew` < block_size by
  construction (`:132`), `sparse_inside` subtraction form (`:231`),
  TLV/table/data bounds before copy. `scmi_perf.c` — dead on A71
  (no SCMI feature in board data; thermal uses EPSS/OSM), query and
  domain bounds checked anyway. `nas.c` — TLV guards, PLMN name
  bounded by its description length/bytes (`:80`). `soc.c` — 15
  lines, four lock declarations, no logic. `cputop.c` — proc cap
  640 (`:18`), log line `snprintf` guarded by `sizeof - at` (`:108`).
  `virtio_net.c` — QEMU-only; used-ring id `% QUEUE_SIZE` (64),
  buffer 2048 B (`:31,34`), caller caps frames at 1514 B
  (`net.c:149` out, `net.c:182` in). `loc.c` — TLV guards, SV list
  exact-size equality, `by_system[8]` indexed only under
  `system < 8` (`:128`). `audio.c` — write chunk 1024 frames =
  4096 B stack, length clamped and frame-rounded (`:240-251`);
  record copy refused unless `rec_used + hdr + bytes <= rec_size`
  in u64 before any `memcpy` (`:135`), seconds capped 1200
  (`:315`); report rate guarded `lasted >= 1s` (`:115`) and
  `latest <= frames` by lock snapshot (`:103`); volume ioctl is
  `_IOW` 8 B kernel copy (`audio.h:40`), `below > 960` EINVAL
  before store (`audio.c:269`). `virtio_sound.c` — stream format
  channels must equal `HAKIOS_AUDIO_CHANNELS` 2 (`audio.h:23`).
  `virtio_blk.c` — descriptor/page layout fits 4096 B exactly.
  `cell.c` — DHCP/ARP replies fixed-size buffers, session fields
  from modem-bounded values. `thermal.c` — groups capped
  `HAKIOS_CPU_GROUPS` 4 (`board.h:89`; counter stops at cap,
  `board.c:76`), worst log text 44 B < 48 B buffer. `battery.c` —
  current clamped ±20000 mA before minutes math
  (`battery_core.h:34,166`), mV producer-bounded.
  `sta.c` — SSID length ≤32 at both producers: apple80211 refuses
  `> sizeof(ssid)` (`apple80211.c:710`); `hakios_wifi_network`
  zeroes any line longer than the caller's 32 B buffer
  (`wifi.c:3865`), `join_given` casts only that capped length
  (`wifi.c:4004`). `net.c` — `trace_frame` gated at length ≥42
  (`:85`), ports only under `l4+4<=end` (`:90`), DNS labels under
  `label+1+len<end && n+len+2<128` (`:98`), TCP flags under
  `l4+14<=end` (`:107,120`); frames over 1514 B dropped (`:182`).
  `wlfw.c` — BDF file refused outside 4..256 KiB (`:277`), piece
  `data_len` ≤ `MAX_DATA_SIZE`, `left` u32 from ≤256 KiB (`:285`);
  refused-request dump reads at most index 118 of the 6400 B buffer
  (`:252`); `printable` stops at `i+1<size` (`:161`); register
  window kept only on exact address+size equality with the known
  radio window (`:561`); cfg pipe/service loops bounded by the same
  generated tables that size the generated structs (`:399-413`).
- Confirmed fault (`drivers/board/cpufreq.c`): three unchecked
  `ml_io_map` dereferences — `domain_map` read the EPSS enable word
  through a possibly failed (0) mapping, and `l3_raise`/`llcc_setup`
  dereferenced their blocks unguarded; a failed map faults at
  null-plus-offset. (Correction, measured later: `io_map` post-VM
  uses `KMA_NOFAIL`/`KMEM_NOFAIL`, which panics on failure rather
  than returning 0 — `ml_io_map` never returns 0, so these guards
  are defense-in-depth, not a live fault fix.) Fixed: `base != 0` guard in `domain_map`,
  early refuses in `l3_raise` and `llcc_setup`. Harness
  `verify.py cpufreqmap`: 3 checks `ok`, `verdict: ok`;
  guard-removed mutant FAILs `verdict: 1 mismatches`, exit 1.
  Kernel rebuilt 18421856 B sha256
  `f9ddf7a3a98a49a49403658a6a0a7f180176f068ee3cbc535e377ab094e87e4d`,
  swapped into payload round-trip asserted. Full
  `boot-test.sh build` EXIT=0: keys `all checks passed`, glue
  `all checks passed`, fw `listed: 78, disabled: 2`, six
  `verdict: ok`. New candidate `tmp/boot-be9b447c670c.img`
  8863744 B sha256
  `be9b447c670cdaed0dd117d439cc2333b553a959020c1d5d1895575bdab43e87`.
  Superseded `tmp/boot-e2ddbc7e55cc.img` deleted. Not flashed.
- Board drivers re-read in full this cycle (prior-segment claims
  void, now fresh), candidates disproven with numbers: `lx.c` —
  register window subtraction-form bounds (`:138-139`), queue full
  check `in-out==256` before slot reuse (`:350`), length >1514
  refused before copy, IRQ vector guards on attach/enable/disable/
  count. `sec_ts.c` — `id>contacts` refused, contacts 1..10,
  `x*65535/panel_x` fits u32 (12-bit x, panel ≤0x1000), events ≤31
  bounded, SPMI chain: v5 channel word max 0x10FC<0x1100, v7 table
  max 0x27FC<0x2800 with `before+channels ≤512` (`spmi.h:126`).
  `fts.c` — dead on A71 (SEC Y771); buffers exact-fit 71 B
  (`FTS_SPI_BYTES`), decode masks 12-bit + count≤10 refused, RPMh
  count capped, panel ≤`FTS_COORDINATE_MAX` refused at init.
  `backlight.c` — A71 offsets 0xb00c/0x3000/0x2080 inside
  0x80000/0x4000 mappings; `backlight_core.h` divisions
  const-guarded, curve `x1==x0` guarded (`:135`). `buttons.c` +
  `spmi.h` tail — every `hakios_spmi_read` caller count 1–8 with
  exact buffers (buttons/rtc/torch/wifi/camera/bt_uart chains
  followed). `guard.c` — caller bounds verified: attenuation
  ≤960 via `sound.c` chain (`below>960` EINVAL `:269`, gain
  clamped `HAKIOS_GUARD_MAX_GAIN` `:1571`). `rtc.c` — carry
  re-read guarded by `problem==NULL` short-circuit (`:109`),
  sysctl u64 count overflow only after ~584 years uptime.
  `input.c` — queue 512 full-check before slot reuse (`:172`),
  `finger>=32` refused before shift (`:145`), x/y clamped 65535
  (`:185-186`), touch type range 1..5 exact (`:300`).
  `torch.c` — `wanted` clamped ≤1000 before `light()` (`:551`),
  `ua` max 125000·1000 fits u32, `code` clamped to Android ITARGET
  9 (`:462`), `secs` clamp 1..120 with precedence verified
  (`:741`), `max_secs` capped 3600 (`:734`); SPMI counts 1–8.
  `bt_host.c` + `bt_queue.h` + `bt_hci.h` — `trace_packet` line
  73 B fits exactly 24·3+1 (`:86-98`), `bt_line_put`/`bt_ring_put`
  subtraction-form room checks, `bt_h4_length` reads only within
  `have`, `(uint16_t)length` cast guarded by buflet-limit check
  (`:287`). `ft5x06.c` — dead on A71; `ft5x06_slots` ≤ contacts
  ≤10 so stack `points[60]` exact (`ft5x06_report.h:60-68`),
  panel refused 0 or >0xfff at init (`:833`), TLMM 256 pins ·
  0x1000 = 0x100000 mapping covers pin 255 (`tlmm.h:22`).
  `ipa.c` — QMAP loop bounded `at+4+packet<=length`, `pad<=packet`
  (`:679`); transmit length caller-capped 1514 (`cell.c:295`←
  `net.c:182`) so no `length+4` wrap; event-ring write pointer
  range-checked before index math (`:482`); `ml_io_map` results
  checked (`:863`). `bt_uart.c` — event buffer 258 fits exactly
  3+255 (`:586-598`), version reads bounded `length>=offset+12`
  (`:570`); `supply_count>8` refused at init (`:966`, also
  `boards.py:569`), votes five distinct 0..31 (`boards.py:559`)
  so `1u<<votes[i]` safe; download size >4 GiB refused via
  identify-with-0 path (`:683`).
- Confirmed fault (`drivers/board/fastrpc.c`, frpc_call copy-back):
  output args copied back with
  `memcpy(args[i].data, base + (remote[0] - dsp_address(pool)), …)`
  where `remote[0]` is a u64 in DSP-writable pool memory (the whole
  4 MB pool is SMMU-mapped to the DSP) and the only check was
  `remote[0] != 0`: an arbitrary kernel-VA read into the caller's
  buffer, or an unmapped fault; underflow wraps huge. Fixed: the
  offset is range-checked (`off <= CALL_BYTES && length <=
  CALL_BYTES - off`) before copying, the caller's buffer is zeroed
  on refusal. Harness `verify.py frpcmap`: 4 checks `ok`,
  `verdict: ok`; pre-fix source (git HEAD) FAILs `verdict:
  4 mismatches`, exit 1. Kernel rebuilt 18421856 B sha256
  `575a5ab665b38d50262bd5e0176434f716bacd9476a5e902b04c90c998d2ee10`,
  swapped into payload round-trip asserted. Full
  `boot-test.sh build` EXIT=0: keys `all checks passed`, glue
  `all checks passed`, fw `listed: 78, disabled: 2`, six
  `verdict: ok`. New candidate `tmp/boot-2d7f45ae090d.img`
  8863744 B sha256
  `2d7f45ae090d28383a53fad6a75f90a5086e4f07d492a1905c590330f5ccaada`.
  Superseded `tmp/boot-be9b447c670c.img` deleted. Not flashed.
- Board drivers read in full this cycle, candidates disproven with
  numbers: `apple80211.c` — station structs bounded by `sta.h`
  (`ssid[32]`, `frequencies[64]`, `pmk[32]`, `passphrase[64]`), SSID
  ≤32 both producers, scan loop `i < 400 && channel_count <= 64`
  before `frequencies[frequency_count++]`. `haptic.c` — the
  unchecked `ml_io_map` at `:945` is the `KMA_NOFAIL` case above
  (panics, never returns 0). `imu.c` — BMI160 range codes
  0x03/05/08/0c nonzero so the `!=0 ? : -1` sentinel is correct;
  `counts_per_g` 16384/8192/4096/2048 nonzero and `range<0` refused
  at init (`:981`) before scale use (`:988`); `orientation_names`
  indexed only by ORIENT_* 0..6; sysctl appends length-guarded
  (`:758`). `ssc.c` — `HAKIOS_MOTION_SENSORS=7` matches hardcoded
  `sample[0..6]`; protobuf readers slice-bounded, packed loop
  `i+4<=n`; `milli()` exponent clamped >30; QMI frame walk
  `at+3+size>end` breaks before reads. `qmi.c` — all put/get
  subtraction-bounded; string decode refuses `value >= elem_len`
  before `to[value]=0` (`:504-508`); DATA_LEN count refused above
  `elem_len` encode (`:388`) and decode (`:527`); `qmi_receive`
  header checks short-circuit before `header[5]/[6]` (`:753-754`).
  `speaker.c` — ACF chain sound under u32 wrap (passing requires
  count ≤64 ⇒ data_length ≤260), monitor rows capped 8, volume
  target arithmetic wrap-free. `bt_wcn6750.c` — baud/sampling
  nonzero before every division (sampling set `:1458`, rate 0
  refused `:1493`), receive loop check-before-write with
  `length>room` refused, cmd-db slave bounds exact to 0x20000.
  `goodix.c` — `max_report_x/y < 2` refused before the
  `65535/(max-1)` divisions (`:1045`); `poll_us` clamped
  250..100000 before `80000/poll_us` and `1000000/poll_us`
  (`:1435-1441`); `focaltech_write` refuses
  `transfer_length > sizeof(focaltech_tx)` (`:815`); report slot
  `id >= FOCALTECH_MAX_TOUCHES` breaks before indexing (`:1129`).
  `sound.c` — `below+extra ≤ 1920` (both clamped ≤960:
  `sound.c:1558`, `audio.c:269` EINVAL), AFE packet structs all
  <64 B slack in the fixed packet buffers, period loops <8,
  `1u << (token & 31)` shift-safe, SMMU third-level index
  0+24 < 512. `mic.c` — `got` capped at `MIC_PERIOD_FRAMES` 960
  (`:1671`) before sample indexing, `mic_secs` clamped 1..600
  (`:1923`), SWR pin count 2..4 host-enforced (`boards.py:594`)
  so `found_pin_cfg[4]` is exact, slew bit ≤30 even
  (`boards.py:595`). `apfs_check.c` — path append refused past
  PATH_CAP 2048 (`:639`) before copy, `anc[49]` bounded by
  `nanc <= MAX_DEPTH` (48), `read_chunk` clamped 4096..4 MiB
  (`:137`), symlink hash bounded by `MAXPATHLEN` ≤ buffer.

## SMEM walks, GMU walk, loader bounds (2026-12-09)

- SMEM allocation walks (`our_item_make` adsp.c/wifi.c, `smem_item_make`
  mpss.c) advanced `at += sizeof(entry) + padding_header + size` in u32
  with only `size > header.size` checked: padding_header 0xFFFFFFE0 +
  size 16 advances exactly 2^32 ≡ 0 (mod 2^32) — infinite re-read of one
  entry holding the SMEM hardware lock. Fixed: break when the u64 sum
  passes `header.free_uncached`, mirroring smem.h's read walk. Harness
  `verify.py smemwalk`: fixed source `verdict: ok`; pre-fix HEAD sources
  `verdict: 3 mismatches`, EXIT=1.
- Adreno `step_gmu_firmware` (adreno.c:1787) lacked the file-end check
  its sibling `step_gmu_space` (:1736-1740) has before copying
  block.size bytes out of the GMU firmware file. Sequencing made it
  unreachable (step loop breaks on step failure; skipping step 13 or
  `adreno_only=14` leaves gmu_firmware NULL), but the copy now carries
  its own guard: `if (at > gmu_firmware_size) return false;` after the
  advance. Harness `verify.py gmuwalk`: fixed `verdict: ok`; pre-fix
  HEAD `verdict: 1 mismatches`, EXIT=1.
- Kernel rebuilt with both: 18421856 B sha256
  `aafa1e2ef0f3763cb8f29f70c11f86090d07290c91ada75f112441e9a730107a`
  (supersedes smemwalk-only `62de23e1…`, itself superseding fastrpc
  `575a5ab6…`). Swapped into payload round-trip asserted (non-kernel
  entries byte-identical). Full `boot-test.sh build` build9 EXIT=0:
  keys/glue `all checks passed`, fw `listed: 78, disabled: 2`, six
  `verdict: ok`; candidate 8863744 B sha256 `fb759789…` (superseded).
- Loader (arch/arm64/boot/src) full read, every file, this cycle. Three
  bounds bugs, one harness (`verify.py bootwalk`: fixed `verdict: ok`;
  pre-fix HEAD `verdict: 3 mismatches`, EXIT=1):
  - `block_gpt_fallback` (ufs_service.c) checked the GPT entry table
    fits BLOCK_BUFFER_SIZE (4 MiB), then read_blocks asked for bytes
    rounded UP to a media block: bytes just under the limit with a
    block size not dividing them read past block_buffer. Rounded count
    now refused past the buffer.
  - Same pattern in `ufs_check_gpt` (ufs_survey.c, 1 MiB ufs_buffer):
    rounded read now refused past the buffer.
  - `run.c` appended every OFF core to `cpu_mpidr[8]` unchecked:
    harmless only while the platform says cores ≤ 8 (A71 soc.dtsi:
    `cores = <8>`, so ≤8 entries incl. boot core). Append now stops
    at 8.
- Candidates examined in boot/src, disproven with numbers: payload.c
  `kernel_layout` checks every load command inside sizeofcmds room,
  segment file part inside entry and ≤ vmsize, vmaddr+vmsize no wrap,
  entry inside segments — run.c's segment memset/memcpy and pac.c's
  walks are bounded by it. pac.c `pac_sign_chain` checks
  `sg->vmsize - off < 8` each step (advance ≥8, no stall/wrap);
  fixup offsets checked against datasize end before every read
  (:330 short-circuit order keeps cs ≤ data_end). identity_given.c:
  length ≤ size-at-36 checked before advance, count ≤128 = array,
  at>size refused. devicetree.c: dt_room before every write, depth
  ≤16. ufs_service.c block_poll write gate: part < block_parts_kept
  (loader-kept copy, not kernel-writable shared page), count ≤
  BUFFER/block_size, lba+count inside partition, write only to the
  darwin partition at lba ≥ BLOCK_WRITE_FIRST, RAW_GPT refused.
  logstore.c compose_logs: klog_len clamped to
  sizeof(out_buf)-n-KERNEL_PART_ROOM (n ≤32768, no underflow at 2 MiB).
  othercore.c `kernel_log_believable`: log_head+log_ring ≤64 MiB cap,
  all four fields inside window, total fits after log_pa. commands.c
  `oem read`: off/len checked against partition size without adding
  (off > total, len > total-off), len ≤2 MiB. download.c
  `download_room`: no host-chosen sum (patch room = resident-at).
  storage{} in board.dts vs GPT partition 32: type/unique GUID
  1B81E7E6-…3335, first-lba 2475264, last-lba 31218654, write-first
  2042368 — verbatim match.
- Board-driver disproofs same rotation: wifi.c `step_image` refuses
  `(at|memory_size)&7` (:1641) so word writes exactly fill segments;
  GLINK INTENT `whole=round8(8+8*param2)` u64, `whole>theirs_size-8`
  breaks (:2220); camera.c ctab parser: modes ≤16, `at+12<=end`
  checks, count promoted to 64-bit before multiply; adreno
  `zap_header`: size 116..PAGE_SIZE checked before reads, exact
  `52+32*segments+hashes==size`; sta.c channel count clamped
  CHANNELS_MOST before memcpy (≤8). mpss.c: qrtr length >8192
  (HAKIOS_QRTR_MAX) refused before padded alloc (:3335), tftp blksize
  clamped 8..8000, write length ≥4 checked, written_size+n >1 MiB
  refused before memcpy, IPA rules count ≤64 with size==1+count*173
  exact, UIM AID ≤32 into ready_aid[33].
- Full `boot-test.sh build` build10 (loader fixes; kernel unchanged
  `aafa1e2e…`) EXIT=0: keys/glue `all checks passed`, fw
  `listed: 78, disabled: 2`, six `verdict: ok`. Candidate
  `tmp/boot-339e1bbdd259.img` 8863744 B sha256
  `339e1bbdd259f09793a88f6e5487cace98785fda71476635f1fa84aa48db2cd4`.
  Superseded build8 candidate deleted. Not flashed; no device.
  Regression `verify.py smemwalk gmuwalk frpcmap cpufreqmap bootwalk`
  run singly: all `verdict: ok`, EXIT=0.

## UEFI a71Pkg full audit (2026-12-09)

- Inventory: all 22 files of
  `uefi/Platforms/Samsung/a71Pkg` read in full (devices copy; byte-identical
  to the uefi checkout copy, `diff -r` clean). `a71.dec` is a 0-byte file;
  no INF/DSC references it (all PCDs come from MdePkg/ArmPkg/Silicium/Qcom
  token spaces), harmless.
- `verify.py fw`: `listed: 78, disabled: 2`, `verdict: ok` (the 2 disabled are
  CPRDxe/DisplayDxe behind `USE_CUSTOM_DISPLAY_DRIVER=0`; SimpleFbDxe is the
  display path; UFSDxe is the stock A71 binary sha256 `064d4a6b…`).
- `verify.py map --xbl artifacts/.../xbl.elf --dtb <dtb>`: `verdict: ok`,
  65 XBL descriptors vs 69 map descriptors. AddMem arithmetic re-checked by
  hand: SEC Heap→Info Blk chain is exactly contiguous
  0x9FF00000→0xA0000000; Kernel High ends 0xA1400000 = SEC DEBUG/LOG start;
  Kernel Top ends 0xA2B00000 = DRAM Above Kernel start, top
  0xA2B00000+0x15A000000 = 0x1FCB00000 (6 GiB SKU). Removed Region keeps the
  XBL boundary 0x86200000+0x2D00000 (live tree's longer range would overlap
  PIL Reserved). Nested MMIO (IMEM cookie inside IMEM Base) is stock XBL —
  not "fixed". Descriptor counts 69 (map) / 32 (config) fit the UINT8 count
  fields.
- `verify.py dts` against a fresh decompile of the stock DTB: `checked 13 own
  nodes, 342 live units`, `verdict: ok`.
- Panel: `verify.py panel` needs the lost
  `artifacts/android/hw/live.dts`; rebuilt equivalent from the stock A71
  overlay source `a71-work/.../sm7150-sec-a71-eur-overlay-r05.dts` (panel
  node at :7215) → `tmp/live-panel.dts` (gitignored scratch, kept in the
  device tree `a71/tmp/`). Result: `ok DSIInitSequence 69 bytes from the
  live node`, `ok DSITermSequence 8 bytes from the live node`; tag-set check
  `verdict: 1 mismatches` — the historical reference
  `Panel_ss_ea_f10_fhd_cmd.xml` no longer exists anywhere on disk (only the
  DSC boe panel and the ss_a71 panel remain), and against the DSC panel the
  tag sets legitimately differ. Recorded as missing-evidence, not a code
  defect; the ss_a71 XML is not embedded in this build anyway
  (`USE_CUSTOM_DISPLAY_DRIVER=0`, RAW.inc embeds only the boe DSC panel
  behind the same flag). Note: `/home/signalss/Downloads/dtbo.img` is a
  different device (NT36523 panel) — do not use as A71 source.
- Candidates examined, disproven/low-risk: HakiShim PE map — optional-header
  span covered by the `e_lfanew + sizeof(NT_HEADERS64) <= LoaderSize` check
  before any Opt deref; sections and relocation blocks each refused past
  image/entry bounds; reloc advance ≥8 per block. Sections out of range are
  skipped silently (zero-filled) — acceptable: the PE comes from our own
  hash-verified payload and entry RVA is checked inside the image.
  `FindPayloadEntry` advance matches the packer's 16-byte alignment and is
  length-checked against End before every read. A71KeysCore queue drops on
  full (head/tail modulo, `Next == Tail` refuse); debounce 2/4 polls at the
  stock 50 ms period. `KeyReset` flush re-reads hardware at TPL_NOTIFY while
  `PollKeys` deliberately runs at TPL_CALLBACK (PMIC protocols "not
  guaranteed at notify level") — inconsistent, but SPMI reads spin on
  registers without IRQs and the path is exercised at every menu reset on
  device per sec_log history; no fault evidence, left as-is and noted here.
  SecLogSerialPortLib re-reads the ring index every call and resets it when
  ≥ capacity (2 MiB − 16 B); magic rechecked per write. DecompressDxe refuses
  undersized Destination/Scratch via `UefiDecompressGetInfo` before the
  legacy 3-arg decompress. uefipil.cfg `ImageLoadInfoBase` 0x146BF94C lies
  outside the listed IMEM window, but [AUTO]/[RETAIL] are both empty (by
  design, ABL excluded) so PILDxe never dereferences it in this firmware.
- No code changed this cycle; no rebuild. Candidate
  `tmp/boot-339e1bbdd259.img` unchanged.

## Area 3 audit — userdata / darwin (2026-12-09)

Read in full this cycle: `hakios/darwin/tools/darwin-write.py` (397 lines),
`hakios/drivers/board/ufs.c` (2148), `hakios/drivers/board/ufshc.c` (1770),
`hakios/tools/apfs/apfs.py` (1233), `docs/darwin-root.md` (281),
`scripts/mk-ramdisk-userdata.py` (85; hakios copy byte-identical),
`hakios/init/init.c` flash_root/mount_cryptex (lines 1–340, call sites 2275,
2491), `hakios/firmware/a71/darwin.json` vs board.dts storage node, and the
generated chain `build/boards/board_table.h` / `platforms.h`
(`.storage = { .first_lba = 2475264, .blocks = 28743391, .write_first = 2042368 }`).
No unread Area-3 file remains on this list.

Fresh image evidence: sha256 of `tmp/ios-check/{os,systemos,app}.img` reproduces
`9f430a58…` / `2279bf44…` / `6b9d1f09…`; sizes 1374208 / 665600 / 2560 blocks sum
2042368. `apfs.py info/ls` on all three (0 bad checksums; os tree 890359 records),
`stat /sbin/launchd` (decmpfs type 4, 525088 bytes, kernel decodes it), `census`
on app (superblock 690 files / 163 dirs, 0 bad). `verify.py apfsguard`: verdict ok.

Write-gate chain, end to end: board.dts `write-first = <2042368>` → boards.py
validation → generated headers; loader refuses `lba < BLOCK_WRITE_FIRST`
(`ufs_service.c:396`); kernel ufs.c gate; native ufshc window check
(`hc_write_refusal`, blocks-outside-window refusal, wrap-safe `blocks > end - lba`)
with a 30-case made-up-commands self-test that is never sent.

Bugs fixed in `darwin-write.py` (host tool only; no kernel/loader change, no
rebuild, boot candidate unchanged):
- GPT read was a fixed 3 blocks (header + 64 entries), so any phone whose GPT
  has more than 64 entries (128 is standard) made `check` always refuse. Now:
  read the header block, take `ent_lba/n/esize` from it under sanity caps
  (0 < n ≤ 4096, 32 ≤ esize ≤ 4096, ent_lba ≤ 1024), read exactly the table
  blocks, length-check both reads, and let `check_gpt` re-validate fields and
  both CRCs. Real entry count still unverified until the device is back (GPT
  backup lost 2026-12-09); the tool now handles any count in those caps.
- `number()` used `str.isdigit()`/`int()`: Unicode digits and `1_0` separators
  were accepted. Now ASCII digits only.
Test (`/home/signalss/a71/tmp/work/darwin_gpt_test.py`, kept): synthetic
128-entry GPT with darwin at entry 32 passes `check_gpt`; the old 3-block slice
refuses ("GPT table not where it was"); header-size 0 does not crash;
`number('1_0')`, Arabic digits, '-1', '' refused, `'007'` = 7; `blocks_ok`
accepts block 2042367 count 1, refuses count 2 past SYSTEM_END.

Candidates examined and disproven/noted, no change: flash_root devpath length
guard (96) before the join; `join` truncation returns "" (checks fail, no
overrun); getdirentries `.app` scan guards `len < 5` before the suffix compare
and reclen-0 break; mount_cryptex rejects md0 container 1 (this image's small
volume, no `System/`) and unmounts it before falling back to the flash — its
`/hakios` mount is a separate mountpoint; the "our system image" branch leaving
`flash_root_mode = 0` is correct (`/sbin/launchd.darwin` exists in the new root;
rewriting to `/sbin/launchd` would re-exec stage0); mk-ramdisk asserts 4096
multiples and exact concatenation; ufshc `hc_make_read/write` byte-length
overflow needs >1M blocks in one command but every caller caps blocks at the
slot buffer (≤1024); `hc_place` PRD count is bounded by the probe's `ucd_size`
check; `hc_uefi_slot0`'s `ucd + 32` wrap needs a descriptor pointer within 32 B
of 2^64 in the loader-noted UEFI list — firmware state, not kernel input, left.

## Area 4 audit — timer PPI27 + execve EFAULT (2026-12-09)

Host-side only; both owed proofs still need the phone (runtime PPI27 delivery,
numeric execve errno). Fresh disassembly of the built kernel
(`mach.development.bcm2837.unstripped`, llvm-nm/objdump this cycle):

- Timer: `_gic_v3_irq_cpu_init` + `_gic_irq_handler` + `_rtclock_intr` are in the
  binary. Source chain read fresh: GICv3 redistributor enables PPI27
  (`mine = 1u << GIC_INTID_VTIMER`, IGROUPR0/IGRPMODR0/ISENABLER0, priority
  default), CPU interface PMR=0xff, IGPRPEN1 on; handler acks ICC_IAR1, on
  VTIMER sets `cpu_decrementer = -1` and calls `rtclock_intr(TRUE)` →
  `timer_intr` reprograms via `setPop` → `ml_set_decrementer`.
  `_ml_set_decrementer` disasm: stores raw dec, scales `(dec*4+4)/5` (magic
  umulh …3334) only when `hakios_timebase_24`, writes CNTV_TVAL_EL0.
  `hakios_timebase_24` is set in `pe_identify_machine.c` when CNTFRQ reads
  19.2 MHz (tb24=1 default): counter ticks are 19.2 MHz, kernel timebase
  emulated 24 MHz (`hw + hw/4`), decrementer inverse-scaled — directions
  consistent, never-early rounding (+4 before /5). `deadline_to_decrementer`
  clamps [DECREMENTER_MIN, DECREMENTER_MAX].
- Exec: `IS_64BIT_PROCESS` candidate re-examined — `#ifdef __arm__` would stub
  it to 0, but disasm of `_IS_64BIT_PROCESS` in the built kernel shows the real
  test (`ldrb w8,[x0,#0x46c]; tbnz #2` = P_LP64), so `__arm__` is not defined
  for this build and ptr_size=8 path is live. `thread_userstack` disasm shows
  flavor 6 (ARM_THREAD_STATE64) reading `sp` at `[x2,#0xf8]` (and unified
  64-bit at `#0x100`): the STATE64 handling is in the shipped kernel.
  `exec_extract_strings` chain read fresh: copyinptr over argv/envv entries
  then copyinstr per string; any bad user address surfaces as EFAULT=14
  before image activation, matching the on-device symptom. No host-side fault
  found in these chains; the rebuilt init prints numeric errno
  (`init.c:539`), so the next device boot separates argv-array copyin failure
  (fork-child VM/stack copy) from string copyinstr failure.

No code changed; candidate unchanged.

## Area 5 audit — init/libmini/var_store, full inventory (2026-12-09)

Read in full this cycle: `init/init.c` (2522 lines, every range),
`init/var_store.c` (2270), `init/stage0.c` (41), `init/stage0dsu.c` (50),
`init/child.c` (20), `lib/libmini/mini.c` (644), `mini.h` (202), `start.S` (60).
Call chains followed into `syscalls.master` (xnu tree) for every number in
mini.h: harness `tmp/work/syscall_check.py` (kept) — `checked 54 mini.h
numbers; mismatches: 0`, `SYSCHECK ok`, plus start.S fork=2/pipe=42.

Bugs fixed (hakios local, init only; kernel entry byte-identical in payload):

1. `var_store.c:390` `parse_number` (watch seconds) accumulated in signed
   `long` with no saturation — signed overflow UB. Pre-fix, extracted verbatim
   from HEAD and compiled with `-fsanitize=undefined`: `runtime error: signed
   integer overflow: 999999999999999999 * 10 cannot be represented`, values
   `200376420520689663` and `2147483648` (casts to INT_MIN in the caller).
   Now saturates at INT_MAX, mirroring init.c's own `parse_number`.
2. `init.c:1134` `var_apfs_format` size check multiplied in u64:
   `dev_blocks * dev_bs < head.blocks * 4096` wraps for head.blocks ≥ 2^52.
   Now `dev_blocks > UINT64_MAX / dev_bs || head.blocks > dev_blocks * dev_bs
   / 4096` (short-circuit order keeps the division safe).
3. `init.c:1151` run check `run[0] + run[1] > head.blocks` wraps in u64
   (run=(2^64−1,10) passed). Now
   `run[0] > head.blocks || run[1] > head.blocks - run[0]`.

Harness `tmp/work/init_overflow_test.py` (kept, compiles the extracted real
`parse_number`): `HARNESS ok`, all saturation vectors pass, old multiplying
forms shown to admit crafted values, new forms refuse; `verdict: ok` EXIT=0.
Rebuild: init/child/stage0/var_store recompiled (xnu-clang, build.sh flags),
unixthread.py converted, `mk-ramdisk-userdata.py` (8388608 B = Boot 4194304 +
small 4194304, OK), `repack-userdata.py` asserted kernel identical, payload
26908488 B sha256 `73375d75…`. Full `boot-test.sh build` EXIT=0 (build11):
candidate `tmp/boot-f6db709e.img` 8863744 B sha256
`f6db709e32fe56969bc4cbb3b647b2a0349edc9230490c44889383a46f2b9d44`, all
`verdict: ok` lines. Regressions fresh: `smemwalk`, `gmuwalk`, `frpcmap`,
`cpufreqmap`, `bootwalk`, `apfsguard` — each `verdict: ok`.

Candidates examined and disproven this cycle (numbers):
- `var_store out_flush(last)` padding into a BUFFER-sized mmap: BUFFER is
  4 MiB, a multiple of BLOCK 4096, so padding from `buffered ≤ BUFFER` stops
  at ≤ BUFFER; index stays inside (var_store.c:541–543, 2207).
- bplist walk (`bplist_open/object/count/drop_old_date`): table bound
  `objects ≤ (len−32−table)/offset_size` keeps every offset-table read
  `< len−32`; `count ≤ 0xffffff` caps key/value walks;
  `values + count*rs ≤ table` checked before any move; delta =
  head−new_head+2·rs cannot underflow — extended encoding is monotonic in
  count, so head ≥ minimal-for-count ≥ new_head for count−1; exponent shift
  `mantissa >> (52−exponent)` runs only when 0 ≤ exponent ≤ 40 (known gate).
- Every getdirentries walk guards `d_reclen == 0` (init.c ×7 sites,
  var_store.c gather_names/ls). A reclen past the remaining bytes ends the
  walk (`at < n` test) without dereferencing past the record; name reads rely
  on the kernel NUL-terminating within the record, same trust as
  `listxattr` name iteration in pack_xattrs.
- `whole_path` (var_store.c:1361): len < 1010 keeps
  `path[13+len] ≤ 1022 < MAX_PATH 1024`; `..` check indexes `relative[i+2]`
  only when `i+2 < len` (short-circuit at `i+2 == len`).
- `mount_cryptex` buffers: at[64] holds the 31-char prefix + OS/App; spec[200]
  holds devpath ≤ 95 + ",c=1"; what[200] worst ≈ 19+99+6+34 < 200 for the two
  real callers. `in_image`/`join` refuse (empty string) past their static
  buffers instead of truncating.
- libmini printf: `digits[24]` holds u64 decimal (20) + sign; width overflow
  needs a format literal with a ≥10-digit width — every caller's formats are
  literals with widths ≤ 8 (grep of init/var_store).
- `usleep` is a documented busy-wait on gettimeofday (`ponytail:` at
  mini.c:164): a passing `--time--` on device proves CNTV/gettimeofday only,
  NOT PPI27 delivery. Runtime timer proof still owed on device.
- mini.h `struct stat` layout is used by every stat read in init/var_store;
  host cannot prove it against the kernel — the pattern-file test on a device
  boot is the proof. Listed, not claimed.

Still unproven (device): all of the above runtime paths, execve EFAULT
numeric errno (init prints it at init.c:539), PPI27 delivery, var_store
save/load round-trip on flash (ufs_write gate), var_apfs format path.

## Wifi area-6 audit: wifi.c full + headers (2026-12-09)

Read in full: `drivers/board/wifi.c` (4230 lines, every range),
`smem.h` (202), `smp2p.h` (51), `glink_queue.h` (122), `qrtr_frame.h`
(62), `mdt.h` (102), `cmd_db.h` (163), `ipc.h` (66), `spmi.h` (285),
`mmio.h` (73); callers of `hakios_wifi_radio_map`/`_msi` in
`drivers/board/lx.c` + `kernel/lx/src/lx_base.c` pool. Shared headers
`kernel.h`/`board.h`/`time.h`/`scm.h` not re-read (audited in their own
areas).

Bugs fixed (hakios local; kernel rebuilt + payload kernel swapped,
non-kernel entries identical asserted):

1. `wifi.c` `hakios_wifi_quiesce` first branch (DSP not started) set
   `leaving` then `radio_space_off()`, whose `put()`/`get()` call
   `hold(true)` → `sleep_ms(pause_ms)` when `wifi_fine=1` — a sleep on
   the panic/loader-return path (interrupts off, one processor;
   `loader_return.c:621` calls quiesce there), contradicting the
   function's own "nothing here sleeps" contract. The second branch
   already set `new_from = ~0u` (no pauses) before its shutdown; the
   first branch now does the same. Narrow window (needs `wifi_fine`,
   a pause, and a radio mapping taken before the DSP starts) but the
   asymmetry was plain.
2. `spmi.h` `hakios_spmi_read` documented count 1..8 but enforced
   nothing: count>8 reads past `data[2]` and writes past the caller's
   buffer; count=0 sends `(count-1)=0xffffffff` in the command. All
   current callers pass literals 1/2/4/8 (enumerated: wifi 2/8,
   buttons 1/2/8, torch 1/2/8, rtc 1/2/4, bt_uart/camera 1), so this
   was latent, fixed anyway like the earlier GPT/cpu-list bounds.
   Now refuses count==0 or >8 before any bus write.

Harness `tmp/work/wifi_audit_test.py` (kept): compiles the extracted
real `hakios_spmi_read/problem/wait` with stub rd/wr — new code
`HARNESS ok` (0 and 9 refused with zero bus writes and buffer
untouched; 1..8 served with correct bytes); pre-fix HEAD code under
ASan: count=9 → `AddressSanitizer` abort (exit 1). Quiesce shape
checks: `hold()` condition verbatim present, quiesce sets
`new_from = ~0u` twice, first before the first `radio_space_off()`;
`step >= ~0u` is false for every real step (≤16). `verdict: ok` EXIT=0.

Rebuild: kernel 18421856 B sha256 `99b9b1c7…` (was `aafa1e2e…`),
swapped into payload (26908488 B sha256 `6eb540e0…`, non-kernel
entries byte-identical asserted; init/ramdisk from Area 5 kept).
Full `boot-test.sh build` EXIT=0 (build12): candidate
`tmp/boot-66759fa3.img` 8863744 B sha256
`66759fa3dcc1cdaff4b95ee348292305d9c98e7b57777c259ade926f0f5c569c`,
all six `verdict: ok` lines. Regressions fresh, each `verdict: ok`:
`smemwalk`, `gmuwalk`, `frpcmap`, `cpufreqmap`, `bootwalk`,
`apfsguard`, `fw`, `map` (65 XBL vs 69 map descriptors, `--dtb
tmp/live.dts`), `dts` (checked 13 own nodes, 342 live units).

Candidates examined and disproven (numbers):
- snprintf accumulations: `show_words` guard `at < 320-40` vs worst
  append ~32 chars; `show_partition` 12×" %u (%u)" worst 12×25=300
  <320; `show_rpmh_resource` levels guard `at<152` can leave
  `at`≤162>160 after one append but the loop rechecks and exits —
  snprintf itself never writes past 160, `at` unused after;
  `step_rails` flushes at >240, remaining ≥80 vs ≤9-char appends.
- `glink_pump` INTENT walk: `glink_message_length` is u64 (2^29
  intents = 2^32 bytes, no wrap) and `whole > theirs_size-8` breaks
  the link before any peek; peeks wrap modulo queue size inside the
  mapping. DATA: `fill ≤ intent.size` invariant (check
  `words[0] > size-fill` before increment); packet alloc
  `sizeof+fill ≤ 65544`.
- `glink_put`/`glink_send` length wraps: only callers are
  `glink_say` (8+≤16) and `qrtr_out_packet` (≤8192+32, checked
  before use); `padded` cannot wrap on any reachable input.
- `step_image`/`step_header` copies: `mdt_within` bounds every
  segment inside WPSS memory before `at`/`memory_size` are stored;
  header ≤ PAGE_SIZE enforced by `mdt_segment_count(largest=
  PAGE_SIZE)`; `mdt_apart` uses u64 sums.
- `radio_map` address arithmetic: rounding cannot exceed
  0x10000000 (the cap is a page multiple); `next` invariant
  `next ≤ 0x10000000` maintained by the subtraction-form check, so
  `SIZE - next` never underflows. Unlocked `next` bump: only
  callers are the one-time pool (`lx_base.c:877`, init-guarded) and
  the once-only MSI page — no concurrent caller exists to race.
  Table capacity: 44 MB pool + MSI = 25 of 32 tables (root + 1 L2 +
  23 L3); exhaustion fails closed in `radio_enter`.
- `hakios_wifi_network`: ssid buffer is 32 B (`sta.h:27`), lengths
  >buffer zero it and the ==0 / <8 checks refuse; buffer sizes come
  from the caller's `*name_length`/`*passphrase_length`.
- `hakios_wifi_radio_address`: third hex digit, empty byte, 7th
  byte, non-hex all set `good=false`; `bytes[]` read only under
  `count==6` short-circuit after all six stored.
- `smem.h` walks: bottom advance ≥16 B/entry and u64-bounded by
  `free_uncached`; top walk `step_back` underflow lands `at ≥ size`,
  loop never entered; both progress or break (Area "smemwalk"
  harness covers the allocator side).
- `cmd_db_data` slave index: no bounds check in the header, but
  every caller passes a slave from `hakios_cmd_db_find` (0..7) or a
  bounded loop (`ddr.c` s<8, wifi s<8) — unreachable, not fixed.
- `spmi.h` channel tables: v5 core map 0x1100 holds exactly 512
  entries at 0x900 (2304+2044=4348<4352); v7 0x2000+4·512=0x2800
  exact, guarded `before+channels ≤ 512`; v8 channels ≤8192 =
  table size. `hakios_spmi_map` returns false on any unknown
  version before drivers index anything.
- `qrtr_frame`: size check is subtraction-form (`size > length-at`
  after `at > length`), no wrap; v2 `*at = 16+data[3] ≤ 271` then
  same check. `qmp_box_usable`: subtraction form, box aligned ≥0x3c.
- `link_stop` frees packets after a 6 s wait for the link thread;
  a thread still in a callback owns its dequeued packet (not in the
  list), and `glink_pump` exits at once with `up=false` — the free
  list cannot contain a packet the thread holds. Noted, not fixed:
  `qrtr_servers` reads in `step_qrtr` telemetry are unlocked while
  the link thread writes (plain u32s, display only).

Still unproven (device): all runtime wifi paths (steps 1–16, GLINK/
QRTR exchange, ath11k handoff, SMMU context programming accepted by
the hypervisor), the quiesce path under a real panic, and every
holder of the comments' October device results.

## Camera area-6 audit: camera.c full (2026-12-09)

Read in full: `drivers/board/camera.c` (4444 lines, every range).
Headers it includes read in their own areas or this cycle (`spmi.h`,
`cmd_db.h`, `mmio.h`, `time.h`); `tlmm.h`/`i2c_gpio.h` macros in their
driver areas.

Bugs fixed (hakios local; kernel rebuilt + payload kernel swapped,
non-kernel entries identical asserted):

1. `ctab_load` refused a missing/short header and modes outside 1..16
   but never checked the modes array against the file size: a tab
   claiming 16 modes in a file holding 15 was accepted, and the mode
   dump (and later capture setup) read up to 728 bytes past the file
   end (48 B/mode, head 40 B). Now refuses
   `ctab_size < sizeof(head) + modes * sizeof(mode)`; the product is
   only reached with modes in 1..16 (short-circuit order).
2. `frames_alloc` computed `frame_bytes = stride * height` in u32 from
   file-controlled mode numbers (cam=4 takes any mode in the tab, no
   pixel cap — the darwin path's 13 MP cap does not apply): at
   0x40000000 x 4 the product wraps to 0, a 4 KiB allocation succeeds,
   and the code then reads/flushes past it (`frames + CAM_HEADER_BYTES
   + 256`, `p[0..9]`). Now computes in u64 and refuses a product past
   0xffffffff (the header's frame_bytes is u32 anyway).
3. `smmu_up` wrote `second[t]` for t < thirds with no cap: the table
   has 512 entries (FRAME_ADDRESSES 0x40000000 is L1 index 0), so
   thirds > 512 (frames past 1 GiB) wrote past the allocated page
   tables. Unreachable while allocations of that size fail first,
   fixed anyway. Now refuses thirds > 512 before allocating.

Harness `tmp/work/camera_audit_test.py` (kept): compiles guard
expressions extracted verbatim from the patched source and the pre-fix
`b79bcc56` source — honest tabs/frames accepted (2 modes honest, 16
honest, 15000x9000, thirds==512 exactly); pre-fix accepts 16 modes in a
15-mode file and 1 mode in a head-only file, fixed refuses both;
modes=0, modes=0xffffffff, modes=17, NULL tab, bad magic all refuse;
0x40000000x4 wraps to 0 pre-fix and refuses fixed; 1 GiB+1 page
(thirds 513) and 8 GiB refuse. `verdict: ok` EXIT=0. (The wifi harness
now pins its pre-fix spmi.h to `81b08f93` since HEAD moved; re-run
`verdict: ok`.)

Rebuild: kernel 18421856 B sha256 `4161294b…` (was `99b9b1c7…`),
swapped into payload (26908488 B sha256 `acf639a7…`, non-kernel
entries byte-identical asserted). Full `boot-test.sh build` EXIT=0
(build13): candidate `tmp/boot-57a01b1e.img` 8863744 B sha256
`57a01b1eadba8e0c17997a28c38b18cecfd474213440022c5936e4399ebccdbe`,
six `verdict: ok` lines. Regressions fresh, each `verdict: ok`:
`smemwalk`, `gmuwalk`, `frpcmap`, `cpufreqmap`, `bootwalk`,
`apfsguard`, `fw`, `map` (65 vs 69, `--dtb tmp/live.dts`), `dts`
(13 own nodes, 342 live units), `wifi_audit_test`, `camera_audit_test`.

Candidates examined and disproven (numbers):
- `ctab_block`/`ctab_load` power walks: block header needs
  `at+12 <= end` before the count at at+8 is read; entries returned
  only when the whole block fits (`at+12+n*12 <= end`, 64-bit product
  via sizeof promotion, n ≤ 2^32-1 advances ≤2^35 with no pointer
  wrap at ramdisk addresses); consumed entries always validated.
- `smia_look` snprintf accumulation: 11 registers, worst append
  11 chars => at ≤121 < 256, never truncates, size argument never
  underflows. `show_rail` guard leaves ≥8, append ≤6 (u16 level);
  `show_csiphy` guard leaves ≥6, append 3.
- `select_sensor` index: callers pass loop indices < sensor_count
  (:4320) or the board's test/darwin sensor; `tools/boards.py:1166`
  emits those as `names.index(...)` over the validated sensor list
  (:547), in-range by construction.
- `keep_picture`: `c*c->b <= 2*bytes` checked in u64, `want` bounded
  by the 64 MB keep piece before the uiomove, `(int)` cast safe.
- `darwin_line_ns` divisor: fps_milli and frame_length > 0 checked
  (:4155) before the division (:4159). `pll0_output_khz` divisors
  guarded (odd field?field:1, even field+1).
- `exposure`/`exposure_limits` u32 wraps (frame_length near 2^32):
  values are masked to 16 bits at the sensor writes; no memory access
  depends on them. Hardware-truth values from our own generated tabs.
- `raw10 stride` wrap at the macro: a wrapped stride only undersizes
  the SMMU mapping (now refused at the product in frames_alloc for
  cam=3/4; darwin sizes are under the 13 MP cap); IFE writes fault in
  the SMMU, never corrupt kernel memory. CPU-side reads past the
  allocation were the reachable fault fixed in (2).
- `camdev_read` ring lifetime: `darwin_readers` counted under
  darwin_lock with the copy done lock-free; ring_free waits for
  readers on msleep. `place_started` never hands a READING place on.

Still unproven (device): every runtime camera path (cam=1..5, PM8008i
bus behavior, sensor tables against real chips, CSIPHY/CSID/IFE
programming, frame contents), and the October session results the
comments cite.

## Adreno area-6 audit: adreno.c full (build14)

Read in full fresh: `drivers/board/adreno.c` (4613 lines pre-fix, all
ranges), `adreno_profile.h` (71), vendor tree
`/home/signalss/work/src17/kernel/vendor/qcom/opensource/graphics-kernel/`
(adreno_hfi.h, adreno_a6xx_hfi.c, adreno_a6xx_gmu.c) for HFI layout,
`tools/boards.py` gpu validation, BoardGPU.cpp submit/alloc callers.

Bugs fixed (hakios local; kernel rebuilt + payload kernel swapped,
non-kernel entries identical asserted):

1. GMU HFI block was one page (`block_new(..., PAGE_SIZE)` at old :1753)
   but the layout needs the descriptor table (840 B, data at +848) plus
   3 queues of 4096 B = 13136 bytes (vendor HFIMEM_SIZE = table + 16 +
   3*HFI_QUEUE_SIZE = 12928). Queue 0 data already overran the page;
   queues 1/2 sat entirely outside both the SMMU mapping (GMU could not
   write answers) and the CPU wcomb mapping (`block_uncached`).
   Vendor: adreno_hfi.h:12,419-421, adreno_a6xx_hfi.c:20-21
   (HFIMEM_SIZE). Our own workbench test allocates
   `HFI_QUEUE_AT(HFI_QUEUES)` = 13136 — the kernel allocation was the
   odd one out. Now `GMU_HFI_SIZE 0x4000` at 0x60006000, abutting the
   log block end (0x60002000+0x4000) exactly. `block_uncached` already
   refuses non-contiguous pages, so a scattered 16K allocation fails
   safe (step 15 stops) instead of mapping wrong pages.
2. `gmu_data` bounds `diff < size - 3` underflowed at size 0 (a firmware
   NEEDS block with value 0 rounds to size 0): every address past it
   "matched" and `memory + diff` was read wild. Now u64 form
   `(uint64_t)diff + 3 < size`; identical answers for size >= 4096.

Harness `tmp/work/adreno_audit_test.py` (kept): layout arithmetic
(840 -> 848 -> 13136 <= 0x4000; abuts log end), compiled extracted
gmu_data conditions old vs new (size-0: old matches, new refuses;
4K: identical accept/refuse at last word, one-past, below-block),
display_probe vectors. `verdict: ok` EXIT=0. Existing host test
`workbench/adreno_driver_test.c` compiled host-only with run.sh's own
setup (full run.sh NOT run: qemu-aarch64 is installed, QEMU forbidden):
all 12 scenarios ok under ASan/UBSan (quiesce_second_stream,
map_fails_between_levels, unmap_makes_no_tables,
stale_stop_measures_ahb, stale_stop_without_ahb, stop_after_cx,
stop_as_asked_keeps_cx, stop_with_cx_not_ours, short_answer,
error_text, zap_header_short, display_probe_bounded).

Rebuild: kernel 18421856 B sha256 `7525f421…` (was `4161294b…`),
payload 26908488 B sha256 `0a33a9e2…` (non-kernel identical asserted).
Full `boot-test.sh build` EXIT=0 (build14): candidate
`tmp/boot-73d719b0.img` 8863744 B sha256
`73d719b0b5ccf5552deacca1288ac95fd228a5b42531cdf06b6f8e3416395011`,
six `verdict: ok`. Regressions fresh each `verdict: ok`: smemwalk,
gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, fw, map, dts,
wifi/camera/adreno/init harnesses, syscall_check.

Candidates examined and disproven (numbers):
- `zap_header`: `52+32*segments+(uint64_t)hashes != size` is u64
  (cast on hashes promotes the sum), segments <= 65535; memcpy bounded
  by `size <= PAGE_SIZE` checked first. The diagnostic
  `size - (52+32*segments)` can print a huge number for segments > 126
  but the equality check still refuses; no memory effect.
- `block_new` u32 round `(size+4095) & ~4095u`: callers bounded —
  GMU needs value <= 0x100000 refused above (:1746), sqe size <=
  0x40000 checked (:2591), target 4352*2400 = 10444800, constants.
  Partial-failure leak only (step aborts), no corruption.
- `space_new_table`: one table per allocated page (spare_left init 1);
  `space_map` L2 cache keyed by entry pointer stays valid because L2
  entries are never cleared and tables never freed in a space.
- `step_core_power` speeds: profile speed_count 2..6 into speeds[6]
  (adreno_profile.h:43-44,63-68); default_speed 1..len(speeds)
  enforced by tools/boards.py:815; gpu[2..3] prints read static zero
  when fewer levels. `adreno_speed` arg guarded `< gpu_levels`.
- `hfi_send` word counts are caller constants (perf 68, bw 160,
  vote 4, start 1, slumber 3) all < 1024-word queues; `hfi_receive`
  caps at 256 messages, guards message[8], breaks on words==0.
  `gmu_post_mortem` log loop: `i+4 <= 1024` events bounds words
  4i..4i+15 < 4096.
- `hakios_gpu_address` refuses 0 and > UINT64_MAX-2*granule before
  span (:3534); `hakios_gpu_address_free` callers (BoardGPU.cpp
  :916/:949/:1126/:1155) pass stored sizes of successful allocations;
  overlap double-free refused before counters move (:3566-3570).
  `hakios_gpu_unmap` sizes come from the same stored buffers.
  `hakios_gpu_submit` refuses count > RING_WORDS/4 (:3803) before
  `26+4*count`; BoardGPU caps each IB at GPU_IB_WORDS_MOST (:1828).
- `display_probe` gone/rate: first term u64 promotes the whole
  expression; frame-boundary wrap vector (frames 10->11, lines
  2400->10, per_frame 2432) = 42 elapsed lines both signed and
  unsigned forms. No fix (an earlier draft changed it; reverted).
- `smmu_layout` product bounded (pages<=256, page<=0x10000, product
  checked against smmu.size before contexts are computed from it);
  `space_on` root from tables[0] only called after blocks made a root.
- `show_rpmh_resource` snprintf: u16 levels, guard leaves >= 8.

Still unproven (device): all runtime GPU paths, contiguity of the new
16K HFI allocation (`block_uncached` refuses if scattered — then step
15 stops and software renders; device boot will show), and whether
October's in-code success claims for steps 17-22 reproduce — with the
old 1-page HFI block they could not have passed through queue 1 as
laid out; the phone has the answer.

## MPSS/QMI/NAS area-6 audit (2026-12-09)

Files read in full fresh: `drivers/board/mpss.c` (7030 lines, all ranges;
hot functions re-read for verdicts: `ipa_firmware_load`,
`qrtr_input`, `rmtfs_receive`, `tftp_*`, `servreg_*`, `ipa_host_receive`,
`ipa_client_receive`, `ipa_init_driver`, `glink_pump`, `glink_send`,
`glink_say`, `qrtr_out_packet`, `qmi_tlv`, `step_firmware`, UIM/DMS/NAS/WDS
receive handlers), `drivers/board/qmi.c` (1119, full),
`drivers/board/nas.c` (197, full). No strcpy/strcat/sprintf anywhere in
the three files. 22 memcpy sites inventoried and verdicted individually.

Bug fixed (1): `ipa_firmware_load` IRAM readback (`mpss.c:2397`) copied
4 bytes at `at < n` with `n = min(file_size, 256)` unrounded: when
`file_size % 4 != 0` the last `memcpy(&file, segment_file[i] + at, 4)`
read up to 3 bytes past the segment file's buffer (sized exactly
`file_size`, `root_file` checked at :2336). Reachable only for an IRAM
segment (`vaddr` in `0x1e00000..0x1f00000`, `file_size >= 16`) whose size
is not a multiple of 4. On-disk IPA fw sample (S931B `ipa_fws.b00..b04`:
212/18456/128/1000/3992, all %4==0) does not trigger it; A71's own
`yupik_ipa_fws.*` was on the phone's `/fw`, not on host disk — found by
whole-disk search, absent. Fixed anyway (same class as prior latent
fixes): `n` now `(min(file_size,256)) & ~3u`; `file_size >= 16` checked,
so `n >= 16` still. The `rd()` side was already safe: offset
`(vaddr & 0xfff) + at` max `0xfff + 252 + 3 = 0x10FE < 0x8000` block.

Harness `tmp/work/mpss_audit_test.py` (kept): pre-fix line extracted from
git HEAD `e3314a12`, fixed line from tree; compiled old/new loop forms
under ASan/UBSan on exact-size heap buffers — new form clean for sizes
16,17,18,19,20,21,100,101,255,256,257,600; old form
`heap-buffer-overflow` at size 17. `HARNESS ok`, `verdict: ok` EXIT=0.
Host tests (run.sh's own setup, host-only compile, full run.sh NOT run;
qemu-aarch64 present, QEMU forbidden): `workbench/qmi/run.sh` — `66
checks, 0 failed` EXIT=0; `mpss_driver_test` scenarios qrtr_hello_again,
intent_told_again, data_too_long, ipa_late_answer, rmtfs_no_pieces all
ok under ASan/UBSan; `nas_test` scenarios plain_name, escape_in_name,
utf8_and_zero, long_name all ok.

Rebuild: kernel 18421856 B sha256
`d3a1c0cef4c89c828713e9dc8f76244e3fc1372026a545c904fd209b6df048ab`,
payload 26908488 B sha256 `983348cecafadda8cf2788421230d9d10c75c4debe034df624718c6b8eaf899a`
(non-kernel entries identical asserted; backup
`tmp/work/a71.payload.bak-area6mpss` kept). Full `boot-test.sh build`
EXIT=0 (build15): candidate `tmp/boot-b3926c9e.img` 8863744 B sha256
`b3926c9e097a689c6c2adf97a52d54dbde463a45082a46f12e44d2cdba14ab48`
(supersedes build14 `boot-73d719b0.img`, deleted), six `verdict: ok`.
Regressions fresh each `verdict: ok`: smemwalk, gmuwalk, frpcmap,
cpufreqmap, bootwalk, apfsguard, map (`65` xbl / `69` map descriptors),
dts (`checked 13 own nodes, 342 live units`), wifi/camera/adreno/init
harnesses, `SYSCHECK ok` (54 numbers, 0 mismatches).

Candidates examined and disproven (numbers):
- `qrtr_input` v2: `at = 16 + data[3]` <= 271; `(uint64_t)at +
  header.size > length` checked at :3515 before any `data + at` use;
  v1 bounded by `length >= sizeof(header)`. Control copy is
  `min(header.size, sizeof(control))` into a zeroed struct.
- `qmi_tlv` (:3974): loop guard `at + 3 <= length` before `m[at+1..2]`;
  `at + 3 + n > length` refuses (size_t, no wrap); value ptr in-range.
  Ignores the header's own length field but walks only the datagram
  `qrtr_input` already bounded.
- `rmtfs_receive` RW_IOVEC: `entries_size < 1` short-circuits before
  `entries[0]`; `entries_size == 1 + 12*count` checked before the piece
  loop; last `le32` ends at `12*count + 1 <= entries_size`; sector/
  physical/bytes checks are u64 (`bytes` <= 2^41) with the
  `physical >= pa` half evaluated first. OPEN's `memcmp` gated by
  `size == strlen(path)` first. Answer buffer: max 7+7+11=25 <= 64.
- `tftp_send_window`: offset in u64, `n <= blksize` (clamped 8..8000 at
  request parse), rsize clamp in u64 before narrowing; packet alloc
  `blksize + 4`. Write path refuses `written_size + n > TFTP_WRITE_MAX`
  before memcpy; `expected` u32 vs wire u16 block cannot wrap before
  the 1 MiB cap refuses (65535 blocks * 512 >> 1 MiB).
- TFTP OACK snprintf chain: worst-case writes bounded by clamped
  values (blksize <= 8000: 4 digits; wsize <= 4; rsize/seek u32: 10
  digits; size u64: 20) total <= 96 B < `oack[160]`; no truncation, so
  the return-value advance cannot run past the buffer.
- `servreg_receive`: entry writes gated by `at + 64 < sizeof(answer)`
  (512); one entry max 47+1+4+1+4 = 57 < 64. `jsn_string` loop in
  `servreg_load` always advances (search restarts past the found key).
- `ipa_host_receive` filter rules: `size == 1 + count*173` and
  `count <= 64` checked; id memcpy ends at `count*173 <= size`; answer
  max 274 B equals the buffer exactly. `ipa_init_driver` packet[200]:
  tallied worst case 158 B.
- `glink_pump`: whole-length in u64, refused past `theirs_size - 8`;
  `waiting < length` before handling; OPEN name peek
  `min(param2, 31)` into zeroed `name[33]`; INTENT peeks covered by
  `whole`; DATA intent index `param2-1` (0 wraps to 0xffffffff,
  refused); `words[0] > intent.size - fill` safe since `fill <= size`
  invariant (fill only grows after that check, resets on drop/done).
- `glink_say` pending copy gated `more_length <= sizeof(more)`;
  `qrtr_out_packet` refuses `length > HAKIOS_QRTR_MAX` before the
  padded alloc; `step_firmware` refuses `size > PAGE_SIZE` (:1249)
  before the page copy at :1561; UIM card-status loops guarded
  `at + 6 <= size` / `at + 7 <= size`, AID copy gated `aid <= 32` into
  `ready_aid[33]`; DMS TLV walks guarded `at + 3 <= length` (result
  reads) and `at + 3 + size > length` break (mode reads); WDS APN copy
  `n <= 63` into a 114 B request at offset <= 77.
- `qmi.c`: put/get_number bounded by reader/writer ends; decode string
  refuses `value >= elem_len` before `to[value] = 0`; decode_counted
  refuses `value > elem_len` before storing count; `qmi_receive`
  length check short-circuits before `header[5..6]` deref at
  `length < 7`; txn id walk terminates via the `id == last_id` return
  (ids 0..65534). `nas.c`: every TLV read gated by `size >= needed`
  and `5 + value[4] <= size`; operator-name copy capped at
  `sizeof-1` and NUL-terminated inside the struct.

Still unproven (device): all modem runtime paths (MPSS start, GLINK/
QRTR conversations, rmtfs/tftp serving against the real modem, IPA
firmware load + IRAM readback against the phone's actual
`yupik_ipa_fws.*` sizes).

## ADSP area-6 audit (2026-12-09)

Files read in full fresh: `drivers/board/adsp.c` (3395 lines) plus the
shared headers its safety depends on (`mdt.h`, `glink_queue.h`,
`qrtr_frame.h`, `cmd_db.h`, `ipc.h`, `smp2p.h`, `plug_watch_core.h`)
and the APR/FastRPC callers (`sound.c`, `mic.c`, `fastrpc.c` call
sites). No strcpy/strcat/sprintf anywhere in adsp.c (0 hits); 35
memcpy/strlcpy/snprintf sites inventoried. Note the A71 board.dts
`adsp { }` block is commented out (reserved memory `0x97f00000` +
`0x02800000` named in the comment), so `hakios_adsp_init` returns
before touching hardware on this board today; the fixes below are
the same latent class as prior cycles and apply where adsp is on.

Bug fixed (1): `apr_input` (`adsp.c:2573`) stored at most
`sizeof(apr_answer.words)` (256 B) of payload but set
`apr_answer.length = payload` uncapped. GLINK APR intents reach
`0x2000`, so a long answer packet made `answer->length` (copied out
by `hakios_adsp_apr`) claim up to ~8 KB inside a 256 B `words[64]`;
any caller copying `length` bytes out of `words` over-reads the
struct. The events path in the same function already capped its
length. Now `length` is capped at the stored bytes; the copy above
it already was. Existing callers read only `words[0..1]` and print
`length` (`sound.c`/`mic.c` `command()`), and `step_apr`'s loop
already bounds `i < 64`, so behavior is unchanged there.

Harness `tmp/work/adsp_audit_test.py` (kept): pre-fix line from git
`19eee6dd`, fixed line from tree; ASan/UBSan caller-copy simulation
on a 300 B payload — fixed length (256) copies clean, pre-fix length
(300) heap-buffer-overflows the 256 B destination.
`HARNESS ok`, `verdict: ok` EXIT=0. Host test (run.sh's own setup,
host-only compile, full run.sh NOT run; QEMU forbidden):
`adsp_driver_test` scenarios intent_answer_own_channel,
intent_told_again, dsp_gives_up, dsp_text_filtered, qrtr_hello_again
all ok under ASan/UBSan.

Rebuild: kernel 18421856 B sha256
`6f5441f58aad2aba01bf1a1cce846f2f96c2906ae4a139e8698c960a62a6dc1c`,
payload 26908488 B sha256
`9df7e2c69f41ed536bf806738abcf7959f39ca3ef8b62ded60a0655b28abddd2`
(non-kernel entries identical asserted; backup
`tmp/work/a71.payload.bak-area6adsp` kept). Full `boot-test.sh build`
EXIT=0 (build16): candidate `tmp/boot-2f40892b.img` 8863744 B sha256
`2f40892bcc653d15dce2c75e7b3311301fb9acfe0afee95e142533bed0eb1f92`
(supersedes build15 `boot-b3926c9e.img`, deleted), six `verdict: ok`,
keys/glue `all checks passed`, fw `listed: 78, disabled: 2`.
Regressions fresh each `verdict: ok`: smemwalk, gmuwalk, frpcmap,
cpufreqmap, bootwalk, apfsguard, map (`65` xbl / `69` map
descriptors), dts (`checked 13 own nodes, 342 live units`),
wifi/camera/adreno/init/mpss/adsp harnesses, `SYSCHECK ok` (54
numbers, 0 mismatches).

Candidates examined and disproven (numbers):
- `mdt_segment_count(header, size, 48, PAGE_SIZE)` refuses
  `size > PAGE_SIZE` and `count > 48` (`mdt.h`), so the
  `step_header` page copy fits and `image.segment[48]` indices stay
  0..47; `mdt_within` (u64) requires `file_size <= memory_size` and
  the segment wholly inside the reserved memory, which also bounds
  `highest` (no u32 wrap) and `cleared` in `step_image`.
- `step_image` refuses a segment whose `at` or `memory_size` is not
  a multiple of 8 before writing; `segment_word` copies at most
  `file_size` bytes per 8-byte step.
- `show_partition` line build: 12 entries × max 24 chars
  (`" %u (%u)"`, two u32s) = 288 < `line[320]`, no truncation, so the
  `at` advance cannot pass the buffer. `show_words` is guarded by
  `at < sizeof(line) - 40` against ~29-char worst-case appends.
  `rail_position` text: name literals are 7 chars, address ≤10 hex
  digits, 16 levels × `" 65535"` (6) = 127 < 160.
- `root_file` refuses `va_data_size > ADSP_MEMORY_SIZE` before the
  `(int)` cast in `vn_rdwr`; this board's reserved size is
  `0x02800000` (40 MB), far under INT_MAX.
- `glink_pump`: `whole` is u64 and refused past `theirs_size - 8`
  before `waiting < length`; OPEN name peek is `min(param2, 31)`
  into a zeroed `name[33]`; INTENT peek offsets stay inside the
  bounded message; DATA `intent = param2 - 1` wraps to `0xffffffff`
  at `param2 == 0` and is refused by `intent >= our_intent_count`;
  `words[0] > intent.size - fill` is safe since `fill <= size` is
  invariant (fill grows only past that check, resets on drop/done).
- `glink_queue_put`/`peek` index `(head % size + i) % size`: every
  read/write stays inside the queue allocation whatever the DSP
  advertises; `glink_send`'s u32 length sum can wrap only toward a
  `padded` the queue arithmetic keeps in bounds, and APR (≤256 B)
  and QRTR (≤8192 B) callers cap length before it.
- `qrtr_frame` (shared header) guarantees `at <= length` and
  `header.size <= length - at` before `qrtr_input` reads
  `data + at` or passes `header.size` to a port's receive callback;
  `qrtr_out_packet` refuses `length > 8192` before allocating.
- `mailbox_send` writes only after `qmp_box_usable` (no wrapping
  add: `box <= block && size <= block - box`) and a zero length
  word; `our_item_make`'s entry walk breaks on the u64 sum past
  `free_uncached`, entries advancing ≥16 B.
- `battmgr_input` copies `min(length, sizeof(m))` into a zeroed
  message, so the short-message word reads are zeros, and
  `battmgr_get` refuses answers shorter than the full message;
  `battmgr_charge_uah` divides by a divisor that init sets only
  when nonzero (default 1).
- `step_queues` peek/name reads are bounded by `head < theirs_size`
  and the 32-byte name cap, and `printable` NUL-terminates in
  place; at most 8 shown iterations whatever `param2` says.

Still unproven (device): the whole ADSP path on hardware (firmware
load/start, SMP2P/GLINK/QRTR/APR conversations, battmgr rounds) —
and on A71 it is not even enabled until the board.dts `adsp { }`
block is uncommented with the phone's firmware in place.

## FastRPC + SSC area-6 audit (2026-12-09)

Files read in full fresh: `drivers/board/fastrpc.c` (1182 lines),
`drivers/board/ssc.c` (1088 lines), plus the call chains into them
(`adsp.c:3005` packet dispatch, `adsp.c:3321-3322` dsp_up calls,
`backlight.c:639` `hakios_als_report`, `include/board/motion.h`:
7 sensors, ring 32). Entry is gated on boot-arg `sensors=1` with
adsp up, same dead-on-A71-today status as adsp.

Bugs fixed in fastrpc.c (4):
1. `apps_mem` rounded the DSP's u64 length up before the pool check
   (`(length + 4095) & ~4095ull`): a length near 2^64 wraps the
   rounding to a small value and passes `pool_used + length`. Length
   now clamped to `POOL_PAGES * 4096 + 1` before rounding (still
   refused by the pool check, honest lengths unchanged).
2. `unpack` checked `at + n > length` in u32: a buffer length near
   2^32 wraps the sum. Now `at > length || n > length - at`.
3. `is_dir` compared manifest lines with `strncmp(line, dir, n)`
   unbounded by the bytes left in the exact-size manifest buffer —
   a last line without newline over-reads the allocation. Now the
   line length (to newline or buffer end) must be ≥ n first.
4. `readdir`'s skip loop compared the next line with
   `strncmp(next, line, slash-line+1)` unbounded by bytes left; a
   tail shorter than that prefix over-reads. Now the remaining
   bytes must cover the prefix first.

Bugs fixed in ssc.c (2):
5. `milli()` right-shifted by `-shift` up to 149 for tiny floats
   (exponent field 1): shift ≥ width is UB, and the arm64 masked
   shift returned garbage thousandths (1e-38 read back as 4.0).
   `mantissa * 1000 < 2^34`, so shift ≤ −34 now returns 0.
6. `lookup_event` ignored `pr_id`'s result: a malformed id message
   (missing low or high) marked the sensor found with id 0,0. The
   found assignment and id log now gate on `pr_id` success
   (`id_ok`), matching `report()`'s existing `have_id` handling.

Harnesses (kept in `tmp/work/`): `fastrpc_audit_test.py` — ASan/UBSan
old-vs-new forms: wrap vectors accepted by old forms, refused by
fixed, honest vectors identical; `is_dir` old form heap-over-reads
an exact-size manifest tail. `ssc_audit_test.py` — compiled
old `milli` trips UBSan `shift exponent ... too large`; fixed form
matches a long-double reference on all vectors plus a sweep of all
256 exponent fields × mantissas × signs. Both `HARNESS ok`,
`verdict: ok` EXIT=0.

Rebuild: build17 (fastrpc only, kernel sha256
`975c3f555a4be7ffe3f6859aaa5a3b6835b5b51899c13996c56952bf8093ce09`,
boot sha256 `c2a75d864c20e11e17ad28f9a4df979149d654f13409f02bfb4310cc1195535e`,
EXIT=0, six `verdict: ok`) was superseded same cycle by build18
after the ssc fixes were confirmed: kernel 18421856 B sha256
`b7629863a94b2b157fd10b6b5ee3e4e5848f5e01285e60a591ac485f9d3bc7fb`,
payload 26908488 B sha256
`dfe5948d72dc8b749f0c5e9fe7856fb8421bf3d7bd79f895a8ecfe000f153097`
(non-kernel entries identical asserted; backups
`tmp/work/a71.payload.bak-area6frpc` and `.bak-area6frpcssc` kept).
Full `boot-test.sh build` EXIT=0: candidate `tmp/boot-32871d1b.img`
8863744 B sha256
`32871d1bc1c6ff0f0b3b86405066471d5ef046fc1f527256dc02ea5b78231c73`
(supersedes build16 `boot-2f40892b.img`, deleted), six
`verdict: ok`, keys/glue `all checks passed`, fw `listed: 78,
disabled: 2`. Regressions fresh each `verdict: ok`: smemwalk,
gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, map (`65` xbl /
`69` map descriptors), dts (`checked 13 own nodes, 342 live
units`), wifi/camera/adreno/init/mpss/adsp/fastrpc/ssc harnesses,
`SYSCHECK ok`, `darwin_gpt_test` ok (runs with `HAKIOS_BOARD=a71`).

Candidates examined and disproven (numbers):
- `hakios_fastrpc_input` reads 8+4 B after a `length < 12` refuse;
  packets come from the adsp pump with intent-capped lengths
  (fastrpcglink intents {0x40×16, 0x200×2} at `adsp.c:1639` → max
  512 B), so `unpack`'s align step (`at` ≤ 512) cannot wrap either.
- `frpc_call`: `n` from SCALARS masks ≤ 62, meta math is size_t;
  `MAX_ARGS=8` check precedes any pool write; per-arg
  `at + length > CALL_BYTES` (512 KiB) refuses before memcpy, `at`
  stays ≤ CALL_BYTES so the u64 page-range math cannot wrap
  (addresses are `0x3_40000000`-based). Copy-back uses the checked
  offset (`off ≤ CALL_BYTES && length ≤ CALL_BYTES − off`).
- `word()` callers are all literals 0/4/8 (`at + 4` cannot wrap);
  `string_arg` refuses `length > room` and requires a trailing NUL
  inside the copied bytes, so every `char` buffer is terminated.
- `apps_std` fread: `at ≥ size` → n=0; otherwise n = min(size,
  size−at) in u64 with `out_length[1] ≥ size` required first.
  fseek `at` grows only via int32 offsets (SEEK_END/SET bounded by
  the fw file size + 2 GiB; SEEK_CUR accumulation needs ~2^32 DSP
  round trips to approach int64 overflow — refused by `to < 0`
  long before any write, and fread refuses `at ≥ size`).
- `pack`: `at + 4 + 8 + out_length[i] > room` with out_length ≤
  64 KiB (gated in `out_sizes`) and room 68 KiB — no u32 wrap, and
  the ≤7 B alignment pad fits the 12 B headroom. `out_sizes`
  returns true for count=0 only, so handlers are never reached
  with mismatched buffer counts; handlers re-check
  `out_length` before every write (8/96/264/16).
- `readdir`: `strncmp(line, path, n)` runs only when the line is
  longer than n (bytes exist); name copy is `k < 256` into a
  256 B buffer, written at `out+4` into a checked 264 B output;
  `at = size + 1` past the last line is caught by the
  `at ≥ manifest_size` eof check next round (no deref).
- SMMU setup: `root[1]`, `second[0..1]`, `third[0..511]` indices
  are constants under the masks; tables alloc `(2+2)·4096` covers
  exactly root+second+thirds; `used[s2cr & 0xff]` ≤ 255.
- SSC protobuf reader: `pr_varint` checks `at < end` per byte,
  max shift 63; `pr_field` checks `(end − at) < bytes` and
  `value > end − at` without addition; `ssc_receive` checks
  `at + 3 + size > end` in size_t before any value read, and
  `report` is reached only with `n + 2 ≤ size`.
- `ssc_request` frame: `preq.length ≤ 192` (overflow-checked before
  use), frame needs 7 + 5 + 192 + 4 = 208 ≤ 224.
- `say_raw`: 48 bytes × `"%02x "` (3) = 144 + NUL = 145 =
  `sizeof(hex)` exactly; snprintf return cannot overrun `n`.
- `attribute_string` callers pass room=40 only (`room − 1` safe);
  `lookup_event` name copy is `min(type_length, 23)` into
  `name[24]` with explicit NUL.
- `magnitude()` input is bounded: `milli` output ≤ 2^41 (or the
  2147483647 clamp), never LLONG_MIN. `keep_sample` indices come
  from `sensor_of` (−1 refused by caller) or constants; ring
  index `(count−1) % 32` is unsigned-safe at count wrap.
- `sysctl_sensors_wanted` refuses `value ≥ 1<<7` and negatives
  before narrowing to the u32 bitmask.

Still unproven (device): the whole sensors path on hardware
(fastrpc file serving against the real sensorspd domain, hub
lookups/attributes/streams, ALS reporting into backlight) — gated
off on A71 today by the commented-out adsp block and `sensors=1`.

## UFS area-6 audit: loader-offer validation (2026-12-09)

- Files read in full fresh: `drivers/board/ufs.c` (2148 lines),
  `drivers/board/ufshc.c` (1770), `ufshc.h` (39); loader side
  `ufs_service.c` offer + request gate and `block_page.h` contract;
  `board.dts` storage{} (`write-first = 2042368`).
- Bugs fixed (hakios, ufshc.c +4/−3, ufs.c +12):
  1. `hc_uefi_slot0` bound `ucd + 32 > pa + size` wraps when the
     descriptor address from UEFI's list words is near 2^64: the
     check passed and the copy read outside the one mapped page.
     Now subtraction form `ucd - pa > size - 32` after the
     `ucd < pa` short-circuit.
  2. `ufshc_probe` area fit `area_size < ucd_offset + 32*ucd_size`
     computed in u32: a sum past 2^32 wrapped small and admitted a
     tiny claimed area (slot pointers would land outside the map).
     Now widened to u64; real loader values (4096 + 32·2048 = 69632
     ≤ 69632) pass unchanged.
  3. `ufshc_probe` end check `area_pa + area_size - 1` could wrap;
     now refuses `area_pa > ~0ULL - area_size` first.
  4. Leaks: `ufs_bench` returned without freeing `dst` when darwin
     was missing; `ufs_native_check` returned without freeing
     buffers allocated before a NULL sibling (up to 32 MB). Both
     now free what they hold.
- Harness `tmp/work/ufshc_audit_test.py` (kept): old forms admit
  ucd=2^64−16 and the wrapping area sum; new forms refuse both and
  accept the boundary vectors (4064 ok / 4065 refused) —
  `HARNESS ok`, `verdict: ok`, exit 0; pre-fix source gives
  6 mismatches, exit 1.
- Host workbench (kernel-view setup in `tmp/work/wbufs`, host cc +
  ASan/UBSan, NO QEMU): `ufs_driver_test` 52 scenarios ok,
  `ufs_whitelist_test` 10 ok, `ufs_native_read_test` 17 ok.
- Candidates examined, disproven: write gate end-to-end (loader
  `BLOCK_WRITE_FIRST` from board storage, kernel `UFS_WRITE_FIRST`
  equality checked at init, `ufs_write` division-form bounds,
  native window `end ≤ 2^32` + per-command `hc_write_refusal`
  judged twice in `hc_place`); `hc_make_read/write` truncation —
  callers cap blocks at `per = slot_buffer/4096` ≤ 1024 before the
  CDB casts; PRD count vs `ucd_size` — probe requires
  `ucd_size ≥ 1024 + 16·(slot_buffer/PRD_MAX + 1)`, loader offers
  2048 for a 4 MB slot buffer's 16 entries; read-queue `q[32]`
  holds at most the 31 free slots; poller/timeout slot retirement
  (timed-out slot never reused, `hc_dead` sticks); probe slot-buffer
  failure path leaks earlier buffers only under OOM at probe time
  (single call, kernel continues on the mailbox) — accepted.
- Rebuild build19: kernel 18421856 B sha256
  `11d933877cb2bf56ff0e06fe02f418b19662ae9edd4574a621806e7376063381`,
  payload 26908488 B sha256
  `c32fe3cf6935813d6d04c75f6f45f37ee36710e65355840eea13299007b59251`
  (non-kernel identical asserted, backup
  `tmp/work/a71.payload.bak-area6ufs` kept), full
  `boot-test.sh build` EXIT=0 (keys/glue `all checks passed`, fw
  `listed: 78, disabled: 2`, six `verdict: ok`), candidate
  `tmp/boot-66f4f64d.img` 8863744 B sha256
  `66f4f64de6523a19eacead07facc570504eb80285f8414642c39978f9ad185be`
  (build18 candidate deleted). Regressions fresh: smemwalk,
  gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, ufsbench,
  map, dts, fw all `verdict: ok`; wifi/camera/adreno/init/mpss/
  adsp/fastrpc/ssc/ufshc harnesses `HARNESS ok`; `SYSCHECK ok`;
  darwin_gpt_test ok. Not flashed; no device.

## Mic/sound area-6 audit: AFE packet pad, vote index, slew range (2026-12-09)

- Files read in full fresh: `drivers/board/mic.c` (1941 lines),
  `drivers/board/sound.c` (1599); contracts `adsp.c` `hakios_adsp_apr`
  (answer copied only when answered; untouched on timeout),
  `audio.h` answer struct, `audio.c` volume clamp, `boards.py`
  lpass/speaker validation.
- Bugs fixed (hakios, mic.c +14/−1, sound.c +6, tools/boards.py 1 line):
  1. `afe_service_param`/`afe_port_param` in both files copied the
     caller's `size` into a 64-byte pad after the 16-byte header and
     12-byte param with no check. All current callers pass 4..44
     bytes (clock 20, group 44, enable 4, TDM config 36, slot
     mapping 28, codec DMA config 16) — latent class. All four now
     refuse `size > 64` before the copy.
  2. `mic.c vote()`/`devote()` indexed `vote_handle[5]`/`voted[5]`
     by an unchecked block argument. Only callers pass constants
     3 and 4. Both now refuse `block >= 5` (sizeof form).
  3. `mic.c dsp_path_on` passed `answer.words[1]` to `not_done()`
     on the unanswered path; `hakios_adsp_apr` leaves the answer
     untouched on timeout, so that read uninitialized stack. The
     answer is now zero-initialized, as `listen()` in the same file
     already was. (The guarding conditions themselves short-circuit
     correctly; only the argument evaluation read it.)
  4. `tools/boards.py` slew validation `bit > 30 or bit & 1` admits
     negative even bits: −2 passes, generates `.swr_tx_slew = { -2 }`
     which lands in a `uint8_t` as 254, and mic.c then shifts
     `3u << 254` (UB). Now `not 0 <= bit <= 30 or bit & 1`, matching
     the adjacent pin range check. No shipped board file carries a
     negative slew; generated tables unchanged for valid boards.
- Harness `tmp/work/mic_audit_test.py` (kept): old slew predicate
  admits −2/−30/−100, new refuses; ASan-compiled guarded copy
  refuses 100 bytes and accepts 64. Pre-fix source:
  `verdict: 9 mismatches` exit 1; fixed: `HARNESS ok`,
  `verdict: ok` exit 0. `workbench/boards_test.py`: 86 tests OK.
- Host workbench (kernel-view setup in `tmp/work/wbufs`, host cc +
  ASan/UBSan, NO QEMU): `mic_driver_test` 42 scenarios ok,
  `sound_driver_test` 32 ok, `audio_device_test` 15 ok.
- Candidates examined, disproven: MMIO offsets vs block sizes —
  tx_macro max 0x498 < 0x1000, va_macro 0xd8 < 0x1000, tx_swr max
  0x1164 < 0x2000, LPASS pins validated 0..15 with count 2..4
  (offset ≤ 0xf004 < lpi 0x10000, `found_pin_cfg[4]` fits), codec
  reset pin validated 0..255 (offset ≤ 0xff004 < tlmm 0x100000);
  `mic_events` indexes `read_sizes[8]` only after the
  `(token & 0x3fffffff) >= 8` refusal, and its bit is that same
  period; sound `events()` sets bits without array indexing and
  every consumer masks to periods < 8; ring indices run mod 32768
  resp. 16384, both divisors of 2^32, so u32 wrap is consistent;
  sound volume sum `below + extra` ≤ 960 + 960 (both clamped to
  `HAKIOS_AUDIO_BELOW_MOST` = 960, audio.c and sound init) — no
  wrap; speaker pins validated distinct 0..255 and tdm 0..4 by
  boards.py; `command()` in both files reads the answer only
  after a true return.
- Rebuild build20: kernel 18421856 B sha256
  `a770c85a30bde1292614fe335b53ffeb3a2d6f8c50f87c3e3685ae9ed2b6c9e4`,
  payload 26908488 B sha256
  `d13628d795e7706d140af75d92095ccfba1b0de4cbb50d3d9705b775e06a7671`
  (non-kernel identical asserted, backup
  `tmp/work/a71.payload.bak-area6micsound` kept), full
  `boot-test.sh build` EXIT=0 (keys/glue `all checks passed`, fw
  `listed: 78, disabled: 2`, six `verdict: ok`), candidate
  `tmp/boot-05a431db.img` 8863744 B sha256
  `05a431db37c4d6454314928726b2aef412119ebf854554e9cccec8cf605c9238`
  (build19 candidate deleted). Regressions fresh: smemwalk,
  gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, ufsbench,
  map, dts, fw all `verdict: ok`; wifi/camera/adreno/init/mpss/
  adsp/fastrpc/ssc/ufshc/mic harnesses `HARNESS ok`;
  `SYSCHECK ok`; darwin_gpt_test ok. Not flashed; no device.

## Speaker area-6 audit: ACF monitor file input (2026-12-09)

- File read in full fresh: `drivers/board/speaker.c` (1187 lines);
  contracts `i2c_gpio.h` (`i2c_gpio_read` returns uint8_t),
  `cmd_db.h` (NULL-safe via `hakios_cmd_db_valid`), `boards.py`
  speaker validation (addresses distinct 0x08..0x77, pins distinct
  0..255, tdm 0..4, sound_function 1..15).
- Bugs fixed (hakios, speaker.c +5/−2):
  1. `acf_profiles` formed `acf + offset` for a monitor entry even
     when `offset` lay past the file end (length clamped to 0, and
     `acf_monitor` returns on `length < 0x48` before dereferencing,
     so no bad read — but forming the pointer is UB). The pointer
     is now formed only when `offset + length` fits the file;
     otherwise `acf` itself is passed with length 0.
  2. `acf_monitor` added the vbat row's computed reduction into a
     `uint16_t` field with a truncating cast. With a small
     `per_eighth` (derived from the temp rows) and a large |vmax|
     the sum wrapped to a small reduction, which would let the
     guard allow more volume than the battery table asks. The sum
     now saturates at 0xffff. The shipped file's shape (per_eighth
     ≈149, reductions ≈24) is unchanged.
- Harness `tmp/work/speaker_audit_test.py` (kept): old form wraps
  (60000 + 2^31 → ≠0xffff), new saturates; real-file-shape vectors
  identical. Pre-fix: `verdict: 4 mismatches` exit 1; fixed:
  `HARNESS ok`, `verdict: ok` exit 0.
- Host workbench (kernel-view setup in `tmp/work/wbufs`, host cc +
  ASan/UBSan, NO QEMU): `speaker_driver_test` 45 scenarios ok.
- Candidates examined, disproven: ACF entry walk — `entry_size /
  entries ≥ 0x30` and `at + entry_size ≤ size` (u64) bound every
  per-entry read (name at +4..+20, kind/length/offset at +28..+40)
  inside the file; Music block `data_length == 4 + 4*count` with
  `count ≤ 64` checked in the same condition makes the
  `0x3c + data_length` sum wrap-free, and reads at +0x10/+0x20/
  +0x24/+0x3c are covered by `length ≥ 0x40`; monitor rows —
  counts ≤ 8, sizes ≥ 12, `(u64)at + count*size ≤ length` checked
  before any row read, `per_eighth` division guarded by
  `less != 0` and `per_eighth > 0`; `volume_at` max
  15·48+63 = 783 and profiles with `volume_at ≥ 720` refused;
  `hakios_speaker_volume` adds `volume_at + below` only when
  `below ≤ 720` (larger clamps first), so no u32 wrap from any
  caller; monitor averaging indices `looks % 3` with the divisor
  `looks < 3 ? looks : 3` taken after increment (never 0), first
  `looks` slots are exactly the written ones; fuse math
  `icalk/vcalk` are 1000 + sign-extended 10-bit, i.e. 488..1511,
  guarded `≤ 0` anyway, `8192*icalk` fits int.
- Rebuild build21: kernel 18421856 B sha256
  `2887643b5ee49db5348b700ba169faaf925594e0b6bf22d168782580d2074e07`,
  payload 26908488 B sha256
  `b366b3c86a8a1cfe9d4d6493fc1c1115999f820664494a16407984ab822106a1`
  (non-kernel identical asserted, backup
  `tmp/work/a71.payload.bak-area6speaker` kept), full
  `boot-test.sh build` EXIT=0 (keys/glue `all checks passed`, fw
  `listed: 78, disabled: 2`, six `verdict: ok`), candidate
  `tmp/boot-7f6190f8.img` 8863744 B sha256
  `7f6190f84fdabb6134c85c3701c83e1497b3fc5cac85640fd55f6cdb4f335ec1`
  (build20 candidate deleted). Regressions fresh: smemwalk,
  gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, ufsbench,
  map, dts, fw all `verdict: ok`; wifi/camera/adreno/init/mpss/
  adsp/fastrpc/ssc/ufshc/mic/speaker harnesses `HARNESS ok`;
  `SYSCHECK ok`; darwin_gpt_test ok. Not flashed; no device.

## IPA area-6 audit: transmit length wrap, IPA base identity (2026-12-09)

- Files read in full fresh: `drivers/board/ipa.c` (922 lines),
  `include/board/ipa.h` (59); call chains `mpss.c` setup/stop call
  sites (:2444, :2486, :5822 endpoints), `cell.c` transmit/poll/status
  callers (:295, :336, :360) and its receive lock ordering; stock A71
  DTS `qcom,ipa@1e00000` regs (ipa-base 0x1e00000+0x34000, gsi-base
  0x1e04000+0x2c000) from `tmp/live.dts`.
- Bugs fixed (hakios, ipa.c +9/−1):
  1. `hakios_ipa_transmit` refused `length + 4 > buffer_size`: a
     length near SIZE_MAX wrapped the sum small, passed, and memcpy'd
     past the 2 KB slot. Only caller (cell.c) passes frame lengths
     today — latent class. Now `length > buffer_size - 4`.
  2. `hakios_ipa_data_setup` trusted the IPA_SHARED_MEM_SIZE register
     read through the boot-arg-or-default IPA base with no sanity
     check, then wrote endpoint registers through that base. The
     defaults are the first phone's (0x1e40000; stock A71 is
     0x1e00000) and no producer of `soc_ipa_base` exists in tree, so
     on a board with a different base the driver would write another
     device's registers. Setup now refuses when the register reports
     zero local-memory bytes or an offset whose 0x3000 bytes fall
     outside the 0x4000 SRAM window — the same bound mpss.c
     `ipa_memory_init()` already applies. The path is inactive on
     A71 as shipped (no `modem=1` in the payload cmdline, no modem
     node in board.dts); POCO's live register value is unconfirmed
     host-side, and if it ever exceeded this bound the data path
     refuses cleanly instead of writing blind.
- Harness `tmp/work/ipa_audit_test.py` (kept): old form admits
  SIZE_MAX−2, new refuses; boundary vectors 0/1/2044/2045/100000
  agree. Pre-fix: `verdict: 5 mismatches` exit 1; fixed:
  `HARNESS ok`, `verdict: ok` exit 0. No host workbench test exists
  for ipa.c; the kernel build is its compile check.
- Candidates examined, disproven: slot addressing — `slot_virt/phys`
  index `pages[at/PAGE_SIZE]` only with slot < slots (checked in
  receive_event, modulo in transmit/command, posted range in setup),
  page_count covers all four channels (command 1, lan-rx 16, modem-tx
  8, modem-rx 64 pages); `dma_sync` length sum — every caller passes
  ≤16384 bytes at a kernel VA, no wrap; QMAP parse — pad ≤ packet and
  `at + 4 + packet ≤ length` checked before the receive call, clamped
  length ≤ buffer_size; trace printf reads buffer[0..7] inside the
  slot allocation (≥64 B) even when length < 8, log data only;
  event-ring walk — write pointer bounds-checked u32 against the
  ring, index < slots terminates the loop in ≤ slots steps, slots are
  powers of two so u32 counter wrap stays consistent; doorbell/endp
  register offsets — max ENDP_STATUS(16) = 0xf40 < 0x1000 map, max GSI
  offset used 0x6210 < 0x7000 map; lock order — cell.c takes cell_lock
  then ipa_lock on output, poll takes ipa_lock then calls receive
  which never takes cell_lock; `ipa_command` already refuses
  size > 64-byte slot and ≥ slots−1 outstanding; setup retry leaks
  pages only if called again after partial failure — single call
  site in mpss.c, accepted like the ufshc probe leak.
- Rebuild build22: kernel 18421824 B sha256
  `2f18af930e30665d1c25c3da0d6227035aaad49224fbe38911599b3b8afc65cb`,
  payload 26908456 B sha256
  `7b9becfe5cbb9bb9cf1fc7507a210d2fdc5d08bcd69209852dee5d2a2ba81d41`
  (non-kernel identical asserted, backup
  `tmp/work/a71.payload.bak-area6ipa` kept), full
  `boot-test.sh build` EXIT=0 (keys/glue `all checks passed`, fw
  `listed: 78, disabled: 2`, six `verdict: ok`), candidate
  `tmp/boot-3c609811.img` 8863744 B sha256
  `3c609811b72e402782839f52b762e9937ba49433cf0335279401c4ea24e9a154`
  (build21 candidate deleted). Regressions fresh: smemwalk,
  gmuwalk, frpcmap, cpufreqmap, bootwalk, apfsguard, ufsbench,
  map, dts, fw all `verdict: ok`; wifi/camera/adreno/init/mpss/
  adsp/fastrpc/ssc/ufshc/mic/speaker/ipa harnesses `HARNESS ok`;
  `SYSCHECK ok`; darwin_gpt_test ok. Not flashed; no device.

## Cell area-6 audit: en1 bounds (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/cell.c` (436 lines);
  contracts `ipa.c` receive length bound (QMAP packet−pad ≤16384 by
  construction), `net.c hakios_net_input_unit` (refuses length >
  HAKIOS_NET_FRAME_MAX=1514 itself).
- Candidates examined, disproven with numbers:
  - DHCP options walk (`dhcp_answer`): the `2+option[1]` increment is
    reached only when the inner `option + 2 + option[1] > end` break
    did not fire, so the pointer lands at most exactly on `end`; pad
    advance is +1 from `option+2<=end`. Body reads (type at +2,
    wanted at +2..+5) sit inside the same check. Harness
    `tmp/work/cell_audit_test.py` (kept) mirrors the walk over 3000
    random option buffers: pointer and reads never past end —
    `HARNESS ok`, `verdict: ok`.
  - `dhcp_request` reads ports only after `14+ihl+8+240 ≤ length`
    with ihl ≤60 (no size_t wrap); `dhcp_answer` reads
    `request[0..2]` and magic at +236 only inside that guaranteed
    240 bytes.
  - Reply construction: worst-case options 3+8+8+8+8+10+4+1 = 50
    bytes after bootp+240; size clamps to 300 minimum; input length
    14+20+8+300 = 342 ≤ 346-byte reply ≤ 1514 frame max.
  - `cell_mask`: bits 24..8 so the shift is 8..24 (no UB); 10.0.1.0
    takes /23, 10.0.0.5 and 192.168.0.1 take /24, x.0.0.0 shapes take
    the /24 fallback (functional edge only, `session.up` already
    requires address ≠ 0); router derivation ≠ address in all vectors.
  - `cell_receive`: `length + 14` cannot wrap from the sole caller
    (ipa.c delivers packet−pad ≤ 16384); `packet[0]` guarded by
    `length > 0` before the `< 20` refusal.
  - `arp_answer` reads stay inside its `length ≥ 42` gate
    (arp+28 = frame+42); `checksum` odd-byte tail handled, sum over a
    header cannot wrap u32.
  - Lock order: cell_lock → ipa_lock on output; poll takes ipa_lock
    and `cell_receive` never takes cell_lock — no inversion.
- No code changed, no rebuild. Candidate from the previous build22
  image remains current (`tmp/boot-3c609811.img`).

## IMU area-6 audit: orientation index, mount, scales (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/imu.c` (1070 lines);
  contracts `orientation_core.h` (detector returns), `sensors_core.h`,
  `sensor_axes_core.h` (mount/scale), `lsm6dso_core.h`/`bmi160_core.h`
  (range tables), `tlmm.h` (pin offsets), `boards.py` imu validation
  (pins distinct 0..255, address 0x08..0x77, full_scale in set,
  mounting a permutation).
- Candidates examined, disproven with numbers:
  - `orientation_names[now]`: `orient_update` returns only
    `d->current`; current is set from ORIENT_UNKNOWN or candidate ∈
    {FACE_UP 5, FACE_DOWN 6, LANDSCAPE 3/4, PORTRAIT 1/2, current} —
    always 0..6 inside the 7-entry table.
  - `sensor_mount_ok` `seen[axis]`: axis is `uint8_t`, so `> 2`
    refuses every invalid value 3..255; no negative index exists.
    boards.py generates only axis permutations of 0..2.
  - `sensor_to_darwin` division: accel den = counts_per_g(range) ∈
    {16384, 8192, 4096, 2048} for every code either chip's `range()`
    returns (tables match 1:1); gyro den is the constant
    180·113·1000. No zero denominator reachable.
  - `regs_read` buffers: count 1 into 1-byte locals at every call
    site except `sample()`'s count 12 into `out[OUTPUT_BYTES]`.
  - sysctl texts: accel worst "%d %d %d" = 35 chars < 48; sample's
    second snprintf gated on the first length.
  - pins: board-validated 0..255 distinct; GPIO offset
    0x1000·255+4 = 0xff004 < TLMM_SIZE 0x100000.
  - LSM6DSO reset wait bounded at waited==10 with read-failure exit;
    BMI160 loops bounded by their *_MS constants (small products).
- Harness `tmp/work/imu_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`. Host workbench (kernel-view setup in
  `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `imu_driver_test` 62 scenarios ok; `orientation_test` 27 checks,
  0 failed; `sensor_axes_test` 27 checks, 0 failed; `sensors_test`
  6 checks, 0 failed.
- No code changed, no rebuild. Build22 candidate remains current.

## Haptic area-6 audit: waveform file, gain (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/haptic.c` (1054 lines);
  contracts `boards.py` haptic validation (pins distinct 0..255,
  `f0_calibration` 0..0x3f), `mic.c` pretend callers (constants
  0/20000 only).
- Candidates examined, disproven with numbers:
  - `choose_tap` entry reads: loop guard `5 + 4ull*w <= size`
    makes the last read byte `5+4*(w-1)+3 = 4w+4 <= size-1`.
    Harness mirrors the walk over 4000 random headers: reads
    never past end.
  - `load_waveforms`: `size >= 8` checked before any read;
    `length = size-4`, so `file+4+at+n <= file+size` for every
    chunk; write chunks ≤32, readback chunks ≤ `sizeof(back)`=64,
    `memcmp` length `n` inside both.
  - `gain_for`: top = `android_regs[AW_PLAYCFG2]` = 0x80, low =
    5/8·top = 80, third = 32767/3 = 10922. Below third the product
    `(128-80)·peak ≤ 48·10921` fits u32 by two orders of
    magnitude; at/above third the top branch returns 128. Result
    always in [80,128] for any u32 peak (harness sweep 0..39999
    plus 2^32−1).
  - `haptic_write`: `bytes` clamped to `sizeof(samples)`=512
    and made even before `uiomove`; loop `i < bytes/2 ≤ 256`
    stays inside `samples[256]`; `first` starts at `bytes/2`
    and only takes `i < bytes/2`, so
    `onset_frames = before + bytes/2 - (onset ? first : 0)`
    never underflows.
  - `hakios_haptic_pretend`: sole callers pass 0/20000
    (mic.c); peak only compared/stored, no shifts or indexing.
  - `tap_gain` boot-arg clamped to Android gain at parse
    (haptic.c:1025); `f0_calibration` board-validated to six
    bits before generation.
- Harness `tmp/work/haptic_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`. Host workbench (kernel-view setup in
  `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `haptic_driver_test` 35 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## Torch area-6 audit: level math, register walks (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/torch.c` (836 lines);
  contracts `spmi.h` (`hakios_spmi_read` refuses count 0 or >8;
  arbiter channels masked to 11 bits, ≤2047, fits the uint16_t
  channel field), `boards.py` torch validation (ids 1..0xfff,
  low byte nonzero).
- Candidates examined, disproven with numbers:
  - `light()` level math: sole callers pass permille ≤1000
    (`torch_write` clamps `wanted`, torch=2 passes literal 1000).
    `ua` floored to IRES_UA before `code-1`, code clamped to
    ANDROID_ITARGET=9 before any uint8 cast. Harness sweep
    permille 0..1000: code always in [0,9], endpoints 0→0,
    1000→9.
  - `show_registers`: worst line = 12-char prefix + 32×" %02x"
    = 108 < 200-byte line, so `snprintf` never truncates and
    the accumulating `n` never reaches `sizeof(line)` — the
    `sizeof(line) - (size_t)n` subtraction cannot underflow.
  - `note()`: timestamp prefix worst 19 chars (full u64 ns)
    < 200-char slot; vsnprintf size stays positive.
  - `trouble()`/`too_warm()` snprintf into fixed buffers with
    `sizeof` bound: truncation-safe by construction.
  - `spmi_read` literal counts at every call site ∈ {1,2,8}
    into buffers of that size (`r[8]`, `more[8]`, `latched[2]`,
    `id[2]`, 1-byte locals); `hakios_spmi_read` refuses 0/>8
    itself.
  - `torch_read`: offset≠0 returns EOF before any copy; copy
    length is `MIN(4, resid)`.
  - `put_bits` callers pass only registers in `writable_regs`;
    `put_off` accepts only the two off registers.
  - `max_secs` clamped ≤3600 at parse; `torch_secs` clamped
    ≥1 (≤120 unless `torch_max_s` allows more, ≤3600).
- Harness `tmp/work/torch_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`. Host workbench (kernel-view setup in
  `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `torch_driver_test` 34 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## Soc/cputop area-6 audit: shared locks, top table (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/soc.c` (15 lines),
  `drivers/board/cputop.c` (136 lines); contracts: lock users'
  extern decls (`wifi.c:191`, `adsp.c:111`, `mpss.c:101`),
  `proc_best_name` (`kern_proc.c:1807` returns `&p_name[0]` or
  `&p_comm[0]`, never NULL).
- `soc.c` holds no logic: four `LCK_MTX_DECLARE` definitions
  (aop mailbox, smem alloc, rsc, smmu). Every lock holder was
  audited in its own driver cycle (wifi/adsp/mpss/camera/sound).
- `cputop.c` candidates examined, disproven with numbers:
  - snprintf accumulation into `line[640]`: worst entry
    (23-char name, 11-char INT_MIN pid, 14-digit ms) = 52 chars;
    12 shown worst 624 < 640. Even under pathological
    truncation, the `at >= sizeof-1` break fires before any
    further snprintf, so `sizeof(line) - (size_t)at` is never
    evaluated with at ≥ size (harness simulates C would-be
    length semantics).
  - `bcopy(now→was, sizeof(entry)·now_count)`: `now_count`
    incremented only after the ≥640 refusal, so ≤640 into a
    [640] array.
  - `cputop_seconds` clamped to 3600 before `seconds*1000`,
    so the u32 ms wait maxes at 3,600,000 (no wrap).
  - `took` subtraction guarded by `total >= was.total`.
  - `strlcpy` name copy bounded by 24 from a never-NULL,
    NUL-terminated source.
- Harness `tmp/work/soc_cputop_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. No workbench test exists for
  either file.
- No code changed, no rebuild. Build22 candidate remains current.

## RTC area-6 audit: count read, carry retry (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/rtc.c` (200 lines);
  contracts `spmi.h` (read refuses count 0/>8; channels masked
  & 0x7ff), `boards.py` rtc validation (peripheral id form).
- Candidates examined, disproven with numbers:
  - `read_count` uninitialized use: `*carried = problem == NULL
    && again < b[0]` — C short-circuit means `again`/`b[0]` are
    never evaluated when either read failed; when
    `problem == NULL` both reads succeeded and both are defined.
  - Buffer sizes: `b[4]`/count 4, `again`/count 1, `kind[2]`/
    count 2 at every call site.
  - `kind[]` used only after the problem returns at
    rtc.c:173-176, i.e. only after both reads succeeded.
  - sysctl accumulation is u64 (`count_at_boot` promoted);
    `since` is a tick difference read after `read_at` was
    stored — no wrap; sum cannot overflow u64 in any uptime.
  - Carry retry mirrors Linux's single re-read: a second carry
    inside the re-read window (microseconds) is a functional
    accuracy edge (~≤255 s), not a memory bug; accepted as-is.
  - Read-only driver: the only bus writes are arbiter read
    command words.
- Harness `tmp/work/rtc_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`. Host workbench (kernel-view setup in
  `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `rtc_driver_test` 14 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## HID area-6 audit: record queue, device table (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/hid.c` (238 lines);
  contracts `include/board/input.h` (`hakios_hid_record`, 24 B;
  ids "a number from 1"), sole caller
  `drivers/iokit/MiniIOHIDResource.cpp` (counter starts at 1,
  REPORT/REMOVE guarded `fID != 0`).
- Candidates examined, disproven with numbers:
  - `record_make`: padded length formed in u64 and refused past
    INT_MAX before the u32 cast, so `size` fits the `(int)want`
    uiomove takes and `memcpy(length)` fits the padded
    allocation. `hakios_hid_post`'s u32 length guard cannot wrap
    (operands ≪ INT_MAX).
  - Ring queue: full-queue eviction (`head++`) then store at
    `tail++ % 256` lands in the just-freed slot; harness models
    200×3000 random put/evict/get sequences with exact waiting
    counts and slot identity.
  - `hid_read`: pops (`head++`) before unlocking for uiomove, so
    eviction can never free the record being copied; the next
    record is rechecked under the lock against `uio_resid`.
    `want = size − offsetof(r)` cannot underflow
    (size ≥ 32 > offsetof 8).
  - Device table sentinel: id 0 marks empty slots; the sole
    poster assigns ids from a counter starting at 1 and never
    posts 0 — unreachable confusion. REMOVE frees with the
    ADD-stored length (== kalloc length) and clears the pointer;
    the stale length is never read while id==0 (`hid_open`
    skips those slots; next ADD overwrites it first).
  - `hid_open` re-queues ≤8 device ADDs into a flushed 256-deep
    queue: cannot fill or evict itself.
- Harness `tmp/work/hid_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`. No workbench test exists for hid.c.
- No code changed, no rebuild. Build22 candidate remains current.

## Bench area-6 audit: membench/cpuload math (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/bench.c` (238 lines).
  No device touched; boot-arg gated (`membench=`, `cpuload=`).
  `workbench/bench_test.py` tests the unrelated host `bench`
  tool, not this driver — not run for this file.
- Candidates examined, disproven with numbers:
  - `memory_bench` divisions by `ns[0..2]`: each sums 4 rounds
    of 32 MiB ops; even at an impossible 100 GB/s one round is
    ≥335,544 ns, so the accumulated ns is never 0 on any real
    clock. (Sibling `bench_all` divisions are ternary-guarded;
    ARM64 has no divide instruction — compiler-rt's unsigned
    divide returns 0 on a zero divisor rather than trapping.)
  - `load_thread` percent division by `(now−then)`:
    `cpuload=` start refuses 0, so the delay is ≥1 ms and
    `now−then` ≥1 ms of ticks > 0. `busy ≤ now−then` by
    construction, percent ≤100.
  - `load_thread` line build: prefix ≤25 chars; per-core entry
    worst " 255:100" (8 chars) appended only when
    `at < sizeof−12`, keeping the snprintf size ≥13 — no
    truncation, no size underflow.
  - Array bounds: bench threads capped by
    `MIN(num_cpus, BENCH_THREADS)`; load loop bounded by
    `num_cpus && MAX_CPUS` for `idle_before[MAX_CPUS]`.
  - Read sweeps step 8 u64 over 16/32 MiB (64 B multiples):
    the last element ends exactly at `end`.
  - Partial `kmem_alloc` unwind frees the first buffer iff
    `a != 0`; `bench.core/ns` reads in `bench_all` happen
    after the release-incremented `done` counter (acquire
    load), so writes happen-before reads.
- Harness `tmp/work/bench_audit_test.py` (kept): `HARNESS ok`,
  `verdict: ok`.
- No code changed, no rebuild. Build22 candidate remains current.

## SCMI-perf area-6 audit: shmem words, domains (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/scmi_perf.c` (321 lines);
  callers `thermal.c` (domain/set wrappers), `boards.py`
  scmi_perf generation (driver itself refuses bad doorbell).
- Candidates examined, disproven with numbers:
  - Request words: `nin > SCMI_WORDS` (25) refused; writes at
    `0x1c+4i` for i<25 end at 0x7c, inside the 0x80 shmem.
  - Answer words: length gate 8..0x68, 4-aligned ⇒ words ≤24;
    reads at `0x20+4i` end at 0x7c. Copy bounded by
    `min(nout, words)`; every caller's nout matches its buffer
    (1/1/4/1/2/0).
  - `words` out-param: set only on the path returning the
    firmware status; every read is gated in the same expression
    (`status != 0 || words < 1` / `== 0 && words >= n`), so it
    is never read after an early-return channel error.
    `attr[]`/`level`/`limits` reads likewise gated (attr[2..3]
    additionally on `words >= 4`).
  - Domain arrays [4]: count capped by
    `MIN(attrs & 0xffff, 4)`; stores only as a prefix
    (`domain == scmi_domains`); both exported entry points
    refuse `domain >= scmi_handed`. Internal `scmi_set` relies
    on its two bounded callers (init prefix loop, wrapper).
  - Doorbell offset refused when > mailbox−4 or unaligned,
    before any ring; shmem/mailbox bases must be nonzero.
- Harness `tmp/work/scmi_perf_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `scmi_perf_test` 37 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## Virtio-net area-6 audit: queue rings, frame lengths (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/virtio_net.c` (289 lines);
  contracts `virtio.h` (register offsets, slot size 0x200),
  `net.c` (transmit caller gates `length <=
  HAKIOS_NET_FRAME_MAX` at :149 and passes
  `mbuf_pkthdr_len`; input_unit refuses >1514 itself).
  QEMU-only driver: gated on `virtio_net=1` + board `virtio`
  feature, absent on A71. No QEMU run attempted (standing
  order); no workbench test exists for this file.
- Candidates examined, disproven with numbers:
  - Transmit copy: sole caller caps length at 1514, so
    12-byte header + frame = 1526 ≤ 2048 buffer; the u32 desc
    length cast is exact at that bound.
  - Receive: device-supplied id taken `% QUEUE_SIZE` before
    buffer indexing; length must satisfy
    `12 < length ≤ 2048` before `hakios_net_input` (which
    refuses >1514 itself). Frame end fits the buffer.
  - Transmit reclaim: free-list push refused at
    `free_count >= 64` (duplicate used entries dropped, `seen`
    still advances); pop refused at 0. Indices stay <64 into
    `free[64]`.
  - Ring page: desc 64·16=0x400 ends at avail; avail 4+128 ends
    before used at 0x800; used 4+64·8=516 ends <0x1000. One
    PAGE_SIZE allocation holds all three.
  - Slot scan refusal (`slot == VIRTIO_SLOTS`) present;
    transports/base are trusted generated board data (same
    trust as every driver's MMIO bases) and the feature gate
    keeps this off boards without a `virtio` section.
  - `queue_make` partial-allocation failure leaks the rings
    page at boot-init time only (init then refuses the
    interface; DRIVER_OK is never set, so the device cannot
    DMA into the half-made queue). Leak only, no corruption.
- Harness `tmp/work/virtio_net_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`.
- No code changed, no rebuild. Build22 candidate remains current.

## Virtio-input area-6 audit: events, command keys (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/virtio_input.c` (355 lines);
  contracts `virtio.h`, `input.c` `touch_post` (clamps x/y to
  65535; `count_fingers` refuses finger ≥32 before shifting).
  QEMU-only: `virtio_input=1` + board virtio feature, absent on
  A71. No QEMU run attempted; no workbench test exists.
- Candidates examined, disproven with numbers:
  - `command_key`: `plain[]` indexed only under
    `key < sizeof(plain)-1`; `name[32]` appends only while
    `length < 31`, so ENTER's `name[length] = 0` writes at
    ≤31, inside the buffer.
  - ABS scaling `value * 65535 / 0x7fff`: a non-conforming
    device value >65537 wraps the u32 product (defined, no UB,
    no derived index); `touch_post` clamps coordinates to
    65535 and finger shifts are guarded at 32. QEMU's tablet
    sends 0..0x7fff regardless.
  - Events: used-ring id `% 64` before `events[id]`; the
    64×8 B area at OFFSET_EVENTS ends 0x1200 inside the 2-page
    allocation; desc len is driver-fixed at 8.
  - `devices[4]`: attach guarded by `device_count <
    MAX_DEVICES`; poll/quiesce iterate `i < device_count`.
  - F11 synthetic fingers are constants 5..9.
  - Attach-failure paths leak the 2-page alloc at boot init
    only and return before QUEUE_READY/DRIVER_OK (same accepted
    pattern as virtio-net).
- Harness `tmp/work/virtio_input_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`.
- No code changed, no rebuild. Build22 candidate remains current.

## Virtio-sound area-6 audit: tx buffers, ring (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/virtio_sound.c` (406 lines);
  contracts `virtio.h`, `audio.h` (RATE 48000, CHANNELS 2, FRAME 4),
  sole producer `audio.c` (`audio_write` buffer CHUNK_FRAMES=1024
  frames, count = bytes/4). QEMU-only: `virtio_sound=1` + board
  virtio feature, absent on A71. No QEMU run attempted; no
  workbench test exists.
- Candidates examined, disproven with numbers:
  - TX reclaim validates the device id (even, `id/2 < 32`,
    `tx_free_count < 32`) before pushing to `tx_free[32]` or
    indexing shared buffers; buffer end is inside SHARED_SIZE
    by the same `sizeof(tx_buffer)` macro that sizes it.
  - Frame copies: `frames[2i+1]` max index 959 = last of
    `frames[480·2]`; ring reads bounded by `% RING_FRAMES`
    (max element 32767). Pump consumes a period only while
    `tail−head ≥ 480`.
  - Ring invariant `tail−head ≤ 16384` (play takes ≤ room,
    pump advances head only by whole periods present), so
    `room` never underflows; head/tail wrap together and
    16384 divides 2^32, keeping `%` correct after wrap.
  - `sound_play` reads ≤ count frames from `audio_write`'s
    1024-frame buffer; `taken ≤ count`.
  - Control queue: fixed-size requests (≤24 B) and answers
    (≤4+8·32=260 B) into 0x800 slots ending before the tx
    rings at 0x2000; device stream count clamped to 8 before
    the answer copy into `streams[260]`. Direction-byte reads
    stay inside the filled answer.
  - Attach failure after DRIVER_OK leaves no buffers queued
    (avail idx still 0); quiesce resets the device.
- Harness `tmp/work/virtio_sound_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`.
- No code changed, no rebuild. Build22 candidate remains current.

## Virtio-blk area-6 audit: request bounds, capacity (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/virtio_blk.c` (558 lines);
  contracts `virtio.h`, both `blk_read` callers in the same file
  (strategy + char read). QEMU-only: `virtio_blk=1` + board
  virtio feature, absent on A71; read-only by design (writes
  refused EROFS at open/strategy). No QEMU run attempted; no
  workbench test exists.
- Candidates examined, disproven with numbers:
  - Capacity gate: `len ≤ 64 KiB`, offset 512-aligned, and
    start-sector checked before end-sector. Both callers
    guarantee `len % 512 == 0` (BSD buf counts; char read
    enforces resid%512 and trims chunk to the 512-aligned
    end−offset), so `(offset+len)/512` is the exact end
    sector. offset+len wrap would need a ~2^64-byte disk;
    capacity is the real host image size.
  - Descriptor chain: worst-case page-span for 64 KiB is
    exactly BLK_MAX_DATA_DESC (17 @4 KiB pages, 5 @16 KiB);
    the `idx` guard refuses before any out-of-bound desc
    write, and the status desc lands ≤18 ≪ 64.
  - strategy: blkno pre-checked ≤ UINT64_MAX/512 before the
    multiply; EOF-at-end and past-end returns happen before
    offset+len is formed for trimming; `blk_read` re-checks
    capacity independently. resid cast is bounded by
    buf_count ≤ done accounting (error ⇒ resid = count).
  - char read: offset ≥0 and %512 gated; chunk never 0 when
    offset < end (both 512-aligned); EOF breaks with a short
    read. uiomove int cast ≤64 KiB.
  - Header/status offsets fit the page (used ring ends
    0x800+516 < hdr 0xc00); status pre-set 0xff so a bogus
    completion without a status write reads as EIO.
  - Timeout (>10 s): `blk_ready` cleared under the device
    lock; open/strategy/ioctl/read all refuse re-entry, so the
    still-outstanding request's descriptors are never reused.
    Residual examined: a caller that passed its entry check
    before a >10 s stall could proceed after the timeout —
    requires a host-page-cached read (normally microseconds)
    to stall past 10 s and later complete: the given-up device
    case, accepted.
- Harness `tmp/work/virtio_blk_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`.
- No code changed, no rebuild. Build22 candidate remains current.

## Buttons area-6 audit: SPMI channels, key state (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/buttons.c` (616 lines);
  contracts `spmi.h` (shared arbiter: `hakios_spmi_read` refuses
  count 0/>8, channel caps per version), `boards.py` buttons
  validation (0 < id ≤ 0xfff, low byte nonzero, pon ≠ volume_up).
  Inactive on A71 as shipped: no `buttons-pmic` feature and no
  buttons section in A71 `board.dts`.
- Candidates examined, disproven with numbers:
  - Every `spmi_read` count is 1, 2 or 8 and matches its buffer
    (`status` 1, `is[2]`, `r[8]`, `more[2]`, `c[8]`); spmi.h
    refuses 0/>8 before any bus write as a second gate.
  - Channel scan `n < arb.channels`: v5 clamps channels to 512
    (core table offset 0x900+4·511 ends 0x1100 = mapping size;
    owner table ends exactly at 0x1000); v7 caps before+channels
    at 512 (table ends 0x2800 = mapping); v8 ≤8192 with tables
    mapped at that count. `p->channel` (uint16) fits all caps.
  - Transfers only for found peripherals: `identify` refuses
    `!found` before reading; step-4/poll only for identified,
    usable keys. Step-4 index use: `r[0..5]`, `more[0..1]`,
    `c[0..7]` incl. pull/enable offsets 2/6 — all inside 8.
  - PON subtype range 1..9 from `identify`, then accepted only
    1/4/9 with bit constants 0x01/0x02 or 0x80/0x40 — nonzero,
    so `__builtin_ctz` is defined.
  - Release-held time: `now - since` reachable only when
    `down` is true, and `down` is set only together with
    `since = now` in the press branch; unread/give-up paths
    clear `down` before any later release. `unread` saturates
    at LET_GO_LOOKS=62 (`+= unread < 62`).
  - `now_text` is snprintf-bounded (64 B); worst realistic
    line ~33 B. Bus counters are touched only by the single
    buttons thread. `tick` wraps after ~2.2 years at 16 ms —
    only the periodic summary is skipped once.
- Harness `tmp/work/buttons_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `buttons_driver_test` 32 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## Thermal area-6 audit: sensors, rows, step (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/thermal.c` (467 lines),
  `thermal_core.h`, `cpufreq_hw.h`, `board.c` group counting.
  A71 as shipped: TSENS present in soc.dtsi, no cpufreq section,
  so looking-only with 0 groups unless SCMI gives levels.
- Candidates examined, disproven with numbers:
  - Sensor arrays: 8 controllers × 16 sensors = 128 entries;
    index max 127. TSENS_STATUS max 0xdc+4 ≤ 0x200 mapped size.
    A zero controller base skips the read; all-silent gives
    TH_NONE and `th_next_step` holds the step.
  - `tell_look` 48-byte buffers without a length guard in the
    loop: still safe for any register contents — groups ≤4
    (both counting paths capped at HAKIOS_CPU_GROUPS=4), limit
    masked to 0x3ff ⇒ ≤19641 MHz (5 digits; worst line 23 B),
    asked MHz from an 8-bit field ⇒ ≤4896 (worst 19 B).
  - `rows_text` guards `at < size` before each snprintf, so
    `size - at` never underflows even with u32-max rows.
  - `read_table`: 40-row bounded scan, table-repeat break;
    `cpufreq_hw_row` clamps any perf_state value to row 39;
    top_row = MIN(perf_state, last), floor clamped ≤ top.
    `floor_mhz * 1000` uses trusted generated board data
    (same trust class as MMIO bases).
  - Step arithmetic (`thermal_core.h`, host-tested): floor>top
    clamped in `th_row`; backlight division guarded by
    most==0 and step>=most; step increments clamped to most.
  - Policy ordering: boot args fully validated
    (0 ≤ clear < trip < critical ≤ 1250, else defaults);
    sysctl writes gated 0..1250; the thread only adopts a
    policy when fully ordered (`in_force` keeps the last good).
  - Residual examined: SCMI `found > top` (firmware violating
    its own max level) would underflow `most`, but `th_row`
    clamps rows to top and the failure direction is the
    lowest backlight cap — restrictive only, accepted.
- Harness `tmp/work/thermal_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `thermal_test` 27 checks 0 failed; `thermal_driver_test`
  31 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## WLFW area-6 audit: exchange stub in shipped build (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/wlfw.c` (646 lines);
  callers `wifi.c` (`hakios_wifi_file`, `hakios_wifi_radio_window`,
  step-15/16 use of `hakios_wlfw_registers` at wifi.c:3194).
- Build fact, measured: the shipped kernel's `wlfw.o` (xnu BUILD
  obj dir) was compiled from the STUB branch only — its `.d`
  dependency file has no `wlfw_ath11k.h`, and `strings` on the
  object finds the stub text "THE EXCHANGE IS NOT BUILT IN"
  (count 1) and no "MISSION MODE" (count 0). The generated
  header and `tools/mk-wlfw.sh` are absent from disk: `find`
  over /home/signalss/a71 and /home/signalss/a71-work for
  mk-wlfw*/ath11k/wlfw_ath11k.h returned no hits outside the
  (deleted) BUILD tree. So the October on-device exchange
  success was a build whose generated header no longer exists;
  before any future step-15 attempt the generator + ath11k
  sources must be restored and this body re-audited compiled.
  The stub that ships is three trivial functions (log + false),
  no buffers, no derefs.
- Candidates examined in the (uncompiled) exchange body,
  disproven with numbers:
  - `printable`: loop `i+1 < size && in[i]`, terminator at
    i < size; both callers pass size == sizeof(the field
    array), so non-NUL-terminated firmware strings are still
    bounded.
  - `ask` refused dump: encode target is bytes[6400+hdr];
    dump capped at<96 with inner at+i<ret, so bytes index
    <120; text[73] written at 3i (i<24) with 4-byte snprintf
    ends at 73 exactly. Negative encode return dumps nothing.
  - `ask` presets reply result/error to failure values before
    the transaction; every caller bzeroes its reply first, so
    an empty/undecodable answer is never read as success.
  - `send_file`: size gated 4..256 KiB before data[0..3];
    piece length min(left, QMI_WLANFW_MAX_DATA_SIZE_V01);
    cumulative reads end exactly at size; left decreases by
    ≥1 per piece (terminates, ≤~110 pieces at 2400 B).
  - Radio registers kept only when firmware bar_addr/bar_size
    exactly equal the board's known window (both valid bits);
    sole caller passes stack pointers.
  - `mission` pipe/service copies loop over the generated
    WLFW_*_COUNT tables into the generated cfg arrays (sizes
    from the same ath11k extraction; unverifiable locally
    while the header is absent — recheck on regeneration).
- Harness `tmp/work/wlfw_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host `wifi_driver_test`
  (stubs wlfw itself): 8 scenario invocations ok, exit 0.
- No code changed, no rebuild. Build22 candidate remains current.

## FTS area-6 audit: SPI reads, report decode (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/fts.c` (761 lines),
  `fts_protocol.h`, `geni_spi.h` (rate/transfer contracts),
  `rpmh.h` send gate, `tlmm.h` pin offsets, `boards.py` touch
  validation. Inactive on A71 as shipped: no `touch-ft3658u`
  feature/touch section in A71 board files.
- Candidates examined, disproven with numbers:
  - `fts_read`: length gated 1..62; tx/rx are FTS_SPI_BYTES=71,
    transfer 7+len+2 ≤ 71, CRC bytes at payload[len..len+1]
    max index 70 < 71. Callers match (1-byte reads, 62-byte
    report). Bitbang and GENI transfers both bounded by the
    same length argument.
  - `fts_decode`: header count read only when length == 62
    (short-circuit); point bytes used max index 59 < 62;
    id ≥10 breaks as sentinel before any shift/index;
    duplicate ids and event 3 reject the frame; coordinates
    > panel max reject; active count must equal header count.
  - Scaling `coord * 65535 / panel`: coords ≤ panel ≤ 4095
    after decode, panel nonzero (0 → default 1080/2400,
    >4095 refused at init); product ≤ 4095·65535 fits u32;
    downstream `touch_post` clamps again.
  - Board-data bounds are validated in `boards.py`: votes are
    5 distinct bits 0..31 (shifts defined), vote_register and
    clocks < 0x100000 with clocks[2] ≤ 0x100000−0xc0 so the
    SE rate registers (+0xbc) stay inside the GCC map; pins
    0..255 distinct (TLMM offset max 0xff·0x1000+4 < 0x100000).
  - `rcg_rate`: parent index masked &7; fractional mode
    divides only when n ≠ 0; result never exceeds the 600 MHz
    parent (no u32 truncation, ratio m/n ≤ 1).
  - RPMh sends: `send_with` refuses count 0 or >3; this file
    passes only 1 or 3 with matching local arrays. Supply
    base type-checked ((base>>16 & 0xf) == 4) before use.
  - Power-off safety: maps are checked with short-circuit ||
    before `fts_bring_up()` runs `pins_record`; `fts_power_off`
    early-returns when `!pins_found`, so no unmapped GCC/TLMM
    register is touched on the map-failure path. Quiesce busy
    wait is bounded (100 × 1 ms).
  - Poll failure accounting bounded (`++trouble.failures`,
    resets capped by the ≥3 give-up); `tick` wraparound only
    skips a periodic summary once (~48 days at 125 Hz... at
    8 ms loop ≈ 397 days).
- Harness `tmp/work/fts_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `touch_fts_read_test` 17, `touch_fts_reports_test` 5,
  `touch_fts_thread_test` 14, `touch_fts_wiring_test` 5
  scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## Cpufreq area-6 audit: tables, governor, parking (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/cpufreq.c` (823 lines);
  contracts `cpufreq_hw.h` (row clamp, khz bounds), `board.c`
  group counting (cap 4). Inactive on A71 as shipped: no
  `cpufreq-epss` feature in A71 board/soc files — init prints
  disabled; only the parking thread can run.
- Candidates examined, disproven with numbers:
  - `table_top`: row < 40, `counts[41]` written at row and
    row+1 ≤ 40, terminator set each accepted row, so the
    turbo scan terminates inside the array. Frequencies come
    from the 8-bit khz field (≤4,896,000) or the 300,000
    alternate.
  - Group indexing: `domain_of` returns −1 or 0..3 (board.c
    caps groups at HAKIOS_CPU_GROUPS=4); every `cores[]`/`gov[]`
    use is guarded. Core-bit loops bounded i<32 (1u<<31 OK).
  - Governor: rows ≥1 always (row 0 cannot break the scan),
    top ≤39; hint_row ≤ top; all khz[]/looks_at[] indices
    ≤39 < 40. `need` is computed in u64 (khz ≤4.896M × busy
    ≤100 × 125) and fits u32 after /10000.
  - Busy accounting: `busy_of[32]` zero-initialised and capped
    at 100; the idle-delta subtraction is ternary-guarded
    against underflow; the divisor is the elapsed since the
    8 ms delay. Row-history snprintf calls sit under
    `at < sizeof−16/−12` guards, so `size−at` stays positive.
  - L3/LLCC probes: table line worst 40 rows × ≤10 chars <
    600 B by format bound; the words dump guards
    `used < sizeof−24`. Permutation arrays are sized exactly
    bytes/64 entries and the chase pointers stay inside the
    kmem buffers. LLCC banks gated 1..4 before
    kb·1024/banks/64; slice register offsets (≤0x21f2c,
    id·0x1000 ≤ 0xd000) are inside the 0x58000 mapping.
    Partial allocation failure frees the buffer and skips
    the chase (perm untouched).
  - `domain_map` returns 0 for a group whose enable bit is
    clear (the mapping is leaked at boot init only, same
    accepted pattern); raise/governor never write perf_state
    on an unmapped or disabled group.
- Harness `tmp/work/cpufreq_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `cpufreq_driver_test` 21 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## BT host area-6 audit: kernel control, Skywalk pipe, carry thread (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/bt_host.c` (879 lines),
  `bt_hci.h`, `bt_queue.h`, `include/board/bt.h` (controller
  contract), `log.h` say(). Inactive on A71 as shipped: no
  bluetooth feature/section in A71 board.dts/soc.dtsi.
- Candidates examined, disproven with numbers:
  - `trace_packet`: line[73], at most 24 × 3-byte writes at
    offsets 0..69, worst end 72 < 73; the advertising-report
    filter reads p[3] only under n ≥ 4.
  - Packet buffers: to/from-controller are BT_H4_MOST =
    5+0x3fff = 16388 B, exactly the room passed to the
    controller's receive (bt.h contract). answer/translated
    are 300 B; `bt_command_complete` refuses room < 7+data
    and data > 251; the largest vendor-answer table entry is
    212 B (7+212 = 219 ≤ 300).
  - TX path: `pipe_sync_tx` room test runs under the lock
    before `tx_put_locked` (which also refuses length > the
    16384 B line); `control_send` sums the mbuf chain and
    gates total against size−count under the same lock
    before any `bt_line_put`. Oversized packets are dropped
    whole by design, slots still detached.
  - RX path: `pipe_sync_rx` refuses a packet longer than the
    buflet limit before the (uint16_t) length cast (slot
    buffer attribute 2048 B); alloc failure preserves the
    ring packet, attach failure drops one packet (data loss
    only). `bt_ring_take` resets on the impossible
    length > count (only whole packets are ever put).
  - Carry thread: `bt_translate` returns ≥10 B when >0
    (0xfe29: 10; 0xfe37: 7+5·count, count ≥1), so
    translated[1..2] exist; pending-slot search bounded by
    PENDING=4 with modulo reuse. BT_ADV_RELEASE requires
    n ≥ 7 in `bt_adv_answer` before `from_controller[6]` is
    read; adv_command[4] is written by the 11-byte HOLD
    command before `giving` can be set. Controller pointer
    is set before the thread starts and never cleared on the
    success path; both in-tree callers pass static structs.
  - Nodes/termios: `node_write` copies ≤8 B into bytes[8],
    name index guarded minor < 3; termios copies happen only
    at length == sizeof(program_termios) = 72 (asserted);
    UUID getopt checks pipe_ready under the same lock that
    clears it in pipe_unmake, so no copy from a freed
    provider instance.
  - Residuals accepted: trace counters (trace/said) are
    raced by the sysctl with no lock — aligned u32s, worst
    case a lost count, no memory effect. `tx_waiting` is not
    reset on a new channel; worst case one spurious notify.
    Receivers (bt_uart/bt_wcn6750) honoring `room` is their
    own audit's contract, re-checked there.
- Harness `tmp/work/bt_host_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `bt_host_test` 2, `bt_queue_test` 5, `bt_hci_test` 8
  scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## FT5x06 area-6 audit: I2C reads, report decode (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/ft5x06.c` (905 lines),
  `ft5x06_report.h`, `i2c_gpio.h` (loop bounds), `cmd_db.h`
  (entry bounds), `boards.py` touch_i2c validation. Inactive
  on A71 as shipped: features = "touch-sec-ts" only (the
  touch-i2c section in A71 board.dts is the SEC chip's).
  Never run on a phone per its own header.
- Candidates examined, disproven with numbers:
  - `ft5x06_slots` returns 0 for count > contacts, else
    min(count+down, contacts) ≤ contacts ≤ 10 (exhaustive
    model over all status/down/contacts), so `report_read`
    writes ≤60 B into points[60].
  - `ft5x06_decode`: loop bounded by slots and contacts,
    slot bytes used max index 57 < 60; id ≥ contacts skipped
    before any store; a coordinate past the panel rejects
    the whole frame. A frame with fewer active fingers than
    the count is accepted and missing fingers lift — data
    semantics only.
  - Scaling coord·65535/panel: coords ≤ panel after decode,
    panel 0 or >4095 refused at init (no divide by zero);
    product ≤ 4095·65535 < 2^32, quotient ≤ 65535.
  - Board data validated in boards.py: pins 0..255 distinct
    (TLMM offset ≤ 0xff·0x1000+4 < 0x100000), address
    0x08..0x77 (ADDRESS<<1 fits a byte), contacts 1..10.
    PIN_AVDD is only touched under HAS_AVDD.
  - `pins_kept` ≤ 3 = KEPT_PINS; power_off restores only
    recorded pins and early-returns when nothing was
    powered. I2C clock-stretch <100 iterations, unwedge
    ≤9 clocks, quiesce spin ≤100 ms. Trouble resets stop
    polling after TROUBLE_RESETS+1 failures; tick wraparound
    (~397 days at 8 ms) only fires one extra look/summary.
  - cmd_db regulator lookup is size-bounded in u64
    (cmd_db.h); RPMh sends pass count 1 or 3 through the
    send_with gate (≤ RPMH_MOST_COMMANDS).
  - `identify` stale-byte paths: a failed re-read leaves the
    previous attempt's byte, but `identity` is recomputed
    from `acknowledged` each attempt, so no stale accept.
- Harness `tmp/work/ft5x06_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `touch_ft5x06_test` 34 scenarios ok.
- No code changed, no rebuild. Build22 candidate remains current.

## WCN6750 area-6 audit: UART bring-up, firmware download (2026-12-09, one tooling bug fixed)

- Files read in full fresh: `drivers/board/bt_wcn6750.c`
  (1578 lines), `bt_wcn6750_qca.h` (360), `board.h` bt_wcn6750
  fields, `boards.py` bt_wcn6750 schema/generation/validation.
  Inactive on A71 as shipped: no bluetooth section in A71
  board.dts/soc.dtsi, and init gates on
  HAKIOS_HAS_BLUETOOTH_WCN6750. Redwood wiring by design
  (fixed SE7/GCC offsets are that board's, not A71's).
- CONFIRMED BUG (fixed, hakios `c7e99548`, tooling only):
  `boards.py` had no range validation for the bt_wcn6750
  section — schema int only, then generation emitted the
  values into `uint32_t serial_engine, wrapper` (board.h).
  A negative or >32-bit board value would wrap into a wrong
  physical mapping at `ml_io_map`. Fix: both addresses must
  satisfy 0 < v < 2^32, be page-aligned (the sizes mapped are
  0x4000/0x2000), and differ. Valid boards generate identical
  output (no device code changed, no rebuild);
  `boards_test.py`: 86 tests OK.
- Candidates examined in the driver, disproven with numbers:
  - `controller_receive`: room <5 refused before any write;
    the length>room `out_of_step` check runs before the byte
    write at h4[have] in every iteration (modelled over all
    header/length/room combinations — the write index is
    always < room or the flush fires first). IBS prelude is
    bounded by the wait_ms deadline.
  - `receive_event`: 258 B buffers, n > 258 skipped before
    memcpy (an event's total is 3+b[2] ≤ 258); dump line[49]
    worst end 48.
  - `receive_byte`: rx_left ≤ 4 (valid >4 discarded), outer
    tries < 1,000,000 plus deadline. `transmit` reads only
    i+j < length; FIFO-full and done waits bounded
    (2000 tries, 2000+length iterations).
  - Clocks: want = baud·sampling with baud ∈ {115200,
    3200000}, sampling ∈ {16,32} — never 0, no u32 overflow;
    rcg_rate parent &7, division guarded. Preset/RCG register
    offsets (≤ +0xb8 over 0x17860) stay inside GCC_SIZE.
  - Local `rpmh_address`: entries used only when
    count ≤ 512 and 144+header_offset+count·24 ≤ 0x20000
    (CMD_DB_SIZE), magic checked first. `rpmh_write` count
    is 2 or 3 at its only caller (supplies_on).
  - QCA header: identify case-1 reads ≤ index 21 < 4+22 ≤
    size; segment needs room ≥ 6+length with at < size;
    command refuses length > 255 before the room test;
    nvm_fit checks i+12+n ≤ length before every tag access
    and bounds said[] by used < room. `download()` sends a
    >4 GiB size to identify(…,0) → NOT_ONE → returns before
    the (uint32_t)size cast is used for segmentation.
  - `power_down()` touches SE/GCC/TLMM only under changed
    flags set after successful maps; the map-failure path
    skips power_down (goto done); quiesce returns at se==0.
    All waits bounded (≤2000×100 µs class).
  - Residual accepted: `speed_up` leaves MANUAL_RFR held
    not-ready when the clock change then fails (the transmit
    failure path does clear it). Bring-up then fails and
    powers down; the single thread never retries. No memory
    effect.
- Harness `tmp/work/wcn6750_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `bt_wcn6750_test` 1, `bt_qca_test` 4 scenarios ok;
  `boards_test.py` 86 tests OK after the fix.
- Device code unchanged. Build22 candidate remains current.

## Goodix area-6 audit: SPI touch (Goodix/FocalTech) (2026-12-09, two latent bugs fixed)

- Files read in full fresh: `drivers/board/goodix.c` (1579
  lines), `geni_spi.h` (242), `tlmm.h` (62), `board.h` touch
  fields, `boards.py` touch validation/generation. Inactive
  on A71 as shipped: features = "touch-sec-ts" only. The
  shipped `focaltech_fw.h` is the empty stub (FW_LENGTH 0), so
  the FocalTech PRAM download path refuses before sending.
- CONFIRMED LATENT BUG 1 (fixed, hakios `5fa604e0`):
  `focaltech_read`/`focaltech_write` computed the u32 transfer
  length before checking it against the 71-byte buffers; a
  length near UINT32_MAX wrapped small, passed the check, and
  overran the buffer in memcpy. All current callers pass
  ≤62 B, so latent. Fix: length-form guard before the sum
  (`length > sizeof(tx) - 9` read, `- 7` write). Pre-fix wrap
  demonstrated in harness (0xFFFFFFF9 → transfer 2).
- CONFIRMED LATENT BUG 2 (fixed, same commit): `boards.py`
  touch `serial_engine` had no <2^32 check (generated into
  uint32_t; same class as bt_wcn6750 `c7e99548`). Now
  0 < v < 2^32, page-aligned. (Message line-continuation
  syntax slip in that edit repaired in `bc0d8527`;
  `boards_test.py` 86 tests OK.)
- Candidates examined, disproven with numbers:
  - `goodix_read`/`goodix_write` refuse length > 1024 before
    any buffer use; spi_tx/rx are 1032 B. Callers pass
    28/16/<1024/26/≤82 into version[28]/answer[16]/
    info[1024]/report[90].
  - `goodix_probe`: length le16 refused <40 or ≥1024; offset
    walk checks offset < length before each info[offset]
    read (advance ≤511 ×5); offset+50 ≤ length precedes the
    le32 reads; offset+144 ≤ length precedes le16 at +140.
  - Scaling: coords are le16 (≤65535), so x·65535 ≤
    65535·65535 = 4294836225 < 2^32; max_x/max_y ≥2 by init
    refuse and the chip overwrites only with nonzero le16.
    FocalTech path clamps x < max then scales in u64.
  - Reports: count ≤10 gate precedes the 8·count+2 read into
    report[90] (exact fit) and its checksum; id ≥10 skipped
    before any contact store (both chips). FocalTech slot
    bytes max index 60 < report[62]; id ≥10 breaks the loop.
  - GENI: tx[sent] read only for sent < length; drain stores
    only received < length; fifo_depth ≥4 gate; rcg_rate
    parent &7, division guarded n≠0. Caller clamps spi_hz
    to 100 kHz..10 MHz before the divider computation.
  - boards.py: pins 0..255 distinct (TLMM offset
    ≤0xff·0x1000+4 < 0x100000), votes 0..31 distinct
    (1u<<vote safe), clocks <0x100000 with se_clock
    ≤0x100000−0xc0 (perf registers end at +0xbc),
    vote_register 4-aligned <0x100000.
  - Poll thread: poll_us clamped 250..100000 and fast_us
    ≥250, ≤poll_us, before any division. All waits bounded.
- Harness `tmp/work/goodix_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `touch_goodix_poll_test` 30, `touch_goodix_wiring_test` 5
  scenarios ok; `boards_test.py` 86 tests OK.
- Rebuild: kernel (goodix.c changed) 18421824 B sha256
  `2fd93e07…`; swapped into payload (non-kernel entries
  byte-identical, round-trip asserted), payload 26908456 B
  sha256 `84c610d2…`; full `boot-test.sh build` verdict ok.
  Build23 boot image `a15cb448…` at `tmp/boot-a15cb448.img`
  (8863744 B) is the current candidate (build22 superseded).

## Apfs_check area-6 audit: census walk + write/store checks (2026-12-09, one bug fixed)

- File read in full fresh: `drivers/board/apfs_check.c`
  (2120 lines), `bsd/sys/dirent.h` layout. Kernel-side VFS
  census tool (boot-arg `apfs_check=N`, modes 1–8) plus the
  `kern.hakios_switch_root` sysctl and `apfs_volume=` mount
  that the flash-root path uses. No host workbench test
  exists for it (compile check = kernel build).
- CONFIRMED BUG (fixed, hakios `0802c31e`): `census_dir`
  checked `d_reclen == 0` and record-fits-`got`, but never
  that the name fits the record. `d_namlen` is uint8 (≤255),
  `d_name` at offset 12; a damaged-volume dirent with
  reclen=12, namlen=255 near the end of the 4096-byte dbuf
  made the `memchr` name scans and the `census_child` memcpy
  read past the allocation (modelled in harness; even the
  `.`/`..` tests could step past `got`). Fix: refuse
  `d_reclen < offsetof(d_name) + d_namlen` in the same guard.
- Candidates examined, disproven with numbers:
  - `hash_file`: READ_CHUNK clamped 4096..4 MiB before the
    ternary that casts `(size-off)` to int; resid comes from
    vn_rdwr's uio and cannot exceed `want`; size > container
    refused EFBIG with the f_blocks·f_bsize product
    overflow-guarded. `hash_link`: MAXPATHLEN iov into a
    ≥4096 buffer, resid likewise uio-bounded.
  - `census_child`: `len + name_len + 2 > PATH_CAP` refused
    before the path memcpy; depth <48 and nanc ≤48 gates
    precede the `anc[nanc]` store into anc[49]; parallel
    walkers get PATH_CAP paths and nanc ≤49 copies.
  - Census line buffer PATH_CAP+128: worst line ≈2080 B
    (path 2048 + u32 uid/gid + u64 size + 16-hex hash) <
    2176, so scnprintf's return never overstates it.
    `census_print_line` escapes under `o+5 < cap` into a
    ≥4096 buffer.
  - `par_push` stack growth doubles from 1024 (u32 wrap only
    at 2^31 dirs, unreachable); allocs freed on every failure
    path. Walker/thread counts clamped (PAR_MAX 16,
    MAX_THREADS 8 = jobs array).
  - Modes 7/8: payload lens clamped (0 < len ≤1 MiB / 4 MiB)
    before kalloc/memset; the `was[]` copy is taken only for
    ino.size ≤1 MiB with a got-length check. `wdev_io`:
    devblock gate at both callers (nonzero, 4096 % it == 0),
    off/len block alignment refused, chunks ≤128 KiB.
    `wdev_hash` compares ino.size against the u64 container
    product (no wrap for u32 parts).
  - sysctl switch_root: newlen <512 checked before
    SYSCTL_IN and the NUL write; pid1 + suser + once gates.
  - `apfs_volume_mount`: dev[48] into path[64] (worst 52 B).
    Residual accepted: two pid-1 sysctl calls racing could
    both pass the once-check — process 1 only, no memory
    effect.
- Harness `tmp/work/apfs_check_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok` (includes the pre-fix over-read
  model).
- Rebuild: kernel 18421824 B sha256 `52b4fbfd…`; swapped
  into payload (non-kernel entries byte-identical), payload
  26908456 B sha256 `09189d86…`; full `boot-test.sh build`
  verdict ok. Build24 boot image `45d81d68…` at
  `tmp/boot-45d81d68.img` (8863744 B) is the current
  candidate (build23 superseded).

## Apple80211 area-6 audit: Darwin Wi-Fi ioctl shim (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/apple80211.c`
  (1006 lines), `include/board/sta.h` field sizes,
  `drivers/board/sta.c` `hakios_sta_channels` cap, caller in
  `drivers/board/net.c:266`. Reached only on a wireless
  link's ifnet ioctl; sets additionally suser-gated.
  User-controlled `req_len`/`req_data` are copyin/copyout
  form throughout.
- Candidates examined, disproven with numbers:
  - `give()` copies `min(length, req_len)` and nothing for a
    NULL `req_data` — every get answer is bounded by the
    kernel object's size either way.
  - `set_scan`: `req_len >= sizeof(request)` (5456 B) before
    copyin; ssid memcpy gated `ssid_length <= 32` into
    ssid[32]; channel stores require channel_count ≤64,
    frequencies[64] exact fit, frequency ≤5980 fits u16.
  - `set_join`: `req_len >= offsetof(rest)` (0x88) before
    copyin of exactly that; every field read (ssid[32],
    key[64] at 0x48..0x88) is inside; ssid_length 1..32
    gate; passphrase 8..63 into passphrase[64]; PMK length
    ==32 == sizeof(pmk). `auth_refused` index <3 by loop.
  - `give_network` IE walk: elements clamped ≤1024
    (`bss_elements_length` vs sta.h's 1024 array); the outer
    guard `at+2+len <= elements` puts every
    `elements[at+2+i]` read inside (modelled over 3000
    random buffers); rates[] store gated rate_count <15.
    SSID/elements lengths re-clamped to 32/1024 before the
    memcpy into the 1164-byte result.
  - Channels: `hakios_sta_channels(out, most)` returns
    min(channel_count, most) (sta.c), called with 96 into
    96-slot stack arrays; answers hold 401 channels /
    400-row arrays — slack, not risk.
  - `channel_frequency` refuses channel 0/>196/6 GHz flag
    before arithmetic. `channel_number` underflows for
    freq <2407 or 4000≤freq<5000 — a nonsense channel
    number to Darwin only; frequencies come from wifi.c's
    own scan/channel lists, not from user space.
  - `note()` kinds[96] insert gated `i < 96`. Residual
    accepted: `hakios_apple80211_summary` reads kind_count
    unlocked while `note()` writes it under the lock — a
    benign log race (aligned u32; worst a stale log line).
  - SNR casts: rssi is int16, noise −95 or station int, the
    difference fits int16 for any int16 rssi.
- Harness `tmp/work/apple80211_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, host cc + ASan/UBSan, NO QEMU):
  `apple80211_test` 20 scenarios ok.
- No code changed, no rebuild. Build24 candidate remains
  current.

## Battery area-6 audit: charger-word plausibility gates (2026-12-09, one bug fixed)

- Files read in full fresh: `drivers/board/battery.c`
  (489 lines), `drivers/board/battery_core.h` (228 lines),
  the loader producer `arch/arm64/boot/src/othercore.c`
  battery block (cache at an aligned(0x2000) physical page,
  struct 56 B, so the kernel's one-page map always contains
  it), and `run.c`'s pass of the shared address. Two sources:
  the loader's UEFI charger cache, and the audio DSP's
  battery manager (adsp.c producer audited earlier).
- CONFIRMED BUG (fixed, hakios `052fa47c`): the loader
  cache's `voltage_mv` was passed unchecked — only the
  VOLTAGE_VALID flag gated it — then multiplied by 1000 for
  Darwin (`state.voltage_uv`) and had the resistance drop
  added in `bat_ocv_mv`. A firmware word >2,147,483 mV
  overflowed int32 (UB in the add; and `mv+1600` wrapped in
  the estimate). This is the same unchecked-word class the
  file already guards for temperature (`battery_plausible_c`,
  −40..100) and current (±20000 mA, BAT_MOST_MA). Fix: the
  voltage is taken only for 0..20000 mV, else none (−1),
  exactly like the other two words. Latent on sane firmware
  (3.0–4.8 V); the gate is the same shape as its siblings.
- Candidates examined, disproven with numbers:
  - Snapshot seqlock: 4 retries, requires even+stable
    sequence; failure counts and retries next poll. Sample
    gated on magic/version/`size >= sizeof`/VALID/soc
    0..100 before any use.
  - Current clamped ±20000 mA in `tell_ios` before *1000 and
    before the estimate; `bat_time_look` re-refuses beyond
    ±20000·1000 µA. Temperature hundredths bounded
    [−27300, 10000] by plausible_c.
  - `percent_hundredths = shown_tenths*10`: shown comes from
    gated soc (≤1000) or the OCV table (≤1000); override
    ≤1000 (100*10). `percent + 50` on the DSP path: the
    sole producer computes soc*100 from a 0..100 gauge.
  - DSP temperature range-gated before the ±50 rounding;
    voltage_uv/1000 and current_ua/1000 cannot overflow.
  - battery_core: interpolation denominators are table
    deltas >0; `bat_time_charge_uah` percent gated 0..10000
    with the product in long long; `bat_time_minutes`
    left*60 in long long, rate ≥20000 gate before divide;
    covered_ms/dt bounded by the TAU reset branch.
  - Quiet logic: `now > fresh_at` unsigned compare precedes
    the subtraction; atomics are relaxed u64/bool loads.
    Single carry-retry there is accuracy only.
    (`voltage_mv` remains the one live firmware word whose
    plausibility now matches its siblings.)
- Harness `tmp/work/battery_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `battery_driver_test`
  36 scenarios ok.
- Rebuild: kernel 18421824 B sha256 `e688da5e…`; swapped
  into payload (non-kernel entries byte-identical), payload
  26908456 B sha256 `abc4da87…`; full `boot-test.sh build`
  verdict ok. Build25 boot image `ef9edca4…` at
  `tmp/boot-ef9edca4.img` (8863744 B) is the current
  candidate (build24 superseded).

## Ddr area-6 audit: RPMh bandwidth vote + cmd-db lookup (2026-12-09, one latent bug fixed)

- Files read in full fresh: `drivers/board/ddr.c` (253
  lines), `drivers/board/cmd_db.h` (163 lines) and
  `drivers/board/rpmh.h` (123 lines) — the shared lookup and
  send helpers every RPMh user (adsp, adreno, camera, wifi,
  touch) goes through. Boot-arg `ddr=1` read-only dump,
  `ddr=2` (default with cpufreq) votes the memory's BCMs to
  the top; `hakios_ddr_quiesce` hands a middle vote back to
  the loader.
- CONFIRMED (latent) BUG (fixed, hakios `6b2a4c83`):
  `hakios_cmd_db_data` lacked `hakios_cmd_db_entry`'s own
  guards. With `size < sizeof(*db)` (144), `size -
  sizeof(*db)` underflows to ~2^64 and the bound check
  passes, returning a pointer past the mapping; and
  `slave` was never checked before `db->slave[slave]`
  (entry() checks `slave >= CMD_DB_SLAVES`). Every shipped
  caller passes the board's cmd_db_size (0x20000, one board
  0x2000) and a slave from `hakios_cmd_db_find` (<8), so
  latent — same class as the spmi.h fix. The fix mirrors
  entry()'s guards exactly; behaviour on every shipped
  board is unchanged.
- Candidates examined, disproven with numbers:
  - `ddr_look` loop terminates: `hakios_cmd_db_entry`
    returns NULL at `index >= slave.count`, and a slave
    claiming >512 entries is refused outright; the
    header_offset + count·24 fit is checked in u64 against
    size−144. The name copy is 8 bytes into a zeroed
    name[9].
  - `ddr_slots` worst read offset is tcs_offset + 0x1668;
    shipped boards carry tcs_offset 0xd00/0x1c00, inside
    the 0x10000 map (bound 0xe998). Its V2-hardcoded
    offsets on a V3 sequencer only misread for the
    read-only level-1 dump; the actual send path uses
    `hakios_rpmh_send_rsc`'s version-chosen layout.
  - `ddr_raise`: vote gated 1..0x3fff (and BCM_VOTE masks
    14 bits regardless); all three BCM addresses must be
    nonzero; `ddr_voted` is set only when the vote
    triggered (answered or no-answer), so quiesce never
    restores a vote never sent, and `ddr_rsc` is mapped
    before either use.
  - `hakios_ddr_quiesce`: rest MIN'd to 0x3fff; 0 sends the
    bare COMMIT ("no request", documented); runs under the
    loader_return stopped-cores contract rpmh.h states.
  - rpmh.h send: count gated 1..16; both wait loops
    bounded by RPMH_TRIES (2000×100 µs); a busy slot set is
    refused before any write; registers restored on every
    path. `count` shifts use u64.
  - `hakios_cmd_db_find` copies the name with at most 8
    bytes + zero fill; `hakios_cmd_db_levels` reads
    data[2l], data[2l+1] only while l < length/2, inside
    the validated length. Residual accepted: each
    `cmd_db_address` call maps the database afresh and
    never unmaps (≤ a handful of boot-time calls; ml_io_map
    is panic-on-failure, never NULL).
- Harness `tmp/work/ddr_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `ddr_driver_test`
  14 scenarios ok.
- Rebuild: kernel 18421824 B sha256 `11d6adab…`; swapped
  into payload (non-kernel entries byte-identical), payload
  26908456 B sha256 `53ac8f6b…`; full `boot-test.sh build`
  verdict ok. Build26 boot image `c20541b1…` at
  `tmp/boot-c20541b1.img` (8863744 B) is the current
  candidate (build25 superseded).

## Drivers area-6 audit: init dispatch (2026-12-09, zero device bugs; host-test gap fixed)

- File read in full fresh: `drivers/board/drivers.c` (176
  lines) — pure dispatch, no buffers. Caller verified in
  the xnu tree (`bsd/kern/bsd_init.c:1006`, once).
- Candidates examined, disproven:
  - Order: `hakios_input_init` (the /dev/hakios-touch queue)
    and `hakios_board_init` (feature table) run before every
    consumer; `touch_controller_init` runs after input_init,
    so the queue exists before its producers register.
  - Touch else-if chain: a board listing two touch
    features gets only the first — by design ("a board has
    one"). A71 lists touch-sec-ts only; the generated
    kconfig has CONFIG_TOUCH_SEC_TS 1, so sec_ts is the
    driver started there.
  - Every CONFIG-off branch logs why; `KCONFIG_OFF[0]` is
    safe for the generated empty string; the touchscreen=
    notice is gated on a successful parse and a nonzero
    value. Unconditional inits (input/board/net/audio)
    link in every configuration — the kernel build proves
    the symbol set.
- HOST-TEST GAP (fixed, hakios `3b76260a`):
  `workbench/drivers_kconfig_test.c` predated the sec-ts
  dispatch branch: no STARTS stub for
  `hakios_sec_ts_init` (the test failed to link) and no
  scenario for a sec-ts board. Added the stub and the
  `touch_sec_driver_kept` scenario (board "a71").
  Test-only change; shipped image unchanged.
- Harness `tmp/work/drivers_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU):
  `drivers_kconfig_test` 5 scenarios ok (was: link failure).
- No device code changed, no rebuild. Build26 candidate
  remains current.

## Guard area-6 audit: speaker protection arithmetic (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/guard.c` (315
  lines), constants in `include/board/audio.h`, sole feeder
  callers in `drivers/board/sound.c`. Integer-only sample
  path: 200 Hz high-pass, three power averages (0.2/3/60 s),
  a peak limiter, and the amplifiers' monitor reduction.
- Candidates examined, disproven with numbers:
  - `block()` count: `hakios_guard_process` caps each block
    at MAX_FRAMES=1024 (work[2048] indexed `i < 2*count`);
    count ≥1 inside block, so `sum/count` and the gain
    interpolation never divide by zero.
  - `amplitude(n)`: index n%48; the multiply loop shrinks
    the value ~×0.5 per step and stops at 0 — modelled:
    reaches 0 in 31 iterations for any n, so even the
    maxima its callers can pass (attenuation ≤783 eighths
    from the speaker volume table; monitor saturating at
    0xffff in speaker.c) terminate immediately, and the
    value never exceeds 2^30 (no overflow).
  - Gain: `hakios_guard_configure` caps at
    HAKIOS_GUARD_MAX_GAIN=96 eighths (12 dB);
    amplitude(96)=269711751 ≠ 0, gain≈4.27e9. Then
    |x| ≤ 32768·gain≫22 ≈ 3.34e7, and the HPF's five
    products sum to ≤9.9e17 even with a pessimistic 4×
    state bound — inside int64 with ~9× margin. work[] ≫8
    fits int32; the power product goes through __int128.
  - `headroom`: (limit≪30)/power with limit ≤2^30 from the
    compile-time amplitudes (48/72/96 eighths, all
    nonzero); the divide branch has power > limit ≥1.
    g2≪30 ≤2^60; isqrt pre-shrinks its bit to ≤value, so
    root+bit ≤2^31.
  - Peaks: in the limited branch the ceiling is ≥23197
    (amplitude(≤24) ≥ 7.6e8), the envelope divisor exceeds
    ceiling≪16 > 0, and peak_gain < 65536. Output is
    clamped to int16 range before the cast; magnitude of
    −32768 fits u32.
  - `hakios_guard_decibels`: ratio 0 returns −999;
    top is the highest set bit; index ≤15 into
    fraction[17]; result ≤~1024 fits int.
  - Cross-thread fields (attenuation/monitor/gain/hpf)
    are volatile word-sized; worst case is a one-block
    stale gain — the feeder owns all state (doc by design).
- Harness `tmp/work/guard_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `guard_test`
  14 scenarios ok. (Sound itself is inactive on A71 as
  shipped: no speaker feature in the A71 board.dts.)
- No code changed, no rebuild. Build26 candidate remains
  current.

## Loc area-6 audit: QMI LOC GNSS client (2026-12-09, zero confirmed bugs)

- Files read in full fresh: `drivers/board/loc.c` (357
  lines) and `include/board/loc.h` (119 lines); sole caller
  is mpss.c's modem path (modem-gated; A71 ships no modem
  feature and no `modem=1` in its payload cmdline). No
  dedicated workbench test exists for loc.c.
- Candidates examined, disproven with numbers:
  - Frame walk: length ≥7 and payload_size == length−7
    exactly; each TLV needs ≥3 bytes of header and
    size ≤ remaining before any read; fixed-size branches
    re-check size==4/8 before le32/le64. Modelled over
    5000 random buffers: always terminates (at advances
    ≥3 per step), never reads past the end; a malformed
    frame discards the staged copy, state untouched.
  - SV Info: the read branch requires
    size == 1 + count·28 exactly, so every record read
    (max byte base+27) stays inside the TLV for
    count ≤255; `by_system[8]` matches the system<8 gate
    in loc.h. A size-mismatched SV list zeroes the sky
    instead of reading it.
  - Position validity: hacc float-bits refuse sign,
    zero, Inf/NaN exponent; valid also needs lat+lon,
    the satellite technology bit, session_status 0/1.
  - Send side: `loc_send` refuses size >89 into
    frame[96]; put_tlv literal totals (28/18/51/4 bytes)
    fit tlvs[48]/[64]/[8] at every call site, so the
    u8 size casts in the header are safe under the cap.
  - Lifecycle: open validates all transport ops and
    closes on lookup failure; receive checks connected +
    peer node/port before applying. The engine-state
    `changed =` overwrite was examined: within an
    ENGINE_STATE frame no earlier branch can have set
    changed, so no update is lost.
  - Residuals accepted (semantics only): u32 counters
    wrap cosmetically; last_error is not cleared by a
    later success; answers counts malformed frames;
    loc_server ignores service version/instance.
- Harness `tmp/work/loc_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`.
- No code changed, no rebuild. Build26 candidate remains
  current.

## Lx area-6 audit: ath11k layer glue (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/lx.c` (665
  lines) — the kernel services the externally built ath11k
  object (kernel/lx) binds to: memory, the early radio pool,
  register-window mapping, threads/sleep, the TX frame
  queue, the MSI vector dispatch, and weak stubs when the
  object is absent. (The shipped kernel's wifi object
  presence was measured in the wlfw cycle; lx_start's ENXIO
  stub is the absent path.)
- Candidates examined, disproven with numbers:
  - `lx_os_map_registers`: the window check is
    subtraction-form and short-circuit ordered
    (physical<window, then physical−window > window_size,
    then size > window_size−(physical−window)) — no
    underflow at any step; a zero-size window refuses
    every nonzero size. Modelled over window/phys/size
    combinations: accepted ranges never escape the window.
  - Radio memory: size page-rounded; the early pool is
    taken only when it fits and is nonzero, consumed
    exactly once, and restored (or the contiguous block
    freed) on the failure path. A failed pool reservation
    leaves the pointer 0, so the normal path is used.
  - TX queue ring (256 slots): producer refuses full
    (in−out == 256) and length > 1514 before copying;
    the consumer holds its slot until out++ after
    transmit, and in%256 == out%256 only at diff 256,
    which the producer refuses — the in-flight slot
    cannot be overwritten. u32 wrap is exact (diff ≤256).
  - IRQ vectors: attach/enable/disable/count all gate
    vector <32; the arrived handler is registered only
    for first+v (v<32), so `1u << (intid−first)` is <32
    by construction. detach_all clears attached under
    the lock and waits running==0 before masking lines.
  - Sleep deadline: now+converted ns; u64 wrap yields an
    already-past deadline (immediate timeout), the safe
    direction. Firmware length u64→unsigned long is
    width-preserving on LP64.
  - Residuals accepted (driver contract): two concurrent
    irq_attach calls could both start the dispatch thread
    (init is single-threaded; worst one leaked thread,
    pending still xchg-safe); irq_disable reads attached
    unlocked (benign bool); net_attach memcpy assumes
    the caller's 6-byte MAC (ours, both sides).
- Harness `tmp/work/lx_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU; recipes per
  workbench/run.sh): `lx_test` 2 scenarios ok,
  `lx_wpa_test` 6 scenarios ok, `lx_base_test`
  4 scenarios ok.
- No code changed, no rebuild. Build26 candidate remains
  current.

## Sec_ts area-6 audit: Samsung Y771 touch (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/sec_ts.c` (720
  lines). This is A71's shipped touch driver (feature
  touch-sec-ts; gated on boot-arg touchscreen≠0, −1 =
  looking-only). Hand-driven I2C (i2c_gpio.h bounds audited
  in the ft5x06 cycle), DVDD via an SPMI PMIC GPIO (spmi.h
  bounds audited in the buttons cycle). File header: NOT
  RUN ON A PHONE, model-tested only.
- Candidates examined, disproven with numbers:
  - `coordinate()`: finger id (≤15 from the event) refused
    when 0 or > contacts; contacts is gated 1..10 at init
    before the thread starts, so contact[id−1] is always
    inside contact[10]. x/y are 12-bit (≤4095);
    x·65535 ≤2.7e8 fits u32; panel_x/y gated 1..0x1000
    before any divide.
  - `read_events()`: waiting count is event[7]&0x1f (≤31);
    >30 clears the stack instead of reading; the loop
    reads at most left+1 ≤31 events, each a fixed 16-byte
    regs_read into event[16]. Empty/non-report first
    events refuse before the loop. regs_read counts at
    every call site (3/1/16) match their buffers.
  - Init gates: touchscreen present+nonzero, tlmm≠0,
    sda≠scl, address≠0, contacts 1..10, panel 1..0x1000.
    boards.py pins touch_i2c pins 0..255 distinct and
    address 0x08..0x77 (goodix/ft5x06 cycles), so
    ADDRESS≪1 fits u8 and the pin macros cannot be −1.
  - DVDD: channel scan bounded by arb.channels (spmi.h
    caps per version); zero maps skipped; the GPIO is
    written only when system-owned; writes retry dropped
    ×3 with readback compare.
  - Bus record/restore: pins recorded once (atomic
    bus_found) at the first take — always in the board's
    original order, since the pin swap happens only
    after a failed take on those pins; restore is by pin
    number.
  - Thread loop: 375 consecutive read failures end
    polling (reset on any success); waits abort on
    leaving; quiesce spin bounded 100×1 ms, then stops the
    bus and unwedges. Residual accepted: a run's end
    between the AVDD pin read and the powered store can
    leave the pin driven (loader_return context, same
    shape as ft5x06; no memory effect). tick wraps after
    ~397 days — cosmetic.
- Harness `tmp/work/sec_ts_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `touch_sec_ts_test`
  12 scenarios ok.
- No code changed, no rebuild. Build26 candidate remains
  current.

## Sparse area-6 audit: RAM-disk sparse block device (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/sparse.c` (314
  lines); producer `tools/apfs/mksparse.py` magic/format
  cross-checked. /dev/rsp0 serves present-blocks-only
  images out of md0 at boot-arg `apfs_sparse=<offset>`, so
  the real APFS root can be read before UFS exists.
- Candidates examined, disproven with numbers:
  - `sparse_inside()` is division-form with
    short-circuit-guarded subtractions (off≤size,
    start≤size−off, count≤(size−off−start)/each) — no
    product is ever formed; modelled exactly against the
    true fit predicate over 20000 random cases. `each`
    is nonzero at both call sites (sizeof(header); the
    block size after its ≥512 gate; literal 4).
  - Init order: header-fits check precedes header reads;
    block_size (multiple of 512, ≥512), counts and
    present≤count gates precede the data/table fit
    checks; block_count·block_size overflow refused
    before any pointer is formed.
  - `sparse_block()`: blk<block_count; the table span is
    validated (count×4 bytes inside md0) so blk·4 is in
    bounds; slot must be 1..present (0 = absent,
    >present counted bad), so (slot−1)·block_size stays
    inside the validated data span.
  - Strategy: negative blkno and blkno·512 overflow
    refused; exactly-at-end is EOF, past-end EINVAL;
    the copy loop advances ≥1 byte per step (terminates)
    and src+skew+n never leaves its block.
  - DKIOCGETBLOCKCOUNT's product is ≤UINT64_MAX/512 by
    the init gate; the init printf product likewise.
    Read-only is enforced at open (FWRITE→EROFS) and in
    strategy (!B_READ→EROFS).
  - Residuals accepted: hit/miss/bad counters increment
    unlocked (cosmetic); a buffer spanning the device
    end zero-fills its tail instead of short-reading
    (documented design; the APFS reader above issues
    exact-size reads).
- Harness `tmp/work/sparse_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `sparse_driver_test`
  27 scenarios ok.
- No code changed, no rebuild. Build26 candidate remains
  current.

## Input area-6 audit: /dev/hakios-touch queue (2026-12-09, one bug fixed)

- File read in full fresh: `drivers/board/input.c` (323
  lines) — the 512-slot touch sample ring behind
  /dev/hakios-touch, its single-reader open rule, root-only
  writes, the 5-finger exit gesture, and the
  kern.hakios.restart_phone sysctl.
- Confirmed bug fixed (hakios `a88c0f7f`; host regression
  `db5fdf02`): `touch_close` cleared `touch_reader` on ANY
  close. Root's rwtouch opens O_WRONLY, writes samples and
  closes — all while the window server reads — so the
  single-reader slot the open path exists to guard was
  freed by an unrelated close; any app could then open
  O_RDONLY as co-reader and watch every sample (passcode
  touches included, per the file header). The host test
  caught it: scenario `one_reader` failed after the fix
  draft because it modelled the old unconditional clear;
  the scenario now checks a stranger's close keeps the
  slot and only the reader's own close frees it. Fix:
  clear only when `proc_selfpid() == touch_reader` (root
  readers are never recorded, so their closes are slot
  no-ops by construction).
- Candidates examined, disproven with numbers:
  - Ring: 512 slots (power of two); head/tail u32
    wrap-exact (diff ≤512 ≪ 2^31; 512 divides 2^32). Full
    queue drops oldest under lock. Reader copies under
    lock, uiomoves unlocked — safe: the producer can only
    rewrite that slot after 512 newer records.
  - Read: resid < 24 B refused EINVAL before sleeping;
    uiomove exactly 24 B per record. Residual accepted:
    a faulting uiomove loses that one sample (head
    already advanced).
  - Write: root re-checked at write (a handed-on fd from
    root still can't be written by uid 501); type
    range-checked [1,5] before posting; kernel overwrites
    time and clamps x/y to 65535.
  - Exit gesture: finger ≥32 refused before `1u<<finger`;
    armed only on the 4→5 crossing, cancelled on 5→4.
  - restart_phone sysctl: `CTLFLAG_RW` without
    `CTLFLAG_ANYBODY`; kern_newsysctl.c's legacy
    enforcement requires proc_suser on write (verified in
    xnu source), so only root can trigger the PSCI reset.
    Value must be 1.
  - Record line: vsnprintf into a 192-byte buffer.
- Harness `tmp/work/input_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `input_queue_test`
  16 scenarios ok.
- Rebuild: kernel 18421824 B sha256 `aa7b3a06…`; payload
  26908456 B sha256 `2ac345cd…`; full `boot-test.sh build`
  verdict ok. Build27 boot image `2fec4c8d…` at
  `tmp/boot-2fec4c8d.img` (8863744 B) is the current
  candidate.

## Backlight area-6 audit: panel light + DCS backend (2026-12-09, two latent board-data bugs fixed)

- Files read in full fresh: `drivers/board/backlight.c`
  (769 lines), `drivers/board/backlight_core.h` (256
  lines); callers checked (drivers.c init once,
  loader_return quiesce, thermal set_cap, ssc als_report,
  MiniIOMobileFramebuffer soft dim). A71 ships a dcs
  backlight section (min 1, max 0x1a9, 2 bytes, msb-first,
  command mode); reaching the panel still needs the phone.
- Two latent bugs fixed in `tools/boards.py` (hakios
  `6aff7b28`; tooling only, no device code, no rebuild —
  valid boards generate identical headers; boards_test
  86 OK):
  1. [clocks] offsets had no range check. Backlight and
     adreno's display probe map 0x80000 of GCC and 0x4000
     of DISPCC and rd/wr through them at
     gcc_disp_ahb_cbcr / dispcc_mdss_*; a soc.dtsi offset
     past the map (or unaligned) generated a board.h the
     drivers would access outside the mapping. Now:
     gcc_disp_ahb_cbcr multiple of 4, <0x80000; the four
     dispcc_mdss_* offsets multiple of 4, <0x4000. Shipped
     values (a71 0xb00c/0x3000/0x2080; template
     0x27004/0x3000/0x2080/0x2004/0x200c) pass unchanged —
     proven live in the harness sandbox.
  2. backlight `restore` was never compared to `max`;
     quiesce sends raw_restore as it stands (the DCS word
     builder clamps only to the command width), so
     restore > max would leave the panel above its rated
     maximum. Now refused when both are given
     (restore == max accepted; absent = 0 = none, as
     before).
- Candidates examined, disproven with numbers:
  - `bl_light_q16`: level ≥1000 (or any caller value)
    early-returns table[16]; worst in-table level 999
    gives index 15, part 255 — table[i+1] never past 16.
  - `bl_level_to_raw`/`bl_level_to_dim`: u64 products
    (<2^48 even at full u32 range), rounding never
    exceeds raw_max; floor clamped to 256.
  - `bl_log2_lux_q8` at millilux=UINT32_MAX: x+1000 in
    u64 cannot wrap; halving stops in [1000,2000),
    t ≤255, frac clamped ≤255, whole ≤22.
  - `bl_step`: move ≥128 but capped by remaining
    distance; modelled monotone, no overshoot, always
    reaches target (20000 pairs).
  - `bl_thread` starts from user_level≪10; every writer
    clamps user_level to ≤1000 (sysctl incl. negative
    writes → 0xffffffff clamps to 1000; bl_level boot-arg;
    set_cap; auto target clamped in core), so
    goal≪10, now+512 and the by-hand quarter-step all
    fit u32 with huge margin.
  - DCS completeness gate in bl_choose (dsi/dispcc/gcc
    nonzero, raw_min ≠0, raw_max > raw_min, bytes 1|2,
    1-byte max ≤0xff) runs after boot-arg overrides and
    degrades the backend to none rather than running
    half-configured. `bl_dcs_brightness_words` returns
    2 words for both widths into words[4] and clamps raw
    to the command width.
  - bl_backend[8]: PE_parse_boot_argn NUL-terminates on
    every string path (disasm of the shipped kernel's
    _PE_parse_boot_argn_internal: strb wzr at copy end
    and at size−1); real values are ≤4 chars.
  - auto_offset stays in [−1000,940] (both terms
    clamped ≤1000/≥60); sysctl power 0/1/2 normalized;
    DCS waits bounded (20 ms send, 20 s busy cap).
  - Residuals accepted: apply() records shown_level
    before a failed send succeeds (bl_thread retries via
    `behind`); backend/als sysctl names before bl_choose
    read the zero-init profile ("none"/"virtual").
- Harness `tmp/work/backlight_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok` (incl. live sandbox runs of
  boards.py load(): bad gcc/dispcc offsets and
  restore>max refused, shipped values accepted). Host
  workbench (kernel-view setup in `tmp/work/wbufs`, NO
  QEMU): `backlight_test` 10164 checks 0 failed,
  `backlight_driver_test` 33 scenarios ok.
- No device code changed, no rebuild. Build27 candidate
  remains current.

## Audio area-6 audit: /dev/hakios-audio write path (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/audio.c` (360
  lines) + `include/board/audio.h`; both sinks
  (virtio_sound `sound_play`, sound.c `darwin_sink`) and
  both recording callers (sound.c fed kept frames, mic.c
  240-frame chunks) checked in their own files.
- Candidates examined, disproven with numbers:
  - `audio_write`: chunk clamped to 4096 B then rounded
    down to whole frames (≥4 B whenever resid ≥4);
    uiomove either consumes those bytes or errors — the
    loop always progresses. `audio_play` count ≤1024;
    its peak scan reads count·2 ≤2048 samples inside
    frames[2048].
  - `audio_record`: frames-cap and
    rec_used+16+count·4 ≤ rec_size both refused before
    any memcpy. seconds is clamped to 1200 first
    (size ≤ ~233 MB, frames ≤57.6M), count·4 < 2^34 in
    u64, so the fit sum cannot wrap; header blocks (u32)
    cannot wrap before the frames cap stops recording
    (≤57.6M blocks; ≤14M by size at 0-frame writes).
    Callers bounded: play ≤1024, sound fed ≤960
    (nonzero-guarded kept), mic fed ≤240/chunk.
  - Sinks: both return taken = min(count, room) ≤ count,
    so the lost-frames subtraction cannot underflow.
  - `audio_report`: rate division guarded by
    lasted ≥1 s; frames ≥ latest by construction
    (both reset in the same locked snapshot; the next
    play sets frames=latest=count from 0); peak ≤32768
    so peak·100 fits u32; lost·1000 would need
    >1.8e16 lost frames (~12000 years) to wrap u64.
    stretch_last is set before the first report arm in
    the same locked section.
  - ioctl: below >960 (BELOW_MOST) refused EINVAL before
    storing — sound.c double-guards the same bound at
    its sum (:1564); the 8-byte volume struct is one
    kernel-copied ioctl buffer (static-asserted), no
    user TOCTOU.
  - Recording init: alloc failure leaves rec_base NULL
    and loader_sound zeroed — recording no-ops and
    loader_return's cache-clean loop runs zero
    iterations. rec_sound_fed/rec_sound_mic exclusive.
  - Peak scan: −(int32_t)INT16_MIN = 32768 fits int32.
  - Residuals accepted: any local user may write (sink
    drops when full, never blocks — the audio.h design)
    and set volume within the clamped range (0666 node
    by design); generation u32 wraps after 2^32
    settings (cosmetic; sound.c re-reads regardless).
- Harness `tmp/work/audio_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `audio_device_test`
  15 scenarios ok.
- No code changed, no rebuild. Build27 candidate remains
  current.

## Bt_uart area-6 audit: QCOM GENI UART Bluetooth (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/bt_uart.c` (974
  lines) + bt_hci.h/bt_qca.h contracts and
  bluetooth_problems in boards.py; callers are
  hakios_bt_uart_init (drivers.c, boot-arg bt=-1/1/2 +
  feature gate) and bt_host's controller ops. Inactive on
  A71 (no bluetooth feature/section in its board.dts).
- Candidates examined, disproven with numbers:
  - Board data is gated at generation
    (bluetooth_problems): clocks/clock_source/
    vote_register distinct, 4-aligned, <0x60000 with
    clock_source ≤0x5ffec so RCG(+0x14) ends exactly at
    bt_uart's 0x60000 GCC map; votes five distinct bits
    0..31 (the 1u≪votes shifts); pins distinct 0..255;
    supplies 1..8 matching supply_mv (driver also refuses
    supply_count 0/>8, so rail[8] is index-safe).
  - SE offsets are literals ≤0xe30 in the 0x4000 map;
    wrapper+4 in 0x1000; TLMM pins ≤255 (tlmm.h audited
    with ft5x06).
  - uart_init: FIFO depths are 6-bit fields gated ≥4
    before rx_depth−3/−2; sampling is a ways[] literal
    (16/32) so the divider is 4 or 2 (no zero divisor).
  - transmit: packing guarded i+j<length; FIFO-full wait
    bounded 1000 tries, done-wait 1000+length polls; a
    degenerate depth still terminates into
    transmit_failed. Callers: probe/reset/getver literals,
    qca segments ≤BT_QCA_COMMAND_MOST, controller_send
    under bt_host's audited room gate.
  - receive_byte: rx_left ≤4 by construction; an
    overlong valid-count word is discarded; 1e6-try
    backstop plus caller deadline.
  - receive_event into event[258]: length = 3+event[2]
    ≤258 exactly the caller buffer; the %02x log line
    (49 B) always has ≥4 B remaining per write.
  - version_event: length gates precede reads in
    short-circuit order (≥5/≥7), then ≥offset+12 before
    p[0..11]. bt_h4_length reads only present bytes
    (ISO length masked 0x3fff; ACL ≤65540);
    controller_receive checks length>room before
    reading the byte at index have, and refuses room<5.
  - wait_segment's refusal log reads event[5]/[6] only
    when segment_answer returned <0, which requires
    n≥6/n≥7 (258 B buffer regardless). download: a
    >4 GiB file is identified at size 0 → NOT_ONE →
    refused before any (uint32_t)size segment math.
  - Cleanup drains rails by decrement (index always
    <supply_count); resync drop capped 65536 B/50 ms;
    a partial transmit latches tx_lost and
    controller_send refuses for the run.
  - cmd_db/spmi/RPMh helpers are the audited shared
    ones (ddr/buttons cycles); RPMh counts here are 1..3.
- Harness `tmp/work/bt_uart_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `bt_uart_test`
  49 scenarios ok.
- No code changed, no rebuild. Build27 candidate remains
  current.

## Board area-6 audit: board lookup + hw.board sysctls (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/board.c` (164
  lines) + board.h/board_table.h contracts and the
  boards.py generation/validation gates.
- Candidates examined, disproven with numbers:
  - `loader_named`: the /chosen/darwin-board property size
    must equal strlen(name)+1 before memcmp runs, so a
    truncated or overlong loader string can neither match
    nor over-read; names come from the generated table
    (build-time bounded). board_test's almost_named
    scenario covers the near-match refusal live.
  - `hakios_board` lookup-once: found/looked written by a
    racing first pair stores the identical row pointer
    either way (in-source note); an unknown name leaves
    found NULL and hakios_board_has / cpu_groups /
    cpu_group_of / features_text / both sysctl arms all
    NULL-check before dereferencing.
  - CPU groups: domain_cores is uint8_t[4]; boards.py
    gates 1..4 groups of 1..255 summing to platform cores
    (1..8), so first+domain_cores[group] ≤8 in
    cpu_group_of and cannot wrap; both loops stop at
    HAKIOS_CPU_GROUPS=4.
  - `features_text`: HAKIOS_FEATURES_TEXT is generated as
    sum(len(name)+1) over every bit (305 shipped), so all
    names fit; snprintf's would-be length accumulates and
    the loop breaks at ≥size with text[0]=0 first, keeping
    size−at ≥1 at every call. Shipped bits are 0..23, so
    1u≪bit never approaches 32.
  - hakios_board_init's line (160+TEXT) is snprintf-bounded
    and always NUL-terminated (size>0); the log walk stops
    at that NUL.
  - sysctl_board hands SYSCTL_OUT strlen(text)+1 on
    generated NUL-terminated strings or the features
    buffer; arg2 values are the four compiled SYSCTL_PROC
    constants.
- Harness `tmp/work/board_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `board_test`
  10 scenarios ok.
- No code changed, no rebuild. Build27 candidate remains
  current.

## Image area-6 audit: drivers' firmware lookup (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/image.c` (191
  lines); the callee chain into `bsd/miscfs/apfs/apfs_lib.c`
  in the XNU tree followed for apfs_nx_open block_size
  validation, apfs_read_file/read_plain output capping and
  stream_plan covered bounds.
- Candidates examined, disproven with numbers:
  - `mem_read` (APFS dev callback) is subtraction-form
    (off > length || len > length−off) before memcpy — no
    off+len wrap reaches the copy.
  - The NXSB probe memcmp(base+32) runs only after
    length ≥4096, so base+36 is inside the image.
  - Path build refuses snprintf truncation (≥200 B) rather
    than looking up a cut-short path; kept[] paths are
    strlcpy-bounded.
  - kept[64] stays dense: entries are never freed and data
    is stored last under image_lock, so a locked reader
    sees a whole entry or none; a full table refuses a
    copy with ENOSPC before alloc/store, while an in-place
    file still returns without consuming a slot. Returned
    pointers are never freed.
  - fsize is capped (0 or >256 MiB refused) before the
    kalloc_data cast; the copy loop asks for fsize−off and
    advances by got, with zero progress turned into EIO.
    apfs_read_file caps output at the requested length
    (read_plain clamps len to stream_size−off and sets
    *out only on success; stream_plan covered ≤len), so
    got ≤fsize−off and data+off stays in the buffer.
  - In-place form: addr·block_size is formed only after
    addr ≤length/block_size, so the product ≤length and
    cannot wrap; fsize ≤length−addr·bs keeps the file
    inside the image. block_size is validated in
    apfs_nx_open (power of two within
    [APFS_NX_MINIMUM_BLOCK_SIZE, APFS_NX_MAXIMUM_BLOCK_SIZE],
    block_count·bs ≤dev.size) — never zero at the division.
  - hakios_image_file tries md1 then md0, skipping missing
    disks; *size is set only on a found file.
  - Error paths free the copy at its allocation size, fini
    the zeroed cfile, and free nx/vol exactly once.
- Harness `tmp/work/image_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host suite (NO QEMU):
  `workbench/apfs_image_test.sh` EXIT=0, verbatim tail
  `image_file_test: ok` (kernel image.c lookup exercised
  against mkapfs-built containers incl. damaged dirents).
- No code changed, no rebuild. Build27 candidate remains
  current.

## Net area-6 audit: en0/en1 ifnet glue (2026-12-09, one latent UB bug fixed)

- File read in full fresh: `drivers/board/net.c` (439
  lines) + `include/board/net.h`; callers checked
  (virtio_net ring slots, lx queue buffer, cell replies/
  frames), transmitters are the audited virtio_net/wifi/
  cell links.
- One latent bug fixed (hakios `f6a8dfbb`): `trace_frame`
  formed `l4 = ip+4·IHL` unconditionally and compared
  `l4+4`/`l4+14`/`l4+8+12` against end; the DNS walk also
  formed `label+1+len` and `label+2`. For the shortest
  traced frame (cell.c's 42-byte reply[42]) with IHL=20
  the UDP gate formed frame+54 — 12 bytes past the
  caller's buffer. No deref ever occurred there (every
  l4[k]/label read sits behind its gate), so this was
  strict-C UB pointer formation, same class as the
  speaker acf fix. Fixed offset-form: l4 clamps to end
  when the header runs past length, gates become
  (size_t)(end−l4) ≥4 / >20 / ≥14 and
  (size_t)(end−label) >1+len / >2. Harness brute-forces
  old vs new gate outcomes identical for every length
  42..1599 × all 16 IHL nibbles (0 diffs).
- Candidates examined, disproven:
  - trace_frame's length ≥42 gate covers every ungated
    read (frame[12..13], ip[0], ip[9], ip[12..19] at
    offsets ≤33); runs before input_unit's own checks
    but is the stricter gate. Callers pass buffers
    holding ≥length bytes; trace_packet caps its stack
    copy at 192 B.
  - DNS label walk: len<64, fits-frame and fits-name[128]
    (n+len+2<128 keeps the trailing dot in bounds);
    empty name writes name[0]=0.
  - net_output: length ≤1514 and link up, transmit under
    tx_lock, mbuf freed on every path, length cast fits u32.
  - input_unit: length <14 or >1514 refused before
    allocpacket; copyback failure frees + counts a drop.
  - ioctl: media copyout (one int) only when user buffer
    non-NULL and ifm_count>0; MTU writes range-checked.
  - attach: unit<2 bounds net_ifs[2]; uniqueid fits 16 B;
    address is inline uint8_t[6]; double-attach refused;
    failures clear link + destroy lock for retry.
  - net_thread unsigned tick/quiet wraps only perturb log
    cadence / one delay. Residuals accepted: said/names
    counters raced lock-free (lost increment skips a log
    line); up/count fields are best-effort stats.
- Harness `tmp/work/net_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. No dedicated workbench
  test for net.c exists (virtio_net_test is QEMU-only);
  kernel rebuild is the compile check.
- Rebuild: kernel 18421824 B sha256 `058e7139…`; payload
  26908456 B sha256 `063f9ef5…`; full `boot-test.sh build`
  verdict ok. Build28 boot image `deb82937…` at
  `tmp/boot-deb82937.img` (8863744 B) is the current
  candidate; build27 image deleted; payload backup
  `tmp/work/a71.payload.bak-area6net` kept.

## Sta area-6 audit: station-boundary thread (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/sta.c` (577
  lines) + `include/board/sta.h`; producers (apple80211
  join/scan forms, wifi.c file network) and the station
  side (lx_80211 boundary_channels/heard) checked.
- Candidates examined, disproven:
  - `heard_one`: heard[] (128 slots) is written only by
    sta_runs via ops->heard in the scan arm
    (sta_calls=true throughout); the <128 check and the
    locked increment cannot be split by a second writer.
    heard[] is allocated before the thread starts;
    attach(NULL) waits sta_calls==false && sta_reads==0
    before zeroing counts.
  - `hakios_sta_heard`: index<heard_count under lock
    before the copy; count is 0 while heard==NULL.
  - SSID lengths ≤32 at both producers (apple80211 refuses
    0 or >sizeof(ssid); wifi.c hakios_wifi_network zeroes
    an overlong line against the 32-byte destination).
    sta.c's tried-standing memcmp runs only when
    standing.ssid_length == tried_length, inside ssid[32].
  - Channels: attach clamps the returned count to 96
    before memcpy; boundary_channels also stops at
    count<most; reads copy min(count, most).
  - `hakios_sta_state`: sta_reads++/-- bracket ops->state
    under the same wait attach(NULL) uses.
  - Lock-free sta_ops reads (present/powered/address)
    see NULL or the never-freed static lx boundary; a
    stale NULL only defers work. address copies 6 bytes
    from the inline address[6].
  - ask_join's fallback/standing swap is atomic under
    sta_lock (standing set in the same hold); the join
    arm re-checks pending asks before restoring fallback.
    rejoin_tries wraps only after 2^32 rejoins (cosmetic).
  - Sleep deadlines recompute the nearer of
    rejoin_at/quality_at each pass; a passed rejoin with
    no standing network clears rejoin_at (no busy spin).
  - hakios_sta_country: NULL alloc → false; only A-Z pairs
    copied with NUL.
  - Residuals accepted: the unlocked single-writer/static
    reads above, as noted in-source.
- Harness `tmp/work/sta_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `station_test`
  17 scenarios ok.
- No code changed, no rebuild. Build28 candidate remains
  current.

## Nas area-6 audit: QMI NAS parser/client (2026-12-09, zero confirmed bugs)

- File read in full fresh: `drivers/board/nas.c` (197
  lines) + `include/board/nas.h`; caller is mpss's
  nas_changed via the QRTR client. Inactive on A71
  (modem-gated, as loc).
- Candidates examined, disproven:
  - Frame gate: length ≥7 covers le16 at +3/+5;
    payload_size must equal length−7 exactly.
  - TLV walk: <3 bytes remaining refused before type/size
    reads; size>remaining refused before value reads; at
    advances by 3+size ≤length — always terminates.
  - Result TLV: size==4 before le16. Serving TLV (0x24/1):
    size<5 short-circuits before value[4]; size≥5+value[4]
    covers the log's value[5]. PLMN TLV (0x10): same
    short-circuit; name copy ≤31 bytes reads value[5+i]
    at indices <size, NUL-terminates in operator_name[32];
    non-printables become '?'.
  - Signal TLVs size-gated before reads (0x17≥4/value,
    0x14≥6/value+2, 0x13/0x12≥1/value[0]); level stored
    only in [-150,-30].
  - strcmp on operator_name: both sides from zero-init
    states (open zeroes, server-gone resets) and every
    write NUL-terminates within [32].
  - Client: open NULL-checks ops, closes idempotently on
    lookup failure; poll refuses disconnected/NULL port,
    u16 transaction skips 0 on wrap; receive forwards
    only the connected peer's frames.
  - Residual accepted: the first-4 log counter is a plain
    static, serialized by transport callbacks (nas.h).
- Harness `tmp/work/nas_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host workbench (kernel-view
  setup in `tmp/work/wbufs`, NO QEMU): `nas_test`
  4 scenarios ok.
- No code changed, no rebuild. Build28 candidate remains
  current.

## Qmi area-6 audit: QMI codec + handle layer (2026-12-09, zero confirmed bugs, fresh re-read)

- File read in full fresh: `drivers/board/qmi.c` (1119
  lines, both OS shims). Callers are ath11k's qmi.c
  (compiled as-is, lx) and mpss; modem/Wi-Fi gated.
- Candidates examined, disproven:
  - put/get_number are subtraction-form (end−at<count
    refused) and cursors advance only by checked counts.
    bytes[8] in put_number and load/store's 8-byte default
    are reachable only with sizes {1,2,4,8} (is_number
    gate) or literal 1/2/4 callers.
  - Encode: header and per-TLV reserves checked before
    the cursor advances; >0xffff TLV/message refused after
    (writes stayed put-bounded inside the caller buffer);
    VAR_LEN counts gated ≤elem_len (and ≤255 for 1-byte
    counts); unterminated strings refused (deliberate
    deviation from Linux, header comment).
  - Decode: said-length and each TLV's end gated before
    the cursor advances; unknown TLVs skipped; element
    reads refused past their TLV's end; string decode
    refuses value≥elem_len (NUL room) and value>remaining
    before memcpy; counts gated ≤elem_len before the u32
    count store.
  - qmi_receive: the length gates short-circuit before
    header[5..6] are read; replies must match a live
    transaction's id, message id, and origin node/port.
  - Lifetime: enter() bumps users under the state lock
    after the handles-lock lookup; release clears sock,
    drains+ wakes transactions, then waits users==0 under
    the same lock — a pre-clear enter() slipping into the
    wait is seen on recheck and leaves via its dead checks.
    Port closed only after users==0. Double release sees
    sock NULL.
  - Txn id search skips 0xffff, wraps, and returns
    −ENOMEM after a full fruitless cycle (terminates).
  - send_request marks the transaction sent under lock
    before transport->send; wait_ms re-reads monotonic
    time each pass and reads done/result after release
    drained the list.
  - Residuals accepted: hakios_qmi_connect bypasses
    enter() (setup-path contract); qmi_server could
    double-add under a hypothetical concurrent transport
    (callbacks serialized per qrtr contract); ei tables
    and caller struct sizes are trusted kernel data.
- Harness `tmp/work/qmi_audit_test.py` (kept):
  `HARNESS ok`, `verdict: ok`. Host suite (NO QEMU):
  `workbench/qmi/run.sh` EXIT=0, verbatim tail
  `66 checks, 0 failed` (ath11k tables subset not run:
  no ath11k sources on disk — find over a71 empty).
- No code changed, no rebuild. Build28 candidate remains
  current.

## Area 1 fresh audit: bootloader loader (2026-12-09)

- Inventory: every file of the loader read in full this cycle —
  `loader.c`, `efi.h`, `identity.h` (generated), `src/*.c` all 28,
  `src/conventions.h`, `src/platform.h`, `src/xnu.h`, `src/block_page.h`
  (pre-checkpoint read, unchanged), `build.sh`, `mkboot.py`,
  `mkidentity.py`, `mkpayload.py`, `dts/a71/board.dts` storage{},
  `dts/a71/board.toml`, boards.py storage schema/validation/gen, and
  the generated `platforms.h`/`board_table.h`. No unread files.
- Bugs fixed (hakios `db0dd004`, +36/−2):
  1. `dsu_read` (dsu_place.c) passed a piece cut at a mid-block extent
     end to `read_blocks` in non-whole blocks. Simulated old pieces for
     extents [(16,7),(1000,16)] sectors, bs 4096: `[(8192, 3584),
     (512000, 4608)]` — 3584 % 4096 != 0. Now pre-validates every piece
     boundary before reading, mirroring `dsu_write`.
  2. `oem dsu load` inline loop (dsu.c) had the same piece defect
     (simulated first piece 3584) and its misaligned-extent FAIL
     returned without clearing `resident_rd_size`, leaving a stale
     image claimed resident. Pre-check added; reset before the loop.
  3. `pac.c` MULTI-chain gate formed `&cs->page_start[idx]` (idx up to
     65535, i.e. up to ~131110 B past `cs`) before checking bounds.
     Now offset-form; brute-force gate equivalence old==new for all
     idx 0..65535 sampled with cs_size/avail corners.
- Candidates examined and disproven with numbers: `kernel_layout`
  gates (cmdsize >= 8, %8, <= end-at; segment >= 72) close every pac
  walk (`find_segment`, section room subtraction); `parse_payload`
  entry-vs-remaining and text NUL checks; DT writer overflow latch +
  depth cap 16; `choose_window` exclusion without sums;
  `block_start`/`block_gpt_fallback` parts caps (160, trailing-unit
  appends exactly fit), CRCs verified; write gate (`part ==
  block_write_part`, lba >= 2042368, kept-table bounds);
  `block_is_darwin` GUIDs/LBA/unit/block_size/read-only all refused
  otherwise; `logstore` compose caps; `dsu_extents` total bound
  4096 extents x 229907128 sectors x 512 = 482234079379456 < 2^64;
  `identity_from_blob` at<=size invariant; identity.h props in bounds
  (root 7/100 B, product 52/368 B, camera 31/124 B, offsets
  sequential); ufs_survey super gate short-circuits before header
  deref and 16384 tables cap bounds dumps inside the 256 KiB buffer;
  `ufs_hash_partition` want % bs == 0 for bs 512/1024/4096.
- Storage chain verified end to end: board.dts storage{} ==
  generated platforms.h `.own` == board_table.h `.storage`:
  first 2475264, last 31218654, write_first 2042368, blocks
  28743391. Both GUIDs `1B81E7E6-F50D-419B-A739-2AEEF8DA3335` in
  type and unique slots, as recorded from sgdisk partition 32
  (`docs/darwin-root.md`); if that record is wrong the write gate
  refuses, never writes — re-pull owed with device.
- Residuals accepted: `oem dsu load` final round-up can read < 1
  block past `want` (bounded by RESIDENT_RD_RESERVE); `run.c`
  `loader_return_after=` parse has no token boundary check (payload-
  trusted, cosmetic); media `last_block` near 2^64 from lying
  firmware bounded by `read` deriving from capped `bytes`.
- Harness `tmp/work/boot_audit_test.py` (kept): pre-fix EXIT=1 with
  exactly the 3 source asserts failing; post-fix verbatim
  `FAILURES: none`, `verdict: ok`. Host test
  `workbench/tools_test.py` BOOT_LINE_LENGTH compare: `Ran 1 test`,
  `OK` (TMPDIR in project tmp, no QEMU anywhere).
- Rebuild: loader built clean (94208 B, sha256 `ae8d2f81...5477`),
  swapped into a71.payload via `tmp/work/swap_loader.py` (non-loader
  entries byte-identical asserted; backup
  `tmp/work/a71.payload.bak-area1boot`). Payload 26908968 B sha256
  `8b3ef349...bd3`; kernel entry unchanged `058e7139...fd6`.
  First `boot-test.sh build` correctly refused: `FAIL loader in the
  payload equals loader.efi on disk — payload 93ea27d1fe4e4a04`
  (UniXNU packs a71.payload verbatim; the swap is the step that
  refreshes it). Second build EXIT=0, all steps `verdict: ok`,
  boot.img 8863744 B sha256
  `5f2f6d58ced59fb2bacc61dd1c1e6e473403f0363c5fb2f6797aef7eab5298cd`
  at `tmp/boot-5f2f6d58.img`; build28 candidate deleted.

## Area 2 fresh audit: UEFI a71Pkg (2026-12-09)

- Inventory: all 27 files of `a71/uefi/Platforms/Samsung/a71Pkg`
  (canonical copy; `uefi/` checkout is the installed copy, verified
  byte-identical before edits) read in full — HakiShim.c (559),
  DecompressDxe.c (133), A71KeysDxe.c (599), A71KeysCore.c (168),
  A71KeysCore.h (103), ConfigurationMapLib.c (62),
  SecLogSerialPortLib.c (135), MemoryMapLib.c (116), a71.dsc, a71.fdf,
  a71.dec (0 B), 6 .inf files, Include/APRIORI.inc + DXE.inc +
  RAW.inc, RawFiles/panel XML + uefipil.cfg. No unread files except
  binary stock drivers under `Binaries/` (opaque firmware payloads,
  not source in this repo).
- Bugs fixed (hakios-devices, code in a71Pkg + host test shim):
  1. HakiShim `StartLoaderMapped` silently skipped any PE section
     whose raw/virtual range fell outside the entry or image, then
     called the entry point into a partially-mapped loader. Now a
     nonzero section outside either bound frees the pages and returns
     `EFI_UNSUPPORTED` (zero-size sections still skipped).
  2. A71KeysDxe `StartInput`: on `InstallMultipleProtocolInterfaces`
     failure the code freed the context pool while a partially
     installed handle could still publish `&Ctx->TextIn` pointing
     into it. Now uninstalls the same interface list (guarded on
     handle != NULL) before the Fail path frees anything. Host glue
     test fake gained `UninstallMultipleProtocolInterfaces`, models
     partial-install-creates-handle, and TestInstallFailure asserts
     exactly one uninstall.
- Candidates examined and disproven with numbers: HakiShim XNUP walk
  (End = 8 + declared refused past PayloadSize; per-entry
  `length > End - At - 24` breaks before advance; pad16 advance
  cannot wrap at ≤64 MiB window); header gate (e_lfanew + NT headers
  ≤ LoaderSize, SecOff + sections*40 ≤ LoaderSize subtraction-form,
  SizeOfHeaders ≤ SizeOfImage ≤ 0x4000000, entry RVA < SizeOfImage);
  relocation walk (dir bounds subtraction-form, block ≥ 8 and ≤
  remaining, DIR64 target + 8 ≤ SizeOfImage). A71KeysCore simulated:
  press fires at poll 2, release needs 4, bounce-back in between
  resets count with no double fire, queue usable capacity 7 of 8
  (Next==Tail drop), EFI_ERROR keeps Stable (0xFF sentinel never
  pressed in all three hardware readers). SecLog: stale index ≥
  capacity reset, per-byte wrap, final index ≤ capacity (0x1FFFF0)
  simulated. DecompressDxe: GetInfo gate runs
  before legacy 3-arg decompress, undersized destination/scratch
  refused. ConfigurationMapLib: 32 entries, TzApps
  0x86D00000+0x04B00000 verbatim from xbl.elf comment values.
  MemoryMapLib: 69 regions; overlaps exactly the 4 known nested
  MMIO pairs from stock XBL (IMEM Base/Cookie, GPU_CC/CPR,
  DISP_CC/MDSS, QTIMER/WDT) — no Conv region overlaps a Reserv
  region; FD region 0x9FC00000+0x300000 matches build FD_BASE/SIZE.
  a71.dsc: `PcdImageLargeAddressLoad|FALSE`, FD stack/FB PCDs as
  recorded. a71.fdf/APRIORI/DXE/RAW: stock A71 DXE set only (own
  UFSDxe, phoenix binary explicitly excluded by comment), ABL
  absent from [AUTO]/[RETAIL] load lists in uefipil.cfg.
- Harness `tmp/work/uefi_audit_test.py` (kept): pre-fix EXIT=1 with
  exactly the 2 source asserts failing (plus one harness miscount,
  69 vs assumed 78, corrected to the parsed 69); post-fix verbatim
  `FAILURES: none`, `verdict: ok`. Host suite (NO QEMU):
  `a71/scripts/keys-test.sh` EXIT=0, verbatim `keys: all checks
  passed`, `glue: all checks passed`.
- Rebuild: first `boot-test.sh build` EXIT=1 at the keys glue test
  compile (`'EFI_BOOT_SERVICES' has no member named
  'UninstallMultipleProtocolInterfaces'`) — fixed in the test shim
  above, re-ran keys-test EXIT=0, then full build EXIT=0, every step
  `verdict: ok`. a71.payload byte-identical to Area 1
  (`8b3ef349...bd3`, kernel `058e7139...fd6`) — firmware-only change.
  boot.img 8863744 B sha256
  `bc95982eebfb506a5acc8b4c0911d04818c7979ef4174836b0c14ebd551529dd`
  at `tmp/boot-bc95982e.img`; Area 1 candidate deleted.

## Area 3 fresh audit: userdata/darwin (2026-12-09)

- Inventory read in full: `hakios/darwin/tools/darwin-write.py`
  (408, canonical — docs run it from the hakios checkout; the
  `hakios-devices/darwin/` mirror is stale by the standing
  not-synced pattern and differs by exactly the two prior fixes),
  `scripts/mk-ramdisk-userdata.py`, `scripts/repack-userdata.py`,
  `scripts/verify.py` `cmd_darwin` (2371-2451) plus its constants.
  Other `darwin/tools/*` (aea/fips26/frames/mkimage26 etc.) are
  iOS-image tooling outside the userdata write path; not re-read
  this cycle.
- Bugs fixed (hakios `e37f77a`, +20/−4, host tool only — no rebuild,
  nothing in the payload changes):
  1. `cmd_selftest` still read the GPT as a fixed 3 blocks while
     `identity()` (since `d9301f88`) reads the table to the header's
     size. On a 128-entry GPT the selftest's 3-block read is short
     (`n*esize > len(raw)-BS`) and `check_gpt` refuses spuriously.
     Simulated: 128-entry GPT fails check_gpt at 3 blocks, passes
     header-sized; 32-entry passes both. Selftest now mirrors
     `identity()` (header block, plausibility caps 0<n≤4096,
     32≤esize≤4096, ent_lba≤1024, table to `need` blocks) and
     returns FAILED cleanly if the read cannot be assembled.
  2. `check_gpt` CRC'd `hdr[:hsize]` with no bounds: hsize > 4096
     truncates the slice, hsize < 20 extends the bytearray via the
     CRC-field zeroing slice-assign. Now refuses hsize < 92 or
     > BS ('GPT header size %d implausible') and CRCs 92 bytes.
  3. `load_identity`: a non-string `node` in darwin.json raised an
     uncaught TypeError from `re.fullmatch` (traceback, still
     fail-closed). `isinstance(node, str)` guard added.
- Candidates examined and disproven with numbers: `blocks_ok`
  (0+1374208, 1374208+665600, 2039808+2560 all ≤ 2042368; last block
  2042367 ok, +1 refused; zero/negative refused); `number()` ASCII
  loop (Unicode digit '٤٢' refused — the old isdigit+int accepted
  it, already fixed); `check_gpt` field equality (number/type/
  unique/first/last vs darwin.json, overlap scan, both CRCs,
  ent_lba==2/esize==128 re-check after the header-sized read);
  `guarded()` shell (node regex `/dev/block/[A-Za-z0-9]+` admits no
  shell metachars, bytes int, DEV/TMP constants — dd target never
  from argv); write path (DARWIN_WRITE=yes, phone-side sha256 of
  the pushed copy, identity() twice, readback sha256 must equal);
  UNIT derivation sda32→sda; verify.py `cmd_darwin` ran host-side:
  `verdict: ok` (LBAs 2475264..31218654, SYSTEM_END == write_first
  == 1374208+665600+2560 = 2042368, node partition number matches).
  `verify.py darwin` verbatim tail: `verdict: ok`.
- Harness `tmp/work/darwin_audit_test.py` (kept): pre-fix EXIT=1
  with exactly the 3 fix asserts failing; post-fix verbatim
  `FAILURES: none`, `verdict: ok`. Module imported host-side
  (HAKIOS_BOARD=a71): synthetic 128/32-entry GPTs pass check_gpt,
  hsize 8192/10 refused, blocks_ok/number gates verified against
  the real functions. No QEMU anywhere.
- No rebuild: darwin-write.py is not shipped in the payload.
  Build candidate `tmp/boot-bc95982e.img` remains current.
  Stale-mirror note: `hakios-devices/darwin/tools/darwin-write.py`
  still lacks `d9301f88`+`3c03921e`+this fix; canonical use is
  from the hakios checkout per `docs/darwin-root.md`.

## Area 4 fresh audit: timer/exec (2026-12-09) — zero confirmed host bugs

- Scope read this cycle: `init/init.c` exec sites (536-594,
  2260-2313), clock floors (1623-1655, 1990-2010), `test_time`
  (2383-2396); `init/child.c` + `init/stage0.c` in full;
  `lib/libmini/mini.c` in full (644), `mini.h` syscall numbers +
  timeval, `start.S` fork/syscall stubs; patch 0002 timer hunks
  (hakios_timebase, ml_set/get_decrementer, CNTKCTL mask), patch
  0006 errtrace/exec hunks; xnu tree `pe_identify_machine.c:174`
  (timebase24 set) and `osfmk/arm64/cpu.c:1193` (wfe_mode gate,
  upstream). Sections of init.c outside exec/time/clock paths not
  re-read this cycle (Area 5 territory, audited there).
- Numbers: libmini `usleep` elapsed math is exact mod 2^64 for all
  sec/usec combinations tested (signed subtractions cast per-term;
  cross-second negative usec diff wraps to the correct total);
  200 ms boundary case exact. Decrementer set `(dec*4+4)/5` never
  early (`hw*5 >= dec*4` checked to 2^31-1, 64-bit mul no overflow);
  get-back `hw + hw/4` roundtrip error over dec 0..200000 is only
  {0: 160001, +1: 40000} — at most one 24 MHz tick overstated,
  ≤41 ns, harmless. init `test_time` formula: cross-second
  truncation toward zero rounds 199.5 ms to 200 ms, inside the
  [190,1000) check window. errtrace name copy bounded
  (`colon-spec > MAXCOMLEN` refused before memcpy).
- Built-kernel evidence re-read fresh (unstripped kernel,
  llvm-objdump): `_ml_set_decrementer` at fffffff007579ff0 computes
  `(x0<<2)+4` scaled by magic 0x3334... (unsigned /5), `csel` gated
  on the `hakios_timebase_24` byte; `_ml_get_hwclock` returns
  `hw + (hw>>2)` gated on the same byte. Matches patch source.
- Sidesteps confirmed in tree: libmini usleep busy-waits on
  gettimeofday with a `ponytail:` comment (restore select() sleep
  when PPI27 delivery is proven); `wfe_mode=0` boot arg gates idle
  WFE in upstream cpu.c. Exec errno path: both init exec sites
  print numeric errno (`execve failed: %d`), so the device photo
  after flash gives the EFAULT root-cause number directly.
- Harness `tmp/work/timer_exec_audit_test.py` (kept): verbatim
  `FAILURES: none`, `verdict: ok`, EXIT=0 (two initial harness
  expectation errors corrected: test_time cross-sec rounding,
  wfe_mode located in xnu cpu.c not patch 0002). No code changed,
  no rebuild. Candidate `tmp/boot-bc95982e.img` remains current.
- Still device-only (unchanged): PPI27 runtime delivery, exec
  EFAULT root cause (numeric errno from rebuilt init on device).

## Area 5 fresh audit: init/libmini (2026-12-09) — 1 bug fixed

- Inventory read in full this cycle: `init/init.c` (2522, all
  chunks), `init/var_store.c` (2276), `init/child.c`,
  `init/stage0.c`, `init/stage0dsu.c`, `lib/libmini/mini.c` (644),
  `lib/libmini/mini.h`, `lib/libmini/start.S`. `mini.c` printf
  internals were read in the prior Area 5 cycle and are covered
  by the harness source asserts here; not re-read line by line
  this cycle.
- Bug fixed (hakios `d3590050`, init.c +9): `var_apfs_format`
  validated each template run inside the loop that wrote it,
  despite its own comment ("the whole of it checked before
  anything is written"). A hash-valid template (the FNV is over
  the file as shipped — a build-side run-table bug keeps a valid
  hash) whose late run fell outside the volume left a partial
  volume on the flash, and block 0 could read back `NXSB` next
  boot, mounting a half-written volume. All runs are now
  bounds-checked in a first loop before the first pwrite (the
  write loop keeps its own check).
- Candidates examined and disproven with numbers:
  - `parse_number` (init.c:614 radix 8/10, var_store.c:390):
    saturates at INT_MAX before overflow (harness vectors:
    '755' octal, stop-at-8, 40×'9' → INT_MAX); every caller casts
    to int (mode/uid/gid/watch seconds).
  - `decimal_at_most` (init.c:636): callers' max ∈ {86400
    MAX_SLEEP, 4102444800 EPOCH_2100}, both > 9, so (max−digit)
    never negative; saturates at exactly max (harness boundary
    86400/86409); sleep loop seconds*5 ≤ 432000 fits int.
  - `join`/`in_image`/`path_join`: length-checked, return empty
    on overflow (boundaries simulated); every strcpy site fed
    by them has inputs bounded well under the destination
    (flash_root devpath gate strlen(dev)+5 < 96 at entry;
    cryptex name/at/spec are constants; staged-apps name
    < 256 into 400/800-byte buffers).
  - `read_whole` (init.c:916): loops to size−1, one-byte probe,
    backs to last newline; simulated short/long/no-newline.
  - bplist walk (init.c:1676-1875): `bplist_open` caps
    objects ≤ (len−32−table)/offset_size so offset reads stay
    < len−32; count ≤ 0xffffff; key memcmp gated by
    at+head+key_len ≤ table; date read gated at+9 ≤ table;
    delta = head−new_head+2·rs never underflows — enumerated
    counts 1..200000, head(count) ≥ head(count−1) always
    (monotonic size brackets 1/2/4 bytes).
  - var_store `out_flush(last)` pad: BUFFER 4 MiB is a BLOCK
    multiple, so padding any buffered ≤ BUFFER stops at
    ≤ BUFFER (index inside the mmap); `already` reads n ≤ BUFFER.
  - var_store streaming: `in()` refuses n > stream_left before
    touching the device; want clamped to stream_limit−at;
    read_head rejects bytes > SLOT_BYTES−BLOCK, which also caps
    `erase`'s round-up (no 64-bit wrap: ≤ 2 GiB + 4095).
  - xpack packing (var_store.c:875/899/915/934): all four pack
    sites guard used+8+namelen+vlen against XPACK (512 KiB)
    before memcpy; exact-fit/one-past simulated.
  - `glob_n` (var_store.c:304, var_store_skip patterns): '['
    range branch lacks a *text≠0 test, but lo ≥ 1 for any
    bootarg-sourced pattern char, so NUL fails ≥ lo; patterns
    are operator bootargs, not file input (self-DoS only).
  - `run_command` argv[64]: guard at argc==63 refuses the line
    before overflow; ">>" and "&" stripping bounded by argc>2/1.
  - `list_tree` recursion: depth ≤ 3 from caller, ≤32 subdirs,
    full < 64 for recursion, path-length checked before strcpy.
  - `configure_vnodes`: memsize/65536+1024 vs MAX_VNODES 32768
    compares in u64 before the int cast.
- Harness `tmp/work/init_audit_test.py` (kept): pre-fix verbatim
  `FAILURES: ['var_apfs_format validates all runs before first
  pwrite']`, `verdict: FAIL` EXIT=1; post-fix `FAILURES: none`,
  `verdict: ok` EXIT=0. Regressions fresh this cycle, each
  `verdict: ok`: init_overflow_test, darwin_audit_test,
  timer_exec_audit_test, boot_audit_test, uefi_audit_test.
- Rebuild: init/child/stage0/var_store recompiled (xnu-clang,
  build.sh flags), unixthread.py converted (init pc
  0x10000bd40), mk-ramdisk-userdata.py 8388608 B OK,
  repack-userdata.py asserted kernel identical, non-ramdisk
  payload entries byte-identical (loader/kernel/cmdline/
  identity SAME); payload 26908968 B sha256 `8054620e…`.
  Full `boot-test.sh build` EXIT=0, 6× `verdict: ok`;
  boot.img 8863744 B sha256
  `ec05ff44bf439e4bcaf9836045e17426d04bf8a6f4b8b5d6f909e44547a26e38`
  at `tmp/boot-ec05ff44.img` CURRENT (bc95982e deleted).

## Area 6 continuation fresh: ufs write gate (2026-12-09) — zero confirmed bugs

- Scope re-read fresh: `drivers/board/ufs.c` write paths
  (gate at 657-718, var window 735-839, setup refusal at 1992),
  `drivers/board/ufshc.c` write refusal/window (330-407,
  1076-1119). Loader-side gate (own_partition) was Area 1 this
  cycle; the three gates share board storage{} write_first.
- Numbers (harness sims mirroring C short-circuit order,
  nbs=4096, WF=2042368, partition 28743391 blocks): first
  writable block ok; last cryptex block (WF−1) EROFS; block 0
  EROFS; last partition block ok; len past end EROFS (offset ≤
  bytes checked before bytes−offset, no wrap); offset past end
  EROFS. Native window [3145728, +8388608 blocks): edges inside
  ok; F−1, E, E−10+11, and lba=2^64−1 all refused (lba ≥ end
  short-circuits before end−lba). `ufshc_set_write_window`
  refuses lun ≥ 8, end ≤ first, end > 2^32, and any second
  differing window (EPERM); no-board UFS_WRITE_FIRST =
  UINT64_MAX refuses every write here even before the setup
  refusal at ufs.c:1992 (loader page write_first mismatch).
- Harness `tmp/work/ufshc_audit_test.py` (kept, extended this
  cycle with the gate sims): verbatim `HARNESS ok`,
  `verdict: ok`, EXIT=0. Regressions run fresh this cycle
  (Area 5 rebuild): init_overflow/darwin/timer_exec/boot/uefi
  audit tests each `verdict: ok`.
- No code changed, no rebuild. Candidate
  `tmp/boot-ec05ff44.img` remains current.

## Area 1 fresh re-audit: bootloader (2026-12-09, second fresh pass) — zero confirmed bugs

- Inventory read in full this cycle: loader.c (132), run.c (911),
  payload.c, devicetree.c, usb.c, commands.c (428), pac.c (435),
  othercore.c (509), othercore_start.c (221), ufs_service.c (473),
  ufs_block.c (301), ufs_survey.c (318), window.c, logstore.c,
  identity_given.c, return.c, ramfb.c, unit.c, watchdog.c,
  console.c, charger.c, charger_start.c, download.c, exception.c,
  nvram.c, partition_named.c, own_partition.c, dsu.c, dsu_place.c,
  dsu_extents.c, dsu_write.c, base.c, conventions.h, platform.h,
  xnu.h, block_page.h, efi.h 160-276, board.dts storage{}.
  Not re-read this cycle (reason): efi.h 1-159 (UEFI typedefs;
  fields load-bearing here cross-checked: media struct + EXC_CTX
  indices vs EDK2 EFI_SYSTEM_CONTEXT_AARCH64 — FP=29, LR=30,
  SP=31, V regs 32..95, ELR=96, SPSR=97, ESR=99, FAR=100, exact
  match); build.sh/mkboot.py/mkidentity.py/mkpayload.py and
  generated platforms.h/board_table.h (unchanged since prior
  cycle's full read; harness asserts their generated bounds).
- GPT backup hunt (rule 3): find over /home/signalss for
  *gpt*/*partition*/*sgdisk* backups outside UniXNU/out — none
  found (only darwin_gpt_test.py harness + unrelated files).
  GUIDs/first/last survive in board.dts storage{} (type AND
  unique `1B81E7E6-F50D-419B-A739-2AEEF8DA3335`, first 2475264,
  last 31218654, write_first 2042368) matching the sgdisk
  partition-32 records in docs/darwin-root.md:150,157-158.
  Re-pull on device return still owed; write gate refuses
  safely if the record is wrong.
- Candidates examined and disproven with numbers:
  - run.c lowdma text: LOW_DMA_SIZE 0x8000000 → 128 MB; final
    k=32 (+NUL 33) ≤ text[48]; hundreds digit '1' (mb<1000).
  - dt_prop/dt_begin name literals in run.c: max 30 / 19 chars,
    both < 32-byte field; cpu name '0'+i with cpu_count<8 guard.
  - fastboot download: total parsed radix-16, refused if
    total>limit (download_room: to==1 before<area checked,
    room=area−before; to==2 patch_at<resident checked) before
    any rx; usb_tx callers all chunk ≤ USB_CHUNK (1 MiB) or
    ≤63 B replies. cmd buffers 128 B, rx clamped 511→127.
  - screenshot staging: geometry gate gw,gh ≤8192, gs ≤65536
    & ≥4·gw; cache-clean loop terminates immediately if
    shown+staged_len wraps (at starts above the wrap point).
  - logstore compose: log_len ≤32767 (console.c:48 cap) so
    sizeof(out_buf)−n−KERNEL_PART_ROOM (33344) cannot underflow
    at :93; media block_size is u32 so (klen+bs−1) and
    kblocks·bs cannot wrap (klen ≤ KERNEL_LOG_MAX 0x100000);
    staged len round-up bounded by last_block·bs gate :171-172.
  - ufs_service listing loops all guarded: nunits<16 (:116),
    parts+nunits<160 (:140,:149), GPT fallback
    parts+local+1+16<160 (:61) → block_keep_last's parts−1
    index always ≥0 and <160. block_poll: count≤BUFFER/bs and
    count≤kept.blocks−lba at :373-375 before bytes=count·bs;
    write gate part==block_write_part && lba≥WRITE_FIRST,
    RAW_GPT and DSU writes refused.
  - GPT fallback/survey header reads: header_size 92..512
    gated before CRC; count≤160, entry 128..4096; bytes and
    round-up read both fit BLOCK_BUFFER_SIZE (4 MiB) checked
    :53/:158-survey; entries_lba>last_block short-circuits
    before (last+1−entries_lba)·bs.
  - ufs_survey liblp dump: slot gate 12288+(slot+1)·max_size
    ≤262144 before header deref; tables_size ≤16384 caps dump
    end ≤12288+slot·max_size+256+16384 ≪ buffer in all cases
    (max_size<header_size u32 wrap neutralised by the 16384 cap).
  - window choose_window: lo align-up wrap → allocate_pages
    AllocateAddress fails → return 0 (fail-safe); desc_size=0
    would hang print_memory_map (UEFI spec guarantees
    ≥sizeof descriptor; firmware is UEFI core itself).
  - dsu_parse: room≥4352 before room−4096−header_size;
    po+pn·ps / eo+en·es in u64 ≤ tables_size; entry reads
    within ps≥52/es≥24 minima; extents pre-validated
    (sector ≤ userdata_sectors−count each) before any stored.
  - dsu_write/dsu_read/dsu load: whole-block prechecks before
    first transfer (this cycle's Area 1 fixes re-verified in
    place); offset+n ≤ dsu_bytes by gate at entry, no wrap.
  - identity_from_blob: size≤0x8000 enforced by caller before
    the walk; length≤size−at−36 per prop; at>size caught :119
    before next iteration's size−at; count∈[1,128] per section.
  - pac.c: fixup data bounds short-circuit (:294), starts
    ≤datasize−4, seg_count fit check, MULTI entry_at+2 vs
    cs->size and vs data_end (Area 1 fix re-verified);
    pac_sign_chain off>vmsize gate each step.
  - othercore log reads: kernel_log_believable span check
    total ≤ ram_size−(log_pa−win_base) with log_pa−win_base
    < ram_size proven by the field loop; reverse() ranges
    gated ring_at<log_ring; compose_live_log PUT macro refuses
    when n≥room before room−n.
  - return.c ctx offsets vs enum arithmetic: LOG_PA 216,
    REASON 232, ELR 248, LR 264, TPIDR_EL1 280, SP_EL0 304,
    ICC_PMR/IGRPEN1/BPR1 344/352/360 — all match.
  - device_path_bytes: walk capped 1024 B / 64 nodes, len≥4
    and len≤1024−n checked before advancing; residual:
    early-node reads trust firmware's own path buffer length
    (no size source exists in the protocol) — stock paths are
    well-formed; recorded, not fixable here.
  - unit_seed_from_args: key match stops at NUL; digits≠16 or
    non-hex refused; value wrap harmless (result discarded).
- Harness `tmp/work/boot_audit_test.py` (kept, extended this
  cycle with lowdma/dt-name/cpu-name/usb-chunk/download-gate
  sims): verbatim `FAILURES: none`, `verdict: ok`, EXIT=0.
- No code changed, no rebuild. Candidate
  `tmp/boot-ec05ff44.img` remains current.

## Area 3 fresh re-audit: userdata/darwin (2026-12-09) — zero confirmed bugs

- Inventory read in full this cycle: `hakios/darwin/tools/darwin-write.py`
  (424, canonical), `scripts/mk-ramdisk-userdata.py` (85),
  `scripts/repack-userdata.py` (63), `drivers/board/ufs.c` (2160, full),
  `docs/darwin-root.md` (281, full), `init/init.c` flash_root/mount_cryptex
  115-329 + stage0.c container mount, `firmware/a71/darwin.json`,
  `tools/boards.py` storage{} validation + generation sites.
  Not re-read this cycle (reason): other `darwin/tools/*` (iOS-image
  tooling outside the userdata write path), `apfs.py` internals (used as
  reader only; its layout is pinned by `run-tests.sh`).
- Images verified fresh: sha256 `9f430a58…` (os, 5628755968 B),
  `2279bf44…` (systemos), `6b9d1f09…` (app) — all match manifest.
  `apfs.py info` fresh on all three: os 1374208 blocks, 142299 files,
  0 bad checksums; systemos 665600 blocks, 1094 files, sealed; app
  2560 blocks, 690 files, sealed. End 1374208+665600+2560 = 2042368 =
  SYSTEM_END = write_first (verify.py darwin `verdict: ok`, 16 checks).
- Write gate chain verified end to end: darwin-write `blocks_ok`
  (0 ≤ block, block+count ≤ 2042368, count>0) → kernel `ufs_write`
  (offset/nbs ≥ UFS_WRITE_FIRST from board storage{}, offset+len ≤
  partition bytes without wrap) → loader own_partition (GUIDs).
  `identity()` re-reads GPT header-sized table (sanity 0<n≤4096,
  32≤esize≤4096, ent_lba≤1024); `check_gpt` requires ent_lba==2,
  esize==128, 92≤hsize≤4096, both CRCs, field equality, no overlap.
- Candidates examined and disproven with numbers:
  - `blocks_ok` bool-is-int: CLI reaches it only via `number()`
    (ASCII digits → int), never bool. Unreachable.
  - `number()` 4300-digit ValueError: traceback, fail-closed,
    host CLI only. Recorded.
  - `check_gpt` overlap test misses reversed first>last entries:
    would need table CRC to match phone GPT; no entry named darwin
    can hide that way (name-matched first). Fail-safe.
  - `phone_sum` empty-output IndexError: `phone()` refuses on
    nonzero exit first; dd|sha256sum cannot emit nothing with
    exit 0. Cosmetic only.
  - `guarded()` shell injection: NODE validated
    `/dev/block/[A-Za-z0-9]+` at load_identity:84-88, DEV constant,
    sizes are ints. Safe.
  - repack-userdata `dict(payload_entries)` duplicate-name
    collapse: boot-test build packs single entries; asserts are
    host-side build gates. Residual recorded.
  - ufs.c `ufs_native_check` unaligned spans can run ≤2621440 B
    past partition end (`offset < bytes−2MiB`, len ≤512KiB):
    read error → STOP printed; check-only path, shipped cmdline
    (`-v systrace=1 … ufs=2 root_apfs=ufs_darwin bootcpu=7`, read
    from payload fresh) has no `ufs_native_check`. Not a write risk.
  - ufs.c spread batch = 32×1MiB = 33554432 = UFS_CMP_BUFFER
    exactly; unaligned batch max 16MiB; scattered 1MiB. All fit.
  - ufs.c `strncmp(name,"darwin",7)` matches darwin-prefixed
    names: write gate additionally requires index == loader-offered
    (GUID-checked) partition. Cosmetic.
  - mount_cryptex buffers: what[200] worst 183 B (App+flashdev
    paths); from[800] worst 572 B. md0,c=1 small image rejected by
    `looks_like_cryptex` (no System/) then flash c=1/c=2 tried —
    container numbering matches write layout 0/1374208/2039808.
  - mk-ramdisk rmtree targets are named subdirs of workdir only.
- Host runs fresh: `verify.py darwin` verbatim `verdict: ok` EXIT=0;
  `darwin_audit_test.py` verbatim `FAILURES: none`, `verdict: ok`,
  EXIT=0; `darwin-write.py check/plan` refuse correctly without
  phone (`adb: no devices/emulators found`, exit 2); `selftest`
  refusals 11/11 correct, then REFUSED at phone read, exit 2.
- No code changed, no rebuild. Candidate `tmp/boot-ec05ff44.img`
  remains current. GPT backup still lost (hunted Area 1 cycle):
  values survive in board.dts/darwin.json; write gate refuses
  safely if wrong; re-pull owed on device return.

## Area 4 fresh re-verification: timer/exec (2026-12-09) — zero confirmed bugs

- `timer_exec_audit_test.py` re-run fresh: verbatim `FAILURES: none`,
  `verdict: ok`, EXIT=0.
- `_ml_set_decrementer` disasm re-read fresh (unstripped kernel,
  `llvm-objdump` @fffffff007579ff0): `ubfiz x10,x0,#2,#32` zero-extends
  32-bit dec, `+4`, `umulh` by 0x3334… (= unsigned /5), `csel` gated on
  `hakios_timebase_24` byte (`ldrb`/`tst #1`/`csel eq`). Matches
  `machine_routines.c:2570` `(dec*4+4)/5`. Gate set at
  `pexpert/arm/pe_identify_machine.c:174` (note: `arm/`, not `arm64/`).
- `thread_userstack` cast discrepancy resolved: patch 0002 DOES carry
  the fix (`status.c` ARM_THREAD_STATE64 case: state32 cast → state64
  cast, patch line 2057). Current tree `status.c:2375/2386`: STATE32
  case casts state32 and requires `!is_64bit_data`; STATE64 case casts
  state64 and requires `is_64bit_data`. Both gates present, casts
  match flavor. Earlier summary claim "not in patch" was wrong;
  tree + built kernel have the fix. No bug.
- Still device-only: PPI27 runtime delivery, exec EFAULT root cause
  (numeric errno from rebuilt init on device). Host chains proven.

## Area 5 fresh re-audit (second pass): init/libmini (2026-12-09) — 2 bugs fixed

- Inventory read IN FULL this pass: `init/init.c` (2531), `init/var_store.c`
  (2276+), `lib/libmini/mini.c` (644), `mini.h` (202), `start.S` (60),
  `init/child.c` (20), `init/stage0.c` (41), `init/stage0dsu.c` (50),
  `tools/apfs/mkvarapfs.py` (62), `drivers/iokit/build_date.h` (129, clock
  floor input), `scripts/mk-ramdisk-userdata.py` (85), `scripts/unixthread.py`,
  `userland/userland/build.sh` build section. Cross-repo: xnu
  `bsd/sys/stat.h` __DARWIN_STRUCT_STAT64 + `_types.h` widths,
  `bsd/sys/dirent.h` __DARWIN_STRUCT_DIRENTRY, built
  `bsd/sys/syscall.h` (458 defines, DEVELOPMENT_ARM64_BCM2837 obj +
  EXPORT_HDRS identical), `drivers/board/ufs.c` var claim/write gate
  (prior cycles re-read; gate constants unchanged). Disk hunt for mirrors:
  `hakios-devices/init/var_store.c` + `workbench/var_store_test.c` exist
  (stale mirrors, not synced per standing pattern); UniXNU/uefi trees hold
  no var_store/init source (only copied scripts under out/).
- BUG 1 (fixed, hakios `f31c3353`): `launchservices_settle()`
  (var_store.c:207 pre-fix) wrote the kept image-id with
  `O_WRONLY|O_CREAT|O_TRUNC` as root, following symlinks. Chain end-to-end:
  pack_one stores an ENT_SYMLINK at `db/hakios-image-id` faithfully;
  unpack_one restores it via `symlink(target, path)` (1676); settle then
  truncates+writes through it (or through a symlinked `db` parent) to an
  arbitrary target. Fix: parents checked with `parents_are_dirs()` (the
  unpacking guard), name unlinked, recreated `O_EXCL|VS_O_NOFOLLOW`.
  `path` global definition moved above settle + forward decl.
- BUG 2 (fixed, same commit): `gather_names()` treated a getdirentries
  error (n<0) as end-of-directory, so a save could pack a partial
  directory under a valid archive CRC. Fix: n<0 resets arenas to marks
  and returns -1, failing the save loudly (the slot holding the
  directory stays), matching the oversize-dir policy at pack_tree.
- Syscall cross-check (corrected source): all 54 mini.h enum values match
  built `bsd/sys/syscall.h` exactly (0 mismatches); fork=2, pipe=42 match
  start.S use. (Prior pass's syscalls.master regex was wrong-format and
  is discarded; numbers in master lines 3,4,6,12,41,90,153,154,197,234,
  240,274,339,344 independently spot-checked identical.)
- struct stat (mini.h) matches stat64 field-for-field: dev i32, mode u16,
  nlink u16, ino u64, uid/gid u32, rdev i32, 4×timespec{long,long},
  size i64, blocks i64, blksize i32, flags/gen u32, lspare i32,
  qspare i64[2]; offsets 0,4,6,8,16,20,24,32…128, size 144.
  struct dirent matches __DARWIN_STRUCT_DIRENTRY (ino/seekoff u64,
  reclen/namlen u16, type u8, name[1024]).
- Candidates disproven with numbers: mount_cryptex join→strcpy worst
  lengths at≤30<64, spec≤94<200 (devpath ≤90 by flash_root:211 refusal),
  what≤148<200, marker≤37<256; flash_root apps to≤277<400, from≤570<800.
  test_files loop: body breaks on n≤0, so done+=n increment never sees
  negative. read_whole size-1 underflow unreachable (callers 4096/16384/
  65536 fixed). own/copy/graft recursion bounded by 512-B path buffers
  (depth ≤ ~256 worst, realistic image depth <20; own image only).
  list_tree: names copied before recursion, fd closed first, depth≤3.
  var_apfs_format: head.blocks*4096 overflow impossible (1134 product
  check ⇒ floor(prod/4096)*4096 ≤ prod ≤ UINT64_MAX); mkvarapfs body
  layout (runs table then run bytes in order) matches data_at walk;
  hash covers exactly the bytes init re-reads by pread.
  clock_raise_to: kernel+315532800 cannot overflow i64 (kernel from
  build_date_floor ≤ ~4.2e9). bplist: exponent<0 never evaluates the
  shift (ternary); known gate exponent≤40 bounds shift ≥12; delta
  unsigned-safe (new_head ≤ head monotone, +2rs). configure_vnodes
  compares in u64 before int cast. run_command argv[64] guard at 63.
  vdprintf width: every literal format in tree single-digit (%2 %8 %02
  %08). usleep setback wrap needs ~1.8e13 s. whole_path bound
  13+1009<1024; parents_are_dirs prefixes bounded by whole_path.
  unpack_one namelen≥1024/vlen>256KiB skipped via bounded in_skip.
  link_name probe bounded LINKS=8192, remember guarded <256.
  pack_one readlink truncation is data-only (n≤1024 read from target
  buffer, never OOB). bootok fnv over 48 B = struct minus sum field at
  offset 48, arithmetically correct for its own layout.
  dup2(fd<0) at console open in stage0/stage0dsu/init main: EBADF no-op,
  inherited fds remain; fail-safe, not memory-unsafe.
  watch clock-setback fires bootok early (cosmetic).
- Residuals recorded, not bugs on host evidence: (a) boot_state loader
  counterpart (`common/flash/bundlefmt.py` per comment) not present in
  any on-disk checkout (hakios/hakios-devices/UniXNU greps empty) —
  layout cross-check owed when tree found/device returns; var_store
  side self-consistent. (b) init tree walks (own/copy/graft/list) treat
  readdir n<0 as EOF — partial-copy checks only, no archive written.
- Harness `tmp/work/init_audit_test.py` extended (syscall/layout/bounds/
  fix asserts): pre-fix verbatim 5 FAILs (exactly the settle+gather fix
  asserts), `verdict: FAIL`; post-fix verbatim `FAILURES: none`,
  `verdict: ok` EXIT=0. Regressions fresh, each `verdict: ok` EXIT=0:
  init_overflow_test, darwin_audit_test, timer_exec_audit_test,
  boot_audit_test, uefi_audit_test.
- Rebuild: var_store recompiled xnu-clang (build.sh flags), unixthread
  pc 0x100009440; init/child/stage0 recompiled identical inputs (init pc
  0x10000bd40 unchanged); mk-ramdisk 8388608 B OK; repack asserted kernel
  identical, loader/cmdline/identity byte-identical, only ramdisk
  changed; payload 26908968 B sha256 `a72d0a59…`; full
  `boot-test.sh build` EXIT=0, 6× `verdict: ok`; boot.img 8863744 B
  sha256 `c4011a5ad83759f9642062f85edbf7bc35d727580951746706a2b60d1202aa94`
  at `tmp/boot-c4011a5a.img` CURRENT (ec05ff44 deleted).

## Area 1 fresh re-audit (third pass): bootloader (2026-12-09) — 1 bug fixed

- Inventory read IN FULL this pass: `src/base.c` (176), `src/logstore.c`
  (208), `src/window.c` (147), `src/payload.c` (234),
  `src/identity_given.c` (156), `src/console.c` (105),
  `src/devicetree.c` (174). Not re-read this pass, with reason: the
  remaining 24 src files + loader.c were read in full in pass 2
  (record `cd56014a`) and `git log` shows no boot-src commit between
  pass 2's state (`db0dd004`) and this pass's fix; efi.h:1-159 UEFI
  typedefs cross-checked field-by-field in pass 2; build.sh/mkboot.py/
  mkidentity.py/mkpayload.py read in pass 1, generated
  platforms.h/board_table.h bounds re-asserted fresh by harness §4
  (storage first/last/write_first == board.dts storage{}, blocks ==
  last-first+1 == 28743391). UniXNU fork side (payload/bootimg packing)
  verified end-to-end by the full build verdicts below; uefi tree is
  Area 2 territory, untouched.
- BUG (fixed, hakios `80f49f6e`): `format_with()` (base.c:123) treated
  `%d` as unsigned decimal. Callers passing signed values exist:
  charger_start.c:23 casts `(uint64_t)(int64_t)current_ma` — a negative
  current printed 18446744073709551166-style garbage in the boot log.
  Fix: `%d` branch prints '-' then magnitude of int64 (unsigned negate,
  INT64_MIN safe); `%x`/`%u` unchanged. All %d sites audited: arguments
  are sizes/counts/small ints (all < 2^63 by construction) except one
  cosmetic EFI-status print. tmp[24] still fits (sign via put(), digits
  ≤20).
- Candidates disproven with numbers: logstore compose_logs clamp
  (klog_len ≤ 2MiB−n−33344, n=log_len≤32767 by console.c:48 guard, no
  u64 underflow, total ≤ out_buf for nlog∈{0,1,32767} × klen∈{0,100,2MiB,
  20MiB} simulated); write_logs bs edges (bs==0 short-circuits before
  division, last_block ≥ ~0/bs refused, (last+1)*bs cannot wrap given
  the refusal, bs=2^63 refused by len>sizeof(out_buf)); payload step
  walk (entry 24 B, u64 step, break on last); kernel_layout
  LC_UNIXTHREAD pc read within cmdsize≥280 ≤ end ≤ size; parse_number
  0x prefix reads c[1] only when c[0]=='0' (payload_text guarantees NUL
  inside entry); identity platform %s NUL-validated within 32 B
  (identity_terminated i>0) — every %s site in loader passes literals,
  stack NUL-copies, or validated fields, none nullable;
  window.c payload-trim below/above no-wrap (guarded subtractions),
  low_dma overlap at+128MiB with at≤0xFFFFFFFF; devicetree dt_prop len
  wrap unreachable (callers: identity props ≤32764 per IDENTITY_MOST
  gate, literal strings, padded ≤64; dt_room checked in u64 before any
  write); firmware_epoch year/month/day/hour/min/sec ranges refuse,
  leap math exact for 2024–2099, timezone int16 min cannot underflow
  u64 secs (residual: Feb-31 accepted, rolls days — cosmetic, firmware
  RTC trusted); print_memory_map desc_size from stock firmware
  (residual trust noted, desc_size=0 would loop — stock XBL returns 48).
  format_with trailing '%' breaks on NUL without reading past.
- Harness `tmp/work/boot_audit_test.py` extended (§11–13: %d sims,
  logstore clamp/bs sims, payload step sim): pre-fix verbatim exactly
  1 FAIL (`base.c %d signed branch present`), `verdict: FAIL`;
  post-fix verbatim `FAILURES: none`, `verdict: ok` EXIT=0.
  Regressions fresh, each `verdict: ok` EXIT=0: uefi, darwin,
  timer_exec, init_overflow, init_audit harnesses.
- Rebuild: loader.efi via boot build.sh (94208 B sha256 `9cc11ec2…`),
  swapped into payload (non-loader entries byte-identical asserted;
  backup `tmp/work/a71.payload.bak-area1boot` overwritten with pre-swap
  payload); payload 26908968 B sha256 `6b649dde…`; full
  `boot-test.sh build` EXIT=0, 6× `verdict: ok`; boot.img 8863744 B
  sha256 `38381b990762a25c1c93e7bb34419219c87961cdd8827d512854344da950bb3d`
  at `tmp/boot-38381b99.img` CURRENT (c4011a5a deleted).

## Area 2 fresh re-audit (third pass): UEFI a71Pkg (2026-12-09) — 1 bug fixed

- Inventory read IN FULL this pass (22 files in
  `uefi/Platforms/Samsung/a71Pkg`): HakiShim.c (559), A71KeysDxe.c (599),
  A71KeysCore.c (168), A71KeysCore.h (103), DecompressDxe.c (133),
  MemoryMapLib.c (116), ConfigurationMapLib.c (62),
  SecLogSerialPortLib.c (135), a71.dsc, a71.fdf, APRIORI.inc, DXE.inc,
  RAW.inc, uefipil.cfg, Panel XML (86), a71.dec (0 B), all 6 .inf files.
  Canonical copy is hakios-devices; the uefi-checkout copy is installed
  from it by `install-uefi-platform.py` at build time (`diff -rq` of the
  two trees: identical before this pass's fix). Unread, with reason:
  Binaries/ stock firmware blobs (opaque binaries, not source);
  `MooreaPkg.dsc.inc` (shared include, not a71-specific — unchanged);
  EDK2 core sources read only at the two contracts invoked below
  (Notify.c RegisterProtocolNotify, Event.c CloseEvent/dispatch).
- BUG (fixed, hakios-devices `024448c1`, 4 files +107/−8 incl. host
  glue): `KeyReset` (A71KeysDxe.c) raised TPL to TPL_NOTIFY then called
  `A71KeysFlush`, whose `ReadKey` calls the PMIC PON/GPIO protocols —
  the same file states those protocols are "not guaranteed to be usable"
  at TPL_NOTIFY (PollKeys comment :297-300, why the poll timer runs at
  TPL_CALLBACK). Fix: split flush in Core —
  `A71KeysSnapshot` (hardware reads at caller TPL) +
  `A71KeysFlushAdopt` (queue clear + adopt, no hardware read, safe under
  raise); `A71KeysFlush` = Snapshot+Adopt keeps its semantics/tests.
  KeyReset snapshots first, then raises and adopts. Host glue fake now
  tracks current TPL: pre-fix verbatim exactly 1 FAIL
  `reset read the PMIC at TPL 16 (not guaranteed at TPL_NOTIFY)`,
  `glue: 1 failure(s)`; post-fix `keys: all checks passed`,
  `glue: all checks passed`; TestReset also proves queue cleared, held
  key still adopted (no re-emit), TPL restored, next press registers.
- Candidates disproven with numbers: HakiShim FindPayloadEntry advance
  bounded by End (Length > remaining breaks first; step ≤ End−At+15, no
  wrap); e_lfanew negative sign-extends > LoaderSize (NT_HEADERS64 check
  264 B before any Opt deref; SecOff/section/reloc bounds all re-checked
  in u64 — pass-2 fix intact); reloc target AtVa gate exact
  (AtVa==SizeOfImage refuses via 8 > 0); ReadPayload read loop Chunk==0
  breaks, pages freed on error. A71KeysEntry wait-race: DXE dispatch is
  cooperative and `CoreRegisterProtocolNotify` (Notify.c) signals only
  on later install — PmicDxe cannot run between StartInput's failed
  locate and registration inside the entry point, so no lost wakeup.
  PonArrived CloseEvent-in-notify: `CoreDispatchEventNotifies` removes
  the event from the queue and releases the lock before notify and does
  not touch it after return; `CoreCloseEvent` explicitly unregisters
  protocol-notify events — safe. SecLog wrap sim: idx stays ≤ Capacity
  (0x1FFFF0) for starts {0,1,Cap−1,Cap,0xFFFFFFFF} × writes
  {0,1,100,Cap,Cap+5,3Cap}; magic-missing returns 0 without touching.
  MemoryMapLib: 69 descriptors, 4 nested-MMIO overlaps only (IMEM
  cookie, GPU_CPR, DISP_CC/MDSS, QTIMER/WDT) — stock XBL verbatim as
  recorded; no Conv∩Reserv overlap; DRAM Above Kernel ends
  0x1FCB00000 (6 GiB SKU). ConfigMapLib 32 entries (UINT8 count fits).
- Fresh verdicts: `verify.py fw` `listed: 78, disabled: 2`, FD
  3145728, `verdict: ok`; `verify.py map --xbl <artifacts xbl.elf>`
  `xbl descriptors: 65, map descriptors: 69`, `verdict: ok`;
  `verify.py dts --dtb tmp/live.dts` `checked 13 own nodes, 342 live
  units`, `verdict: ok`; `verify.py sec` `verdict: ok`. Panel: live
  node `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD` absent from on-disk
  tmp/live.dts and ref XML `Panel_ss_ea_f10_fhd_cmd.xml` absent
  disk-wide (find over /home/signalss empty — both lost 2026-12-09,
  known owed re-pull; panel XML re-read full this pass, static data).
  Harness `uefi_audit_test.py` extended §9 (TPL split asserts):
  `FAILURES: none`, `verdict: ok` EXIT=0. Regressions fresh, each
  `verdict: ok` EXIT=0: boot, darwin, timer_exec, init, init_overflow.
- Rebuild: full `boot-test.sh build` EXIT=0, 6× `verdict: ok`; payload
  byte-identical `6b649dde…` (firmware-only change); boot.img 8863744 B
  sha256 `07f5300d9bacc55972101ae492eb9cdc135d83978fa9d9d97b9f53519e51f8ef`
  at `tmp/boot-07f5300d.img` CURRENT (38381b99 deleted).

## UniXNU logo hang — second-connect re-entry (2026-12-09)

- Device fact (user flashed `07f5300d…`, reported stuck on Project Silicium
  logo, phone in TWRP): pulled `/proc/last_kmsg` to `tmp/work/last_kmsg_twrp.txt`
  (688295 B, 11672 lines, read-only). Hang epochs: A `UNIXNU starting` 4083,
  parent GPT scan 4084-4248, child BlockSize prints 4249-4280 (indices 0..16),
  `PartitionValidMbr: Bad MBR partition size EndingLBA(726B7762) > LastLBA(2F7F`
  truncated 4281, XBL2 4283; C identical 10596/10761/10794/10796; MenuApp
  epoch Bad truncated 7540. Successful BDS first connects complete the same
  scans (Bad `2F7FF` 5978, `2A7FF` 5983, ramdisk SFS 6920) — hang is a
  second-traversal phenomenon. `UniXNURun` order (Main.c:70 starting →
  :85 `UniXNUConnectAll()` → :87 ConfigLoad → :88 `config:` log): log has
  starting only, so hang inside ConnectAll (prime) or ConfigLoad; ConfigLoad
  reads via ramdisk SFS (in-memory BlockIo), no UFS — ConnectAll.
- Interval pinned: after index16 Bad print (`5EFF` LastBlock → LastSector
  `2F7FF`; EndingLBA bytes `62 77 6B 72`) and before index17 BlockSize print
  (`54FF`). That interval is FatDxe on child16 and/or Partition+Fat sweep on
  child17 before its GPT BlockSize print. Child16 = GPT index16, Start
  `B60B`, TWRP `sda17`/`apnhlos`; pulled first block `apnhlos-head.bin`
  (4096 B FAT16 BPB: BPS4096 SPC4 Rsvd1 NumFATs2 RootEnt512 Tot32 21760
  FATSz16 3, sig 55aa).
- Read in full this pass: UniXNULib Main.c, Inject.c, Volume.c (head +
  discovery), UniXNU.c, UniXNUDxe.c, UniXNURamDiskDxe.c (head + path),
  Partition.c Supported/Start/ReadBlocks/ReadBlocksEx/InstallChildHandle,
  Mbr.c, Gpt.c head, DiskIo.c :530-1029 + Start/head, Fat.c Start,
  Init.c FatAllocateVolume/FatOpenDevice, Misc.c FatDiskIo/
  FatAccessVolumeDirty, DriverSupport.c :620-709. REA on stock UFSDxe.efi
  (sha `064d4a6b…`): FUN_35a4 dispatch, FUN_21a0 sync read, FUN_3b68
  sync-after-async wait, FUN_90a4/FUN_92fc/FUN_baac poll, FUN_3eac kick.
  Unread with reason: UFSDxe FUN_2310 write path and FUN_d0f8 register
  internals (hang is read-side; write path not in interval), UDF routine
  body (already proven fast VOLUME_CORRUPTED return pre-Bad), BdsDxe/
  MenuApp sources (residual below; not needed for UniXNU boot-option path).
- FatOpenDevice simulation on pulled block (harness below): every pre-dirty
  check passes — Rsvd/NumFATs/Sectors nonzero, BPS pow2, BlockAlignment 12
  (=MAX 12), SPC pow2, SPC-align 2 ≤7, Media 0xf8 passes ≤0xf7 guard,
  RootEntries≠0, MaxCluster 5437 < 0xFFF5 (Fat16). First post-BPB IO =
  dirty read @FatPos+2 = 4098, 2 B, in range (VolumeSize 89128960). Children
  0-15 fail BPB checks earlier; ramdisk (512 B) binds SFS (3 installs in log,
  all ramdisk) — child16 is unique-reach for the dirty read. Fat cache init
  is alloc-only (DiskCache.c:684, no IO) and install never logs a SFS on any
  4096 B child in any epoch, so FatOpenDevice fails before install in BDS
  (all fail paths silent: `PcdDebugPrintErrorLevel 0x80000040`, INFO only,
  a71.dsc:43 — zero DEBUG_ERROR lines in whole log).
- Why second time hangs, first time fails fast: `CoreConnectSingleController`
  (DriverSupport.c:640-660) nulls the driver entry only in its per-call
  sorted buffer, so every `ConnectController` retries Partition+Fat on every
  handle. Below Fat: DiskIo blocking entry spins `while
  (!DiskIo2RemoveCompletedTask)` (DiskIo.c:866) with no timeout if a
  non-blocking task is pending; UFSDxe FUN_3b68 inner poll
  `while ((int)result == -0x10)` increments its 4999999 counter uVar7 only
  on the other-error Stall(100) path — NOT_READY spins forever. Exact
  pending-issuer (async BlockIo2 submitter during BDS) not isolated;
  `PcdDiskIoDataBufferBlockNum=64` (dec default, unw overridden in a71.dsc
  grep) sizes SharedWorkingBuffer fine for 4096 B blocks. Candidates
  examined+disproven this pass: duplicate GPT children (zero
  InstallProtocolInterface in UniXNU/MenuApp scans vs ~80 in BDS scans;
  ALREADY_STARTED→SUCCESS Partition.c:1302-1304), DiskIo re-Start
  (ALREADY_STARTED is EFI_ERROR → skipped DriverSupport.c:649), Partition
  re-Start cleanup (closes only on error conditions :349-376, symmetric),
  Fat lock spin (FatAcquireLockOrFail cannot spin), collation (EnglishDxe
  Collation2 present since log 2288, ramdisk Fat binds later same epoch),
  cache-alloc loop (single AllocateZeroPool), UDF (fast corrupt return).
- Fix (UniXNU fork, diff saved `scripts/unixnu-connectall-ramdisk.patch`):
  `UniXNUConnectAll` in Inject.c now locates the UniXNURamDiskDxe BlockIo by
  its vendor device path (GUID `A9C6827C-1BD8-410C-88 5A-C46500F7D836`, kept
  in sync comment): ramdisk already carries SimpleFileSystem → log line +
  return (firmware already connected everything; normal A71 boot-option
  path); ramdisk present but unbound → `ConnectController(ramdisk, TRUE)`
  subtree only; no ramdisk handle → legacy all-handles loop unchanged.
  This is all the call ever existed for (Main.c:79-84 comment: ramdisk SFS
  for payload discovery). A71 payload config has zero injected drivers
  (unixnu-payload-hakios.patch config: no [[driver]]), so the second
  ConnectAll call site (Inject.c driver injection) is unaffected here.
  Residual known: BDS BootManagerMenuApp still second-connects and can hang
  at the same interval (log 7540) if the user enters the firmware menu;
  default BootOrder goes straight to the UniXNU boot option (epoch A).
  Fixing MenuApp = Mu_Basecore BdsDxe stock change, out of scope this cycle.
- Harnesses: new `tmp/work/hang_audit_test.py` pre-fix exactly 4 FAILs
  (guard asserts), post-fix `FAILURES: none`, `verdict: ok`. Fresh
  regressions each `verdict: ok`: boot_audit, uefi_audit, darwin_audit,
  timer_exec_audit, init_audit, init_overflow; `keys-test.sh`
  `keys: all checks passed` + `glue: all checks passed`, EXIT=0.
- Rebuild: full `boot-test.sh build` EXIT=0, 6× `verdict: ok`; payload
  byte-identical `6b649dde…`; boot.img 8863744 B sha256
  `7e4f5dd0cdeeac7ec01c54f327c23832b360a8fb29dc882194a98b68fe38bb3a` at
  `tmp/boot-7e4f5dd0.img` + `/home/signalss/boot.img` (bad `07f5300d…`
  copies deleted). Device proof owed: user-manual flash, then logo should
  pass to UniXNU menu; expect `UNIXNU: connect: ramdisk storage already
  connected, skipping full connect` then `config:` line in sec_log.

## Area 3 pass 3 — userdata/darwin chain, zero confirmed bugs (2026-12-09)

- Inventory read in full this pass: `hakios/darwin/tools/darwin-write.py`
  (424 lines), `a71/scripts/mk-ramdisk-userdata.py` (85),
  `a71/scripts/repack-userdata.py` (63), `a71/docs/darwin-root.md` (281),
  loader `own_partition.c` (42), `block_page.h` (125), `ufs_service.c`
  publish/write sections, `partition_named.c`, `ufs_survey.c` ufs_name,
  kernel `drivers/board/ufs.c` gates (:79-169 layout, :656-718 write,
  :940-985 open, :1970-2135 publish/write-offer/var), init `flash_root`
  + `mount_cryptex` + `boot_arg`/`join` (init.c:40-349, :2480-2531),
  `var_store.c` open/save/bootok (:1943-2060), `stage0.c` (41),
  `firmware/a71/darwin.json`, board.dts storage{}, verify.py cmd_darwin.
  Unread with reason: APFS fs internals (Area 6 apfs closure),
  `ufs_write` native-transfer internals (ufshc Area 6), var_store pack
  internals (Area 5 pass 2).
- Write-gate chain re-verified end to end, numbers: partition 32 first
  2475264 last 31218654 = 28743391 blocks; write_first/SYSTEM_END 2042368 =
  1374208+665600+2560 (fresh `verify.py darwin` `verdict: ok`, 16 checks;
  images fresh sha256 `9f430a58…`/`2279bf44…`/`6b9d1f09…`, sizes
  5628755968/2726297600/10485760, NXSB@32 + 4096 fresh). Loader refuses
  `lba < BLOCK_WRITE_FIRST` or wrong part (ufs_service.c:394-402, read-back
  CRC after write+flush :415-431); kernel refuses misaligned,
  `offset/nbs < UFS_WRITE_FIRST`, and bounds via subtraction form
  (`len > part_bytes - offset` after `offset > part_bytes` check,
  ufs.c:667-675 — no overflow), FWRITE open stripped only for write_part
  (ufs.c:957), other rufs writes EROFS (:1219). Board storage{} absent →
  loader LAST==0 refusal (own_partition.c:18) + kernel UFS_OWN gate
  (write_first=UINT64_MAX) — both fail no-write. Payload cmdline has no
  `ufs_write=1` (bespoke gate, darwin-root.md:265) so var_store saves fail
  soft by design (open/write errors printed, return 0).
- Candidates examined, disproven with numbers: (1) repack-userdata partial
  `--append` assert — subprocess sims 4/4 shapes (none / ufs-only-at-end /
  ufs-only-mid / both) exit 0, token counts exactly 1+1, kernel identical;
  line 42 clears `a.append` unconditionally in the cmdline branch so the
  endswith assert is dead there — harmless, printed cmdline is evidence.
  (2) darwin-write `check_gpt` truncated-raw crash — both callers pass
  ≥2 blocks (identity: hdr BS + need≥1 blocks; selftest guards `if raw`
  and mutations preserve length); unreachable. (3) `phone_sum` empty-output
  IndexError — `phone()` raises Refused on nonzero exit, sha256sum always
  prints on success; dd failure exits via pipeline sha of partial/empty,
  caught by digest compare. (4) GPT overlap check malformed first>last
  entry — range empty by definition, darwin entry itself exact-matched,
  table CRC required. (5) loader name compare overread — `ufs_name`
  always NUL-terminates within size (ufs_survey.c:41-44), loop is
  `sizeof("darwin")`=7 incl NUL. (6) init flash_root devpath overflow —
  length guard at init.c:211 before copy, boot_arg value capped 127,
  join() bounds-checked. (7) payload ramdisk containers — fresh split:
  8388608 B, NXSB at 0 and 4194304, both 4096. (8) stale mirror
  `hakios-devices/darwin/tools/darwin-write.py` differs from canonical
  `hakios/darwin/tools/` — known stale mirror (recorded Area 3 pass 1),
  docs + verify.py point at canonical; not a shipped-code bug.
- Fresh verdicts: extended `darwin_audit_test.py` (pass-3 section: 4 repack
  subprocess sims, 8 gate asserts, identity/board/image asserts)
  `FAILURES: none`, `verdict: ok` EXIT=0; `verify.py darwin` `verdict: ok`;
  `darwin-write.py check/plan` refuse host-side before any adb use
  (board ambiguous in this checkout → `which phone?`, exit nonzero, no
  device touched — attached phone is the forbidden SM-S931B, untouched).
- No code fix, no rebuild (host-chain audit only; shipped loader/kernel/
  init unchanged). Device proof still owed: rename partition 32 → darwin,
  then darwin-write at blocks 0/1374208/2039808 with DARWIN_WRITE=yes,
  readbacks must match the three sha256 above.

## Area 4 pass 3 — timer/exec, zero confirmed bugs (2026-12-09)

- Inventory read in full this pass: `lib/libmini/mini.c` (644),
  `mini.h` (202), `start.S` (60), `init/child.c` (20), `init/stage0.c`
  (41), `init/stage0dsu.c` (50); init.c exec/time/clock sites
  (`test_processes`/`test_dynamic` execve, `test_time`, clock_floor
  head); kernel `gic_v3_irq.c` CPU-init + handler sections,
  `machine_routines.c` decrementer/timebase sections, `locore.s`
  hakios CNTVCT-emulation block, `rtclock.c` deadline/setPop,
  `kern_exec.c` copyinptr + exec_extract_strings, `kern_fork.c`
  retval section, `status.c` thread_userstack STATE32/64 cases,
  `arm_init.c` wfe configure call sites, patches 0002 (timer hunks)
  + 0006 (errtrace bound), Linux `esr.h` SYS64 ISS shifts (a71-mainline
  tree on disk) as ESR-layout authority. Unread with reason: rest of
  gic_v3_irq.c SPI handling (Area 6), rest of kern_exec.c (Area 5/6),
  init.c non-exec/time paths (Area 5 pass 2), UniXNU/uefi trees (no
  timer/exec code there; searched, nothing to read).
- Fresh disasm (unstripped kernel, this cycle): `_ml_set_decrementer`
  @fffffff007579ff0 `ubfiz x10,x0,#2,#32`, `+4`, `umulh` by
  0x3334… (unsigned /5), `csel eq` gated on hakios_timebase_24 byte,
  CNTV_TVAL_EL0 write — matches source `(dec*4+4)/5`.
  `_IS_64BIT_PROCESS` @fffffff007990ed0 real test (`ldrb w8,[x0,#0x46c]`,
  `tbnz #2` = P_LP64): ptr_size=8 path live in shipped kernel.
- Candidates examined, disproven with numbers: (1) locore EL0-timer
  trap decode looked wrong under AArch32-style ISS layout (Rt[4:0],
  Op2[7:5]) — but authoritative SYS64 ISS layout (Linux esr.h:
  DIR[0], CRM[4:1], Rt[9:5], CRn[13:10], Op1[16:14], Op2[19:17],
  Op0[21:20]) makes mask 0xfff1fc1f / value 0x6230f801 / `ubfx #17,#3`
  exact for EC=0x18, IL=1, DIR=read, op0=3, op1=3, CRn=14, CRm=0
  (harness recomputes both constants from the shifts; locore mask
  additionally compares RES0 bits24-22=0). (2) `wfe_timeout_configure`
  tb24 branch ordering — `arm_init.c`: PE_init_platform (which calls
  pe_identify_machine, sets tb24 when hz==19200000) precedes
  wfe_timeout_configure, so dec_clock_rate_hz branch sees tb24=true.
  (3) `ml_get_decrementer` negative-expiry unscaled quirk — zero
  callers in whole xnu tree (harness walks osfmk/*.c: 0), dead code.
  (4) mini.h timeval layout — kernel `__darwin_suseconds_t` is
  `__int32_t` (bsd/sys/_types.h), time_t is long: `long tv_sec;
  int tv_usec` (16 B with tail pad) matches kernel struct.
  (5) Every mini.h syscall number vs syscalls.master name — all match
  (socket/bind real entries, nosys dupes are the MP variants).
  (6) fork child-mark — kernel parent `retval[1]=0` fresh at
  kern_fork.c:577; start.S `cbz x1` contract is upstream arm64 XNU.
  (7) pipe() x9 fds pointer — svc entry saves user x8/x9
  (exception_asm.h `stp x8,x9,[x0,SS64_X8]`), restored on return.
  (8) mini_syscall arg shuffle x0..x6→x16,x0..x5 sequential-safe.
  (9) EL0 trap emulation MSR-write fallthrough (L bit compared:
  DIR must be read, writes go to fleh as before).
- Fresh verdicts: extended `timer_exec_audit_test.py` (pass-3 section:
  48-syscall master compare, ESR constant recompute, timeval,
  wfe-order, zero-caller walk, fork/pipe contracts) `FAILURES: none`,
  `verdict: ok` EXIT=0 (two initial harness expectation errors
  corrected: RES0 bits also compared by locore mask; suseconds regex).
  Regressions fresh: boot/uefi/darwin/init/hang audit harnesses all
  `FAILURES: none`, `verdict: ok`.
- No code fix, no rebuild (host-chain audit only). Still device-only:
  PPI27 runtime delivery, exec EFAULT root cause (numeric errno from
  rebuilt init on device). Candidate `7e4f5dd0…` unchanged.

## Device session — TWRP pulls + candidate flash (2026-12-09)

- Attached device verified before any action: `adb devices` =
  `RZ8N71R3BSA recovery` (A71 only; no other device attached, nothing
  else touched). TWRP root shell (`uid=0`), kernel 4.14.190.
- GPT pulled read-only from live device (`dd /dev/block/sda`, first
  40 blocks + backup blocks, saved `artifacts/android/gpt-head.bin` /
  `gpt-tail.bin`): header `EFI PART`, header-size 92, header CRC ok,
  **36 entries** × 128 B (answers the owed entry-count question),
  entries CRC ok. Entry 31: name `userdata`, type GUID =
  unique GUID = `1b81e7e6-f50d-419b-a739-2aeef8da3335`, first 2475264,
  last 31218654, 28743391 blocks — matches board.dts storage{} and
  `firmware/a71/darwin.json` exactly on the real device. Backup GPT
  header present (LBA 31218687) but its entry blocks read zeroed on
  this unit; primary GPT is CRC-valid and authoritative.
- Live DT pulled read-only (`tar /sys/firmware/devicetree/base`,
  22700 entries, saved `artifacts/android/dt.tar`). Panel ground
  truth recovered: node
  `soc/qcom,mdss_mdp@ae00000/ss_dsi_panel_S6E3FA9_AMB667UM06_FHD`,
  timing `fhd`: width 1080, height 2400, framerate 60, h-pulse 121,
  h-front 120, h-back 122, v-pulse 2, v-back 16, v-front 248
  (the previously missing panel reference is now on disk in DT form).
  Fresh `/proc/last_kmsg` (16686 lines) saved
  `artifacts/android/last_kmsg.txt`.
- Boot partition before flash: first 2164 blocks sha256
  `253981fe…` — NOT the hang-fix candidate (candidate was not on
  device yet). Stock recovery image on host:
  `a71-work/boot-stock-a715f.img` sha256 `85ffbaad…` (64 MiB).
- Flash (candidate `7e4f5dd0…`, harness-passed, standing approval):
  pushed to device `/tmp/boot.img`, on-device sha256 matched
  `7e4f5dd0cdeeac7e…` before write; `dd bs=4096 conv=fsync` to
  `/dev/block/by-name/boot` (2164 blocks, 8863744 B); on-device
  readback sha256 `7e4f5dd0…` match; host pull-back `cmp`
  byte-identical (`READBACK_BYTE_IDENTICAL`).
- Reboot NOT performed by assistant. User manual reboot owed;
  expected evidence: sec_log line `connect: ramdisk storage already
  connected, skipping full connect` then `config:` line (logo pass),
  plus numeric execve errno / `--time--` completion if reached.

## Area 1 pass 4 — full-screen console + persisted panic log (2026-12-09, device-driven)

- Device evidence that forced this pass: candidate `7e4f5dd0…` booted
  past the UniXNU logo (skip-connect line seen in sec_log), kernel ran
  and panicked far in; user saw the loader's returned-log echo in a
  small centered text patch (not full screen) and the panic text
  existed nowhere else: the loader's log partition (`logdump`, the
  conventions.h default) does not exist on the A71 GPT (32 entries,
  pulled live this session), so `find_log_partition` returned NULL and
  `write_logs` only echoed. TWRP RAM recovery also impossible (no
  /dev/mem, /dev/kmem ENODEV under TWRP kernel) — that boot's panic
  text is lost; this pass makes the next one recoverable.
- Fix 1, full screen (`arch/arm64/boot/src/console.c`, hakios
  `f1f5195f`): firmware GraphicsConsole starts at its spec mode
  (80x25/80x50, centered; Mu_Basecore GraphicsConsole.c appends the
  max-columns×max-rows mode last). New `console_fullscreen()` queries
  every SimpleTextOut mode once at banner time and selects the
  largest cols×rows. Applies to loader output and to the returned
  kernel-log echo (same ConOut).
- Fix 2, log persistence (`src/conventions.h` +
  `src/logstore.c`, same commit): new `LOG_PARTITION_OFFSET`
  (default 0, block-aligned) added to every log offset/size guard;
  `echo_kernel_log()` factored out and now also called when the
  UEFI-transfer-list gate refuses the write and when the size guard
  refuses, so a refused write never hides a panic. A71 loader built
  with `-DLOG_PARTITION=u"boot" -DLOG_PARTITION_OFFSET=0x3000000ULL`:
  staged log at boot-partition 48 MiB (blocks 12288.., ≤2 MiB), panic
  log at +2 MiB (≤1 MiB), all inside the 64 MiB partition and past the
  8863744 B image end. Built loader sha256 `62d232c6…` (94720 B,
  verified `boot` name embedded, no `logdump`), swapped into payload
  (non-loader entries byte-identical), full `boot-test.sh build`
  EXIT=0 (6× `verdict: ok` + bootimg ok). New candidate sha256
  `7817ab83ff0197d0fab2dcdc532788f4598b4eaba432e759fa4ac10ed18a66c2`
  at `/home/signalss/boot.img` + `tmp/boot-7817ab83.img`.
- Harness: `boot_audit_test.py` pass-4 section (offset default,
  panic/staged offset uses, guard arithmetic, echo call count = 3,
  fullscreen pick + ordering, 48 MiB + 3 MiB ≤ 64 MiB, image < offset,
  built-loader name) `FAILURES: none`, `verdict: ok`. Regressions
  fresh: uefi/darwin/timer_exec/init/hang audits + init_overflow all
  `FAILURES: none`/`verdict: ok`.
- Device: A71 `RZ8N71R3BSA` re-verified in TWRP; cold-cache UFS read
  after drop_caches: 8 MiB in 0.061 s = 131 MB/s (real flash; earlier
  430 MB/s was page cache). Candidate flashed by dd to
  `/dev/block/by-name/boot`, on-device sha256 match, host pullback
  `cmp` byte-identical (`READBACK_BYTE_IDENTICAL`). Reboot not
  performed by assistant. Next boot owed evidence: full-screen logs;
  after any panic, boot-partition blocks 12288.. hold staged log and
  12800.. hold panic log for TWRP `dd` pull.
- Still unproven: the kernel panic's root cause (that boot's text is
  lost); whether the UEFI transfer-list gate (`hc_list_is_uefis`)
  passes after a kernel panic on device — if it refuses, the echo
  still shows fullscreen but the tail copy stays stale (check the
  `log: NOT WRITTEN` line in the staged log / on screen).

## Exec root cause found on device — chained fixups (2026-12-09, Area 4/5)

- Device boot of candidate `7817ab83…`: user saw no logs, phone just
  rebooted (loader returned from kernel panic, wrote log, cold-reset;
  write succeeded so nothing echoed). Boot-tail panic log pulled from
  TWRP proves the new persistence: staged log ends `log: 36864 bytes
  written … read back the same (0)`; panic log shows kernel reaching
  pid1, then `crash launchd[1] signal 11 pc 100004ef0 lr 1000052c8 …
  far 30000100005384 … x16 3b` and `PANIC: initproc failed to start`.
- Symbolication (stage0 rebuilt with the build.sh recipe, instruction
  offsets match device frames exactly): pc 0x4ef0 = `_vdprintf` %s
  strlen loop; lr chain 0x5310 (_start/_mini_syscall) → 0x4148
  (__mini_start) → 0x4104 (_main after printf, before reboot(8)).
  So: mount ok, `execve("/hakios/sbin/init", …)` failed, error
  `printf("…cannot run %s…", init_argv[0], errno)` crashed taking
  `%s` arg = `0x30000100005384`.
- Candidates examined, disproven: (1) mini.c vdprintf/va_arg bug —
  disasm shows AAPCS-Darwin stack varargs correct (`_printf` ap =
  caller sp slot; caller `stp` pair (argv0, errno) at [sp]);
  (2) kernel user-exception handler corrupting the faulting load —
  sleh.c hakios block only logs (first 16), faults were demand
  pageins (DFSC 7/4) that recovered; (3) execve stack-image overwrite
  of the pair slot — the garbage value exists verbatim in the binary.
- Root cause: that garbage qword sits at stage0 file offset 0x8000 =
  __const template VA 0x100008000 (`ldr q0` in _main copies the
  `{"/hakios/sbin/init", NULL}` template to stack). ld64 emitted
  `LC_DYLD_CHAINED_FIXUPS`; __const pointers hold chained rebase
  encodings (`0x30000100005384`: bits[42:0] = correct 0x100005384,
  top bits = subchain metadata). Nothing applies them: no dyld runs
  these statics (kernel jumps to _start) and mach_loader does not
  apply chained fixups to the main executable. Hence argv[0] passed
  to execve was garbage → kernel copyinptr EFAULT (the long-standing
  device execve errno 14), and the error printf crashed on the same
  pointer. This also explains earlier execve EFAULTs wherever a
  __const argv/template pointer was involved.
- Fix (hakios `a918a2cd`): link all libmini statics with
  `-Wl,-no_fixup_chains` (userland/build.sh LD + root26-darwin.sh LD,
  the only two pagezero link sites in the trees). Rebuilt
  stage0/init/child/var_store + unixthread conversion: 0 chained LC
  in all 4; __const absolute-VA qwords 101/164/100/171, encoded-looking
  0/0/0/0; device garbage qword absent, absolute `0x100005384`
  present. Ramdisk rebuilt (8388608 B, sha256 `8d6cd503…` pre-repack),
  payload repacked (kernel byte-identical asserted), loader rebuilt
  same A71 flags.
- Loader UX (same commit): silent reboot loop fixed — `write_logs`
  scans the returned log for `PANIC:`; on panic the success path also
  echoes the kernel log (full-screen mode) and `efi_main` holds
  (watchdog-pet loop, power button restarts) instead of cold-resetting.
- Build: full `boot-test.sh build` EXIT=0, 7× `verdict: ok`. New
  candidate sha256 `08ab617b2afd38c9d01fd5594076361994478c4894a4581acb0ceaad182b4e97`
  (8867840 B) at `/home/signalss/boot.img` + `tmp/boot-08ab617b.img`.
  NOT flashed this cycle (host-side only); flash + manual reboot owed.
- Harnesses fresh: boot_audit (pass-5 hold checks) `FAILURES: none`,
  `verdict: ok`; timer_exec_audit (pass-4fix: both LD sites, 4 rebuilt
  binaries no-chained-LC + absolute scan, garbage qword absent)
  `FAILURES: none`, `verdict: ok`; uefi/darwin/init/hang audits +
  init_overflow all `verdict: ok`.
- Still unproven: next boot reaching init's own checks (execve
  success on device), flash_root soft-fail path, and whether loader
  echo/hold is visible after kernel GOP mode switches.

## Mkboot bootloader path, UniXNU dropped (2026-12-09, device-proven)

- Decision (user): boot.img built by hakios `mkboot.py`/`mkpayload.py`;
  UniXNU packager, `UniXNUDxe` menu app, `UniXNURamDiskDxe` FAT payload
  delivery and `UniXNULib` dropped from the FD. Boot path now: ABL ->
  BootShim (copies FD + payload) -> Mu-Silicium FD (stock DXE) ->
  `DeviceBootManagerLib` registers HakiShim first in BootOrder ->
  HakiShim maps loader.efi from the shim payload copy at `0xF0000000`
  -> loader -> kernel -> init.
- BootShim (`uefi/BootShim/BootShim.S`, record in
  `uefi/patches/handoff-and-seclog.patch`, regenerated from the live uefi
  tree): header `image_size = FD_SIZE` (mkboot assert); self-copy
  shortcut removed; payload copy after the FD copy, size from the XNUP
  header at `_Payload+FD_SIZE`, skipped when 0 or > `0x04000000`,
  destination `0xF0000000`; payload cache-clean loop added. Staged
  BootShim.bin sha256 `3346506092b16984854fcb17d74b91ce76384a5507597e07ae0cef2803ce4bfd` (464 B).
- `MemoryMapLib`: `DRAM Above Kernel` (`0xA2B00000`+`0x15A000000`) split
  into `DRAM Above Kernel` +0x4D500000 Conv, `Payload`
  `0xF0000000`+`0x04000000` Reserved, `DRAM Above Payload`
  `0xF4000000`+`0x0108B00000` Conv. Ends unchanged; source and rationale
  in `docs/hardware-baseline.md`. Reserved so DXE never allocates over
  the shim copy; HakiShim `PayloadFromShim` therefore does not
  `AllocatePages` and the caller does not `FreePages` the shim payload
  (FAT-volume fallback still allocates/frees).
- `a71.dsc` / `Include/DXE.inc` / `Include/APRIORI.inc`: UniXNUPkg,
  DarwinBoot, DecompressDxe, UniXNURamDiskDxe, UniXNUDxe components
  removed (APRIORI DecompressDxe INF removed in this cycle: the FD build
  failed on its stale path reference). New
  `Library/DeviceBootManagerLib` (GUID matches `HakiShim.inf`
  `64478724-56DA-44F8-A2D8-0ADCE48D4F4D`): `BeforeConsole` registers the
  HakiShim boot option first, reusing an identical Boot#### or the
  lowest free number.
- FD build without the UniXNU builder: `build_uefi.py -d a71` needs a
  `DeviceBuild.py` a71Pkg never had; replicated
  `UniXNU/scripts/unixnu/firmware.py` build steps directly (BootShim
  make with `FD_BASE=0x9FC00000 FD_SIZE=0x300000`, EDK2 tree from the
  UniXNU feed copy `out/feeds/mu_basecore-8f10084c` because the uefi
  tree `Mu_Basecore` submodule lacks the `mipisyst`/`brotli` contents,
  `CLANG_BIN` from the UniXNU toolchain dir, `-D FD_BASE/FD_SIZE/
  FD_BLOCKS=768 DEVICE_MODEL=0 ENABLE_SECUREBOOT=0`). FD sha256
  `e0f0013d91206ff59bb61e8dfb0e0fb95e39ef8b7075e81f7038ef6241f6c69f`
  (3145728 B). FVMAIN has no UniXNU/DarwinBoot module GUIDs (utf16 count
  0); remaining ASCII `UniXNU` hits are feed debug paths.
- Image: `mkpayload.py` XNUP (loader.efi `1d40a16b…` first, kernel
  `058e7139…`, fixed ramdisk `848620d0…`, identity, cmdline with
  `bootcpu=7`), payload sha256
  `b5bd583069137b42229406d95f4b45fd199598f67019d2f0407a4e58863cc927`
  (26909992 B); `mkboot.py --board a71` (board `uefi{}` node
  fd-base/fd-size/header-version 1, synced hakios-devices `board.dts` =
  hakios copy), stock dtb appended. Candidate sha256
  `39872e7346270e9fcd28535c415b430e14a6e7c18bb0097ba7269941a05a21e3`
  (8556544 B), round-trip verified via `tools/image.py`
  (`boot_image_parts`/`boot_image_payload` byte-identical: front =
  shim+FD, payload = mkpayload output, dtb = stock `451e5946…`).
- Ramdisk-content fix (same cycle, `scripts/mk-ramdisk-userdata.py`):
  Boot tree gains `private/var` + `tmp -> private/var/tmp` and
  `var -> private/var` links; small tree gains `share/pattern.bin`
  (300000 B, init.c `pattern()` formula); required `--var-skel`
  (112 dirs, 1 link, from the verified os.img walk). Ramdisk sha256
  `848620d0…`.
- Host verdicts fresh: `mkboot_audit_test.py` `FAILURES: none`,
  `verdict: ok`; `verify.py fd` ok (SEC HOB GUID checked in FD blob,
  HakiShim present, UniXNU/DarwinBoot GUIDs absent — verify.py updated
  this cycle); `verify.py fw` ok (`listed: 73, disabled: 2`);
  `verify.py map --xbl …/xbl.elf` ok (`xbl descriptors: 65, map
  descriptors: 71`, `verdict: ok`); `verify.py sec` ok;
  `verify.py darwin` ok. Regressions boot/uefi/darwin/init/
  ramdisk/timer_exec/hang/init_overflow audits all `verdict: ok`;
  `keys-test.sh` EXIT=0.
- Device: flashed by TWRP `dd` (user: "flash it"; heimdall detect found
  no download-mode device, phone was in recovery), on-device head sha256
  after write `39872e73…` = candidate, pullback head byte-identical.
  User rebooted manually. Boot reached kernel + pid 1 with NO UniXNU
  menu: staged log (sha256 `28930ed5…`) shows loader entries, kernel
  load, `log: … bytes written … read back the same (0)` twice, kernel
  returned cleanly. Panic-area log (sha256 `d7d08f09…`, 0 `PANIC:`
  kernel lines; `EXT_PANICLOG` init only): `=== 36 checks, 1 failed ===`
  — the one fail is `mount the Darwin volume read only`, expected
  pre-rename (partition still `userdata`). The 6 ramdisk-content fails
  from the `08ab617b…` boot are gone. `=== init: done ===`, clean
  power-off halt.
- Still unproven: shim payload-copy writability was the risk; the boot
  above proves it. MenuApp reachability (firmware menu second-connect
  hang) unchanged and out of scope. Userdata rename + writes still owed
  (explicit confirmation + Android root shell).

- Direct-boot addendum (same day): `a71.dsc` sets
  `PcdPlatformBootTimeOut|0` (SiliciumPkg.dsc.inc sets 3). BdsDxe
  `BdsWait()` then skips its loop and the `[Volume Up] Boot Manager`
  splash, booting BootOrder[0] (HakiShim) immediately; the held-Volume-Up
  PriorityBoot check still runs. Built BdsDxe AutoGen:
  `_PCD_VALUE_PcdPlatformBootTimeOut 0U`. FD sha256
  `c7a3a0138d7ba89c7b5373c78261c1f512b84d2722ac2a351bef976b98c97e90`;
  candidate sha256
  `a82855de6c28643a7b7dad68771a17e82b1a2871b68a96031c8672c32c88729f`
  (8556544 B), `mkboot_audit_test.py` verdict ok (incl. both new
  timeout checks), `verify.py fd` ok. Flashed via TWRP dd, on-device
  head sha256 `a82855de…` verified.
- Direct-boot device result: booted straight to loader/kernel/init
  (staged log sha256 `7005d7f4…`, panic-area sha256 `87bfa232…`, 0
  `PANIC:`), clean power-off halt. `=== 36 checks, 3 failed ===`: the
  expected Darwin mount plus the shared-mapping pair. Second check
  cascades (`good && …`, init.c), so one root: `memset` through a
  MAP_SHARED ramfs mapping at offset 1000 not seen by `pread` (or
  short/wrong read). Same kernel/binary/ramdisk passed both checks on
  the `39872e73…` boot, and the only FD change is the BdsWait timeout,
  so recorded as a suspect flaky ramfs fault race, NOT attributed to
  direct boot without a repeat sample.
- Repeat sample (same `a82855de…` image, immediate reboot): staged log
  sha256 `67b967b1…`, panic-area sha256 `82a97650…`, 0 `PANIC:`,
  `=== 36 checks, 1 failed ===` — shared-mapping pair PASSED. Flaky
  confirmed: same image fails the pair 1 boot in 3 (pass on
  `39872e73…`, fail+pass on `a82855de…`). Root cause unresolved;
  next audit candidate is the ramfs shared-fault/page-in path in
  `hakios/fs/ramfs/ramfs.c` (needs repeated-boot statistics or a host
  repro, neither faked here).

## Userdata renamed to darwin + APFS images written (2026-12-09, device-verified)

- User said go. GPT backup pulled read-only first (head sha256
  `0a0fc756…`, tail `4e9dfb1d…`-region corrected pull; entry 32
  `userdata` 2475264..31218654, GUIDs `1B81E7E6-…3335` type+unique,
  header/table CRCs ok, backup GPT intact). Rename in TWRP:
  `sgdisk --change-name=32:darwin /dev/block/sda` (only the name;
  on-disk re-read verified entry 32 `darwin`, CRCs ok, LBAs/GUIDs
  unchanged). Kernel kept the old name (`BLKRRPART` EBUSY even after
  unmounting /cache and SCSI rescan) until a manual TWRP reboot;
  afterwards `PARTNAME=darwin`, `/dev/block/by-name/darwin -> sda32`.
- This TWRP has no working FBE decryption (`/data` unmountable), so
  the canonical script's `/data/local/tmp` staging is impossible and
  its `su` does not exist in recovery. Session-only shim at
  `/sbin/su` (tmpfs, `exec sh -c` pass-through; gone on reboot) makes
  `adb shell su -c …` work. Transport: new
  `scripts/darwin-write-twrp.py` pushes 256 MiB chunks to TWRP `/tmp`
  (2.4 GiB tmpfs < os.img) but imports the canonical tool unmodified
  and reuses its checks verbatim: `prepare`/`blocks_ok` range rule,
  `identity()` before every dd, `guarded()` same-shell node+size
  check, per-chunk phone sha256 vs host bytes, full read-back sha256.
- Canonical `check` ok after reboot (identity matches
  `firmware/a71/darwin.json` exactly); `selftest` ok (every refusal
  refused, GPT as it was). Plans: os.img (1374208 blocks,
  `9f430a58…`) at 0, systemos.img (665600, `2279bf44…`) at 1374208,
  app.img (2560, `6b9d1f09…`) at 2039808 — ends exactly at
  SYSTEM_END 2042368, kernel part untouched.
- Writes (DARWIN_WRITE=yes): all three `twrp-write: done …
  verified`, read-back sha256s `9f430a58…` / `2279bf44…` /
  `6b9d1f09…` — the same. Chunk dd ~370 MB/s.
- Still unproven: first boot with darwin actually published by the
  loader (APFS root mount, flash_root graft, cryptexes). Next boot
  tests that path for the first time.

## First boot on darwin APFS (2026-12-09, device logs)

- Boot partition still holds `a82855de…`. Post-write logs pulled
  read-only from TWRP: `log-staged-postwrite.bin` sha256
  `72716e4bf63dfda93119cdaa86daac5d4c27d6a2d5ec5dd09a1d765c0522a2ba`,
  `log-panic-postwrite.bin` sha256
  `8ea41547b510194fdacd86b1f1cbfe640f2d7ed057753c8ac158571b5929ab91`
  (in `tmp/work/device-pull/`).
- init: `[ ok ] mount the Darwin volume read only`, OS cryptex
  (`/dev/ufs_darwin,c=1`) on `/private/preboot/Cryptexes/OS`, App
  cryptex on `/private/preboot/Cryptexes/App`, `=== 44 checks,
  0 failed ===` (flaky shared-mapping pair passed this boot).
- Then process 1 execs `/sbin/launchd` and dies:
  `Library not loaded: /usr/lib/libSystem.B.dylib … (no such file,
  no dyld cache)` → `PANIC: initproc failed to start`. First real
  launchd-as-pid1 attempt on stock Apple images.
- Root cause, traced in dyld (`/usr/lib/dyld` from os.img) disasm:
  `CacheFinder` ctor, env `DYLD_SHARED_CACHE_DIR` unset, calls
  `_ignite` (libignition in dyld). Stock ignition needs a real APFS
  preboot volume: fsctl(`J`,106) root-device-info (failure 25
  tolerated) then fsctl(`J`,80) devnode-by-role(PREBOOT=0x10) at
  `_ignition_get_devnode_by_role` (0x5f82c), then mount point by
  role via sysctl `vfs.generic.apfs.edt_fstab` (absent in this
  kernel). Our APFS vnop ioctl returns ENOTTY for everything
  (`apfs_vnops.c` `apfs_vnop_ioctl`), so ignition fails 25.
  CacheFinder fallback opens `/System/Library/Caches/com.apple.dyld/`
  on the root volume — absent there (no firmlink registered by
  hakios APFS either; `vnode_setasfirmlink` has no caller) →
  ENOENT, fd −1, `openat(−1, dyld_shared_cache_arm64)` EBADF, no
  shared cache ever mapped, libSystem load fails.
- Our layout has no preboot-role volume at all (os=SYSTEM role,
  systemos/app role 0; RAM boot volume stands in at
  `/private/preboot`), so stock ignition cannot succeed by design.
- Fix (init-layer, minimal): when init execs launchd in
  `flash_root_mode`, pass
  `DYLD_SHARED_CACHE_DIR=/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld/`.
  Disasm-verified: env open succeeds → `_ignite` still fails 25 →
  CacheFinder keeps the env fd (fallback only when fd == −1) →
  dyld opens `dyld_shared_cache_arm64` in the OS cryptex and maps
  it via `shared_region_map_and_slide`; kernel mount check accepts
  it via the hakios preboot-cover patch in `vm_unix.c`
  (CONFIG_CSR off in this build, `NCONFIG_CSR 0`).
  Later processes reuse the mapped shared region. Device proof
  pending a flash of the fixed image.

## Stock DisplayDxe switch (2026-12-09, host-verified, not flashed)

Goal: replace `SimpleFbDxe` (GOP memcpy only, never touches DSI) with the stock
`DisplayDxe` for the A71's own panel, pure stock with the tiniest adaptation.
No device was flashed, rebooted or written; build/verify only.

Changes (canonical `hakios-devices/a71/uefi/Platforms/Samsung/a71Pkg/`):

- `a71.dsc`: `USE_CUSTOM_DISPLAY_DRIVER` 0 -> 1. The flag already wires the
  stock set in `DXE.inc`/`APRIORI.inc`: `DisplayDxe` (+ `CPRDxe`) in,
  `SimpleFbDxe` out. No new driver, no binary patch.
- `Include/RAW.inc`: removed the boe `Panel_boe_amoled_fhd_plus_dsc_cmd.xml`
  FREEFORM (GUID `92FA25C1-5EDD-4328-8924-A66F25F82500`). Evidence below: the
  stock binary never loads an FV file by name, and that XML is the wrong
  panel (1080x2160 BOE) besides.

Panel selection / XML path (REA + disasm of the stock binary, PE sections
VA == file offset, `.text` VMA/rawptr `0x1000`):

- Stock binary `Binaries/a71/QcomPkg/Drivers/DisplayDxe/DisplayDxe.efi`
  sha256 `d4c6d9b0ee4e5b07300841832ef9a43bdfc3231e18693162d93a2ce336c1dde6`,
  323584 bytes. Depex TRUE, FILE_GUID `4138022F-06C7-4F79-9C94-7E33B511A4E7`.
- Entry -> `FUN_74ac(0,6,&DAT_3e260)` -> `FUN_c3d8`. `FUN_c3d8` publishes
  `DisplaySupportedPanelCount` / `DisplaySupportedPanelList` (comma list of
  the 27 baked DT-info names at `0x32260` stride `0xe0`; entry 22 is
  `S6E3FA9_AMB667UM06_FHD_cmd` id 42, long
  `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD:`), then reads the optional
  `DisplayPanelOverride` EFI variable. Nothing presets it; the stock path
  does not need it.
- `MDPDetectPanel` (`FUN_7b6c`) calls platform op0 (GETPANELCONFIG). Case 0
  (`0x1583c`) first stores the Virtio XML ptr `0x33bb4` len `0x7bf`, then
  calls `FUN_eeec(display, param, 0)`, which overwrites ptr/len from the
  per-display context entry (ctx+0x270 ptr, +0x278 len, +0x288 id; second
  slot +0x290/+0x298/+0x2a8 for param3 != 0).
- `FUN_eeec` runs `FUN_e908(ctx)` first: hardware detection. It reads the
  `lcd_id` GPIO bits (`ddi_id`), and for each registered panel compares
  expect vs `ddi_id` under a valid mask (up to 6 patterns), then calls the
  panel's `check_support` callback (ctx+0x8a0). Match -> ctx+0x260 = panel
  index, log `found supported panel: %d`. No match -> `choose last panel`.
  First use (ctx+0x690 == 0) does a minimal DSI init per candidate and
  powers it down again.
- Registration for this panel is `FUN_27024` (no direct `bl` xref; indirect
  table call, REA callers empty): callbacks ctx+0x760=`0x271a0`,
  +0x7b0=`0x27330`, +0x800=`0x2750c`, +0x850=`0x274a0`, +0x8a0=`0x274a8`
  (check_support), +0x940=`0x275ec`; lcd pattern `0x14400` expect+mask;
  embedded XML ptr `0x38291` len `0x12a8` (4776) id 42 stored at
  ctx+0x270/+0x278/+0x288 and duplicated at +0x290/+0x298/+0x2a8
  (`0x27154 add x16,#0x291`, `0x27158 mov w11,#0x12a8`, `0x2715c mov w13,#0x2a`).
  Embedded XML head: `<?xml...?><PanelName>AMB667UM06</PanelName><PanelDescription>LSI Single DSI Command Mode Panel (1080x2400 24bpp)...`
  Timings H 120/122/121, V 248/16/2, IF9/PF3, bitclock 1176500000, lanes 4,
  refresh 60, TE 2400, DSITrafficMode 2, AutoRefreshFrameNumDiv 2,
  DSILP11AtInit True. Six embedded XMLs total (Virtio `0x33bb4`,
  AMS622MR01 `0x36ccc`, AMB667UM06 `0x38291`, AMS667UK01 `0x3961a`,
  AMS646UJ01 `0x3a956`, AMS670TA01 `0x3bc76`).
- op13 (GETPANELXMLINFO, `0x15bc8`) is not the DSI path: id > 3 returns 5;
  ids 0-3 resolve via table2 (`0x412e0` stride `0x48`, ids 15/16/23/29 at
  +0x3c), call `FUN_16288` FindPanelIndex + `FUN_162d0` log, then store the
  Virtio ptr/len anyway. Caller `FUN_b9xx` case 4 copies those into its
  out-struct. Samsung cfg entries (table1 `0x405a8`, ids 33-46) carry
  filename `"Don't Use"` at cfg+0x10 (`0x31cac`); only Qcom reference
  entries carry `Panel_*.xml` names. The FV2 protocol GUID occurs nowhere
  in the binary (`find == -1`), so no FV-by-name load exists to feed.
- Bootargs: `FUN_bd24` writes ` msm_drm.dsi_display0=` + DT long name into
  the bootargs EFI variable; `FUN_c12c` appends the display cmdline to
  `/chosen/bootargs` of the received DT and rewrites
  `/reserved-memory/splash_region`. Missing splash node (true for
  `a71-stock-dtb.dtb` sha256
  `451e5946f841fab9ad8b65b16e328e03560c64001c4d5600bcac3d016a023c14`) logs
  `Display: Could not get splash memory region node` and returns 0 —
  non-fatal. No pre-op0 parse of `msm_drm.dsi_display0=` was found; the
  earlier baseline claim (parse bootargs, load matching FREEFORM) is
  withdrawn in `docs/hardware-baseline.md`.
- GOP Blt (`FUN_2298`): op0 copies then `FUN_2098`; op1 (BufferToVideo)
  copies via `FUN_25b4` and returns 0 skipping `FUN_2098`; op2/op3 copy and
  flush. `FUN_2098` = cache flush only: gated on `(DAT_44e64|0x10)==0x12`,
  `FUN_3264` -> `FUN_3738` line size + `FUN_31d4` loop of `dc cvac`
  (`0x3814`) + `dsb sy`/`isb` barriers. No DSI commit in Blt at any op.
  The old "op1 skips the latch" hypothesis is wrong; op1 skips the flush.
  Whether cmd-mode auto-refresh latches Blt frames without an explicit
  commit (MDP kickoff in `FUN_22400`) is unproven host-side.
- Config selection op6 (`0x159cc`): override entry (from
  `DisplayPanelOverride`) -> DT-info search by id; else `DISPLAYID` var
  index < 4 -> table2[idx]; else platform word `DAT_4a740 == 3` ->
  table2 prim/sec; else table2[0]. This picks interface/timing config;
  the XML above comes from the ctx registration independently.

Build (sanctioned `scripts/fdbuild.sh`, BootShim rebuilt, DEBUG_CLANGPDB):

- Reinstall: `UNIXNU_UEFI=/home/signalss/a71/uefi UNIXNU_DEVICE=.../a71
  python3 scripts/install-uefi-platform.py` -> `a71Pkg -> ...`,
  `handoff-and-seclog.patch already applied`.
- FD `SILICIUM_UEFI.fd` 3145728 bytes sha256
  `0e7d27eb44594f00434c9f141ec09892ca557840f4287ce890ecf2f73460fec4`.
  FVMAIN 6660096 used 6659280 (99%Full), FVMAIN_COMPACT 1428768/3145728.
- FVMAIN.Fv checks: DisplayDxe GUID `4138022F-...` present (off 1124),
  CPRDxe GUID `1B52138D-...` present (off 1490016), SimpleFbDxe GUID
  `DCFD1E6D-788D-4FFC-8E1B-CA2F75651A92` absent, string `SimpleFbDxe`
  absent, boe FREEFORM GUID `92FA25C1-...` absent. (`Panel_boe_...` string
  still present inside DisplayDxe's cfg table — expected, inert.)

Candidate image (`tmp/work/boot-mkboot-displaydxe.img`, not flashed):
shim + new FD + existing payload + stock DTB via `mkboot.boot_image`
(version 1), payload/DTB byte-identical to `boot-mkboot.img`.

- size 8656896, sha256
  `5862701511283e957e6c633f396655f239f4a37fc0bb75339069fdcfafe54e4d`
- FD sha256 `0e7d27eb44594f00434c9f141ec09892ca557840f4287ce890ecf2f73460fec4`
  (3145728 bytes)

Verification verdicts (verbatim tails):

- `verify.py fw --uefi /home/signalss/a71/uefi`:
  `pil cfg: [AUTO] 0, [RETAIL] 0 image(s), 9 sections, device copy embedded`,
  `UFSDxe: stock A71 binary, sha256 064d4a6b9c5c28cb`,
  `listed: 74, disabled: 1`, `FD: 3145728 bytes`, `verdict: ok` (exit 0).
  The 1 disabled INF is SimpleFbDxe (banned-but-absent pass).
- `verify.py fd --fd .../SILICIUM_UEFI.fd --fv .../FVMAIN.Fv`:
  `ok LZMA firmware volume — 6660104 bytes`,
  `ok FD embeds the built FVMAIN — offset 8, sha256 c4f1f775f64543b3`,
  `ok SEC entry-argument HOB`, `ok HakiShim — 64478724-...`,
  UniXNURamDiskDxe/UniXNUDxe/DarwinBoot absent, `verdict: ok` (exit 0).
- `verify.py bootimg` on candidate: same 4 pre-existing mismatches as the
  old SimpleFbDxe image (page 2048 vs expected 4096, shim+firmware inner
  check, `/chosen` initrd window, ramdisk magic) — baseline identical,
  `ok embedded firmware volume — 0e7d27eb44594f00`,
  `ok appended device tree — 388050 bytes`. Not a regression.
- `verify.py config`: `verdict: ok`.
- `verify.py panel`: not run — live DT reference lost (pre-existing, see
  panel note above); embedded XML extracted at
  `tmp/work/stockxml/AMB667UM06.xml` (4775 bytes, trailing NUL trimmed).
- `tmp/work/mkboot_audit_test.py` extended with the DisplayDxe section
  (candidate front == shim+new FD, payload/DTB unchanged, FD sha prefix,
  DisplayDxe/CPRDxe GUIDs present, SimpleFbDxe GUID/string absent, boe GUID
  absent, flag=1, RAW.inc clean, stock binary sha + embedded AMB667UM06 +
  DT-info name): 41 checks, `FAILURES: none`, `verdict: ok` (exit 0).

Residual risks (need first flashed bootlog; explicitly not flashed here):

- `FUN_e908` logs `found supported panel` only if the `lcd_id` GPIO read
  matches the `0x14400` pattern under TLMMDxe; otherwise `choose last
  panel`. Registration order (hence which panel is last) was not resolved
  host-side — indirect callers of `FUN_27024` are unresolved in REA.
- Op6 config default (table2[0] id15 boe-wqhd) applies when no override,
  no `DISPLAYID`, and `DAT_4a740 != 3`. What `DAT_4a740` (PlatformInfo
  fill) holds on this board was not traced to ground; if op6 config and
  ctx XML disagree, bootlog panel name is the evidence needed.
- Blt op1 skipping the cache flush may still matter for GOP text legibility;
  cmd-mode auto-refresh latch behaviour is unproven.
- CPRDxe is included because `DXE.inc` gates it on the same flag (stock
  A71 XBL set); its necessity for DisplayDxe (Depex TRUE, no protocol deps
  in the .inf) was not independently proven, but removal would deviate
  from the stock set for no measured gain.

## Not verified

- The DCS backlight path: the register offsets are from the stock kernel, but
  sending 0x51 through the controller needs the phone.
- Any root device: the firmware still has no UFS block device; see the SMMU
  note in `docs/hardware-baseline.md`.
- Touch (SEC Y771: the board lists `touch-sec-ts`, but the driver has only run
  against a model), audio, cameras, Wi-Fi, GPU and thermal: none has a hardware
  result.
- The charger config (`Binaries/phoenix/RawFiles/QcomChargerCfg.cfg`) is already
  the SM7150 file and holds Samsung's own JEITA and voltage values, but which
  `[Platform*]` section the ABL selects is a runtime platform type no host file
  shows; the selected limits cannot be checked without a charge test.
- The SD card GPIO config keys (`Sdc1/2GpioConfigOn/Off`) have no consumer source
  in the tree, so their values are not corroborated either way.

## DisplayDxe never dispatched: two DEPEX protocols have no publisher in our FD (2026-12-09)

- Device fact (read-only pulls from TWRP, boot partition head sha256-verified
  `9f97105f…` = no-CPRDxe candidate): staged/panic log shas still
  `72716e4b…`/`8ea41547…` after every DisplayDxe boot. Consistent with
  DisplayDxe never dispatching (no GOP, boot proceeds invisibly, kernel never
  returns so loader never flushes logs) — not only with a firmware hang.
- Stock `DisplayDxe.depex` decoded fresh: 9 PUSH (opcode 0x02) + 8 AND (0x03)
  + END (0x08): `157A5C45` PlatformInfo, `B0760469` ChipInfo, `5BEF7C41`,
  `C1BFF82D`, `A966CC4F`, `47861DFF`, `AD9AEC18` TLMM, `B27AE8B1` I2C,
  `241AFAE6` Clock.
- Publisher scan (bytes_le over all 42 `Binaries/a71` .efi, over 305 built
  Build .ffs/.efi/.depex files, and text grep over uefi+feed INF/DEC/H):
  `A966CC4F-EE6C-424D-A762-8ED3B5A4A501` and
  `47861DFF-556F-4269-9B28-062EC3ECB30D` occur ONLY in DisplayDxe's own FFS
  DEPEX section. No publisher anywhere in our build: DisplayDxe can never
  dispatch. Other-device stock FV dumps (worthdoingbadly qcomxbl: lenovo,
  crosshatch, taimen, marlin) show the same 9-GUID DEPEX, so the publishers
  exist in full stock FVs but are not in the `Binaries/a71` set we ship.
  Stock A71 `abl` pulled read-only for reference (sha256
  `16d28246…`): its FV holds Samsung SECAPPs (Odin/LinuxLoader/QuestSOD),
  DXE FVMAIN nested compressed inside LinuxLoader — not yet extracted.
- `DisplayDxe.efi` itself contains only 6 of the 9 GUIDs (157A5C45, B0760469,
  5BEF7C41, AD9AEC18, B27AE8B1, 241AFAE6; zero hits for C1BFF82D, A966CC4F,
  47861DFF): the two missing ones are ordering-only DEPEX deps, never
  LocateProtocol'd by DisplayDxe code.
- Fix (devices, canonical Binaries copy installed by
  `install-uefi-platform.py`): `DisplayDxe.depex` rewritten with only the 7
  GUIDs that have publishers in our FD (126 B: 7 PUSH + 6 AND + END). Stock
  `.efi` binary untouched. CPRDxe stays omitted (single-variable test vs
  `9f97105f…`). Rebuilt FD sha256 `3fa55a2b…`; built DisplayDxe FFS verified:
  g5/g6 count 0, kept GUIDs present. `verify.py fd` ok.
- Candidate `boot-displaydxe4.img` sha256
  `418a4eb6d32f82b55313d988ce63e064a4cc3a4b59eb0373de428a91e851c454`
  (8640512 B, FD `3fa55a2b…` + payload `a71-2` with dyld env fix), round-trip
  front/payload/dtb exact, header v1. Superseded before flashing by
  `boot-displaydxe5.img` below (same FD, diagnostic loader marker added).
- Loader alive marker (hakios `21597228`): `efi_main` prints `LOADER_ALIVE`
  and calls `flush_log()` right after the platform line, before payload
  parse/kernel run. The staged log then proves the loader ran even if the
  kernel never returns or the screen stays black. Loader rebuilt with the
  A71 flags (`-DLOG_PARTITION=u"boot"`,
  `-DLOG_PARTITION_OFFSET=0x3000000ULL`): sha256 `23737852…`, 95232 B,
  `boot` UTF-16 name present, no `logdump`. Payload `a71-3`
  (sha256 `ee22efc0…`) = `a71-2` with only the loader entry swapped
  (round-trip: 4 other entries byte-identical).
- Candidate `boot-displaydxe5.img` sha256
  `3ad72e943f079861a452b1ed2ea51558d4c0fda47634bc1c7acaf881314474c0`
  (8640512 B, FD `3fa55a2b…` + payload `a71-3`), round-trip exact,
  `verify.py fd` ok, `boot_audit_test.py` `FAILURES: none`, `verdict: ok`.
  Device proof pending flash.
- Candidate 5 device result (user-flashed, TWRP read-only pull): staged log
  unchanged (`72716e4b…`), zero `LOADER_ALIVE`. So boot hangs before the
  post-console marker flush — in firmware, HakiShim, or the loader's own
  console/GOP path (`console_banner` -> ConOut set_mode/output_string runs
  before that flush; a GOP Blt hang leaves no trace).
- REA trace of SetMode callees (FUN_7160 SetupPipe FUN_829c, panel init
  FUN_8118->FUN_17da0, FUN_9830, FUN_8198, FUN_17684 packet send, FUN_e908
  lcd_id): loops bounded (e908 compare loop caps at 6 tries; 829c counts
  pipes). No unbounded poll proven. FUN_17684's command-string walk
  pointer advance not fully verified.
- Loader entry marker (hakios `2b1ae114`): `efi_main` seeds `LOADER_START`
  into the log buffer and flushes before `console_banner`. Loader sha256
  `c7172a41…`. Payload `a71-4` sha256 `327b3c9d…` (only loader swapped vs
  `a71-3`). Candidate `boot-displaydxe6.img` sha256
  `f1e102c9b79f6bb230ef222d22ece988e9a9249eba2a44d54edd6bffaa65a395`
  (8640512 B, same FD `3fa55a2b…`), round-trip exact, `verify.py fd` ok,
  `boot_audit_test.py` ok. Decision rule: `LOADER_START` present +
  `LOADER_ALIVE` absent = hang in console/GOP path; both absent = firmware
  never reached loader. Device proof pending flash.
- REA continuation: no unbounded loop found in FUN_7160/829c/8118/9830/8198/
  17684/181bc/195ac/1951c/19174, PHY tables (FUN_1cad4/FUN_1cd10/FUN_1e370
  bounded timeouts), FUN_e908 (6-try cap), FUN_25b4 GOP Blt (bounded fills),
  FUN_6c64/FUN_ca94/FUN_7b6c/FUN_17934/FUN_23fbc/FUN_81dc/FUN_15664 loops all
  counted. Packet-send retries are bounded but can be slow (100 ms timeout
  per attempt).
- CPRDxe restored (single variable vs candidate 5): ClockDxe's clock table
  contains `gx_gdsc`, so CPR's acquire path exists; the omission was only
  ever tested with the broken DEPEX. `DXE.inc`/`APRIORI.inc` re-add CPRDxe
  after ClockDxe. FD sha256 `db92cd71…`, `verify.py fd` ok. Candidate
  `boot-displaydxe7.img` sha256
  `0eccd4ab1a0eaaf4f7789de86baeda56ee061bf7dd84a52e571a16d53b45144a`
  (8654848 B, payload `a71-3` unchanged), round-trip exact,
  `boot_audit_test.py` ok. Device proof pending flash.
- If still black: DisplayDxe dispatches but entry/panel-init fails soft
  (next trace: FUN_6714 MDP init return paths, FUN_6ba4, FUN_7b6c XML parse)
  or CPRDxe omission itself breaks gx_gdsc clock voting (test: restore CPR
  after ClockDxe with the fixed DEPEX).
- DisplayDxe hang audit pass (host REA, no device): SMEM-deadloop
  hypothesis eliminated — SmemDxe entry (FUN_1b70) runs the same
  smem_init (target-info/"not initialized by Boot"/version deadloops)
  unconditionally, SmemDxe is APRIORI in every FD, and SimpleFb FDs
  boot, so init succeeds on this chain; DisplayDxe's linked copy
  (FUN_29060, reached via FUN_291c8 from FUN_b3e4 via FUN_74ac op2 in
  GOP SetMode tail) takes the same path. All 8 runtime-located
  protocol GUIDs in DisplayDxe.efi (PlatformInfo 157a5c45, ChipInfo
  b0760469, Clock 241afae6, TLMM ad9aec18, I2C b27ae8b1, Pmic 5bef7c41,
  PmicGpio 60759b13, SMEM f4e5c7d0) have publishers in Binaries.
  Entry/SetMode traces closed: FUN_6714 table walks bounded
  (>9 exits fail-soft), FUN_7160 all fail-soft returns, FUN_1d64 tail
  bounded, FUN_829c while(true) breaks on param[10] pipe count,
  FUN_16c64/FUN_16fbc while(true) loops counted with return exits,
  FUN_17684 zero-advance only at packet size 252 mod 256 (embedded
  AMB667UM06 init sequence: 23 packets, max 11 B), FUN_d90c clock-name
  walks zero-terminated, FUN_1835c/FUN_18858 contain no while loops.
  MemoryMapLib maps MDSS 0xAE00000/0x134000, DISP_CC, TLMM, GCC, SMMU.
  Remaining suspects: clock/GDSC power state when CPRDxe absent
  (candidate 5) vs restored (candidate 7, pending user reboot),
  display-thread sync (FUN_5314/FUN_53ac), aggregate bounded DSI
  timeouts (slow, not hang). Harness
  `tmp/work/displaydxe_audit_test.py`: FAILURES none, verdict ok
  (all 8 publishers, SmemDxe strings, 23 packets max 11 B, maps,
  DXE wiring checked verbatim).
- Hang audit round 2 (host REA): loader triggers the hang itself —
  `console_banner`->`console_fullscreen` picks largest ConOut mode and
  calls SetMode, GraphicsConsole mismatch -> GOP SetMode FUN_1d64 ->
  FUN_7160 (GPIO op8, SetupPipe FUN_829c, panel init FUN_8118, pipe
  start FUN_9830, init seq FUN_8198). All traced leaves bounded:
  FUN_195ac poll counter param_3/100 x100us then 0xd; FUN_1835c/FUN_18858
  and leaf register helpers FUN_1a224/1abe0/1a3e8/1a448/1aba8/1c400/
  1bb30/1bcb0/1bba4 contain zero loops (single-shot via FUN_1a188);
  FUN_2870c I2C init counted; FUN_18040/FUN_24a14 one for<4 loop;
  FUN_21784 clock loops counted by DAT_4c6c0 table counts. FUN_53ac
  spin = Osal semaphore assert-deadloop (misuse only); thread path
  gated by EnableDisplayThread config (FUN_338c via "UEFI Config Lib"
  FUN_32e4) — absent config leaves DAT_44e68=0, no sync waits.
  No unbounded wait exists in DisplayDxe code on the SetMode path;
  remaining mechanism is below code level: GDSC/clock power state of
  MDSS (ClockDxe table has mdss_core_gdsc + disp_cc_* clocks; CPRDxe
  presence is the candidate5->7 single variable) or aggregate bounded
  DSI timeouts vs firmware watchdog. Candidate 7 (CPR restored,
  0eccd4ab) reboot result still pending user report; staged-log
  LOADER_ALIVE check decides proceed-vs-hang on next TWRP visit.
- Hang audit round 3 (host REA, ClockDxe/CPRDxe binaries): Clock
  protocol interface struct @0x2b140, op+0x50 = FUN_1630 (name lookup
  via inner vtable +0xa8, error 0x8000...18 if absent). CPRDxe entry
  FUN_37a0 deadloops iff Clock locate (GUID 241afae6 at CPR 0xd040,
  verified == DisplayDxe slot 0x3e140) or acquire("gx_gdsc") fails.
  gx_gdsc + mdss_core_gdsc present in ClockDxe GDSC name table
  (file 0x179a7 region), rail_xo/rail_cx/rail_mx sources present.
  ClockDxe entry deadloop paths exist (InitBases FUN_2d3c fail,
  InitTarget FUN_a46c bounded retries, InitVoltage wrapper FUN_6994
  always returns 0) but are CPR-independent and proven untaken by
  SimpleFb boots. Clock enable FUN_3b34: GDSC wait bounded 250 tries
  then warning; rail_xo resolve (FUN_3d48) fail = deadloop, sources
  are ClockDxe-internal target-config list. DisplayDxe FUN_24a14
  callees (2478c/254a8/237d8/254fc/26c94/24848) all zero loops.
  Harness extended (CPR GUID/gx_gdsc/rails): verdict ok.
- Hang audit round 4 (host REA): TLMMDxe ops are thin wrappers
  (op+0x8 FUN_134c -> inner vtable+0x48, op+0x20 -> +0x50, single
  DAL call, no loops). Remaining DisplayDxe callees FUN_224e8,
  FUN_23900 (SetupAutoRefresh), FUN_246ac, FUN_25dd4, FUN_22924 all
  zero loops. Concrete deadloop candidate found in ClockDxe clock
  enable FUN_3b34: clocks with flags&0x28000==0x8000 resolve source
  "/arc/client/rail_xo" (FUN_3d48 bounded search); not found ->
  FATAL + FUN_7eb4 infinite loop. String evidence ambiguous:
  rail_cx/rail_mx descriptors at ClockDxe file 0x32b20/0x32c60,
  rail_xo descriptor slot also exists at 0x360c0 (name ptr
  0x12f4c), so resolve may succeed; trigger (mdss clock carrying
  0x8000 flag) unproven host-side. SimpleFbDxe contains no Clock
  GUID/mdss refs, so SimpleFb boots do not exclude this path.
  If candidate 7 is black after full minute, this is the prime
  suspect; candidate fix is a same-length string patch in
  ClockDxe.efi (/arc/client/rail_xo -> /arc/client/rail_mx) —
  NOT built until device result decides.
- Hang audit round 5 (host REA): rail_xo hypothesis weakened —
  ClockDxe voltage-rail descriptors are 0x38-stride entries; the
  rail_xo name slot at 0x360c0 sits in that table (preceding entry
  fields at 0x36088..), same style as rail_cx/rail_mx slots, so
  FUN_3d48 resolve likely succeeds; trigger flag on mdss clocks
  still unproven. Clock enable FUN_3b34 returns success (0) even
  when the GDSC-on poll times out after 250 tries (warning only) —
  downstream MDSS register access with GDSC off would stall on the
  fabric with no code loop visible, matching all device evidence
  (black, no marker, no unbounded loop anywhere traced). TLMM inner
  ops are single DAL calls behind wrappers FUN_134c/FUN_1460.
  Remaining decision is device-side: candidate 7 (CPR restored)
  reboot result. If black, next single-variable host build is the
  rail_xo->rail_mx same-length string patch in ClockDxe.efi
  (19-byte string, one-byte diff x2), re-verified by harness.
- Hang audit round 6 (host binary parse): disp_cc_mdss source
  descriptors (e.g. 0x33e98 for mdss_mdp_clk) carry +0x10 =
  rail_cx slot (0x32b20) and +0x18 = rail_xo slot (0x360c0) —
  both rails are framework-known, FUN_3d48 resolve succeeds,
  rail_xo deadloop hypothesis dead. Coherent remaining chain for
  candidate 5: without CPRDxe the NPA rail_cx/gx servers are
  absent, ClockDxe voltage votes (FUN_5828 via FUN_67f8-registered
  NPA clients) fail soft, GDSC enable poll (FUN_9448) times out
  after 250 tries yet FUN_3b34 returns success, first MDSS
  register access stalls on the fabric (no code loop). Candidate
  7 (CPR restored, 0eccd4ab) is the exact single-variable test;
  its reboot result decides. No new candidate built this round.
- Hang audit round 7 (host REA): Clock_SourceOn FUN_5ba8 has four
  deadloop exits (unconfigured source, missing calibration config,
  calibrate fail, enable/vote fail) but is reachable only via
  FUN_5828 for non-'/' sources. mdss enable path never gets there:
  FUN_3788 (from FUN_3b34 Clock_EnableClock) calls FUN_5828 on
  src[3] = rail_xo descriptor and FUN_3b34 calls FUN_5828(rail_xo)
  directly; name starts '/' so FUN_5ba8 takes the FUN_5ed8 branch,
  a no-op (rail_xo handles +0x88/+0x90 zero, refcount +0x50 and
  parent +0x68 zero; harness section 7 checks all five fields).
  FUN_347c source-configure loop bounded by *(src+1) (4 for
  mdss_mdp), deadloop only on pool allocation failure. CPR
  FUN_1bc0(1,1): DAT_d4e8 set in first block before second-block
  check, deadloop unreachable from entry; FUN_3870 deadloops only
  for rail id >= 5. Clock FUN_94f8/FUN_9448 zero loops. Untraced
  remainder: CPR FUN_1ed0 per-rail init, FUN_2f40/FUN_3098, Clock
  FUN_5828 callers at 0x41xx/0x54xx (not the enable path).
- Hang audit round 8 (host REA): CPR FUN_1ed0 per-rail init searches
  measurement entries from FUN_2d20 (count byte at +4, stride 0x10)
  via FUN_2c6c; no match leaves rail+0x60 zero -> deadloop at
  LAB_1f54. Data-driven: depends on FUN_524c-populated target image
  (FUN_3a70 allocs counts byte8/9/10 = 1,1,1, arrays, +0x30 block;
  then FUN_524c fills from static table). FUN_2f40 deadloops only
  on null param, FUN_3098 only on alloc failure. Clock FUN_40e4
  (disable path) calls FUN_5828 on freq-config source puVar8 =
  *(param4+8) only when refcounts zero; FUN_5068 ConfigClock uses
  same rail_xo funnel as enable. No reachable hang proven host-side
  in Clock enable path; CPR measurement match is last data-driven
  suspect if candidate 7 is black.
- Hang audit round 9 (host REA): CPR image blob comes from
  smem_get_addr(0x1d9) via FUN_35d4{{-}}FUN_9128; null return ->
  deadloop in FUN_3a70. FUN_9128 needs smem state 3 (device-proven
  via SmemDxe entry), item 473 < max-items word, protocol op+8
  addr nonzero. Item table is XBL-built (abl FVMAIN extraction
  blocked) so item 473 presence is host-unprovable; sampled DXE
  drivers reference imm 0x1d9 only in SmemDxe table walk (0x2a50).
  FUN_3184 returns 0 always; FUN_3120 DAT_d4f4 from DAT_d4c0
  protocol op+0xd8 (FUN_1b14) else 0; FUN_2c6c match needs entry
  type 5 or 0 with range containing DAT_d4f4. FUN_50ec section
  walker bounded unless zero-size section in blob. Remainder is
  exactly one data-driven CPR deadloop (SMEM 0x1d9) plus candidate
  7 device result.
- Hang audit round 10 (host REA): CPR FUN_1a3c LocateProtocol
  deadloop unreachable: GUID at CPR 0xd080 is ae37b942 (DAL),
  CPR DEPEX requires it, publisher DALSYSDxe verified in Binaries
  scan; dispatch guarantee means locate succeeds. CPR linked
  smem_init FUN_8fc0 head identical to SmemDxe/DisplayDxe copies
  (base nonzero, target-info word +0xc0==1, version +0x5c) —
  eliminated round 1 via SmemDxe entry on device. Host audit
  exhausted: every reachable deadloop on Clock enable + CPR entry
  paths eliminated except data-driven SMEM item 0x1d9 addr
  (FUN_35d4) and CPR measurement range match (FUN_2c6c with
  DAT_d4ec=0, DAT_d4f4 from protocol op+0xd8 else 0). Candidate 7
  device result is the decider.
- Hang audit round 11 (host REA): DisplayDxe FUN_9b08 (FE-packet
  path handler) loop bounded by param_1[9] pipe count, failures
  log + return 5 (fail-soft). FUN_25e28/FUN_219a0 zero loops.
  GOP mode globals (DAT_44cb4 family) not referenced in entry
  FUN_156c or mode-query FUN_6c64 pseudo; ConOut-mismatch ->
  SetMode question stays open statically, but every callee on
  that path is fail-soft bounded (rounds 1-2). No SMEM ELF on
  disk to prove item 0x1d9 (artifacts hold only xbl.elf).
- Hang audit round 12 (host REA + binary parse): DisplayDxe mode
  globals at 0x44c80..0x44e40 are zero-filled BSS in file (GOP
  Mode runtime-filled); FUN_ca94 walks DT panel table (stride
  0xe0, match at +0x40, platform op 0xb) and references no mode
  globals. ConOut mismatch question remains statically open but
  immaterial: every SetMode callee fail-soft bounded (rounds
  1-2, 11). Host inventory complete: DisplayDxe entry/SetMode/
  Blt/panel/DSI/PHY/clock leaves, ClockDxe enable/config/disable
  funnels, CPR entry chain, TLMM wrappers. Remaining mechanisms
  are data-driven only: SMEM item 0x1d9 addr, CPR FUN_2c6c range
  value, GDSC poll timeout-then-success fabric stall.
- Hang audit round 13 (host scan): all-driver imm 0x1d9 scan hits
  in TLMMDxe/UsbPwrCtrlDxe are ASSERT __LINE__ args (470/473),
  not SMEM gets; DisplayDxe/SmemDxe/UsbConfigDxe hits are table
  walk adds. No shipped driver proven to consume SMEM item 473
  in SimpleFb-booting paths. CPR GUID slot @0xd4c8 is zero
  storage (runtime handle), publisher scan moot. SMEM 0x1d9
  presence remains host-unprovable; CPR FUN_2c6c range value
  likewise. No new reachable hang found.
- Hang audit round 14 (host): EFISmem.h and Qualcomm include
  tree contain no SMEM item 473 / CPR image definition; item
  0x1d9 stays host-unprovable. Candidate files re-verified on
  disk: boot-displaydxe7 0eccd4ab (8654848 B, matches flashed
  sha), boot-displaydxe5 3ad72e94, boot-dyldenv 9a2b7b31,
  /home/signalss/boot.img == displaydxe7.
- Hang audit round 15 (host harnesses, no QEMU): extended
  displaydxe_audit_test.py section 8 — DisplayDxe mode BSS zero
  in file, CPR mov w0,#0x1d9 @0x35e4 bytes, EFISmem.h has no
  0x1d9/CPR def, all three candidate image shas re-verified
  intact in-harness. displaydxe_audit_test verdict ok;
  boot_audit_test verdict ok.
- Hang audit round 16 (host harnesses, no QEMU): new
  display_candidate_diff_test.py verdict ok — candidate5 vs 7:
  BootShim identical, payload identical (26910000 B), appended
  DTB == stock DTB in both, FD shas 3fa55a2b (5) / db92cd71 (7),
  FV FFS counts 92 vs 93, only7 == CPRDxe GUID
  1B52138D-3FA3-4E50-B958-20887353F809, only5 empty, DisplayDxe
  + HakiShim in both. verify.py fd on extracted candidate7 FD
  verdict ok (built FVMAIN embedded offset 8, sha 961c6df2).
  Single-variable CPR difference proven at image level.
- Round 17 (host full harness suite, no QEMU): all 62
  tmp/work/*_audit_test.py run; 61 verdict ok initially,
  mkboot_audit_test FAIL on stale expectations (old candidate
  boot-mkboot-displaydxe.img + FD sha 0e7d27eb). Fixed harness
  to candidate7 (boot-displaydxe7.img, FD db92cd71, payload
  a71-3.payload): verdict ok. Suite now 62/62 verdict ok.
- Hang audit round 18 (host harnesses, no QEMU): extended
  display_candidate_diff_test.py — shipped DisplayDxe DEPEX in
  candidate7 FV == canonical fixed 7-GUID depex (157a5c45,
  b0760469, 5bef7c41, c1bff82d, ad9aec18, b27ae8b1, 241afae6),
  publisherless GUIDs absent; FV layout order Clock(1898456) <
  CPR(2177080) < Display(2780384). SimpleFb FD c7a3a013 FV has
  92 FFS with CPRDxe and DisplayDxe both ABSENT, ClockDxe present
  -> Clock entry device-proven, CPR entry never device-proven in
  any booting image. Harness verdict ok.
- Hang audit round 19 (host): xbl.elf strings show AOP CPR code
  (cpr_init@30d46c etc.) only; no SMEM item table. EFISmem.h +
  Silicon/Platforms headers contain no SMEM_CPR / item 473 def.
  SMEM 0x1d9 presence stays host-unprovable from disk artifacts.
- Hang audit round 20 (host REA + DTB parse): stock DTB
  (dtc decompile 19217 lines) mdss_mdp children are only
  smmu/rscc/rotator — no panel nodes; Samsung panel selection
  is lcd_id/DDI driven. FUN_e908 traced: iterates panels to
  count-2, DSIDriver_MinimalInit fail -> return error code,
  lcd_id mask/expect compare capped 6 tries per entry, match
  -> check_support vtable+0x8a0, no match -> last panel
  fallback. All bounded; no hang reachable statically.
  Embedded panel names include sec/S6E3FA9 AMB667UM06 entries.
- Hang audit round 21 (host REA): FUN_3120 returns 0 when
  DAT_d4c0 null (FUN_1b14 -> -1); DAT_d4c0 xrefs only at
  0x1a04/0x1adc/0x1afc/0x1b1c (CPR init region). FUN_2c6c
  predicate re-confirmed: entry type 5 or DAT_d4ec(=0) and
  min<=DAT_d4f4<=max. CPR measurement-match deadloop remains
  data-driven only (SMEM 0x1d9 image + range value).
- Hang audit round 22 (host REA): FUN_829c deep callees
  FUN_2251c (0 loops), FUN_21f50 (1 counted for), FUN_22400
  (0 loops) all bounded. FUN_15664 case8 PMIC GPIO chain traced
  into PmicDxe: GUID 60759b13-a8bf-46fe-b7e6-797bfb335df3 proto
  @0x20308 op+0x10=FUN_1e28 -> FUN_8424 -> setters -> FUN_7458
  -> FUN_155e8 -> SPMI proto (fa5f306b) op+0x18. Zero loops at
  every PmicDxe level. SPMIDxe op trace pending (REA provider
  java-timeout; host objdump route next).
- Hang audit round 23 (host): candidate7 FV FFS PE32 sections
  byte-identical to stock Binaries .efi for DisplayDxe
  (d4c6d9b0, 323584 B), CPRDxe (ae8037be, 61440 B), ClockDxe
  (e0605665, 278528 B) — build did not corrupt drivers.
  SPMI write op (PmicDxe FUN_155e8 -> SPMI proto op+0x18) is
  exercised by PmicDxe init in every booting SimpleFb image,
  so arbiter transaction terminates on this hardware.
  Harness gained PE32==stock checks, verdict ok.
- Hang audit round 24 (host objdump xbl.elf): XBL function
  0x1484fde4 does smem_get_addr(473) then smem_alloc(473,0x3000)
  if null (spin only if alloc also fails), then ULog append via
  0x1486fb40. Called by wrappers 0x14851074/0x14851238 from XBL
  CPR rail-init 0x148500e4 (rail ids 0x100/0x101/0x102/0x103/
  0x400/0x401), reached via op-thunk table slot @0x14843580.
  XBL+AOP run before abl/UEFI in every boot on this phone, so
  SMEM item 473 is allocated (XBL) and populated (AOP stock
  flow) before CPRDxe executes: FUN_35d4 null-return deadloop
  in CPR FUN_3a70 eliminated. Remaining CPR suspect: FUN_2c6c
  measurement range match only.
- Hang audit round 25 (host REA): CPR DAT_d4c0 is a DAL device
  handle attached in FUN_197c via DAL proto (DAT_d4b8, GUID
  ae37b942) op+8 with descriptor &DAT_d4c8 (BSS, runtime-filled);
  FUN_1b14 calls device op+0xd8; FUN_3120 fallback value 0 when
  attach/read fails. FUN_2c6c match (type 5|0, range vs fuse
  value) remains the last data-driven CPR suspect.
- Ramfs shared-mmap flake host audit (no change made): read path
  ramfs_sync_mapping -> ubc_msync(PUSHDIRTY|SYNC) ->
  memory_object_lock_request(IO_SYNC) -> vm_object_update ->
  memory_object_data_return synchronous in caller thread;
  write path refresh_cache in place + CLEAR_DIRTY. pagein
  (mount lock, fetch+bzero past size, abort past EOF) and
  pageout (try-lock/EAGAIN only for privileged daemon, spare
  page, store) reviewed clean. Unproven hypothesis: PUSHDIRTY
  missing a page installed writable without dirty bit on first
  write fault; not provable host-side, no fix applied on guess.
  Needs repeat-boot statistics on device (user-gated).
- Suite re-run: 62/62 *_audit_test.py verdict ok;
  display_candidate_diff_test.py verdict ok.
- Hang audit round 26 (host REA + last_kmsg): FUN_50ec section
  walker semantics resolved: header {u16 size, int type@+2};
  type==selector(6) -> advance 0x1e, fill out entry; else advance
  by size, return NULL. Zero-size section = offset never moves
  (FUN_4fec infinite) iff blob unpopulated. Stock last_kmsg.txt
  loaded-driver list (83 names incl. CPRDxe.efi at three boots,
  DisplayDxe.efi, SmemDxe.efi) proves CPRDxe entry completes on
  this hardware in stock boot; our CPRDxe PE32 byte-identical
  stock (round 23) and its inputs (DAL, Clock proto, SMEM 473
  via XBL+AOP) all present/proven. CPR entry hang now only via
  FUN_2c6c range match.
- Hang audit round 27 (host): stock last_kmsg driver list (83)
  vs Binaries INFs diffed. Most stock-only names are EDK2 feed
  drivers already in FD (ConSplitter, GraphicsConsole, Arm*,
  Variable...). Remaining Samsung abl-resident names (Ccic,
  Muic, RidAdc, GpioExp, SCHandlerRtDxe, SecRSADxe,
  VerifiedBootDxe, QcomWDogDxe, CapsuleRuntimeDxe,
  EmbeddedMonotonicCounter) are the only publisher candidates
  for A966CC4F/47861DFF; no binary/source on disk, no GUID hit
  in uefi tree. DEPEX override (devices e35986c8) stays the fix.
- Hang audit round 28 (host REA + objdump): ClockDxe DAL ops
  table located static in .text @0x12960 (header {0x1998,1,
  0x2b1f0,0x1998} + ops array, base idx3). DisplayDxe-called ops
  mapped outer->wrapper->inner->thunk->impl: GetClock
  (+0x08->inner+0x48->thunk 0x1b6c->FUN_31a8, counted while over
  ctx count+0x28 stride 0x60); Enable (+0x10->+0x50->0x1b80->
  FUN_3b34); Disable (+0x18->+0x58->0x1bc8->FUN_3dd4, deadloop
  only if rail_xo resolve FUN_3d48 fails - descriptor proven
  present round 6); SetRate (+0x30->+0x60->0x1c10->FUN_4418, no
  loops/deadloop in body; helper FUN_3f88 counted nearest-freq
  search fail-soft; FUN_40e4 reconfigure no deadloop/no while,
  FUN_5828 only at zero refcounts); Config (+0x48->+0xa0->
  0x1ea8->FUN_4a24, deadloop only on external-source alloc fail
  FUN_9058 when param4!=-1); Acquire/GetPDID (+0x50->+0xa8->
  0x1f38->FUN_4db0, counted over ctx count+0x68 stride 0x48);
  EnablePD (+0x58->+0xb0->0x1f4c->FUN_4e78 clean);
  DisablePD (+0x60->+0xb8->0x1f94->FUN_4f58 clean).
  Correction: FUN_5068 is inner+0x100 impl (thunk 0x206c), NOT
  ConfigClock as round 8 stated. Config deadloop unreachable
  via DisplayDxe: FUN_db90 calls Config only when entry cfgptr
  (+0x28) != 0, and all 40 mdss clock entries in DisplayDxe
  static tables (0x2ec98.. stride 0x38, harness-checked) have
  cfgptr=0, so SetRate branch taken instead (freq!=0 entries:
  gcc_disp_hf_axi_clk, disp_cc_mdss_mdp_clk variants only).
  Harness displaydxe_audit_test.py section 9 verdict ok.
- Hang audit round 29 (host objdump CPRDxe): FUN_52b4 populate
  semantics resolved. FUN_4fec loops FUN_50ec(selector 6) while
  counter < byte at blob+1; on match calls FUN_52b4(x0=blob,
  x1=entry, x2=cursor, x3=config-desc, w4=orig idx), else assert
  477 deadloop (0x5084). FUN_52b4 asserts 913/914/915/918 are
  self-branch sites (0x53c4/53f8/542c/5460) guarding CPR-internal
  config built by FUN_3a70 (count byte +8!=0, array ptr +0x10!=0,
  idx<count). All inputs are CPR-built structures + AOP blob;
  binary byte-identical stock (round 23), blob written by stock
  AOP loaded by XBL before abl in both chains, stock CPRDxe
  entry completes (last_kmsg). Asserts unreachable on our chain.
  Harness section 10 verdict ok.
- Round 29 correction: section 10 first run had 1 FAIL (bl opcode vs b in btarget helper); helper fixed to accept both, rerun verdict ok.
- Hang audit round 30 (host REA + objdump): FUN_6564 voltage
  vote clean (no loops/deadloop; bucket find FUN_665c, apply
  FUN_6708 -> NPA client vote fail-soft per round 6). FUN_958c
  EnablePD tail: null-checked indirect call through per-PD
  descriptor vtable[0] (GDSC-on function pointer from target
  config); poll-bound family already traced rounds 4-5
  (FUN_9448, 250 tries, returns success on timeout). No new
  unbounded wait reachable in DisplayDxe clock/powerdomain
  calls: GetClock FUN_31a8 counted, SetRate FUN_4418 clean,
  EnablePD FUN_4e78 clean, DisablePD FUN_4f58 clean, Acquire
  FUN_4db0 counted, Config FUN_4a24 unreachable for mdss
  (cfgptr=0), DisableClock FUN_3dd4 rail_xo-only deadloop
  (descriptor proven). DisplayDxe wraps every clock op
  fail-soft (FUN_db90/FUN_dd18 log + return).
- Suite re-run: 62/62 *_audit_test.py verdict ok.
- Hang audit round 31 (host objdump CPRDxe): DAT_d4f4 source
  fully mapped. FUN_3120: if DAT_d518 set, value =
  (*(DAT_d518+8)+0x48)(DAT_d518,&out). Else lazy-attach via
  FUN_1b14 -> DAL env device (DAT_d4c0) op+0xd8 with args
  (id=0x200006f, flags=0x10000, &DAT_d518); attach fail ->
  value 0; success -> same op+0x48 read. FUN_1b14 null-handle
  -> -1 (fallback 0). Value is hardware fuse/speed-bin read
  through DAL device 0x200006f; identical binary + identical
  DAL stack (DALSYSDxe in FD, CPR DEPEX only ae37b942) +
  stock completion (kmsg) => same value and same FUN_2c6c
  match as stock. Residual is runtime fuse data, not code.
- FUN_6708 voltage apply re-verified clean: while capped
  uVar4<0x11, NPA vote FUN_57e8 unchecked fail-soft.
- Verify pass + canonical payload fix (host): `verify.py bootimg`
  rejected mkboot images (UniXNU-era layout assumed: page 4096,
  no payload, UNXNFAT1 ramdisk, /chosen initrd window). Updated
  for hakios mkboot layout (page 2048/4096, XNUP right after FD,
  shim image_size==FD size, stock DTB appended verbatim via new
  --dtb, ramdisk placeholder `dummy`); candidate 7 verdict ok
  (FD db92cd71, dtb 451e5946). Also found canonical
  `hakios/build/images/a71/a71.payload` (board.toml target)
  stale: loader 1d40a16b (pre-LOADER_ALIVE) + ramdisk 848620d0
  (pre-dyldfix). Rebuilt via mkpayload.py from disk loader
  c7172a41 (LOADER_START) + kernel 058e7139 + cmdline c0fe5f68
  + identity 10fd20f7 + ramdisk-userdata2.apfs c5f012f6;
  result byte-identical to a71-4.payload (327b3c9d), installed
  as canonical. `verify.py payload` default now verdict ok.
  Candidate 7 payload a71-3 verified separately ok (loader
  23737852 LOADER_ALIVE, no LOADER_START). Canonical rebuild
  is repo hygiene only, NOT a flash candidate.
- Hang audit round 32 (host): display-thread path eliminated.
  FUN_11b88 locates GUID bedaeabc-5e70-4d66-9733-213d072b9d04 =
  gEfiShimLibraryHobGuid (QcomPkg.dec:13); FUN_32e4 resolves
  "UEFI Config Lib" via shim HOB (PlatformPeiLib/ShimLoader.c,
  ConfigLib ops LocateConfigurationEntry String/32/64);
  FUN_338c queries "EnableDisplayThread" into DAT_44e68 (file
  BSS qword 0). a71 ConfigurationMapLib.c:48 (devices copy =
  installed uefi copy, values from phone XBL config text) sets
  {"EnableDisplayThread", 0}. So entry FUN_156c never creates
  DispInit thread; FUN_53ac semaphore spins unreachable in our
  FD. No other binary in Binaries/a71 references the variable.
- Hang audit round 33 (host REA + objdump): GDSC-on poll in
  Clock EnableClock FUN_3b34 is bounded in the caller:
  `while ((FUN_9448(desc) & 0xff) == 0) { if (0xf9 < i) warn
  "Unable to turn ON clock" + break; i++; FUN_9098(); }`
  (250 max, cmp w22,#0xf9 @0x3c54). FUN_9448 = null-checked
  indirect dispatch (*(desc+0x20 vtable)+0x18); FUN_9098 =
  null-checked DAL delay (*(DAT_3fa10+0xa0))(). Timeout warns
  and proceeds; no code-level hang. Post-timeout fabric stall
  would be hardware timing, only reachable if GDSC never
  asserts; with CPR restored the voltage/NPA ack path matches
  stock (same binaries, stock completion per last_kmsg).
  Harness section 11 verdict ok.
- Verify sweep after canonical payload rebuild: all 25 no-arg verify.py subcommands verdict ok; harness suite 63/63 verdict ok (62 *_audit_test.py + display_candidate_diff_test.py).
- Area-6 fresh pass (host, no change): the 5 board files without
  a dedicated harness (bt_wcn6750.c, cputop.c, soc.c, sound.c,
  ufs.c) are covered by wcn6750/soc_cputop/audio+virtio_sound/
  ufshc harnesses. Pattern sweep fresh: all for(;;) loops are
  sleep/deadline workers (ufs queue msleep, sound play 2s grace
  break, bt receive_event deadline, cputop periodic delay).
  Candidates disproven with numbers: ufs bench /n (n>=1, loop
  increments unconditionally, total>0); mailbox take>0 (count>=1
  when len>0, per>=1 from page validation bs pow2 512..buffer,
  buffer>=4096 whole blocks); var_io span-skip>0 (skip<4096,
  span>=4096 capped at buffer>=4096); native-check span moduli
  (darwin = 28743391 blocks * 4096 B on A71, diagnostic-gated);
  sound afe memcpy (size>64 refused, packet sized +64); bt nvm
  memcpy (size>sizeof(nvm) refused). Harness ufshc section
  extended, verdict ok.
- Drift check (host): payload kernel 058e7139 == xnu-12377-hakios BUILD kernel (18421824 B); devices a71Pkg == installed uefi a71Pkg (diff -rq clean); installed DisplayDxe.depex == canonical; hakios tree clean at 2b1ae114.
- Area-5 fresh pass (host, no change): pattern sweep over
  init.c/var_store.c/mini.c strcpy/memcpy/loops. Candidates
  disproven with numbers: mount_cryptex dests (callers are the
  literals "OS"/"App" + ",c=1/2" + devpath gated <96: at<=30<64,
  spec<=98<200, what<=154<200, marker<=37<256); flash_root app
  names (len>=256 refused: to<=277<400, from<=571<800);
  list_tree (full gate before strcpy, names[32][64] gated
  strlen<64, mode[12] writes 11); xpack memcpy (every site
  guarded used+8+namelen+vlen<=XPACK, 64-bit sums); mini
  _exit/usleep for(;;) are exit/deadline loops by design.
  init_audit_test.py extended, verdict ok.
- Ramfs shared-mmap flake, fresh host trace (no fix on guess):
  pread visibility depends on ubc_msync PUSHDIRTY in
  ramfs_read -> memory_object_lock_request RETURN_DIRTY, dirty
  test = vmp_dirty || pmap_is_modified (memory_object.c:133).
  Eliminated by code reading: (1) ramfs_pageout EAGAIN try-lock
  path is daemon-only (hakios_vm_privileged = TH_OPT_VMPRIV,
  osfmk/arm64/vm_bsd.c:16); the pread caller blocks and copies.
  (2) pmap_enter applies pp_attr_bits unconditionally after
  commit (arm/pmap/pmap.c:6547), not dropped on existing-PTE
  update. (3) MODFAULT write upgrade sets PP_ATTR_MODIFIED in
  arm_clear_fast_fault (pmap.c:8454); direct write enter sets
  it at pmap.c:6166. Remaining unproven area is 4K-in-16K
  sub-page enter semantics only; needs device repeat-boot
  statistics. No change made.
- HKSTATE1 residual RESOLVED (host): writer search exhaustive over
  hakios loader/boot/src, devices scripts, uefi, UniXNU fork, xnu tree:
  zero writers. Only reader is var_store bootok() (init/var_store.c
  :2001, STATE_AT darwin block 2091520), fail-soft: magic mismatch ->
  "no boot state: nothing to say", returns 1 (callers :2076/:2170
  treat as ok). Boot-generation tracking was never ported to the A71
  loader; dead feature, harmless, no code change. Collateral: the
  STATE_AT block sits inside the APFS container, but with no writer
  nothing depends on it.
- Ramfs flake, sub-page enter ELIMINATED (host): first touch in the
  failing check is a write fault (memset map+1000; init.c shared
  mapping check). pmap_construct_pte write branch sets
  PP_ATTR_MODIFIED|REFERENCED for fault_type&WRITE when not already
  modified (arm/pmap/pmap.c:6166); pmap_enter_options_internal
  applies pp_attr_bits unconditionally after commit (:6547
  ppath_set_bits), keyed on the same leaf pa that
  pmap_is_modified/phys_attribute_test tests. Set/test granularity
  consistent at any PAGE_SIZE. vm_fault_enter_set_mapped write-fault
  path unchanged. Remaining flake area still runtime-only.
- devices init/ STALE MIRROR SYNCED: hakios-devices/init/{init.c,
  stage0.c,var_store.c} predated hakios f31c3353 (pass-2 settle/
  gather fixes), b236ad48 (DYLD_SHARED_CACHE_DIR, count 0 vs 1) and
  the looks_like_cryptex/flashdev mount fallback. Canonical source
  proven: tmp/work/build-init.sh builds $HAKIOS/init/init.c;
  verify.py varstore default src = hakios/init/var_store.c. No build
  references the devices copy. Synced from hakios; all 5 files now
  byte-identical. init_audit_test.py verdict ok; verify.py varstore
  verdict ok. No image rebuilt (sync is repo hygiene; candidate 7
  payload unchanged).
- FD build NONDETERMINISTIC (host, 3 back-to-back fdbuild.sh runs,
  all EXIT=0): hashes 8a965770..., fd0035a0..., third differs again;
  none equals candidate-7 FD db92cd71.... Byte diff build1-vs-2:
  988029 bytes / 3848 runs, first at 360464 (single-byte 32-bit
  header fields, stride 4) then LZMA-shift divergence from 432890.
  SOURCE_DATE_EPOCH is pinned (uefi git %ct) yet EDK2 GenFv/PE
  embedding still varies run to run. Impact: none functional -
  verify.py fd on fresh build verdict ok (92 listed/2 disabled),
  packed candidates remain trustworthy via structural verify
  (round-trip exact, PE32==stock, DEPEX==canonical), not via
  source-to-image bit reproduction. Not chasing EDK2 determinism;
  recorded as known ceiling. Next automation check: loader fresh
  audit subagent results.
- LOADER FRESH AUDIT (host, subagent notes tmp/work/loader_fresh_audit.md,
  every finding re-verified on source before touching): 6 confirmed.
  Fixes (hakios 57eaf34a + devices shim/mkboot sync):
  1. HakiShim volume fallback: AllocateAddress at Reserved PAYLOAD_BASE
     always EFI_NOT_FOUND on A71; now AllocateAnyPages + CopyMem into
     PAYLOAD_BASE + FreePages temp; shim-path FreePages removed (payload
     lives in Reserved range, never loader-owned).
  2. mkboot.pack(): payload size word now asserted == len(payload)-8
     (host proof pre-fix: 32B payload claiming 1MiB accepted, 1048552B
     over-read); payload-less image gains 16B zero tail so shim size-word
     read stays inside blob.
  3. echo_kernel_log: log_len saved/restored (echo no longer pollutes
     log_buf, capped 32767 dropped later loader lines pre-fix);
     kernel_panicked reset per returned log (sticky echo pre-fix);
     panic scan >=6 (exact "PANIC:" was missed pre-fix).
  4. console echo: (unsigned char)c zero-extends (windows-target signed
     char sign-extended >=0x80 to U+FF80+ pre-fix; log buf unaffected);
     output_string NULL-checked.
  5. window.c/run.c: desc_size==0 break guards (infinite loop pre-fix on
     malformed map); forced physbase window overlap vs payload rejected.
  6. logstore: bio->media NULL -> echo path.
  Rebuilt loader cd25b196 (94720B, LOADER_ALIVE present, utf16 "boot"
  present); payload a71-5 0f17af04... (26909480B; kernel/cmdline/
  identity/ramdisk byte-identical vs a71-3, loader only swapped);
  FD 252b1821... (fdbuild EXIT=0); candidate boot-displaydxe8.img
  4a54c820fc5856812d5eeb5dffb5d2356f8100b33a9d2bcdc072ba770c45494a
  (8654848B): verify.py fd verdict ok, verify.py bootimg verdict ok,
  mkboot rejects lying-size payload (host proof), mkboot_audit_test.py
  verdict ok (updated: cand7 checked vs embedded FD db92cd71 due FD
  nondeterminism; cand8 asserted), displaydxe_audit_test.py ok,
  display_candidate_diff_test.py ok. NOT flashed: awaiting explicit
  user go for this exact image; cand7 on device, outcome unknown.
- Post-fix full suite: 63/63 verdict ok (62 *_audit_test.py +
  display_candidate_diff_test.py), devices f8c8ede0 head. No regressions
  from loader/shim/mkboot fixes. Cand8 remains verified-not-flashed.
- Canonical hakios build/images/a71/a71.payload refreshed on disk to
  a71-5 0f17af04... (ignored build artifact, only loader entry differs
  vs a71-3; kernel/cmdline/identity/ramdisk byte-identical).
  verify.py payload (explicit + default paths) verdict ok.
  Cand7/cand8 embedded FDs extracted: verify.py fd verdict ok on both.
- CORRECTION to previous line: cand7 embedded FD (db92cd71) vs current
  Build FVMAIN = 1 expected mismatch ("FD embeds the built FVMAIN",
  Build overwritten by cand8 build; FD nondeterministic). Structural
  checks on cand7 FD itself (drivers/DEPEX) were ok at its build time
  and cand7 remains byte-identical to flashed image. Cand8 embedded
  FD verify.py fd verdict ok.
- CAND7->CAND8 SINGLE-VARIABLE PROOF (cand78_fd_diff_test.py, verdict
  ok): all 75 resolvable module GUIDs (74 DXE/APRIORI-listed + HakiShim
  app) PE32-compared between embedded FDs (COFF timestamp + RSDS PDB
  GUID zeroed: Pcd.inf's only raw diff was its 8-byte-changed PDB GUID
  at file offset 0x5ef8). Only HakiShim PE32 differs (12095 bytes,
  54784B both); DisplayDxe/CPRDxe/ClockDxe and all other 73 listed
  drivers byte-identical. Payload: loader.efi differs (cd25b196 fixes),
  kernel/cmdline/identity/ramdisk identical. Therefore cand8 display
  behaviour == cand7 display behaviour by construction; any cand7
  black-screen cause would persist unchanged in cand8 (loader fixes
  touch log/echo/volume paths, not GOP/DisplayDxe dispatch). Full
  suite now 64/64 verdict ok. Cand8 still NOT flashed (no user go).
- HakiShim.c FULL RE-READ post-fix (inline): no new bug. Entry flow:
  PayloadFromShim (magic + bounds-checked size word, never freed) ->
  volume fallback ReadPayload (temp AllocateAnyPages freed on both
  paths, CopyMem into Reserved PAYLOAD_BASE) -> StartLoader ->
  StartLoaderMapped (frees own mapping). No double-free, no leak on
  error paths found.
- Automation refreshed: hakios-display-work-reminder-5min deleted
  (aut_25cb4b2e...) and recreated aut_25cc4f048001rENC9e0aEYvKmV
  (every 5 min, Europe/Chisinau, active) with cand8/64-suite state.
- CPR FUN_2c6c fuse trace dispatched (single General subagent,
  ses_da33b01e...): DAT_d4f4 origin + table ranges vs stock blobs.
  Result pending; runtime unknowns otherwise unchanged.
- STOCK ABL CHAIN RE-OPENED (user: "you have kernel, xbl, abl, what is
  missing?"): abl-stock.bin (4MiB, device-pull) carries FV at 12288
  (2MiB) with one type-11 file whose section is LZMA-GUID-defined
  (EE4E5898..., props 5D dict 16MiB usize 5103944) -> abl-fvmain.bin,
  the LinuxLoader FV: 3 files (Odin 2207788B, LinuxLoader 2854968B
  PE32, QuestSOD 41012B). Stock FVMAIN DXE set is inside LinuxLoader
  PE32 .data (1.8MiB): no _FVH, no FV-FS GUID, no module GUIDs, no
  LZMA-alone headers (0 candidates) -> compressed, scheme still
  unidentified (prior LZMA/brotli/zlib/gzip/XZ scans + this pass).
  MISSING for host proof: (1) stock FVMAIN module list/publisher set
  from abl; (2) any host DXE execution path (QEMU banned by user);
  (3) cand7 device outcome. Kernel+xbl.elf+abl binaries themselves
  are all on disk; the gap is extraction of (1), not possession.
- CPR FUN_2c6c FUSE TRACE (General subagent ses_da33b01e, notes
  tmp/work/cpr_fuse_audit.md): NOT proven, NOT eliminated, runtime-only.
  FUN_2c6c @0x2c6c silent-returns 0 on no-match; caller FUN_1ed0
  deadloops @0x21a4/@0x21e4. Rows {type,min,max} are heap objects from
  SMEM473 blob (platform 0x103 section, parsed @0x524c), not static in
  CPRDxe.efi; no blob on disk (Binaries/devices/xbl.elf scanned).
  DAT_d4ec=0 always (FUN_3184 stub). DAT_d4f4=FUN_3120 via ChipInfoDxe
  DAL dev 0x0200006f entry9, fallback 0. Missing inputs to close:
  SMEM473 per-rail rows + this unit's fuse return. Host-exhausted.
- STOCK FVMAIN EXTRACTED FROM xbl.elf (host, decisive): xbl FV at
  535472 carries type-11 file 9E21FD93-9C72-4C15-8C4B-E77F1DB2D792
  (1824658 B) whose first section is GUID-defined gzip
  (1D301FE9-BE79-4353-91C2-D23BC959AE0C, dataoff 24) -> 5932488 B FV,
  104 files (79 type7 drivers, 23 type2, DxeCore, 1 app). Saved
  tmp/work/xbl-fvmain.bin. Module diff vs our FVMAIN: 68 common,
  36 stock-only (SamsungDxe Chg/Muic/Ccic/RidAdc/GpioExp, Qcom
  VariableDxe, FvSimpleFileSystem, QcomWDog + EDK2 variants),
  24 ours-only (generic EDK2 set). DisplayDxe file present
  (4138022F..., 323806 B); its stock DEPEX section decoded: same 9
  PUSH GUIDs as Binaries depex, incl. publisher-less A966CC4F /
  47861DFF (occur only in that DEPEX stream in whole stock FV).
- CORRECTION to DEPEX root-cause theory (devices e35986c8): DisplayDxe
  is in APRIORI in stock (idx 62/73) and in cand7/cand8 (idx 62/72).
  EDK2 Dispatcher.c:1434 sets Apriori drivers Dependent=FALSE,
  Scheduled=TRUE: DEPEX is never evaluated for them. The 7-GUID
  depex rewrite is therefore dispatch-neutral (harmless, kept);
  cand5/cand7 black cause is NOT DEPEX non-dispatch.
- APRIORI DIFF (stock 73 vs cand8 72): CPRDxe (1B52138D...) is NOT in
  stock apriori (module present in stock FV, DEPEX-dispatched after
  apriori queue). Ours had CPRDxe forced apriori at idx 22, right
  after ClockDxe, before TLMM/SPMI/Pmic/GpioExp init the apriori
  queue runs later in stock — CPR entry deadloops if gx_gdsc
  acquire fails, so forced early dispatch is a real deviation.
  FIX: removed CPRDxe INF from canonical APRIORI.inc only (DXE.inc
  module line kept after ClockDxe); reinstall identical (diff -rq
  clean); FD rebuilt fdbuild.sh EXIT=0.
- CANDIDATE 9 (verified host-side, NOT flashed): boot-displaydxe9.img
  = mkboot(new FD a2fec53d... + payload a71-5 unchanged + stock DTB).
  verify.py fd verdict ok; verify.py bootimg verdict ok; embedded
  apriori n=71, DisplayDxe idx 61, CPR module in FV but NOT apriori
  (stock-faithful). mkboot_audit_test.py + displaydxe_audit_test.py
  verdict ok post-fix.
- DISPLAYDXE PUBLISHER RE-SCAN vs FULL STOCK FV (104 files): all 8
  runtime-located protocol GUIDs (slots 0x3E140..0x3E250 in stock
  DisplayDxe.efi) occur in common modules also shipped in our FV;
  I2C (04DE8591...) and Pmic5BEF (5776232E...) publishers are unique
  common files. Stock-only files referencing them (SamsungDxe
  Chg/Muic/Ccic/RidAdc, 5A50AA81...) are consumers, not sole
  publishers. DEPEX pair A966CC4F/47861DFF: ZERO publisher files in
  entire stock FV — stock relies on apriori dispatch, same as cand9.
  Missing-publisher hypothesis closed against stock ground truth.
- OURS-ONLY APRIORI Binaries drivers assessed vs stock apriori:
  UsbMsdDxe/UsbDeviceDxe/LimitsDxe/DDRInfoDxe have NO DEPEX section
  in our FV (dispatch order only, no gate); Vib DEPEX = DAL
  AE37B942 + TLMM AD9AEC18, both published before Vib's apriori
  slot. No entry-hang evidence; same apriori set booted on device
  in SimpleFb era. Left unchanged (no variable churn). EDK2-generic
  ours-only apriori GUIDs are version variants of stock Qcom
  equivalents (VariableDxe 2B0ECDCE, FvSimpleFileSystem 907125C0).
- Post-cand9 full host suite: 64/64 verdict ok (63 *_audit_test.py +
  display_candidate_diff_test.py... incl. cand78_fd_diff_test.py in
  loop count), no regressions from APRIORI CPR removal. Cand9
  844ecf16... remains verified-not-flashed, awaits explicit user go.
- PE32 vs STOCK FV GROUND TRUTH (all Binaries, section-byte compare):
  42/42 inf drivers section-identical to xbl FVMAIN files (.text/
  .data/.reloc EQ), incl. DisplayDxe (323584 B, all sections EQ) and
  TzDxeLA (TzDxe.efi, EQ). No phoenix-substitute binary in shipped
  set. (ffs_pe32 first-hit trap: apriori file also contains module
  GUIDs; walk-based extraction used.)
- STOCK-ONLY MODULES NAMED (36): type7 = SecRSADxe, ASN1X509Dxe,
  VerifiedBootDxe, Qcom VariableDxe, EmbeddedMonotonicCounter,
  SimpleTextInOutSerial, ResetRuntimeDxe, FontDxe, QcomWDogDxe,
  FvSimpleFileSystem, QcomBds (stock BDS, ours EDK2 generic),
  SamsungDxe Ccic/Muic/RidAdc/Chg/GpioExp; type9 app EEE9C2B1;
  type2 data files incl. 92FA25C1 boe panel FREEFORM (multi-SKU
  panel data in stock FV; A71 S6E3FA9 XML is embedded in
  DisplayDxe). No additional display driver in stock FV.
- NEW HARNESS stock_fv_audit_test.py verdict ok (tmp/work): stock FV
  104 files, DisplayDxe+CPRDxe modules present, stock apriori
  Display idx62 / CPR absent, cand9 apriori n=71 Display idx61 CPR
  module-in-FV-not-apriori, all 42 Binaries PE32 section-identical
  to stock FV, DEPEX pair zero publishers in stock FV, FV-order
  inversions stock-vs-ours only CPRDxe/Vib pairs. Suite now 65.
  (Earlier naive apriori parse garbage superseded by validated walk.)
- GOP PATH spot-check (REA/capstone DisplayDxe): MDPSetMode fail
  loop bounded 2 displays calling FUN_7160 (audited); DisplayUtils
  BltVideoFill string xref = FUN_ce84 BMP-draw helper (locates GOP,
  loops bounded by image dims), not GOP Blt implementation. No new
  unbounded loop found host-side.
- CONFIGMAP vs STOCK uefiplatLA.cfg (embedded text in xbl.elf
  ~0xc4772): every numeric key identical to our ConfigurationMapLib
  (NumCpusFuseAddr 0x5C04C, SharedIMEMBaseAddr 0x146AA000,
  NumCpus 4, NumActiveCores 8, MaxCoreCnt 8, EarlyInitCoreCnt 1,
  EnableDisplayThread 0, TzApps 0x86D00000+0x04B00000, SecurityFlag
  0xC4, all GPIO/USB/hotkey keys). Stock-only string keys
  (SpecialLogPartition, DefaultChargerApp, DefaultBDSBootApp=
  LinuxLoader, OsTypeString) are consumed by stock QcomBds, absent
  in our generic BdsDxe (BootOrder path proven in SimpleFb boots).
  DisplayDxe queries only SharedIMEMBaseAddr/EnableLogFsSyncInRetail/
  EnableDisplayThread - all stock-identical. Our two extra keys
  (EnableUfsIOC=0, UfsSmmuConfigForOtherBootDev=0) are queried by
  UFSDxe.efi (strings present); device-proven values in SimpleFb
  era (UFS root worked), left unchanged.
- DEPEX DIFF stock-vs-ours (68 common modules): 53 identical.
  Diffs: DisplayDxe (known canonical 7-GUID vs stock 9-GUID,
  apriori-neutral) + 14 generic EDK2 modules where ours adds
  PUSH 13A3F0F6-264A-3EF0-F2E0-DEC512342F34 (B336F62D also
  1E5668E2-8481-11D4-BCF1-0080C73C8881) generated by Mu EDK2 build
  vs stock Qcom EDK2. All 14 are apriori in stock except
  F80697E9; added pushes are satisfied early (SimpleFb boots
  prove). stock_fv_audit_test.py extended with this check,
  verdict ok.
- APRIORI NAMED DIFF stock(73) vs cand9(71), full GUID->name map via
  Binaries+EDK2 infs: relative order DAL(10/11)<ChipInfo(12/13)<
  Clock(20/21)<Display(62/61) identical both (+1 shift ours = extra
  Pcd apriori idx1). Stock-only apriori named: FvSimpleFileSystem,
  Qcom Variable 2B0ECDCE, QcomWDog 040E1E61, ResetRuntime 3AE17DB7,
  ASN1 C2F9A4F5, SecRSA 32C71E68, VerifiedBoot A25F5839,
  EmbeddedMonotonic(stock GUID 37795BA0; ours EDK2 variant),
  Font ED15FFD5, QcomBds 5A50AA81, Samsung Ccic/Muic/RidAdc/Chg/
  GpioExp, SimpleTextInOutSerial(857A8741; ours EDK2 same-name),
  88ABF42E-EFA7-4D72-A9C8-8B29ACDCF64F = DEAD stock apriori entry
  (occurs once in whole stock FV, at apriori idx65; no module file
  with that GUID exists - nothing to add). Ours-only apriori:
  Pcd, VariableRuntime, ResetSystemRuntime, SecurityStub,
  EmbeddedMonotonic(EDK2), BdsDxe, Vib, UsbBus/UsbKb/
  UsbMassStorage/UsbMsd/UsbDevice, Limits, DDRInfo,
  SimpleTextInOutSerial - all proven to complete entry on device
  in SimpleFb-era boots (same apriori set).
- CPR FUSE-TIMING HYPOTHESIS ELIMINATED (new): ChipInfoDxe is
  apriori idx12 stock / idx13 ours (relative order identical), so
  DAL device 0x200006f (FUN_3120/DAT_d4f4 provider) registers
  before CPRDxe DEPEX dispatch in both. F=real fuse value both,
  not 0-fallback. stock_fv_audit_test.py extended (DAL<ChipInfo<
  Clock<Display order + ChipInfo-DAL gap 2 both), verdict ok.
- XBL SMEM473 WRITER TRACED (capstone, xbl.elf):
  0x148500e4 = blob builder: selectors 0x101/0x100/0x401/0x400 ->
  serializer 0x14851238, 0x102/0x103 -> 0x14851074; object lookup
  0x14850150 (idx via 0x1484f7d8 over registry at 0x14882680,
  count byte [reg+8], ptr array [reg+0x20], obj[0]=selector;
  objects 64B stride from base slot [0x14882680+0x18]);
  serializers call SMEM473 get-or-alloc 0x1484fde4 (only callers:
  0x148510b0, 0x14851284) then 0x14851140 writes object fields
  {+0,+4,+0xc,+0x10,+0x14,+0x18u16,*(+0x28)}; 0x14851238 variant
  appends per-subrecord rows (+0x38 array, 16B records:
  u32,u16,u16,u16,byte,u16...). Registry populated runtime by
  XBL init cluster 0x1484e308..0x14850cb8 (24 adrp refs to
  0x14882000 measured). DECISIVE: identical stock xbl.elf runs
  before abl in BOTH chains (DefaultBDSBootApp=LinuxLoader), so
  SMEM473 blob content is byte-identical stock-vs-ours on same
  unit; CPR row/fuse match proven true-by-stock-boot (last_kmsg
  x3 incl CPRDxe). CPR area now closed host-side modulo the
  already-fixed apriori deviation.
- DOUBLE-INIT OBSERVATION (recorded, no fix): stock DisplayDxe
  runs inside XBL UEFI phase before LinuxLoader in both chains;
  our FD DisplayDxe is therefore a SECOND init on live MDP/DSI
  hardware (stock runs it once). Rounds 1-33 entry audits +
  bounded GDSC poll (250, round33) cover known waits; no
  host-provable unbounded/divergent wait found for already-on
  state. Runtime-only residual, same class as CPR fuse was.
- FV FILE GUID REFS (Display/CPR/Clock binaries vs all 104+92 FV
  file GUIDs): each binary references ONLY its own file GUID
  (image GUID struct @.data base). Zero references to stock-only
  FV files (panel FREEFORM XMLs, BMP logos, menu cfgs, FAT12
  image) and no firmware-file lookup path. stock_fv_audit_test.py
  extended with this check, verdict ok.
- OURS-ONLY FV MODULES FULLY NAMED (24): Pcd, VariableRuntimeDxe,
  EmbeddedMonotonicCounter(EDK2), SimpleTextInOutSerial(EDK2),
  ResetSystemRuntimeDxe, A71KeysDxe, UsbBusDxe, UsbKbDxe,
  UsbMassStorageDxe, BdsDxe, HakiShim(app), RamManagerDxe,
  SmbiosDxe+SmBiosTableDxe, BootGraphicsResourceTableDxe,
  SetupBrowserDxe, BootManagerMenuApp, MsBootPolicy, UFP app
  (643D4788=PerformUFPBootApp), CC680C97 app, FB14ECD8 app
  (FrameBufferBltLib), type2 Logo/BMPs (7BB28B99, 1554FBBE,
  1201F964). All EDK2-generic or platform apps; entry completion
  of apriori subset device-proven in SimpleFb era. No display
  driver among them, no duplicate Display publisher.
- STOCK-ONLY type2 CONTENT ID'd: 92FA25C1 = BOE panel XML
  (d_plus_dsc_cmd.xml, BOE AMOLED alt-SKU; A71 S6E3FA9 XML stays
  embedded in DisplayDxe), ~82KB files = BMP boot logos
  (3E5584ED, 4753E815+), 7A53216A = 16KB FAT12 image, small files
  = menu cfgs (Clock_Menu.cfg/Usb_Menu.cfg strings). None
  consumed by Display/CPR/Clock (ref scan above).
- DISPATCHER SEMANTICS PROVEN from Mu source
  (MdeModulePkg/Core/Dxe/Dispatcher/Dispatcher.c CoreDispatcher
  :437-569): do { drain mScheduledQueue ENTIRELY; scan discovered
  list, DEPEX-schedulable -> scheduled } while(ReadyToRun).
  Apriori drivers are pre-scheduled (Dependent=FALSE :1434 area)
  so the WHOLE apriori queue (incl ChipInfo idx13 ours, Clock
  idx21) drains before ANY DEPEX evaluation. Therefore CPRDxe
  (DEPEX=DAL only) cannot dispatch mid-apriori in cand9: at CPR
  entry, ChipInfo DAL dev 0x200006f and Clock protocol are both
  already published. Stock Qcom dispatcher is same EDK2 lineage
  and stock boots prove the same interleave. CPR timing now
  proven stock-safe host-side, not just order-plausible.
- PCD DEPENDENCY ELIMINATED: DisplayDxe/CPRDxe/ClockDxe/
  ChipInfoDxe INFs declare ZERO [Pcds*] sections (grep over all
  four .inf files). Prebuilt Binaries therefore make no platform
  PCD database reads; a71.dsc PcdsFixedAtBuild (BootTimeOut,
  ImageLargeAddressLoad, memory base, Smbios, FrameBuffer
  1080x2400, PcdPlatformType "WP") cannot alter their behaviour.
  FrameBuffer PCDs only ever fed the removed SimpleFb path.
- MEMORYMAP DIFF vs XBL table (65 AddDev/AddMem/NoHob lines parsed
  from xbl.elf strings vs our 71 MemoryMapLib.c descriptors):
  every common region base+size IDENTICAL, zero exceptions
  (incl MDSS 0xAE00000+0x134000, DISP_CC 0xAF00000+0x20000,
  PDC_DISPLAY, PDC_DISP_SEQ, GCC, TLMMx3, RPMH_CPRF, GPU_CPR,
  Display Reserved FB 0x9C000000+0x1800000). XBL-only: single
  "Kernel" 0x80000000+0x22B00000 SYS_MEM Reserv - ours subdivides
  that window (documented sanctioned deviations: Payload Reserv
  0xF0000000, Kernel High/Top, 6GiB DRAM Above, Removed Region
  0x86200000+0x2D00000 per live-tree PIL overlap note in file).
  Ours-only 7 entries are exactly those HakiOS adaptations.
  Attr column: XBL lines print 4 fields (no ARM attr printed);
  ours adds NS_DEVICE / WRITE_* from Silicium reference - class
  fields (AddDev/MMIO/UNCACHEABLE/MmIO) identical wherever both
  print them. Direct descriptor-struct parse in xbl.elf bounded:
  no alloc-segment name copies/pointer tables found (names live
  in formatted dump strings), strings-level equality stands.
  Display MMIO/FB mapping in ours is stock-faithful.
- FFS SECTION INVENTORY DIFF (all 68 common modules, stock FV vs
  our FVMAIN.Fv, GUID-defined sections descended): section-TYPE
  multisets IDENTICAL 68/68, zero diffs - no stock-only RAW/DATA
  section read path, no missing VERSION/UI/DEPEX section anywhere.
  UI section names DisplayDxe/CPRDxe/ClockDxe identical
  ('DisplayDxe'/'CPRDxe'/'ClockDxe' utf16 both sides). Check
  added to stock_fv_audit_test.py, verdict ok. Combined with
  PE32-content EQ (42 Binaries) + DEPEX diff (known-only), FFS
  packaging of common modules is now proven stock-equivalent.
- FV HEADER DIFF (stock xbl-fvmain vs our FVMAIN.Fv): FS GUID
  8C8CE578-8A3D-4F1C-9935-896185C32DD3 identical, Attributes
  0x3FEFF identical (erase polarity etc), HeaderLength 72 and
  ExtHeaderOffset 96 identical. Only BlockMap block size differs:
  stock 64B blocks (92695x64=5932480) vs ours GenFv-standard
  4096B (1626x4096=6660096). DxeCore parses FVMAIN directly for
  dispatch/section extraction (block size only feeds FvBlock
  protocol for variable-store writes, not Display path; whole
  FV processing device-proven in SimpleFb era). FFS attr byte
  (off+19) = 0 for all 104 stock + 92 ours files; state byte
  differs on 6/68 common files (GenFv construction flags
  0x00-0x04, ignored by dispatcher on read-only FV). FV/FFS
  packaging inventory now complete: PE32 EQ, DEPEX known-only,
  section types 68/68, headers equivalent modulo GenFv blocksize.
- PEI FV IDENTITY PROVEN: cand9 FD outermost FirmwareVolume\n  (type3 9AFFB503, 360376 B @0x48, TE image = SEC+PEI core)\n  byte-identical to the device-proven SimpleFb FD c7a3a013\n  (same sha b4de09d2..., same size). Only type11 9E21FD93\n  (compressed FVMAIN) differs: 1064119 B (cand9) vs 965498 B\n  (SimpleFb). PEI phase therefore identical in both boots;\n  any hang is DXE-side, PEI cannot be the variable. Ancillary:\n  stock outer FV has extra type2  DDE58710 (9535 B, config/\n  data file absent in ours) - Device boot via PEI proven\n  SimpleFb-era, so DDE58710 is not on the critical path.\n- DXECORE + GENERIC STACK DIFF: stock DxeCore D6A2CB7F PE32\n  266240 B vs ours 189440 B (same GUID/file type5; stock is\n  Qcom-patched larger build, ours Mu generic; dispatcher\n  apriori semantics proven from our source, stock boots prove\n  its core completes). PE32 stock-vs-ours over all 68 common\n  FV modules: 42 identical (= exactly the 42 Binaries drivers,\n  already proven PE32==stock), 22 differ (generic EDK2 modules\n  rebuilt from Mu source: DxeCore, GraphicsConsole, ConSplitter,\n  ConPlatform, ArmCpu/ArmGic, RuntimeDxe, HiiDatabase, Fat,\n  DiskIo, DevicePath, Partition, etc.), 4 no-PE32 both (data).\n- SIMPLEFB-PROVEN vs CAND9 FD DIFF (decisive): extracted\n  FVMAINs compared per-GUID, PE32 normalized (COFF timestamp +\n  RSDS GUID zeroed, cand78 method): 89/90 common PE32 IDENTICAL.\n  Only HakiShim differs (same 54784 B size; payload-fallback\n  hygiene fix hakios 57eaf34a, re-read clean 5603ab80). File\n  delta exactly: -SimpleFbDxe, +DisplayDxe, +CPRDxe. Therefore\n  DxeCore/GraphicsConsole/ConSplitter/ConPlatform and all\n  generic DXE are BYTE-IDENTICAL between the device-proven\n  booting FD (c7a3a013) and cand9 (a2fec53d): generic stack\n  eliminated as hang variable. Remaining variable set =\n  {DisplayDxe entry+GOP (stock PE32, all waits host-audited\n  bounded rounds 1-33), CPRDxe entry (DEPEX-dispatched in\n  cand9, host-closed via ChipInfo order + XBL SMEM473 trace),\n  HakiShim rebuild}. All host-provable firmware variables now\n  exhausted; residue is runtime-only (double-init on live\n  MDP/DSI, CPR fuse return on this unit, panel lcd_id).\n- APRIORI OURS-ONLY BINARIES (Vib/UsbMsdDxe/UsbDeviceDxe/\n  LimitsDxe/DDRInfoDxe) FRESH MEASURED: all five present in\n  stock FV, none apriori in stock (DEPEX-dispatched there).\n  DEPEX stock == cand9 byte-identical for all seven checked:\n  Vib=[DAL AE37B942, TLMM AD9AEC18], CPR=[DAL], UsbMsd/\n  UsbDevice/DDRInfo = DEPEX section present, zero pushes,\n  LimitsDxe = no DEPEX section both sides, DisplayDxe = stock\n  9 pushes vs ours canonical 7 (apriori-neutral, known).\n  Ours forces apriori Vib45 UsbMsd56 UsbDevice57 Limits62\n  DDRInfo66 (Display61). KEY: device-proven SimpleFb FD has\n  IDENTICAL apriori indices for all five (45/56/57/62/66,\n  n=71) - entries proven to complete at those slots on this\n  hardware with byte-identical PE32. Stock-faithful removal\n  (post-apriori-drain dispatch, i.e. after Display) removes\n  proven ordering for no demonstrated fault and widens the\n  variable set vs the proven FD. LEFT UNCHANGED deliberately;\n  re-assess only if a booting cand9 ever indicts early Vib/\n  UsbDevice resource grabs. d474f64e assessment stands,\n  now backed by SimpleFb apriori-position proof.\n- GRAPHICSCONSOLE/CONSPLITTER GOP BINDING AUDIT (Mu source,\n  PE32 of both byte-identical SimpleFb-proven FD vs cand9):\n  GraphicsConsoleControllerStart loops GOP QueryMode for\n  ModeIndex < Mode->MaxMode (GraphicsConsole.c:430-450), then\n  SetMode once if needed (:495), text-mode init bounded by\n  static table (:298). ConSplitter loops bounded by\n  CurrentNumberOfConsoles and GOP MaxMode in Query/SetMode.\n  No unbounded wait on GOP in either; only variable is\n  DisplayDxe-reported MaxMode. Host side: DisplayDxe.efi has\n  NO static 1080x2400 mode table (mode info built runtime\n  from panel XML/MDP config); GOP GUID xrefs in binary =\n  3 DisplayUtils consumers only (FUN_ce84 Blt BMP, FUN_baf0\n  splash clear, FUN_d2a0 position calc; all read Mode->Info\n  HRes/VRes, nonzero-checked, fail-soft). MDP display enum\n  audited bounded at 2 (FUN_7160, rounds 1-33) => MaxMode\n  runtime-built from <=2 displays, loop trivial either way.\n  GraphicsConsole/ConSplitter binding eliminated host-side as\n  hang site; identical PE32 to proven FD closes rest.\n- DTB HAND-OFF AUDIT (BootShim->SEC->DXE->DisplayDxe):\n  BootShim.S preserves x0 untouched to FD entry (br x5);\n  Silicium SEC publishes EntryArg=x0 as gSiliciumEntryArgHob\n  (Sec.c:142) but NO consumer exists in cand9 tree (grep:\n  only Sec.c; UniXNURamDiskDxe dropped). DtPlatformDxe is\n  COMMENTED OUT in a71.fdf:102 - no FDT config table installed\n  in ours; neither FV contains a DTB (d00dfeed magic count 0\n  in stock FVMAIN and in cand9/SimpleFb FDs; stock DTB lives\n  outside FV in both chains). DisplayDxe.efi contains NEITHER\n  FDT-table GUID (b1b621d5-f19c-41a5-830b-d9152c69aae0) NOR\n  EntryArg HOB GUID (daee82e6-8090-4e72-bfb9-78c13cd4e359)\n  (measured absent) - its DTB pointer origin is neither\n  (presumed XBL-built Qcom HOB/fixed addr in stock chain,\n  not located host-side).\n- DISPLAYDXE DTB UPDATE FAIL-SOFT PROVEN (REA pseudo):\n  FUN_c12c (DisplayUtils SetProperty id0 target, table\n  0x3fcc8) validates FDT header -> NOT_FOUND return;\n  /chosen missing -> print + continue to splash update;\n  splash/bootargs failures -> print, fallthrough to\n  fdt_write return 0. SetProperty(id0) returns FUN_c12c\n  status; MDPSetMode (FUN_7160) same failure prints\n  \"update cmdline Failed\" and RETURNS error (no loop).\n  Worst case of missing DTB = GOP SetMode error return,\n  GraphicsConsole start error - black screen shape, not\n  hang shape. GOP protocol struct @0x3e2b8 / Mode struct\n  @0x44c88 zero-init, filled by MDP init FUN_6714 (chipset\n  table DAT_2ca4c MDSS base) + panel info FUN_6c64->FUN_1ad4\n  mode list builder; entry FUN_156c fails cleanly with\n  \"MDP init failed\" event cleanup, all bounded.\n- RESIDUAL: DTB pointer origin in DisplayDxe unresolved\n  host-side; DTB gap is a REAL deviation (stock XBL PEI\n  hands DTB internally, ours has no published DTB anywhere\n  DXE can find) but fail-soft proof says it cannot hang -\n  at most SetMode error. Fix path (publish DTB where\n  DisplayDxe actually reads it) requires locating that\n  read site first; no fix invented. Runtime-only.\n- DTB READ-SITE ADDENDUM: panel info path FUN_6c64 builds\n  from embedded MDP config globals only (DAT_45250 structs +\n  panel DB table DAT_2d628), no DTB read; DisplayUtils table\n  DAT_3fcc0 referenced once = entry InstallMultiple arg\n  (0x1924); GOP Mode struct DAT_44c88 refs = QueryMode\n  FUN_1c80 region only. DTB pointer origin in DisplayDxe\n  remains unlocated host-side (accessed via protocol vtable\n  indirection, no direct xref); fail-soft proof stands.\n- STOCK OUTER-FV type2 DDE58710 IDENTIFIED: UI section\n  \"uefiplat.cfg\", FREEFORM 9479 B section = stock XBL PEI\n  config text ([Config] MaxMemoryRegions=73, [MemoryMap]\n  AddMem/AddDev/NoHob table, [RegisterMap]). This is the\n  source our MemoryMapLib.c was transcribed from; base/size\n  equality vs this table already proven (a2a33e42 cycle:\n  all common regions identical, only sanctioned Kernel-\n  window subdivision differs). Not a missing input: our PEI\n  consumes the compiled equivalent, PEI FV byte-identical\n  to proven SimpleFb FD. Closed.\n- FULL HOST SUITE RE-RUN (2026-12-10, after DTB/PEI/GOP cycles):\n  65 harness-uri, OK=65 FAIL=0 (64 *_audit_test.py incl.\n  stock_fv_audit_test.py + displaydxe_audit_test.py +\n  mkboot_audit_test.py, + display_candidate_diff_test.py +\n  cand78_fd_diff_test.py; fiecare verdict: ok verbatim).\n  Zero code changes since cand9 except docs; state verified\n  fresh, no regression.\n- PEI STRING PROBE (stock type3 8AF09F13 258072 B vs ours\n  9AFFB503 360376 B): zero dtb/fdt/devtree/chosen strings in\n  either PEI image. Stock PEI does not handle DTB by name\n  either - DTB placement in stock chain is XBL/abl-side fixed\n  (partition load to fixed address/SMEM), PEI-neutral.\n  DTB-origin residual unchanged, fail-soft proof stands.\n- DISPLAYUTILS SETPROPERTY CALLER SCAN: protocol GUID\n  C0DD69AC-76BA-11E6-AB24-1FC7F5575F19 (DAT_3e100, paired\n  with table DAT_3fcc0 in entry InstallMultiple). GUID\n  occurs ONLY in DisplayDxe.efi (4138022F) in BOTH stock\n  FVMAIN and our FVMAIN - zero external consumers in either\n  (not QcomBds, not generic BdsDxe). Any SetProperty(0)\n  DTB-update caller is abl-side (LinuxLoader) in both\n  chains with identical abl binary handling boot.img-\n  appended DTB (stock boot.img DTB at 18755584 same layout\n  as ours appended after kernel blob). DTB-update call\n  pattern therefore identical stock-vs-ours; DTB gap\n  closed as non-variable. Companion GUIDs at DAT_3e130\n  (09576E91...= DevicePath? ) DAT_3e0e0/DAT_3e0f0 are\n  stock Qcom protocol GUIDs installed by DisplayDxe.\n- DISPLAYUTILS CALLER CORRECTION (measured): GUID\n  C0DD69AC-76BA-11E6-AB24-1FC7F5575F19 also ABSENT from\n  abl-fvmain.bin, linuxloader-pe32.efi (2854912 B) and\n  odin-pe32.efi - zero hits everywhere outside DisplayDxe\n  itself. SetProperty(0) DTB-update caller is therefore\n  internal to DisplayDxe (MDP ops vtable +0x1ae \"update\n  cmdline\" callback in MDPSetMode FUN_7160), identical\n  binary+call pattern stock-vs-ours, fail-soft proven.\n  f56c44d9 entry wording corrected accordingly.\n- STATE VERIFICATION FRESH (2026-12-10): verify.py fd on\n  cand9 staging FD verdict: ok; verify.py bootimg on\n  boot-displaydxe9.img (8654848 B) verdict: ok; image sha256\n  re-confirmed 844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c\n  84dc2954161b95b399. hakios + hakios-devices trees clean.\n  Host-provable diff surface exhausted: FV/FFS packaging,\n  PE32/DEPEX/apriori/memmap/ConfigMap/PEI/GOP-console binding/\n  DTB hand-off/internal-caller - all measured stock-vs-ours,\n  remaining residuals runtime-only (double-init on live\n  MDP/DSI, CPR fuse return on this unit, panel lcd_id),\n  each already recorded. No new host suspect outstanding.\n- DTB OPS CALLBACK FILE DEFAULTS: per-display config structs\n  @DAT_49258 (+id*0x990), callback slot +0x6b8 (puVar2+0x1ae\n  in FUN_7160 MDPSetMode) = 0 in file image for both\n  displays. FUN_7160 semantics: callback NULL or returns 0\n  -> proceed MDPStartPipe success; nonzero -> print\n  \"update cmdline Failed\" return error (no loop). Slot is\n  runtime-registered by MDPPlatformConfigure (FUN_15664)\n  with identical code + identical config inputs in both\n  chains (ConfigurationMap values proven identical). DTB\n  pointer origin thus internal-registered, same inputs\n  stock-vs-ours; DTB area fully closed host-side.\n- DTB-WRITE PATH CLOSED (llvm-objdump full disasm of stock
  DisplayDxe.efi, VA==fileoff): FUN_c12c (DTB validate/resize/
  splash update) has exactly ONE call site, 0xb880, inside
  DisplayUtils SetProperty wrapper FUN_b848 case id0:
  requires x1!=NULL, w2==8, then x0=x1 (DTB pointer supplied
  by caller). SetProperty itself is reached ONLY via the
  protocol interface table DAT_3fcc0 (sole code ref = entry
  InstallMultipleProtocolInterfaces arg build at 0x1924,
  x12=3f000+cc0); no internal blr/bl to FUN_b848 exists in
  the binary. GUID C0DD69AC scan: present only in DisplayDxe
  in stock FVMAIN and our FVMAIN, absent from abl-fvmain and
  LinuxLoader/Odin PEs. => SetProperty(0) DTB-update has NO
  caller in any shipped binary of either chain; dead path
  stock-identical. Complementary: MDPSetMode callback slot
  +0x6b8 == FUN_f978 stores the callback pointer
  unconditionally at config init (adrp f000+978, str
  [x26+6b8] at f83c); FUN_f978 builds the
  DisplayPanelConfiguration RT variable (lcd_id strings),
  returns 0 - the "update cmdline Failed" print fires only
  on nonzero variable-store status. DTB origin question is
  moot: nothing in the boot path consumes a DTB pointer in
  DisplayDxe outside the dead SetProperty. DTB area closed.
- DSI PLL WAIT (llvm-objdump, stock DisplayDxe): both
  "DSIDriver: DSI%d PLL cannot be locked" print sites
  (refs at 0x19d58 and 0x1a04c, string 0x351ad) call the wait
  exactly ONCE via HAL thunk FUN_1c400 (loads ops slot
  [0x4c668+0x28], br if set else return 0 = success). Failure
  is fail-soft at both sites: site1 prints, sets error 10,
  proceeds to function exit; site2 prints, jumps to exit
  0x1a130. No retry loop around the call in either caller.
  Ops table (88 B) is built as static function-pointer
  vectors in platform-configure FUN_1c1d0 (chipset-variant
  branches 1c2b0/1c314/default, copied to 0x4c668 at
  0x1c288); exact slot+0x28 target depends on runtime chip
  struct from FUN_1aa3c - same binary/code both chains.
  Impl-internal poll bound not located host-side; caller
  semantics fail-soft measured, double-init panel already
  streaming does not change caller path. Residual runtime.
- FRESH SPOT VERIFY (2026-12-10, docs-only cycles since
  suite run): stock_fv_audit_test verdict: ok,
  displaydxe_audit_test verdict: ok, mkboot_audit_test
  verdict: ok. Cand9 image sha256 re-confirmed
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84dc2954161
  b95b399 unchanged. No code change.
- PUBLISHER APRIORI POSITION (new harness checks in
  stock_fv_audit_test.py, verdict: ok): all seven true
  publishers of DisplayDxe's runtime-located protocols are
  apriori BEFORE DisplayDxe in BOTH stock FV (Display idx62)
  and cand9 FV (Display idx61):
  PlatformInfoDxe 13/14, ChipInfoDxe 12/13, TLMMDxe(DALTLMM)
  33/32, I2CDxe 49/47, PmicDxe 36/35 (publishes both Pmic
  slots), SmemDxe 9/10, ClockDxe 20/21 (stock/cand9 indices).
  UI-name caveat measured: stock names differ for four
  (PlatformInfoDxeDriver, ChipInfo, DALTLMM, I2C vs ours
  PlatformInfoDxe, ChipInfoDxe, TLMMDxe, I2CDxe); harness
  maps both. GUID-hit consumers (ButtonsDxe, Vib, TsensDxe,
  LimitsDxe etc.) excluded by name. No timing gap at entry.
- CHIPSET VARIANT SELECTION INPUTS (llvm-objdump
  DisplayDxe): FUN_1aa3c is 11 instructions: reads one word
  w8 = *(ptr + 0x94000) where ptr = global [0x4ceb8]
  (installed by setter FUN_2597c from caller struct fields
  [0]/[8] -> [0x4ceb8]/[0x4cec0]; distinct from heap arena
  global [0x44eb8] written at 0x4bfc). Outputs fields
  w8>>28, ubfx(w8,16,12), w8&0xffff. FUN_1c1d0 gates:
  field0==2 && field1==3, then word at ptr+0: top nibble 5
  && ubfx16==3 -> ops variant A (0x1c2b0), top==5 &&
  ubfx16==2 -> variant B (0x1c314), else default (0x1c22c).
  All inputs are hardware register words / protocol-context
  pointer on the same unit, same binary, MemoryMapLib
  base-identical -> variant selected is the same in stock
  and cand9 chains by construction. Input provenance
  closed; register values themselves runtime-only.
- CONTEXT POINTER PROVENANCE CLOSED (llvm-objdump):
  sole caller of setter FUN_2597c is 0x69e0 inside MDP init:
  linear scan (max 10 entries) of static table @0x2ca4c
  {u32 chipset_id, u32 base}: entries (0x56,0xae00000),
  (0x57,0xae00000), (0x5c,0xae00000), (0x60,0xae00000), rest
  zero. Key w21 = [sp+0x1c] from FUN_15664 output struct.
  On match [0x4ceb8] = 0xae00000 (MDSS base, MemoryMapLib
  identical stock-vs-ours). FUN_1aa3c therefore reads the
  single hardware word at 0xAE94000 in both chains.
  No-match path (0x6a0c): prints, returns error 2, init
  aborts before any use - fail-soft, no null deref.
  Static table is in the identical binary both chains.
- FUN_15664 CHIPSET-ID SOURCE (llvm-objdump): lazy init
  (flag [0x4a6a8]) locates PlatformInfo protocol (GUID
  0x3e170 via gBS+0x140 at 0x15744), calls iface+0x8 into
  cache [0x4a738]; locates ChipInfo (0x3e180 at 0x157a8),
  calls iface+0x18 -> cache+0x98 and iface+0x30 ->
  cache+0x9c. Dispatch via jump table @0x31b48 (w1<=0xd);
  case5 (0x159b4, the MDP-init call at 0x6914) memcpy's
  0x88 B cache -> caller out; MDP init then reads out+4
  ([sp+0x1c]) as the chipset-table key. Locate/call
  failures: print, w25=5, continue on memset-zero cache
  (no hang, no null deref). Publishers are the identical
  ChipInfoDxe/PlatformInfoDxe binaries, apriori-before-
  Display proven both FVs (cycle 23) -> same id both chains.
- CAND9 INDEPENDENT LAYOUT CROSS-CHECK (fresh parser,
  not verify.py): ANDROID! page 2048, kernel_size 8649926,
  inner 30055680. Shim prefix == BootShim.bin (464 B);
  header qwords at +8/+16 = 0x9fc00000 / 0x300000
  (FD_BASE/FD_SIZE). FD at inner+464 sha a2fec53d OK.
  Embedded payload: prefix byte-identical to canonical
  a71-5.payload (0f17af04), plus 8 trailing zero bytes;
  XNUP size word 26909472 == len(canon)-8 (mkboot assert
  convention). DTB: gzip unused_data == stock DTB exactly
  (388050 B, d00dfeed), kernel_size == consumed+dtb.
  Image sha 844ecf16 re-confirmed. All consistent; first
  probe mismatches were parser offsets, resolved here.
- BOOTSHIM.S FULL RE-READ (152 lines, fresh): x0 never
  written (hand-off preserved); header qwords at +8/+16 =
  FD_BASE/FD_SIZE consistent with measured cand9 layout.
  FD copy: exact FD_SIZE/16 ldp/stp iterations. Payload:
  size word loaded into x12 (w-load clobbers FD_SIZE reg),
  total=size+8, rejected if >0x04000000 or ==8 (payload-
  less; mkboot zero tail keeps read in-bounds), copy =
  16B chunks + byte tail, exact. Cache: ctr_el0 line size
  4<<log2, FD range cvac, payload range cvac re-read from
  PAYLOAD_BASE (absent payload = 1 harmless line), ic
  iallu + dsb/isb before br x5. sec_log marker: LOGM magic
  check, idx clamped <0x1F0000, bounded clean loop.
  No defect found; assembled bin prefix-matches cand9
  inner (cycle 27).
- MKBOOT.PY PACK() FULL RE-READ (139 lines) vs measured
  cand9: asserts len(FD)==fd_size, shim ARMd magic at 56,
  (text_offset,image_size)@+8 == (fd_base,fd_size), XNUP
  magic + size word == len-8, len <= PAYLOAD_MAX-0x1000.
  blob = shim+FD+payload padded to 16 (464+3145728+
  26909480 -> +8 zeros = inner 30055680 measured), gzip
  level 6 mtime=0 (cand9 gzip header bytes 4-7 zero,
  deterministic), DTB appended after gzip stream inside
  kernel field, header_version=1 measured at img+40,
  kernel_addr 0x10008000, ramdisk dummy 5 B. v2-only
  dtb_addr field correctly absent. No defect; packer
  contract matches BootShim.S consumption exactly.
- FULL HOST SUITE RE-RUN #2 (2026-12-10, after stock_fv
  publisher-position extension): 65 harness-uri, OK=65
  FAIL=0, fiecare verdict: ok verbatim (64 *_audit_test.py
  incl. extended stock_fv_audit_test.py + displaydxe +
  mkboot, + display_candidate_diff_test.py +
  cand78_fd_diff_test.py). Zero code changes since cand9;
  no regression.
- DISPLAYDXE ENTRY BACKEDGE CENSUS (llvm-objdump,
  0x156c-0x1ad4): exactly 4 backward branches. 0x1850
  b.ne ->0x17dc is the only true loop (display counter
  cmp #2 at 0x184c). 0x1a50/0x1ab4/0x1acc target 0x1a04 =
  shared epilogue (stack-canary check cbnz ->0x1ad0 fail
  handler, else restore + ret at 0x1a30); 0x1a48 zeroes
  status x20 and flag [x19+0x1e8] before joining it.
  Not loops. Entry control flow is bounded by
  construction; callee bounds audited in prior rounds.
- FUN_15664 BACKEDGE CENSUS (llvm-objdump, 0x15664-0x16288):
  10 backward branches, 5 true loops + 5 joins.
  Loops: (1) 0x15b0c->0x15a80, w20++ cmp [x19+0x10] count,
  w20 init 0 at 0x15a70, zero count exits at first cmp.
  (2) 0x15b40->0x15b30, counter x8 vs 0x1b=27 exact copy.
  (3) 0x15ba4->0x15b84, x9 init 0x1c=28 decrements, tbnz
  bit63 exit, table stride 0xe0 search max 28.
  (4) 0x15fa4->0x15f94, w10 init 0x1c decrements, tbnz bit63
  exit to 0x15fc0, max 28.
  (5) 0x1609c->0x16050, w21++ cmp [x19+0x10], w21 init 0
  at 0x16044.
  Count field [x19+0x10] is caller-out cache word from
  PlatformInfo/ChipInfo protocols, identical binaries both
  chains (cycle 26); loops advance monotonic counter to it.
  Joins not loops: 0x15c18/0x15f6c -> error print then
  0x16254 epilogue; 0x16160 ->0x15fcc one-way (exits via
  0x16034/0x1613c to 0x16180, FUN_43f8 not re-entered);
  0x15be4 w25=0 retry from 0x1576c PlatformInfo-locate
  success, one-shot into ChipInfo locate at 0x15784, exits
  at 0x15be8/0x1580c dispatch; 0x16284 ->0x16254 epilogue.
  No unbounded loop on FUN_15664 init path.
- ENTRY-CALLEE LOOP CENSUS (llvm-objdump): bl targets
  from DisplayDxe entry 0x156c-0x1ad4 = 0x1ad4, 0x2c14,
  0x338c, 0x3880(print), 0x510c/0x512c/0x517c/0x5278
  small helpers, 0x6714 MDP init, 0x6ba4, 0x6c64 panel,
  0x74ac, 0xb128(memcpy), 0xb368(memset), 0xb6ec, 0xca94,
  0xf6b0, 0xfc60. Checked loops in FUN_6714 (MDP init,
  ends before 0x6ba4) and FUN_1ad4/FUN_1d64 (mode path):
  chipset-table scans 0x69b4 and 0x6aac both cmp #9 b.hi
  exit = max 10 iterations; display loop cmp #2 at
  0x6874; FUN_1ad4 tail loop cmp #2 b.ls at 0x1d54;
  FUN_1d64 loops cmp #2 at 0x1ef0 and cmp #3 at 0x1ff8.
  Remaining backward branches in FUN_6714 are joins to
  continuation labels 0x688c/0x6930 (error paths forward
  to epilogue), not re-entries. No unbounded loop in
  entry callee set measured host-side.
- CLOCKDXE BACKEDGE CLASSIFICATION (llvm-objdump whole
  file, 39533 insns, 250 backedges): 126 unconditional
  joins to continuation/epilogue labels, 24 conditional
  loops cmp against immediate, 91 conditional loops cmp
  against register bound (table-entry counts loaded from
  static config arrays inside the identical stock binary;
  PE32 == stock FV proven cycle 23-era), 9 loops with no
  cmp in prior 8 insns = subs-counter helpers (memset
  family at 0x80a8/0x8108/0x8158/0x81a8/0x81c8 subs x1,#0x40
  b.hi; string compare at 0x9958 sub len/cbz). No poll-
  style backedge without counter found in ClockDxe.
  Stock last_kmsg proves ClockDxe entry completes on
  this hardware in stock chain; binary+tables identical
  ours. No new host-provable suspect here.
- CPRDXE BACKEDGE CLASSIFICATION (llvm-objdump whole
  file, 12179 insns, 134 backedges): 50 unconditional
  joins, 23 immediate-bound loops, 58 register-bound
  loops (counts from SMEM473 blob rows / static config
  in identical stock binary, PE32 == stock FV), 3 with
  no cmp in prior 8 insns = subs-counter helpers
  (memcpy 0x8730/0x87dc subs x2,#0x40 b.hi; word-scan
  0xa4c8 subs x14,#8 b.hs). No counterless poll backedge
  anywhere in CPRDxe besides the already-audited entry
  deadloops (Clock locate fail / gx_gdsc acquire fail,
  both register-state conditions, not loops). Entry
  timing deviation (apriori forcing) already fixed in
  cand9; no new host-provable suspect.
- DISPLAYDXE WHOLE-FILE BACKEDGE CLASSIFICATION
  (llvm-objdump, 59795 insns, 505 backedges): 255
  unconditional joins, 129 immediate-bound loops, 109
  register-bound loops (panel/mode/clock table counts
  from identical stock binary data), 12 with no cmp in
  prior 8 insns, all subs-counter helpers measured:
  memset 0x3ca4 subs #0x40 b.hi, memcpy 0x3ee0 subs
  #0x40 b.hi, string scan 0x9f8c subs w23 b.ge, format
  walk 0xaba8 subs w23/ccmp, packet walk 0xdf50 subs
  x20 b.ge, matrix copy 0xfd74 subs x10,#0x10 b.hs,
  memcmp 0x28f04 subs x2,#1 b.eq, + 0x3cf8/0x3d48/
  0x3d98/0x3db8/0x3f8c same memset family. No
  counterless poll loop in DisplayDxe outside the
  already-audited bounded waits (GDSC 250, DSI PLL
  single-call fail-soft). SetMode path included in
  this census; no new host-provable suspect.
- PMICGPIO SLOT PUBLISHER CONFIRMED (fresh GUID-byte
  scan, both FVs): protocol 60759B13-A8BF-46FE-B7E6-
  797BFB335DF3 (DisplayDxe slot 0x3e230) hits stock =
  DisplayDxe, ButtonsDxe, PmicDxe(5776232E), AdcDxe,
  UsbConfigDxe, RidAdc(stock-only), Vib; cand9 =
  DisplayDxe, ButtonsDxe, PmicDxe, AdcDxe,
  UsbConfigDxe, Vib, A71KeysDxe(ours-only). Common
  set identical except consumer-class RidAdc/A71Keys.
  PmicDxe.efi (Binaries, PE32==stock) contains BOTH
  Pmic slot GUIDs (60759B13 and 5BEF7C41, measured
  present in file bytes). PmicDxe apriori 36/35
  stock/cand9, before Display 62/61 (cycle 23). All 8
  DisplayDxe runtime-located slots now have named
  common publishers apriori-before in both chains.
- LOCATE-FAILURE SEMANTICS, DISPLAYDXE ENTRY PATH
  (llvm-objdump): wrapper FUN_b084 = single
  gBS OpenProtocol call via [gBS+0x48] (0xb0dc blr),
  attrs>0x40 or nonzero status -> return 5 (0xb0e4),
  no internal retry. Its 2 callers branch FORWARD on
  nonzero: 0x6b50 cbnz ->0x6930 MDP-init continuation,
  0x15c0c cbnz ->0x1580c dispatch. FUN_15664 lazy-init
  locates (PlatformInfo 0x15744, ChipInfo 0x157ac):
  failures print, cache stays memset-zero, dispatch
  continues (cycle 26). FUN_2c14 (entry callee x2):
  single LocateProtocol for GUID 0x3e120 at 0x2ca8;
  fail -> print at 0x2c3c, return status; success ->
  tail-call iface fn. Direct site 0x1f34: cbnz ->
  0x1f80 forward. Conclusion: a missing/at-entry-
  absent publisher degrades DisplayDxe init, never
  hangs it; and cycle 23/37 prove all 8 publishers
  apriori-before in both chains anyway. No hang-by-
  locate mechanism exists on this path.
- FUN_6c64/FUN_74ac LOOP AUDIT (llvm-objdump):
  FUN_6c64 panel-info loops: 0x6fbc cmp x21,#0xf b.ls
  max 16 iterations (entry-fill scan; first failure
  exits via cbnz 0x6fec to epilogue), 0x7154 cmp
  (w21-1)<=w20 b.ls loop bounded by panel mode-count
  word w20 from embedded panel struct. Backedges to
  0x6ff0 are joins to the shared epilogue (stack-
  canary check cbnz ->0x715c fail, else restore+ret),
  not loops. FUN_74ac: backward branches target 0x74d4
  epilogue (restore+ret at 0x74ec); display-index
  gates cmp w20,#2/#7 at 0x762c/0x74cc bound its work.
  No unbounded loop in either entry callee.
- FUN_6ba4/FUN_ca94 DONE (llvm-objdump): FUN_6ba4
  (0x6ba4-0x6c60) has ZERO backward branches - fully
  linear, calls FUN_cd34 once and FUN_15664 case1/2
  once, all paths forward to epilogue 0x6c50.
  FUN_ca94: outer loop cmp x21,#2 at 0xccf4-equivalent
  0xcbf4 (2 displays); inner search 0xcb14-0xcb30
  advances index w8 over stride-0xe0 table, exits on
  match or zero-id entry (data-terminated, not
  counter-bounded) - table is embedded in the
  identical binary both chains and stock boot proves
  termination on this config. No new suspect.
- REMAINING ENTRY CALLEES DONE (llvm-objdump):
  FUN_510c/512c/514c/517c = vtable thunks on global
  [0x44ef0]: cbz -> return 0/-3, else br slot, no
  loop. FUN_338c = lazy-init thunk: cbz -> call init
  FUN_32e4 once, still null -> return 0x80000006,
  no loop. FUN_b6ec linear (GetVariable wrapper via
  FUN_338c, forward branches only). FUN_f6b0 loops:
  inner cmp #0xa at 0xf80c (10), outer cmp x23,#1
  b.le at 0xf8d4 (2 displays). Entry callee list from
  cycle 33 now fully loop-audited: every callee loops
  bounded or linear. No remaining host-provable
  entry-path suspect in DisplayDxe.
- APRIORI RELATIVE-ORDER DIFF (fresh probe + permanent
  harness check in stock_fv_audit_test.py, verdict ok):
  stock apriori n=73, cand9 n=71, common 56 GUIDs. Exactly
  10 inversions, ALL10 pairs include GpiDxe (569EA0DE):
  stock idx63 (immediately after DisplayDxe idx62) vs
  cand9 idx46. Crossed set = I2CDxe, AdcDxe, UsbPwrCtrl,
  ChargerEx, UsbfnDwc3, UsbConfig, Buttons, Tsens,
  DisplayDxe + 4BCE7F36. GpiDxe.efi (Binaries,
  PE32==stock) contains NONE of DisplayDxe's located
  protocol GUIDs (TLMM/I2C/Clock measured absent);
  its entry completes at idx46 in device-proven
  SimpleFb FDs sharing our APRIORI.inc. Sole apriori
  ordering deviation vs stock; no entry-timing impact
  on DisplayDxe measured. Stock-only apriori named =
  Qcom set (FvSimpleFileSystem, VariableDxe Qcom,
  QcomWDog, ResetRuntime, ASN1/SecRSA/VerifiedBoot,
  Font, QcomBds, Samsung Ccic/Muic/RidAdc/Chg/GpioExp,
  dead 88ABF42E, SimpleTextInOutSerial stock GUID);
  cand9-only = generic EDK2 equivalents + ours-only
  five (already assessed, elapsed-proven).
- DISPLAYDXE GUID SLOT SWEEP 0x3e100-0x3e260 (fresh
  probe, both FVs): every 16B slot has FV hits in
  cand9, no stock-only sole publisher. Two slots
  newly identified: 0x3e110 6EDC8A6D = ChargerEx
  protocol, cand9 hit = ChargerExDxe only (stock +
  QcomBds consumer); 0x3e120 86212936 = ReportStatus
  Code protocol located by FUN_2c14, cand9 publisher
  ReportStatusCodeRouterRuntimeDxe (+Env/Clock
  consumers), stock RscRtDxe - generic EDK2 router
  proven in SimpleFb boots, failure print+return
  audited cycle 38. Others: 0x3e1a0 PCD protocol
  (PcdDxe cand9 / DxeCore stock), 0x3e240 IOMMU
  protocol (HALIOMMUDxe both), 0x3e140 Clock slot
  cand9 hits include SmBiosTableDxe extra consumer.
  Zero slots lack a cand9 publisher candidate.
- FV POSITION CPR/VIB MEASURED (fresh probe):
  CPRDxe stock FVpos37 (neighbours RpmhDxe/PdcDxe,
  BEFORE ClockDxe stock pos45) vs cand9 FVpos40
  (right after ClockDxe pos39). DEPEX dispatch is
  readiness-driven rescan, not FV order: CPR DEPEX =
  DAL only, DALSYSDxe apriori (stock10/cand9 11)
  publishes during apriori drain, ClockDxe also
  apriori drains before any DEPEX evaluation
  (Dispatcher.c drain proof) -> CPR entry-time
  inputs identical both chains despite FV move.
  Vib stock FVpos78 DEPEX-late vs cand9 FVpos49 but
  apriori idx45 ours -> dispatched in apriori drain
  by list, FV pos irrelevant; entry device-proven
  in SimpleFb FDs. No dispatch-timing suspect left.
- FULL HOST SUITE RE-RUN #3 (2026-12-10, after
  stock_fv publisher-position + apriori-inversion
  harness extensions): 65 harness-uri, OK=65 FAIL=0,
  fiecare verdict: ok verbatim. Zero code changes
  since cand9. Scratch check: no cycle_entry/*.dis/
  probe leftovers from this work segment.
- PANEL XML MODE COUNT (measured from embedded XML in
  DisplayDxe.efi): 6 <?xml docs total in binary.
  Ours (DT-info idx22 S6E3FA9_AMB667UM06_FHD_cmd):
  PanelName AMB667UM06, exactly ONE Active Timing
  group (HorizontalActive 1080, VerticalActive 2400,
  cmd mode, DSI 4 lanes, bitclock 1176500000, init
  seq 23 packets) between <?xml and next binary
  string. One timing group -> one GOP mode entry for
  this panel by construction; second-display enum
  audited <=2 (FUN_7160). GraphicsConsole QueryMode/
  SetMode loops therefore run 1 iteration for
  primary panel. No multi-mode blowup possible.
- DSI PLL WAIT INTERNALS CLOSED (llvm-objdump, all\n  variants): FUN_1c400 loads ops slot +0x28 from\n  table @0x4c668. Store block 0x1c37c-0x1c3a0:\n  stp x10,x13,[x17,#0x20] -> +0x28 = x13. Targets:\n  default x13=0x1cd10 (adrp@1c24c +0xd10@1c274),\n  variantA x13=0x1e370 (adrp@1c2d4 +0x370@1c2fc),\n  variantB x13=0x200b0 (adrp@1c338 +0xb0@1c360).\n  Hardware-status polls, all counter-bounded:\n  default target poll 0x1d2e8-0x1d300 w24=150\n  (mov @0x1d2c4), delay 100, tbnz bit0 exit, fail\n  prints @0x1d308; its callee FUN_1c92c poll\n  0x1cb44-0x1cb64 w25=9 (@0x1cb34), delay 500,\n  fail prints + returns 0x2015. VariantA target:\n  single delay1000 @0x1e44c straight-line, own poll\n  0x1eca4-0x1ecbc w19=150 (@0x1ec70) delay100;\n  callee FUN_1ecd0 one self-call @0x1f190 arg\n  x0.125 (fdiv@1f188/fmul@1f18c), exit fcmp\n  @0x1f170. VariantB target poll 0x20680-0x20698\n  w24=150 (@0x2065c) delay100 (@0x2066c); callee\n  FUN_1fdd4 delay1000 @0x1ff1c + poll\n  0x1ff4c-0x1ff64 w24=150 (@0x1ff40). Bit-scan\n  loops: default cmp#3@0x1d0cc, A cmp#2@0x1e740,\n  B cmp#3@0x204b0. Backward branches @0x206a4/\n  0x206c0 ->0x2016c are shared-epilogue joins\n  (ret@0x20188). No unbounded hardware wait in\n  any variant; fail-soft prints on timeout.\n  Caller fail-soft (round 35) + identical stock\n  binary both chains -> PLL wait closed host-side.\n- DELAY PRIMITIVE FUN_19ee0 CLOSED (llvm-objdump +\n  Mu source): FUN_19ee0 = mov w0,w0; b FUN_b3d0.\n  FUN_b3d0: and x0,x0,#0xffffffff (zero-extend us\n  arg); x9=[0x44ea8] gBS; x1=[x9+0xf8]; br x1.\n  BS offset 0xf8 = Stall (24 + 28*8; UefiSpec.h:1984\n  field order counted). gBS->Stall = CoreStall\n  (DxeMain.c:77; Misc/Stall.c:49): gMetronome NULL\n  -> return EFI_NOT_AVAILABLE_YET immediately;\n  else Counter=us*10/TickPeriod -> WaitForTick.\n  Our build: EmbeddedPkg/MetronomeDxe (DXE.inc:19,\n  APRIORI.inc:12; UI name present in FVMAIN.Fv) -\n  WaitForTick = MicroSecondDelay (Metronome.c:90)\n  -> ArmArchTimerLib NanoSecondDelay: ticks =\n  ns*cntfrq/1e9, loop subtracts cntpct_el0 delta\n  (ArmGenericTimerGetSystemCount), MIN() clamp -\n  ticks strictly decrease as architectural physical\n  counter advances. Poll-site args 100/500/1000us.\n  No unbounded or MMIO-dependent wait under any\n  DisplayDxe poll; delay primitive closed host-side.\n- CORRECTION to cycle 47 FUN_1ecd0 note (llvm-\n  objdump re-read): 0x1ecd0 is NOT recursive. It\n  is a 7-insn ceil helper (0x1ecd0-0x1ecec: fcvtzs/\n  fsub/fcmp/cset/add/ret). The large divider\n  function entry is 0x1ecf0 (sub sp,0x110), epilogue\n  ret @0x1f45c. The bl @0x1f190 targets the ceil\n  helper 0x1ecd0, NOT itself. Measured over\n  0x1ecf0-0x1f45c: ZERO backward branches.\n  s8 set in entry block only (fmov 8.0 @0x1ed4c,\n  fmul s8,s10,s8 @0x1ed84); [sp+0x24]=s2=s9*1.5\n  stored once @0x1ed88; fcmp s8,s1 @0x1f170 is a\n  static one-way compare, both paths exit forward.\n  Callees: memset FUN_19ec8 x1, ceil FUN_1c4ac x16,\n  ceil FUN_1ecd0 x1, getter FUN_1a188 x1,\n  FUN_1f6c4 x5 (MMIO field-write helper, ret\n  @0x1f7f8, zero backedges measured). No recursion\n  and no loop in variant A divider subtree.\n  Cycle-47 \"self-call\" wording superseded by this\n  entry; bounded-poll conclusions unchanged.\n- PLL SUBTREE DEPTH-2 CALLEES CLOSED (llvm-objdump):\n  FUN_1f688 table getter linear (cmp #4 b.hi ->0,\n  indexed load, ret @0x1f6c0); FUN_1f598 straight-\n  line MMIO field writes via FUN_1f688; FUN_216f4\n  chip-field getter linear (MDSS+0 split to out\n  struct, ret @0x21734). FUN_1c698 jump-table\n  getter ([x0+0x48]<=3 else 0.0) linear;\n  FUN_1c7c0 conditional store ret @0x1c800;\n  FUN_1c804 switch (0x1c918 b.eq ->0x1c904 is\n  one-way join into w9=3/w8=2 arm, ret @0x1c928).\n  VariantB region FUN_1fb10/1facc/1f9f4: switch\n  ret @0x1fc34, 0x1fc24 b.eq ->0x1fc10 same\n  one-way join pattern. FUN_1fe44/FUN_20714/\n  FUN_1d348: zero backedges in own span\n  (FUN_20714 calls ceil helper x8 straight-line).\n  Loops @0x218a0/0x218e8/0x21918: counter init 0,\n  increment in body, cmp vs config-struct count\n  field ([x15+0x48]/[x8+0x10]), b.lo exit -\n  register-count bounded. No counterless poll\n  in PLL subtree depth-2; subtree closed.\n- PLL SUBTREE DEPTH-3 CLOSED (llvm-objdump): FUN_21608
  table getter linear ret @0x21640 (cmp #4 b.hi ->0,
  indexed load). FUN_21bf8 zero backedges in
  0x21bf8-0x21f00: jump tables boundschecked
  (cmp #9 @0x21c00, cmp #3 @0x21c20), all arms
  forward to ret @0x21e84/shared tails. Caller loop
  @0x21b2c: w21 init 0 @0x21b20, add w21,#1 in body,
  cmp w21,w19 b.ne - register-count bounded.
  FUN_2579c loop: w8 init 0 @0x257ac, head
  cmp w8,w1 @0x2587c b.lo, body end add w8,#1
  @0x25848 + add x9,#0x28 - bounded by w1 count;
  switch arms (cmp #0x15 @0x257e0) br to shared
  0x25810, single ret @0x25888 after exit.
  Caller loop @0x25938: w8/w20 increments in body,
  cmp w8,w19 b.ne @0x25958 - bounded.
  FUN_26018 zero backedges in 0x26018-0x26400
  (static-table q-reg copy init). FUN_21784 loops
  @0x21918/@0x21944: w19 init 0 (@0x218e0/@0x2193c),
  increment in body, cmp vs config counts
  [x8+0x30]/[x8+0x60] b.lo - register-count bounded.
  No counterless poll at depth-3; PLL subtree fully
  closed host-side.
- PLL SUBTREE DEPTH-4 CLOSED (llvm-objdump): FUN_22924
  is a 1-insn ret stub; real fn 0x22958 loops
  @0x22b54 (x10 init 0 @0x229d0, add @0x22b58,
  cmp x10,#0xf b.ne - max 15) and @0x22ba4
  (x12=0 @0x22b94, add @0x22bac, cmp x12,#0xe
  b.ne - max 14), ret @0x22bd0. FUN_25dd4 zero
  backedges ret @0x25e24; FUN_25e28 zero backedges
  ret @0x25fe8; FUN_246ac zero backedges in own
  span (ret @0x24788). FUN_21980 second loop
  @0x21f80 same shape as @0x21b2c: w21 init 0
  @0x21f74, add in body, cmp w21,w19 b.ne.
  Library helpers decoded: FUN_28bf4 = memset
  (subs x2 counter loop @0x28bfc-0x28c04);
  FUN_28c14/FUN_28c7c region = checked
  memcpy/memmove wrappers - on NULL/overflow args
  print assert via FUN_3984 then self-branch
  `b .` fatal trap (@0x28c50/@0x28c74/@0x28cc4/
  @0x28ce8/@0x28d04). These are the ONLY true
  self-loops in the subtree: unreachable with
  valid args (all PLL-path callers pass stack/
  static buffers), intentional fatal-assert, not
  a hardware wait. No counterless hardware poll
  at depth-4.
- DEPEX SATISFIABILITY SWEEP (new, permanent check in
  stock_fv_audit_test.py, verdict ok): every PUSH GUID
  of every non-apriori module must appear in some
  other module file of the same FV (loose publisher
  test by GUID bytes; apriori modules exempt, DEPEX
  never evaluated for them). Result: ZERO
  unsatisfiable modules in stock FV and ZERO in
  cand9 FV. No DEPEX-dispatched driver is stranded
  waiting on a publisher absent from our FV - the
  ours-only/stock-only module delta strands nothing.
  Caveat: GUID-bytes presence overstates publication
  (consumers also carry the GUID); a stricter
  install-side proof would need per-driver install
  analysis. No candidate change.
- DXE STACK SIZE ELIMINATED: ours
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize
  = 0x40000 (256 KiB, a71.dsc:74) vs ArmPlatformPkg.dec
  generic default 0x10000 (64 KiB) - ours is 4x
  LARGER than generic default, no shrink vs stock
  class. DisplayDxe max single frame measured over
  whole .text (llvm-objdump): 0x750 (1872 B); next
  0x690/0x490. Even pathological 20-deep nesting of
  max frames < 40 KiB, far under 256 KiB. No stack
  overflow path in DisplayDxe entry/SetMode/PLL
  subtrees under ours. (Stock secret stack size
  unknowable host-side; ours >= every plausible
  stock value, and SimpleFb-era FD with same Pcd
  booted on device.)
- WATCHDOG INVENTORY stock vs cand9 FV: stock has
  WatchdogTimer F099D67F (apriori 37), MetronomeDxe
  4C6E0267 (7), QcomWDogDxe 040E1E61 (32, stock-only,
  absent ours), ArmTimerDxe 49EA041E (8). Cand9 has
  WatchdogTimer same GUID (36), MetronomeDxe (8),
  ArmTimerDxe (9) - positions within 1, generic
  EDK2 set (DXE.inc:10, APRIORI.inc:52). Only delta
  = QcomWDogDxe MMIO pet driver absent ours.
  ELIMINATED as hang cause: device-proven SimpleFb
  FDs with identical watchdog set (no QcomWDogDxe)
  completed full DXE+BDS+loader+kernel on this unit;
  DisplayDxe adds only bounded ms-scale polls
  (DSI PLL 150x100us class, GDSC 250) - orders below
  any MSM watchdog window. Watchdog reset would
  also reboot visibly, not black-hang.
- I2C IN DISPLAYDXE (llvm-objdump): all 4 refs to I2C
  GUID slot 0x3e210 are LocateProtocol helpers
  (@0x28774/@0x28940/@0x28ac0/@0x2a48c; BS+0x140 =
  LocateProtocol). FUN_2870c (called from entry
  range @0x16e00, gated on [x19+0x5d8]!=0): guards
  null ctx / [x19+0x28]==0 / count>=9 -> print ret2;
  locate fail -> print ret4; per-transfer FUN_2a460
  nonzero -> print ret5; loop w21 vs [x19+0x20]
  count b.lo bounded. Caller @0x16e04: nonzero ->
  print, fallthrough to epilogue return - fail-soft.
  FUN_2a460 does its own LocateProtocol then
  tail-calls iface[+8] synchronously - no event
  wait, no retry loop in DisplayDxe. Zero backedges
  in 0x2870c-0x287a4 and 0x2a460-0x2a4e0 spans.
- I2CDXE WHOLE-FILE BACKEDGE CENSUS (6067 insns, 67
  backedges): 23 cmp-imm, 8 cmp-reg, 3 test-and;
  remaining 33 = set-error-code stubs jumping to
  shared epilogues (incl. @0x3cd0 tbz join =
  one-way exit, not a poll), subs-counter memcpy
  (@0x37d0 subs x10,#0x10), allocator free-list
  pointer walks (@0x4268+), and alloc retry
  @0x1da0 (FUN_1b10 ok -> FUN_30a0 alloc; alloc
  fail -> error 7 exit; max 2 iterations). No
  counterless hardware poll in I2CDxe either - the
  synchronous transfer DisplayDxe tail-calls
  cannot deadwait in its own code.
- TLMMDXE WHOLE-FILE BACKEDGE CENSUS (5958 insns, 60
  backedges): 22 cmp-imm, 7 cmp-reg, 4 test-and,
  2 subs-counter; 25 no-counter-near all plain
  `b` joins to shared blocks. The three close-
  backward conditional suspects are compiler
  memcpy/memset inners: dc zva loop @0x4be8
  (subs x1,x7 b.hs), 0x40-byte copy loops
  @0x4d10/@0x4dbc (subs x2,#0x40 b.hi) - all
  size-counter bounded. No counterless poll in
  TLMMDxe; DisplayDxe GPIO/TLMM config calls
  downstream cannot deadwait inside TLMMDxe.
  Same census method as I2CDxe (cycle 56).
- PMICDXE WHOLE-FILE BACKEDGE CENSUS (31263 insns,
  340 backedges): 121 cmp-imm, 37 cmp-reg, 44
  test-and, 7 subs-counter. All 131
  no-counter-near backedges are unconditional
  plain `b` joins to shared epilogues - ZERO
  conditional backedges without a cmp/test/subs
  within 14 insns. Close-backward suspect
  @0x4664 b.hs is dc zva memset inner (same
  compiler runtime as TLMMDxe @0x4be8).
  Test-and samples are SWAR byte loops with subs
  counters. No counterless poll in PmicDxe;
  DisplayDxe PMIC regulator/GPIO calls
  downstream cannot deadwait inside PmicDxe.
  Series complete: I2CDxe + TLMMDxe + PmicDxe
  (all DisplayDxe synchronous-call publishers)
  census-clean.
- SPMIDXE WHOLE-FILE BACKEDGE CENSUS (6434 insns, 71
  backedges): 26 cmp-imm, 14 cmp-reg, 2 test-and,
  2 subs-counter. All 27 no-counter-near are plain
  `b` joins - ZERO conditional backedges without
  cmp/test/subs within 14 insns (close-backward
  b.hs @0x1b34/@0x3b7c carry counters in window).
  No counterless poll in SPMIDxe; PmicDxe SPMI
  transfers underneath cannot deadwait here.
  Publisher downstream series now: I2C, TLMM,
  PMIC, SPMI census-clean.
- SMEMDXE WHOLE-FILE BACKEDGE CENSUS (5978 insns, 55
  backedges): 19 cmp-imm, 11 cmp-reg, 2 test-and.
  All 23 no-counter-near are plain `b` joins -
  ZERO conditional backedges without cmp/test/
  subs within 14 insns. No counterless poll in
  SmemDxe; DisplayDxe/CPR SMEM item reads
  downstream cannot deadwait inside SmemDxe
  (consistent with cycle-aaaabfc6 entry proof over
  APRIORI-proven boots). Publisher downstream
  series now: I2C, TLMM, PMIC, SPMI, SMEM clean.
- CHIPINFODXE WHOLE-FILE BACKEDGE CENSUS (7830 insns,
  75 backedges): 23 cmp-imm, 13 cmp-reg, 3 test-and,
  2 subs-counter. All 34 no-counter-near are plain
  `b` joins (29 counted plain in second pass, rest
  carry subs in broader window) - ZERO conditional
  backedges without cmp/test/subs within 14 insns.
  No counterless poll in ChipInfoDxe; DAL dev
  0x200006f fuse reads downstream (CPR DAT_d4f4,
  DisplayDxe FUN_15664 case5) cannot deadwait
  inside ChipInfoDxe. Publisher downstream series
  now: I2C, TLMM, PMIC, SPMI, SMEM, CHIPINFO clean;
  PlatformInfoDxe remains.
- PLATFORMINFODXE WHOLE-FILE BACKEDGE CENSUS (4716
  insns, 38 backedges): 14 cmp-imm, 5 cmp-reg,
  1 test-and, 1 subs-counter. All 17
  no-counter-near are plain `b` joins - ZERO
  conditional backedges without cmp/test/subs
  within 14 insns. No counterless poll in
  PlatformInfoDxe; DisplayDxe FUN_15664
  PlatformInfo iface+8 reads downstream cannot
  deadwait inside it. PUBLISHER CENSUS SERIES
  COMPLETE: all 7 DisplayDxe runtime-located
  protocol publishers (PlatformInfo, ChipInfo,
  TLMM, I2C, Pmic, Smem, Clock - Clock audited
  cycles 16/23/28/33) plus SPMI downstream are
  census-clean; every synchronous call
  DisplayDxe makes into another driver is
  loop-bounded host-side.
- DALSYSDXE WHOLE-FILE BACKEDGE CENSUS (24942 insns,
  80 backedges): 28 cmp-imm, 17 cmp-reg, 1 test-and,
  2 subs-counter. All 32 no-counter-near are plain
  `b` joins - ZERO conditional backedges without
  cmp/test/subs within 14 insns. No counterless
  poll in DAL core; CPRDxe DAL DEPEX dispatch and
  all DAL device calls (ChipInfo dev 0x200006f,
  Clock ops) underneath cannot deadwait inside
  DALSYSDxe. Synchronous-callee census series now
  covers every driver DisplayDxe/CPRDxe call into
  during entry: Display, CPR, Clock, I2C, TLMM,
  Pmic, SPMI, Smem, ChipInfo, PlatformInfo, DAL.
- HALIOMMUDXE CENSUS (7718 insns, 55 backedges): 15
  cmp-imm, 4 cmp-reg, 2 test-and; all 34
  no-counter-near plain `b` joins - ZERO
  conditional without counter in window. RPMHDXE
  CENSUS (12635 insns, 153 backedges): 43 cmp-imm,
  35 cmp-reg, 26 test-and, 5 subs-counter; all 44
  no-counter-near plain `b` joins - ZERO
  conditional without counter. Neither IOMMU
  (DisplayDxe slot 0x3e240 publisher) nor RPMh
  (Clock/CPR synchronous RPC underneath) can
  deadwait in own code on the entry path.
- CMDDBDXE CENSUS (4926 insns, 41 backedges): 18
  cmp-imm, 6 cmp-reg, 2 test-and; all 15
  no-counter-near plain `b` joins - ZERO
  conditional without counter. HWIODXE CENSUS
  (5006 insns, 39 backedges): 14 cmp-imm, 5
  cmp-reg, 2 subs-counter, 1 test-and; all 17
  no-counter-near plain `b` joins - ZERO
  conditional without counter. ClockDxe's
  Command-DB and HWIO synchronous callees cannot
  deadwait in own code. Remaining Binaries drivers
  off the DisplayDxe/CPRDxe/ClockDxe entry call
  trees: NpaDxe, PdcDxe, PILDxe, CipherDxe,
  HashDxe, RNGDxe, ULogDxe, ShmBridgeDxe, EnvDxe,
  DDRInfoDxe, TsensDxe, AdcDxe, GpiDxe + USB/
  charger/HAL set - none called synchronously
  during DisplayDxe entry (publisher/entry audits
  cycles 1-62).
- NPADXE CENSUS (15387 insns, 118 backedges): 24
  cmp-imm, 23 cmp-reg, 6 subs-counter, 2 test-and;
  all 63 no-counter-near plain `b` joins - ZERO
  conditional without counter. PDCDXE CENSUS
  (5480 insns, 56 backedges): 22 cmp-imm, 7 cmp-reg,
  1 test-and, 1 subs-counter; all 25
  no-counter-near plain `b` joins - ZERO
  conditional without counter. Power-domain/NPA
  callees underneath Clock/CPR cannot deadwait in
  own code. Binaries census series now complete
  for every driver on or under the DisplayDxe/
  CPRDxe/ClockDxe entry call trees (13 drivers),
  remaining 29 Binaries drivers off-tree per
  cycle 65 - none called synchronously during
  DisplayDxe entry by publishers/entry audits.
- CONSOLE/FONT STACK INVENTORY stock vs cand9:
  stock SimpleTextInOutSerial 857A8741 (ap69),
  ConSplitterDxe 408EDCEC (71), GraphicsConsoleDxe
  CCCB0C28 (72), FontDxe ED15FFD5 (47), QcomBds
  5A50AA81 (48). Cand9 SimpleTextInOutSerial
  6696936D (67), ConSplitterDxe same GUID (69),
  GraphicsConsoleDxe same GUID (70), BdsDxe
  6D33944A (44) - NO FontDxe module. ELIMINATED:
  Mu GraphicsConsole Supported() requires
  HiiDatabase+HiiFont (GraphicsConsole.c:774),
  and Mu HiiDatabaseDxe installs HiiFont itself
  (HiiDatabaseEntry.c:212) - ours ships it
  (DXE.inc:25, APRIORI.inc:59); stock merely
  splits FontDxe as separate module publishing
  the same protocol. HiiFont GUID bytes present
  9x cand9 FV vs 5x stock. Console chain intact;
  same module delta existed in device-proven
  SimpleFb FDs.
- PCD VIDEO RESOLUTION: no override in a71.dsc /
  MooreaPkg.dsc.inc / SiliciumPkg.dsc.inc - Mu
  defaults PcdVideoHorizontalResolution=800,
  Vertical=600 stand (MdeModulePkg.dec:1963).
  Effect measured in GraphicsConsole.c:417-495:
  CheckModeSupported(800x600) fails on the
  single-mode 1080x2400 GOP, spec fallback
  CheckModeSupported(800x600) fails again, then
  code falls back to current Mode->Info
  (1080x2400, ModeNumber=Mode->Mode) and still
  calls SetMode(ModeNumber=0) - DisplayDxe
  MDPSetMode(0), loop-bounded (cycles 1-33,
  ea98a176). InitializeGraphicsConsoleTextMode
  then sizes text modes from static table.
  No hang path; identical PCD values shipped in
  device-proven SimpleFb FDs.
- FULL HOST SUITE RE-RUN #4 (after cycles 49-68):
  65 ok / 0 fail verbatim (64 *_audit_test.py incl.
  stock_fv_audit_test.py with DEPEX-satisfiability
  checks added cycle 53, plus
  display_candidate_diff_test.py and
  cand78_fd_diff_test.py). Cand9 sha256 unchanged
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84d
  dc2954161b95b399. No tree changes this cycle
  except verification.md.
- SCRATCH CLEANUP this cycle: deleted 26 stale
  suite-created tmp* tempdirs in tmp/work (all
  pre-2026-12-10, 28-32K each); 20 fresh ones from
  cycle-69 suite re-run remain and age out later.
  Kept per rules: all a71*.payload + .bak-*
  backups, boot-displaydxe*.img candidates,
  xbl-fvmain.bin, device-pull evidence, harnesses.
  tmp/work total 974M (payload backups dominate).
- FRESH SPOT VERIFY cand9 (correct invocations):
  verify.py fd --fd cand9-uefi/SILICIUM_UEFI.fd
  verdict: ok (3145728 B, sha256 a2fec53de853737c
  fa4c6dc0b907d979cbdd0c654e30faec05bc54ba075db116
  re-confirmed). verify.py bootimg --image
  boot-displaydxe9.img --fd cand9-uefi/SILICIUM_UEFI
  .fd --dtb cand9-uefi/device-tree.dtb verdict: ok
  (8654848 B; DTB 388050 B verbatim 451e5946f841fab9;
  ramdisk placeholder 5 B mkboot). Image unchanged.
- VERIFY.PY SWEEP (fresh this cycle): fw verdict ok
  (listed 74, disabled 1, FD 3145728 B); config
  verdict ok (30 shared keys compared, info:
  EnableUfsIOC/UfsSmmuConfigForOtherBootDev ours-
  only as before); map verdict ok (xbl descriptors
  65, map descriptors 71, sanctioned Kernel-window
  additions DRAM Above Payload / Removed Region
  0x86200000 listed as before). No drift.
- PRE-DISPLAY APRIORI BINARIES SET (measured):
  stock pre-Display (idx<62) Binaries entries: 30
  (EnvDxe1 Smem9 DAL10 HWIO11 ChipInfo12
  PlatformInfo13 HALIOMMU14 ULog15 CmdDb16 Npa17
  Rpmh18 Pdc19 Clock20 ShmBridge21 Tz22 Sdcc27
  UFS28 Tz30 TLMM33 SPMI34 Pmic36 I2C49 Adc50
  UsbPwrCtrl51 QcomCharger52 ChargerEx53
  UsbfnDwc3 54 UsbConfig55 Buttons56 Tsens57).
  Cand9 pre-Display (idx<61): same 30 (indices
  shifted by ours-only generic entries) PLUS
  Vib45, GpiDxe46, UsbMsd56, UsbDevice57.
  Stock-only pre-Display: NONE. All 4 insertions
  device-proven at identical indices in SimpleFb
  FDs (efa0a11e). No pre-Display entry in cand9
  lacks a stock or device-proven counterpart -
  hang-before-DisplayDxe hypothesis has no
  unaccounted entry.
- ENVDXE CENSUS (12616 insns, 111 backedges): 37
  cmp-imm, 20 cmp-reg, 3 subs-counter, 2 test-and;
  45 plain-b joins - ZERO conditional without
  counter. ULOGDXE CENSUS (16361 insns, 246
  backedges): 72 cmp-imm, 44 cmp-reg, 18
  subs-counter, 4 test-and; 102 plain-b joins -
  ZERO conditional without counter. SHMBRIDGEDXE
  CENSUS (6146 insns, 56 backedges): 17 cmp-imm,
  12 cmp-reg, 1 subs-counter, 1 test-and; 23
  plain-b joins - ZERO conditional without
  counter. All three pre-Display apriori Binaries
  entries (EnvDxe idx1/2, ULogDxe 15/16,
  ShmBridgeDxe 21/22 stock/cand9) cannot deadwait
  in own code; their PE32 identical stock.
- TZDXE CENSUS (11934 insns, 133 backedges): 46
  cmp-imm, 22 cmp-reg, 3 test-and, 2 subs-counter;
  56 plain-b joins - ZERO conditional without
  counter. SDCCDXE CENSUS (21582 insns, 269
  backedges): 101 cmp-imm, 35 cmp-reg, 16
  test-and, 16 subs-counter; 94 plain-b joins -
  ZERO conditional without counter. UFSDXE CENSUS
  (22933 insns, 276 backedges): 91 cmp-imm, 32
  cmp-reg, 3 test-and, 21 subs-counter; 115
  plain-b joins - ZERO conditional without
  counter. Pre-Display entries TzDxe (22/23+30),
  SdccDxe (27), UFSDxe (28) stock/cand9 cannot
  deadwait in own code; PE32 identical stock,
  UFS device-proven in SimpleFb boots.
- ADCDXE CENSUS (6804 insns, 68 backedges): 22
  cmp-imm, 15 cmp-reg, 3 subs-counter, 1 test-and;
  25 plain-b joins - ZERO conditional without
  counter. BUTTONSDXE CENSUS (6272 insns, 53
  backedges): 18 cmp-imm, 11 cmp-reg, 1
  subs-counter, 1 test-and; 17 plain-b joins -
  ZERO conditional without counter (held-key
  boot-manager poll lives in BdsDxe MenuApp,
  not ButtonsDxe entry; documented residual).
  TSENSDXE CENSUS (4329 insns, 36 backedges): 13
  cmp-imm, 7 cmp-reg, 1 test-and; 15 plain-b
  joins - ZERO conditional without counter.
  GPIDXE CENSUS (11649 insns, 120 backedges): 39
  cmp-imm, 16 cmp-reg, 2 subs-counter, 3 test-and;
  56 plain-b joins - ZERO conditional without
  counter. Sole apriori-order inversion driver
  (stock idx63 after Display vs cand9 idx46)
  cannot deadwait in own code at either slot;
  PE32 identical stock all four.
- USBPWRCTRLDXE CENSUS (5494 insns, 55
  backedges): 20 cmp-imm, 4 cmp-reg, 1
  subs-counter, 1 test-and; 25 plain-b joins -
  ZERO conditional without counter.
  QCOMCHARGERDXE CENSUS (4814 insns, 46
  backedges): 17 cmp-imm, 6 cmp-reg, 1
  subs-counter, 1 test-and; 17 plain-b joins -
  ZERO conditional without counter.
  CHARGEREXDXE CENSUS (5204 insns, 50
  backedges): 17 cmp-imm, 3 cmp-reg, 3 test-and,
  1 subs-counter; 21 plain-b joins - ZERO
  conditional without counter. VIB CENSUS
  (4343 insns, 37 backedges): 14 cmp-imm, 3
  cmp-reg, 1 test-and; 19 plain-b joins - ZERO
  conditional without counter. Pre-Display
  power/charger entries (stock 51/52/53,
  cand9 49/50/51) plus ours-only apriori Vib
  (45, device-proven slot) cannot deadwait in
  own code; PE32 identical stock where present.
- USBFNDWC3DXE CENSUS (23941 insns, 269
  backedges): 80 cmp-imm, 47 cmp-reg, 10
  test-and, 11 subs-counter; 115 plain-b joins -
  ZERO conditional without counter. USBCONFIGDXE
  CENSUS (12374 insns, 91 backedges): 31 cmp-imm,
  7 cmp-reg, 2 test-and, 1 subs-counter; 47
  plain-b joins - ZERO conditional without
  counter. USBMSDDXE CENSUS (9779 insns, 73
  backedges): 25 cmp-imm, 5 cmp-reg, 2 test-and,
  1 subs-counter; 34 plain-b joins - ZERO
  conditional without counter. USBDEVICEDXE
  CENSUS (9227 insns, 99 backedges): 34 cmp-imm,
  18 cmp-reg, 5 test-and, 1 subs-counter; 33
  plain-b joins - ZERO conditional without
  counter. Last four named pre-Display Binaries
  drivers (stock UsbfnDwc3 54 / UsbConfig 55;
  ours-only apriori UsbMsd 56 / UsbDevice 57 at
  device-proven identical slots) cannot deadwait
  in own code. With cycles 74-77, every named
  pre-Display Binaries apriori driver now has a
  clean whole-file backedge census.
- LIMITSDXE CENSUS (8304 insns, 75 backedges): 27
  cmp-imm, 12 cmp-reg, 2 subs-counter, 1 test-and;
  29 plain-b joins - ZERO conditional without
  counter. DDRINFODXE CENSUS (6796 insns, 60
  backedges): 20 cmp-imm, 11 cmp-reg, 1
  subs-counter, 2 test-and; 24 plain-b joins -
  ZERO conditional without counter. Both ours-only
  apriori at device-proven slots (Limits 62,
  DDRInfo 66 in SimpleFb FDs and cand9).
  PILDXE CENSUS (20789 insns, 250 backedges): 75
  cmp-imm, 43 cmp-reg, 35 subs-counter, 4
  test-and; 2 probe suspects resolved false
  positives: 0xd088 preceded by subs w4,w1,w7
  (register counter, probe counted only imm
  form), 0xd3a8 preceded by cmn w3,#1 (probe
  missed cmn) in inflate loop advancing input
  [x14],#1. CIPHERDXE CENSUS (9417 insns, 130
  backedges): 47 cmp-imm, 22 cmp-reg, 7
  subs-counter, 3 test-and; 4 probe suspects all
  AES block loops with subs w1,#1 @0x5b50 /
  subs x2,#0x10 @0x5e68,0x5ee4 / subs x2,#0x30
  @0x5fcc just outside 14-insn window. No
  counterless poll in any of the four; PIL/Cipher
  off DisplayDxe entry tree regardless.
- HASHDXE CENSUS (10984 insns, 110 backedges): 44
  cmp-imm, 27 cmp-reg, 5 subs-counter, 3 test-and;
  27 plain-b joins - ZERO conditional without
  counter. RNGDXE CENSUS (4536 insns, 37
  backedges): 14 cmp-imm, 4 cmp-reg, 1
  subs-counter, 2 test-and; 14 plain-b joins -
  ZERO conditional without counter. SCMDXE
  CENSUS (8767 insns, 107 backedges): 52 cmp-imm,
  14 cmp-reg, 1 subs-counter, 1 test-and; 35
  plain-b joins - ZERO conditional without
  counter (probe regex extended with cmn this
  cycle). All three off DisplayDxe entry tree.
  With cycles 49-79, all 42 Binaries .efi files
  (41 driver dirs + ScmDxe.efi in TzDxe dir) now
  carry clean whole-file backedge censuses: no
  counterless poll loop exists in any stock
  Binaries driver we ship. Remaining
  host-unprovable suspects unchanged: runtime
  double-init of MDP hardware (XBL phase +
  ours), CPR fuse match (closed by identical
  XBL SMEM473 writer, cycle 8b837eb1), panel
  lcd_id selection at runtime.
- POST-DISPLAY APRIORI DIFF stock vs cand9
  (measured): stock idx63-72 = GpiDxe 569EA0DE,
  GpioExp C709A5A6, dead 88ABF42E (no module file,
  known), HashDxe 3ADF8DDA, CipherDxe 5F0937CD,
  RngDxe B0D3689E, SimpleTextInOutSerial 857A8741,
  ConPlatformDxe 51CCF399, ConSplitterDxe
  408EDCEC, GraphicsConsoleDxe CCCB0C28. Cand9
  idx62-70 = LimitsDxe F09AD92E, HashDxe same,
  CipherDxe same, RngDxe same, DDRInfoDxe
  7DB0793A, SimpleTextInOutSerial 6696936D (EDK2
  variant GUID), ConPlatformDxe same,
  ConSplitterDxe same, GraphicsConsoleDxe same.
  Cand9 apriori GUIDs with no module file: NONE.
  Console tail (ConPlatform/ConSplitter/
  GraphicsConsole) GUID-identical and same
  relative order both FVs. Absent cand9:
  GpioExp (SamsungDxe stock-only; none of
  DisplayDxe's 8 located protocol slots is its
  protocol per slot sweep cycle 19e9dcda, and
  SimpleFb-proven FDs boot without it) and dead
  88ABF42E (nothing to add). Post-Display
  sequence carries no unaccounted entry that
  could hang before BDS/HakiShim.
- DISPLAYDXE VARIABLE PATH traced (llvm-objdump
  full disasm): FUN_b12c GetVariable wrapper =
  null checks, ONE synchronous call via
  [gBS+0x48], status vs 0 / EFI_NOT_FOUND
  (0x8000<<48|14) -> return status; other errors
  print + return same status. FUN_b1e0
  SetVariable wrapper identical shape: ONE call
  via [gBS+0x58], cbz success return, error
  print + return. MDP callback FUN_f978: calls
  FUN_b12c once @0xf9c0; ANY nonzero status
  (incl NOT_FOUND from absent DisplayPanel-
  Configuration variable) -> print @0xf9dc only,
  falls through to string build @0xf9e0. Loops
  bounded: inner cmp x26,#3 @0xfa54, outer
  cmp x19,#2 @0xfa8c. SetVariable @0xfac4
  nonzero -> print @0xfae0 only, canary check,
  return. Callback invocation sites 0x73bc /
  0x73d8 in FUN_74ac tail: cbz null slot ->
  return status; blr; nonzero -> print ->
  epilogue return. No retry, no loop at either
  site. Generic-vs-Qcom VariableDxe store
  difference in cand9 therefore cannot hang
  DisplayDxe entry; worst case is a print.
- AFTERCONSOLE / BOOT-GRAPHICS PATH audited in
  full source: BootManager.c (245 lines, read
  whole), DeviceBootManagerLib.c (307, whole),
  BootGraphicsLib.c (231, whole),
  BootGraphicsProvider.c (38, whole).
  PlatformBootManagerAfterConsole: PostGopSetup
  (HandleProtocol ConsoleOutHandle GOP; on
  EFI_UNSUPPORTED LocateProtocol + install onto
  ConsoleOutHandle; other errors return NULL),
  DisplayBootGraphic(BG_SYSTEM_LOGO),
  RegisterKeyCallback, DeviceBootManager-
  AfterConsole (returns NULL). No wait loop, no
  key read; EnterBootManager flag checked once
  in PriorityBoot (documented held-VolUp
  MenuApp residual only). DisplayBootGraphic:
  EnableCursor, optional VideoFill SKIPPED on
  first call (PcdPostBackgroundColoringSkipCount
  default 1, MsGraphicsPkg.dec:185, decremented
  to 0), DisplayDeviceState, GetBootGraphic
  (static table scan + GetSectionFromAnyFv),
  TranslateBmpToGopBlt (BmpSupportLib loops
  bounded by BMP PixelHeight/PixelWidth,
  BmpSupportLib.c:344,568), one BufferToVideo
  Blt bounded by logo Width*Height, BootLogo2
  SetBootLogo only if protocol located (GUID
  bytes: cand9 FV 4 hits vs stock 0 - generic
  LogoDxe pair ours-only, worst case bounded
  copy). ColorBarDisplayDeviceStateLib loop:
  while over static mSupportedNotifications,
  pointer incremented every iteration, exits at
  DEVICE_STATE_MAX. DeviceBootManagerBefore-
  Console loops bounded by BootOrder size /
  first-free Boot#### scan. No GOP-dependent
  unbounded wait exists in BDS platform hooks;
  same BootManagerLib ran in device-proven
  SimpleFb boots.
- DISPLAYDXE GOP BLT traced (llvm-objdump): GOP
  protocol struct in file image @0x3e2b8 =
  {QueryMode 0x1c80, SetMode 0x1d64, Blt 0x2298,
  Mode 0x44c88} (VA==fileoff; installed via
  InstallMultiple arg build @0x1918-0x1934,
  x4 = GUID@0x3e2a0+0x18). Blt @0x2298: BltOp
  cmp #3 -> invalid-parameter return via jump
  table @0x2a6a0; every case bounds-checks
  DestX+Width / DestY+Height against panel
  HRes [x9+0x38] / VRes [x9+0x3c] and returns
  error before touching FB. Copy loops bounded
  by caller args: inner cmp Width b.lo, outer
  cmp Height b.lo (VideoFill case 0x2394-0x23b8);
  row loop @0x2600 w25 increments #1 vs Height
  x20, per-row FUN_b128 memcpy wrapper;
  pixel-pack loop @0x2584 x10 increments #1 vs
  x12=ubfx(Delta,3,32). No counterless loop in
  Blt; BootGraphicsLib/GraphicsConsole callers
  pass logo dims (<=40% screen enforced
  BootGraphicsLib.c:167) or text rects. Blt
  cannot deadwait at any legal call site.
- QUERYMODE FUN_1c80 traced (llvm-objdump):
  straight-line, ZERO backedges. Null This/
  SizeOfInfo/Info -> EFI_INVALID_PARAMETER
  (preset 0x8000000000000002). Display helper
  FUN_1d30 loop cmp w0,#2 b.ls (<=3 iters,
  first-populated-slot finder). ModeIndex >=
  mode count [ctx+0x178] -> invalid param.
  Alloc 36B via FUN_360c, null -> error return;
  memcpy 36B mode info via FUN_b128; stores
  SizeOfInfo=36 + Info ptr. No loop over
  hardware, no wait. GraphicsConsole/
  ConSplitter QueryMode scans over MaxMode=1
  (cycle 78b5a84a) therefore cost 1 bounded
  call each.
- SETMODE FUN_1d64 wrapper traced (llvm-objdump):
  fail-fast validation, no retry: null This ->
  error @0x1da0; ModeNumber==0 -> current-mode
  path @0x1dac; cache-lock FUN_3328 nonzero ->
  error @0x1dc0; state [ctx]==1 && [ctx+0x30]==0
  -> error return (tbnz @0x1dec); refcount
  [ctx+0x1e8] cmp #1 b.hi -> error. FB backing
  alloc memset sizes from mode HRes*VRes*4
  ([x22+0x5c] ldp @0x1e50). Only two backedges
  in body: display loop cmp x21,#2 b.ne @0x1ef0
  (<=2 displays) and pipe loop cmp x22,#3 b.ne
  @0x1ff8 (<=3). MDPSetMode FUN_7160 callees
  audited cycles 1-33 (bounded 2/3/10). GOP
  SetMode(0) from GraphicsConsole/ConSplitter/
  loader therefore executes bounded work then
  returns success or error - cannot deadwait.
- FULL HOST SUITE RE-RUN #5 (after cycles 70-86):
  65 ok / 0 fail verbatim (64 *_audit_test.py incl.
  stock_fv_audit_test.py plus
  display_candidate_diff_test.py and
  cand78_fd_diff_test.py). Cand9 sha256 unchanged
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84d
  dc2954161b95b399. No tree changes this cycle
  except verification.md.
- DISPLAY DEVICEPATH / CONOUT VAR PATH measured:
  Silicium BootManager writes ConOut/ErrOut vars
  with DisplayDevicePath = Vendor DP wrapping
  EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID
  (BootDevices.h:64-84). DisplayDxe.efi GUID
  hits for GOP GUID = 4, static Vendor(GOP) DP
  byte pattern (04 03 14 00 + GUID) = 0 hits;
  entry installs DevicePath protocol (GUID
  @0x3e130) with runtime-built node on stack
  (x3 = x29-0x48 @0x18b4; node content not
  fully decoded this cycle). SAME static
  pattern count in device-proven SimpleFb FD
  (boot-dyldenv.img): 0 hits, GOP GUID 11 hits
  (cand9 FV: 0 / 13). So absence of static
  pattern is not a DisplayDxe deviation from
  the proven configuration. Operative binding
  mechanism is protocol-driven: ConSplitter
  Supported opens GOP BY_DRIVER, TextOutAdd
  pairs each TextOut with its GraphicsOutput
  per handle (ConSplitter.c:3050-3100), loops
  bounded by CurrentNumberOfConsoles; BdsDxe
  ConnectAll binds GraphicsConsole by protocol
  regardless of ConOut var path match. Worst
  case if runtime nodes differ: ConOut var
  preseed misses but ConnectAll aggregation
  still installs GOP TextOut into splitter.
  Runtime node bytes remain device-only
  observable; mechanism class identical to
  proven SimpleFb boots.
- LOADER GOP LOCATE ORDER measured in source
  (hakios loader.c:93-111, read this cycle):
  BS->locate_protocol(GOP GUID) returns FIRST
  GOP handle in DB order; fail/null mode/null
  info/fb_base==0 -> GOP=NULL, loader continues
  headless (no hang). DisplayDxe creates its GOP
  handle at DXE apriori entry (idx61 cand9)
  via InstallMultipleProtocolInterfaces on a
  fresh handle; ConSplitter's PixelBltOnly devnull
  GOP (800x600, FrameBufferBase=0,
  ConSplitter.c:784-812) is created only when
  ConSplitter binds at BDS connect time, i.e.
  later in handle order. Same ordering held in
  device-proven SimpleFb boots (SimpleFbDxe GOP
  handle at apriori too), where loader picked
  the real framebuffer. LOADER_START flush
  (loader.c:84) precedes console_banner and
  the GOP locate, LOADER_ALIVE flush @119-120
  follows it: any cand9 boot reaching the
  loader leaves staged-log evidence regardless
  of screen visibility. If LocateProtocol ever
  returned the ConSplitter GOP first, fb_base==0
  fallback makes loader headless-but-alive, not
  hung - distinguishable on next log pull.
- DEPEX GOP/DISPLAYUTILS CONSUMER SCAN (own
  probe, BEFORE/AFTER/PUSH GUID-bearing opcodes
  0/1/2 parsed): modules whose DEPEX section
  pushes GOP GUID 9042a9de or DisplayUtils GUID
  C0DD69AC = ZERO in cand9 FV and ZERO in
  device-proven SimpleFb FD (boot-dyldenv.img),
  measured same parser both. No driver becomes
  newly dispatchable when DisplayDxe installs
  GOP/DisplayUtils; DXE dispatch set differs
  from proven FD only by DisplayDxe (apriori)
  and CPRDxe (DEPEX DAL, stock-faithful since
  cand9) themselves. Deferred-image dispatch
  in BeforeConsole (identical BdsDxe binary,
  89/90 PE32 identity cycle b5f0412c) therefore
  faces the same module set as proven boots.
- GRAPHICSCONSOLE START/SETMODE/OUTPUTSTRING audit closed
  (GraphicsConsole.c read whole this cycle, Mu_Basecore):
  GraphicsConsoleControllerDriverStart (:367-596):
  OpenProtocol GOP BY_DRIVER fail -> Error cleanup
  return (no retry). Resolution pick: PcdVideo
  800x600 default (d3ec48ec) -> CheckModeSupported
  (:697+) loops ModeNumber < MaxMode (=1 on A71,
  78b5a84a) calling QueryMode (straight-line,
  9dc9f547); fail -> retry 800x600 once -> fail ->
  current Mode->Info copy (ModeNumber=Mode->Mode);
  one GOP SetMode(ModeNumber) if mismatch/error,
  fail -> Error return. No loop beyond MaxMode.
  InitializeGraphicsConsoleTextMode (:212-350):
  MaxColumns=HRes/8, MaxRows=VRes/19 (1080x2400 ->
  135x126); dedup loops Index<Count (5 static
  modes) x ValidIndex<ValidCount, both finite;
  full-screen mode appended at Count-1. PreferMode
  scan Index<MaxMode (:535) finite, break optional.
  ConOutSetMode (:1201-1336): ModeNumber>=MaxMode
  -> EFI_UNSUPPORTED instant; same-mode ->
  ClearScreen once; else one LineBuffer alloc
  (null -> EFI_OUT_OF_RESOURCES return), one GOP
  SetMode(GopModeNumber) if mismatch else one
  Blt VideoFill (skipped first time via mClearScreen
  MU_CHANGE, :1296) - Blt bounds-checked (45be4c03).
  OutputString (:905): while(*WString) with
  WString++ / WString+=Count every branch incl
  WIDE/NARROW attribute cases (:981-989); inner
  glyph loop bounded by MaxColumn; scroll Blt
  args = Width/Height from ModeData row constants.
  Zero counterless waits in Start/SetMode/
  OutputString path. Same GraphicsConsoleDxe
  binary in device-proven SimpleFb FD (89/90 PE32
  identity, b5f0412c).
- GRAPHICSCONSOLE TESTSTRING LATENT BUG found,
  ELIMINATED as cand9 cause: ConOutTestString
  (:1101-1127) `continue` on WIDE_CHAR 0xFFF1 /
  NARROW_CHAR 0xFFF0 (:1106) skips Count++ ->
  infinite loop IF called with such a char.
  Reachability measured: only caller in searched
  Mu/Silicium tree outside console drivers is
  NONE; ConSplitterTextOutTestString
  (ConSplitter.c:4523) is sole forwarder, loops
  Index<CurrentNumberOfConsoles; internal
  SpaceStr={NARROW_CHAR,' ',0} (:96) goes to
  OutputString (WString++ correct), never
  TestString. Direct-boot path (timeout=0,
  HakiShim first) reaches loader without any
  TestString call found; identical binary booted
  device-proven in SimpleFb FDs. Stock Mu driver
  left unchanged per stock-only rule; fix only
  if a caller ever appears (BdsDxe menu path,
  out of direct-boot scope).
- Cand9 sha256 re-measured unchanged:
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84dc2954161b95b399.
  No tree changes this cycle except verification.md.
- GRAPHICSCONSOLE GLYPH/CURSOR tail closed:
  DrawUnicodeWeightAtCursorN (:1604-1683) = allocs
  fail-soft + ONE HiiFont->StringToImage call,
  Count <= MaxColumn from OutputString glyph loop.
  FlushCursor (:1699+): CursorVisible false ->
  instant return; else loops PosY<EFI_GLYPH_HEIGHT
  (19) x PosX<EFI_GLYPH_WIDTH (8) fixed, two Blt
  calls with fixed 8x19 rects - Blt bounds-checked
  per 45be4c03. HiiDatabaseDxe Font.c
  HiiStringToImage loops measured: while(*StringPtr)
  / Index<StrLength / RowIndex<MaxRowNum /
  LineWidth+BltX<Image->Width - all string/image
  bounded, no counterless wait. Same HiiDatabase
  binary in device-proven SimpleFb FD. Console
  text path Start->SetMode->OutputString->Glyph->
  Blt now fully bounded host-side.
- TERMINALDXE console loops closed (read this cycle):
  TerminalConOutOutputString for(*WString; WString++)
  increments in for-step so WIDE/NARROW continue
  (:219-226) safe - contrast GraphicsConsole
  TestString bug df3e59ab. AnsiTestString same
  for-step shape (Ansi.c:61) safe. UnicodeToPcAnsi
  table scan terminates at Unicode==0 sentinel
  (:915). AnsiRawDataToUnicode while(!RawEmpty &&
  !UnicodeFull) (Ansi.c:31): each iteration pops
  one raw FIFO byte (progress per iteration),
  input-path only (SimpleTextInOutSerial in
  DXE.inc:16), fires on terminal input events,
  not in pre-loader display output path; same
  binary device-proven in SimpleFb FDs. Zero
  new cause in Terminal path.
- CONSPLITTER loops closed (ConSplitter.c while census
  this cycle): all TextOut mode/map whiles bounded
  Index/Mode < MaxMode or CurrentMaxMode (:2233,
  :2308, :2378, :2447, :2602); nested same-device
  scans bounded ConOutNumOfConsoles x
  StdErrNumOfConsoles (:2545-2547); grow loops
  (:3033) exit on GrowBuffer error return, count
  strictly grows per iter; remove scan Index>=0
  counting down (:3152); count-down Index-- != 0
  (:3870). while(TRUE) in TextInPrivateReadKeyStroke
  (:3350): DequeueKey removes one queued key per
  iteration, breaks on EFI_ERROR (empty) - finite
  queue, returns EFI_NOT_READY after bounded
  per-console ReadKeyStroke scan Index<
  CurrentNumberOfConsoles. Input-path only, same
  binary proven in SimpleFb FDs. Zero new cause.
- GRAPHICSOUTPUTDXE absent all chains: file GUID
  20830080-CC28-4169-9836-7F42B8D0C8C9 byte count =
  0 in cand9 FD, 0 in stock xbl-fvmain.bin, 0 in
  proven SimpleFb boot-dyldenv.img (measured this
  cycle). Not in a71Pkg DXE.inc/APRIORI.inc.
  ConSplitter PixelBltOnly devnull GOP is its own
  internal creation (784-812, prior cycles), not
  this driver. Eliminated.
- SERIAL console loops closed: SimpleTextInOut.c
  OutputString/TestString for(*String; String++)
  progress loops (:532/:584); UnicodeToAscii
  while(*Source) advances Source every iter
  (:461, surrogate extra ++). SerialDxe SerialRead
  (SerialIo.c:492-510): inner poll TimeOut<Timeout
  (default 1000000us template :187) +=10 per
  gBS->Stall(10), breaks to EFI_TIMEOUT; outer
  Count<BufferSize increments per byte. SerialWrite
  single SerialPortWrite call, no poll loop.
  PL011/Uart lib not in DXE.inc (only
  SimpleTextInOutSerial.inf at DXE.inc:16); serial
  path identical binary class to proven FDs.
  Zero new cause.
- HII DATABASE Font.c loop census (3023 lines read
  via grep census + spot reads this cycle): glyph
  list walks Link!=head (:119/:1224), package walks
  bounded NumberOfNarrow/WideGlyphs (:213/:237),
  cell blits Ypos<Height x Xpos<Width (:324) and
  RowHeight/RowWidth-bounded (:415-439). Font-block
  walk while(*BlockPtr!=GIBT_END) (:709): every case
  advances BlockPtr by sizeof(block)/EXT lengths;
  DUPLICATE match resets to GlyphBlock (:745) by
  design (seek CharValue-th glyph; CharCurrent
  recounts) - terminates at END or match return on
  well-formed package; package bytes static in FD,
  identical proven-FD class. String loops all
  advance StringPtr/StringIn per iter (:1830,
  :1855 bounded StrLength, :1930 bounded MaxRowNum,
  :1954 bounded Image->Width, :2974 StringIn++).
  Index runs StartIndex..EndIndex forward/reverse
  finite (:2044/:2152/:2216). Zero counterless
  poll. Same HiiDatabase binary in proven FD.
- PRINTLIB format walk closed (BasePrintLib
  PrintLibInternal.c census this cycle): value
  loops Index<Length/Count (:112/:283/:490),
  do-while(Value!=0) digit emit (:152) strictly
  divides, while(Index<Count) (:1227). Format
  for(Done=FALSE;!Done;) (:704): Format+=BytesPer
  Char every iteration before switch; digit inner
  loop Format+= per digit (:758); NUL falls through
  to default Done=TRUE - terminates <= format
  length. PrintDxe instantiates same lib for
  ConOut Print; binary class identical in proven
  FDs. Zero new cause.
- GOP GUID REFERENCE CENSUS (new harness
  gop_ref_audit_test.py verdict ok): per-file GOP
  GUID 9042A9DE byte counts in cand9 FV - only 9
  modules reference it: ConPlatformDxe(1),
  ConSplitterDxe(1), GraphicsConsoleDxe(1),
  DisplayDxe(4, producer), BdsDxe(2),
  BootManagerMenuApp(1,type9 app),
  MsBootPolicy(1,type9), ufpdevicefw(1,type9),
  MassStorage(1,type9). Type9 apps run only via
  BootManager menu/boot order, not DXE dispatch,
  not in direct-boot path. BdsDxe source has no
  GOP LocateProtocol (BdsEntry.c only
  VariablePolicy locate :814); its GUID bytes
  ride linked BootManager/BootGraphics libs -
  path bounded per 836e98c7. DisplayUtils GUID
  C0DD69AC refs: DisplayDxe only (1), zero
  consumers anywhere (matches 81a5be58 dead
  SetProperty path). No unknown GOP consumer
  can newly bind/hang on DisplayDxe install.
  Suite now 66 harnesses.
- CONPLATFORMDXE loops closed (ConPlatform.c census
  this cycle): IsGopSibling DP walks advance
  NextDevicePathNode (node Length) to EndType
  (:734/:747); USB shortform walk same (:1002);
  TableSize/sizeof(UINT16) bounded scan (:954);
  multi-instance search while(DevicePathInst!=NULL)
  (:1111) advances via GetNextDevicePathInstance
  (&DevicePath) each iter + FreePool. Zero-length
  node infinite-walk requires malformed DP bytes;
  DisplayDxe DP node built by identical stock
  binary in both chains (stock chain completes
  with ConPlatformDxe 51CCF399 present, proven by
  last_kmsg boots), Length field code-deterministic
  (Vendor node 20B class). Same ConPlatform binary
  in proven SimpleFb FD. Zero new cause.
- FULL HOST SUITE RE-RUN #6 (after console-area
  cycles df3e59ab..42a7f4b3): 66 ok / 0 fail
  verbatim (65 *_audit_test.py incl.
  stock_fv_audit_test.py + gop_ref_audit_test.py
  plus display_candidate_diff_test.py and
  cand78_fd_diff_test.py). Cand9 sha256 unchanged
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84d
  dc2954161b95b399. Console stack now source-
  closed: GraphicsConsole Start/SetMode/Output/
  Glyph/Cursor, Terminal, ConSplitter, ConPlatform,
  Serial, PrintLib, HiiDatabase Font - all bounded
  or progress-guaranteed; sole counterless loop
  found (GraphicsConsole TestString WIDE continue)
  has no direct-boot caller and identical binary
  in proven FDs. Display hang host-side space:
  entry/MDP/PLL/delay/panel/SetMode/Blt/QueryMode,
  all 42 Binaries + generic console drivers,
  dispatch/DEPEX/apriori/publishers, DTB handoff,
  variables, boot-graphics, memory map, stack,
  watchdog - all eliminated host-side. Remaining
  unknown is runtime-only (stock DisplayDxe second
  init on live MDP after XBL-phase init, recorded
  8b837eb1) - not host-provable, no guess fix.
  Cand9 stays verified-not-flashed pending user go.
- ABL FV vs XBL FV measured (abl-fvmain.bin walk,
  this cycle): abl FVMAIN = 3 type9 apps ONLY
  (Odin ABA3B456 2207788B, LinuxLoader F536D559
  2854968B, QuestSOD 1F6EE9C8 41012B) - NO DxeCore,
  NO drivers, NO DisplayDxe file GUID (count 0).
  XBL FVMAIN = 104 files incl DxeCore type5,
  DisplayDxe type7, QcomBds. Stock chain = ONE DXE
  session in XBL: DisplayDxe inits MDP/DSI once,
  installs GOP; LinuxLoader/Odin apps run in same
  session on that GOP (GOP GUID hits in abl-fvmain
  = 4, DisplayDxe GUID hits = 0).
- Our chain: XBL session DisplayDxe#1 runs, then
  LinuxLoader jumps to BootShim in boot.img; our FD
  starts a FRESH SEC/PEI/DXE session; DisplayDxe#2
  re-inits live MDP/DSI/PLL hardware already
  programmed by #1, clocks never gated in between
  (LinuxLoader jump identical stock-vs-ours: same
  abl binary reads boot.img kernel entry both).
  SimpleFb#2 (proven FD) never reprograms MDP -
  writes FB memory only - so proven boots do NOT
  cover second-init MDP programming.
- Host-side status of double-init: every DisplayDxe
  hardware poll on #2 path is counter-bounded
  (PLL 150x3 variants, GDSC 250, delays via Stall/
  cntpct) and fail-soft (cycles 1-33 + depth4) -
  worst host-provable outcome = error returns,
  GOP absent/degraded, NOT deadwait. A hang or
  black-only outcome therefore requires runtime
  hardware-state interaction with #1 programming
  (PLL already locked, MDP rev reads, splash FB
  hand-off) - not host-provable from binaries we
  ship. No stock-faithful host fix exists: XBL
  init cannot be skipped (xbl.elf stock), patching
  DisplayDxe PE32 violates stock-PE32 rule and
  would be guesswork. Recorded runtime-only
  residual; cand9 differs from cand7/8 only by CPR
  apriori removal, so cand9 boot result on explicit
  user go remains the decisive experiment - host
  cannot substitute for it. Probe deleted after
  record; abl-fvmain.bin evidence kept on disk.
- DISPLAYDXE SPLASH print sites traced (llvm-objdump
  this cycle, adrp+add refs to 0x2c86b enabled /
  0x2c84b disabled): site1 @0x7ab0 in FUN@0x79a8
  (MDPExitBoot profile): display loop cmp x19,#3
  b.ne bounded <=3, per-display calls 0x77e8/0x6ba4
  fail-soft print+continue, then cbz x24 selects
  enabled/disabled string -> print thunk 0xaec8 ->
  fallthrough epilogue. No RenderSplashScreen call
  on this path; splash DT strings belong to dead
  SetProperty path (81a5be58). Site2 @0x16e28:
  print + return 5 epilogue. FUN@0x79a8 runs at
  ExitBootServices (loader->kernel hand-off), i.e.
  AFTER LOADER_START/ALIVE markers - cannot be
  pre-loader hang cause in any candidate. MDPLib
  splash state = per-display flag bit0 csel logic
  @0x7a00, no wait. Zero new cause. Disasm scratch
  deleted after record.
- CAND9 COMPONENT INVENTORY re-measured this cycle:
  boot-displaydxe9.img sha256 =
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84dc
  2954161b95b399 (8654848B); SILICIUM_UEFI.fd
  a2fec53de853737cfa4c6dc0b907d979cbdd0c654e30faec05
  bc54ba075db116 (3145728B); a71-5.payload 0f17af04
  9ada517541c413eaca999b1556c33655dfc8f0d41c2b70cb601
  a8c59; stock DTB a71-stock-dtb.dtb 451e5946f841fab9
  ad8b65b16e328e03560c64001c4d5600bcac3d016a023c14
  (388050B); BootShim.bin 3346506092b16984854fcb17d7
  4b91ce76384a5507597e07ae0cef2803ce4bfd (464B).
  verify.py fd --fd cand9 FD verdict ok (rerun this
  cycle); verify.py bootimg --image cand9 --fd --
  dtb stock verdict ok (rerun this cycle, appended
  tree stock verbatim 451e5946). No rebuild, no
  tree change except verification.md.
- STOCK DTB splash regions measured (dtc decompile
  this cycle): cont_splash_region@9c000000 reg
  0x9C000000+0x1700000; disp_rdump_region@9c000000
  0x9C000000+0x1800000 (= FB MemoryMap region
  verbatim, a2a33e42); dfps_data_region named
  @9d700000 reg 0x9E300000+0x100000. Frame
  1080x2400x4=0x9E3600 fits all. No overlap with
  Payload 0xF0000000 / Kernel windows. DTB splash
  nodes feed stock kernel MDSS + dead DisplayDxe
  SetProperty path only (81a5be58); our XNU takes
  Apple DT from loader. Zero new cause.
- SIMPLEFB-vs-CAND9 FD DELTA harness new
  (simplefb_cand9_diff_test.py verdict ok):
  cand9-only modules == {DisplayDxe 4138022F,
  CPRDxe 1B52138D}; proven-simplefb-only ==
  {DCFD1E6D SimpleFbDxe}; common modules PE32
  normalized (COFF timestamp + RSDS GUID zeroed)
  identical except HakiShim 64478724. First run
  FAILed on PcdDxe 80CF7257 - investigated same
  cycle: .text/.data/.pdata/.reloc EQ, .rdata diff
  = exactly 8 bytes at file 0x5ef8 = RSDS PDB GUID
  first half; harness norm bug (zeroed RSDS+6
  instead of RSDS+4) - fixed, rerun verdict ok.
  Delta vs device-proven FD is exactly display
  driver swap + CPR de-apriori, nothing else.
  Suite now 67 harnesses.
- HAKISHIM PE32 cand9-vs-provenSimpleFb measured:
  both 54784B, .data EQ, .text 8227B diff (first
  @0x61), .rdata 3816B diff, .pdata 49B diff -
  source evolved between builds (57eaf34a fallback
  fix etc), re-audited clean 5603ab80; shim path
  used from boot.img is PayloadFromShim unchanged
  semantics. Expected delta, not a suspect.
- FULL APRIORI DIFF stock(73) vs cand9(71) re-run
  this cycle (UI names measured): stock-only 17 =
  FvSimpleFileSystem 907125C0, Qcom VariableDxe
  2B0ECDCE, QcomWDogDxe 040E1E61, ResetRuntimeDxe
  3AE17DB7, ASN1X509 C2F9A4F5, SecRSA 32C71E68,
  VerifiedBoot A25F5839, EmbeddedMonotonicCounter
  stock-GUID 37795BA0, FontDxe ED15FFD5, QcomBds
  5A50AA81, Ccic BFAB1BE9, Muic 7473E9BD, RidAdc
  2CC73155, Chg 3C7596FA, GpioExp C709A5A6, dead
  88ABF42E, SimpleTextInOutSerial stock-GUID
  857A8741 - all module-absent in cand9 FV, all
  replaced by generic EDK2 equivalents or proven
  unnecessary in SimpleFb boots (identical apriori
  set in proven FD per simplefb_cand9_diff_test).
  cand9-only 15 = PcdDxe idx1, VariableRuntimeDxe,
  ResetSystemRuntimeDxe, SecurityStubDxe (module
  in stock FV, depex-dispatched there), Monotonic
  Counter variant FCABE6A7, generic BdsDxe,
  Vib/UsbMsd/UsbDevice/Limits/DDRInfo (modules in
  stock FV, depex there), UsbBus/Kb/MassStorage,
  SimpleTextInOutSerial variant 6696936D. Every
  cand9 apriori GUID has a module in cand9 FV;
  zero dead entries ours (stock has 1 dead).
  No new delta vs prior records 68b638d1/83e5c885.
- FULL HOST SUITE RE-RUN #7 (after cycles
  8d3d2fbe..380e555b): 67 ok / 0 fail verbatim
  (66 *_audit_test.py incl stock_fv + gop_ref
  plus display_candidate_diff, cand78_fd_diff,
  simplefb_cand9_diff). Suite tmpdirs cleaned
  after run. Cand9 sha256 unchanged
  844ecf160eff9bcf5ef0b80736fe1188387c68fd42e87c84d
  dc2954161b95b399. Host-side display space now
  exhausted incl. abl/XBL session structure,
  console stack source census, GOP ref census,
  proven-FD delta harness, full apriori diff.
  Sole remaining unknown = runtime double-init
  interaction (8d3d2fbe). No further host-provable
  suspect known; further cycles only re-verify.
- LOADER CONSOLE path re-read fresh (console.c +
  loader.c:79-140 this cycle): LOADER_START seeded
  to log_buf + flush_log BEFORE console_banner/GOP
  locate - staged-log evidence guaranteed if loader
  reached. console_fullscreen loops m<=max_mode
  (ConOut splitter MaxMode from GraphicsConsole
  table <=3: 80x25/80x50/fullscreen), QueryMode
  fail -> continue, one SetMode(best) - audited
  bounded chain ConSplitter->GraphicsConsole->
  DisplayDxe SetMode. put_char: log append capped
  sizeof(log_buf)-1, one ConOut OutputString per
  char (GraphicsConsole per-call bounded). GOP
  locate after banner: fail/null/fb==0 -> GOP=NULL
  headless continue (87762b6d). No loader-side
  unbounded loop before LOADER_ALIVE flush.
- PL011 UART polls ELIMINATED by reachability:
  PL011UartLib.c has counterless polls (init
  TXFE wait :225, write TX_FULL wait :441) BUT
  library unbound in a71 build: a71.dsc:111
  SerialPortLib|SecLogSerialPortLib (SiliciumPkg
  .dsc.inc:162/165 FrameBuffer/Null fallbacks);
  zero PL011UartLib mappings in a71.dsc/.fdf/
  SiliciumPkg.dsc.inc (grep this cycle). Actual
  SerialPortWrite = SecLogSerialPortLib.c:74
  for(At<NumberOfBytes) RAM ring at 0xA1600000,
  magic-gated, index re-read per call, wrap to 0.
  DEBUG/SerialDxe output path in cand9 = SecLog
  only. PL011 code not linked into FD drivers
  via SerialPortLib class. Zero new cause.
- GRAPHICSCONSOLE ClearScreen re-read: one GOP
  Blt VideoFill full rect (bounds-checked
  45be4c03) + FlushCursor 8x19 bounded. Done.
- SERIALPORTLIB instance in cand9 FD PROVEN from\n  build tree (this cycle): Build FD sha256\n  a2fec53de853737cfa4c6dc0b907d979cbdd0c654e30f\n  aec05bc54ba075db116 == cand9 staging FD, so\n  Build/a71Pkg tree IS the cand9 build.\n  static_library_files.lst of GraphicsConsoleDxe,\n  ConSplitterDxe, BdsDxe each contain\n  SecLogSerialPortLib.lib; FrameBufferSerial-\n  PortLib has ZERO files under Build/a71Pkg.\n  Mechanism: a71.dsc:111 [LibraryClasses]\n  SecLogSerialPortLib comes AFTER !include\n  MooreaPkg.dsc.inc (:35) -> QcomPkg ->\n  SiliciumPkg DEBUG FrameBuffer mapping; later\n  DSC statement wins. DEBUG prints in cand9 go\n  to SecLog RAM ring 0xA1600000 (bounded for\n  loop), never PL011 polls, never FrameBuffer\n  SerialPortWrite (whole-FB cache flush per\n  call :266-285 would also be bounded, moot).\n  Prior PL011 elimination (a4fd66d7) stands,\n  now build-output-proven.\n- DISPLAYDXE DEVICEPATH static, well-formed\n  (entry disasm + file bytes this cycle;\n  CORRECTS 4fd64dd4 runtime-node reading):\n  InstallMultipleProtocolInterfaces @0x1934\n  (gBS+0x148) installs 5 protocols: (x1 GUID\n  @0x3e130 = DevicePath 09576E91, x2 =\n  static DP @0x3e2a0), (x3 = stack GOP GUID\n  copy buf x29-0x48, x4 = GOP iface @0x3e2b8),\n  (@0x3e0e0 7BFA4293, @0x3e2d8), (@0x3e0f0\n  F352021D, @0x3e300), (@0x3e100 DisplayUtils\n  C0DD69AC, @0x3fcc0), NULL. Static DP bytes:\n  01 04 14 00 | GOP GUID 9042A9DE (16B) |\n  7f ff 04 00 = HW_VENDOR_DP Type1 SubType4\n  Length 20 + End node. DP walks (ConOut var\n  reconnect, ConPlatform, ConnectDevicePath)\n  terminate by construction. x29-0x48 buf =\n  stack copy of GOP GUID (dwords from\n  0x2a650) + qword C0C0C0C0 pad, passed as\n  GUID pointer value only. Zero new cause;\n  DP suspect closed.\n- WATCHDOG arm points measured (grep this cycle):\n  zero SetWatchdogTimer calls in Silicium\n  BootManagerLib/DeviceBootManagerLib and in\n  BdsDxe sources. Only arms: UefiBootManagerLib\n  BmBoot.c:2185 / BmLoadOption.c:1555 /\n  BmMisc.c:601 set 5*60s immediately before\n  StartImage(boot option), cleared on return\n  (:2224/:1569). DXE dispatch + console connect\n  run unarmed; loader clears right after\n  LOADER_START flush. DisplayDxe entry waits\n  bounded (PLL <=150, GDSC <=250 polls) - no\n  watchdog expiry path pre-loader. Closed.\n- ROOT CAUSE FOUND (host-proven chain, this cycle):\n  DisplayDxe entry stores MaxMode=0xFFFFFFFF -\n  the ONLY store to Mode+0 (0x44c88) in the file\n  (ctx-alias probe v2, fixed stur regex): entry\n  @0x18e4 stur x20(-1),[x4,#-0x2c] where x4=\n  ctx+0x34. No other store to 0x44c88 exists;\n  SetMode FUN_1d64 stores Mode/Info/SizeOfInfo/\n  FBBase/FBSize but never MaxMode. QueryMode is\n  read-only. Consumers loop on MaxMode:\n  ConSplitter first-GOP path allocs\n  36*MaxMode bytes -> NULL -> OUT_OF_RESOURCES\n  fast return (ConSplitter.c:2714). Graphics-\n  Console Start with PCD res 0 (SiliciumPkg\n  .dsc.inc:108-109 [PcdsDynamicDefault]|0)\n  takes branch1: for ModeIndex<MaxMode(4B)\n  QueryMode, NO break on error (Graphics-\n  Console.c:432-447) -> ~4B iterations hang in\n  DXE dispatch before BDS/loader (black,\n  staged log unchanged). Stock works because\n  Qcom DSC presumably pins PCD res to panel\n  native: branch2 CheckModeSupported(1080x2400)\n  QueryMode(0) matches table {1080,2400} ->\n  SetMode(0) -> break iteration 0 (:713-743).\n- FIX (devices a71.dsc): added [PcdsDynamic-\n  Default] PcdVideoHorizontalResolution|1080,\n  Vertical|2400 after Moorea include (Silicium\n  0 overridden, same-type). Reinstall identical.\n  fdbuild.sh EXIT=0 (62s). Cand10 FD\n  7eff27443fcc495399c339bfbe6556e305de269d2688e\n  901da9ea5304e90750a; PcdDxe AutoGen.c token\n  values {1080U}/{2400U}; FV probe: cand10\n  PcdDxe sec0x19 (220B, cand9 212B) contains\n  1080/2400 pair exactly once, cand9 zero;\n  PcdDxe PE32 normalized identical cand9==cand10\n  (delta = PCD database section only).\n  boot-displaydxe10.img sha256\n  f57f838b31e2a8a1bbbab7e48d466f0fa29104d39a5e87\n  2f9f78db456baf8224 (8654848B, payload a71-5\n  unchanged + stock DTB): verify.py fd verdict\n  ok, verify.py bootimg verdict ok (rerun).\n  NOT flashed - explicit user go required.\n"}
- CORRECTION to 59265ae4 cand10 pin (host disasm this cycle):
  DisplayDxe internal mode entry layout (populate
  FUN_1ad4): +0x58=4096 stride field, +0x5c=width,
  +0x60=height, +0x64=PixelFormat 1, +0x68.. masks,
  +0x78=PixelsPerScanLine. SetMode FB-size ldp
  [x22+0x5c] and Blt bounds [ctx+0x38]/[ctx+0x3c]
  (=copy+4/+8) + PPL [ctx+0x54] all read the
  +0x5c/+0x60/+0x78 slots, proving the layout.
  BUT QueryMode (@0x1d00 add x1,+0x58) and the
  SetMode Info copy (@0x1f84 add x21,+0x58;
  @0x2010 memcpy 36B -> ctx+0x34) both copy from
  entry+0x58, so external consumers see the struct
  shifted by one dword: HRes=4096, VRes=width,
  PixelFormat=height. Embedded XML (PanelName
  AMB667UM06 @0x382b7): HorizontalActive 1080,
  VerticalActive 2400; rotation none (fmt global
  [0x2a5c8]=0, only ldr ref @0x1b60; table[0]
  4096x2160, 1080*2400 < 4096*2160). Therefore
  QueryMode(0) externally = {4096,1080,...}.
  Cand10 PCD pin {1080,2400} NEVER matches ->
  CheckModeSupported still loops ~4B -> cand10
  would hang identically. CAND10 SUPERSEDED,
  DO NOT FLASH.
- FIX v2 (devices a71.dsc): PcdVideoHorizontal-
  Resolution|4096, PcdVideoVerticalResolution|1080
  (driver-reported mode; match mode0 -> SetMode(0)
  -> break iteration 0; SetMode gates pass on
  zeroed ctx state/refcount). Reinstall identical.
  fdbuild.sh EXIT=0 (80s). Cand11 FD
  b64449551fac914e960e451048467ddc56a09f2c7067f6
  7de5e738876496ed7c; boot-displaydxe11.img
  sha256 a8d4b9272101da51aa3f64cbd417c03f5b648c4
  6373505b48c5eebc243239017 (8654848B, payload
  a71-5 + stock DTB): verify.py fd verdict ok,
  verify.py bootimg verdict ok. New permanent
  harness pcd_maxmode_audit_test.py verdict ok
  (DSC pin present; cand11 DB sec0x19 (4096,1080)
  x1, cand9/cand10 x0; cand10 (1080,2400) x1
  documented superseded; PcdDxe PE32 normalized
  identical cand9==cand11). Targeted harnesses
  ok: displaydxe/mkboot/stock_fv/simplefb_cand9/
  cand78_fd_diff/display_candidate_diff.
  FULL HOST SUITE #8: OK=68 FAIL=0 verbatim.
  NOT flashed - explicit user go for cand11 sha
  a8d4b927... required. Cand10 do-not-flash.
- CAND11 CONSUMER RE-READ under shifted external
  mode {4096,1080} (host, this cycle):
  PcdPostBackgroundColoringSkipCount actual = 0
  (SiliciumPkg.dsc.inc:105 [PcdsDynamicExDefault]
  overrides MsGraphicsPkg.dec default 1) -> first
  DisplayBootGraphic VideoFill NOT skipped; but
  full-rect fill Width=4096 rejected instantly by
  DisplayDxe Blt bounds [ctx+0x38]=1080 slot
  (single bounded Blt, error return). Either GOP
  (DisplayDxe or ConSplitter devnull) bounded.
  GraphicsConsole Start tail (:470-596) re-read:
  after CheckModeSupported break, ModeNumber==
  Mode->Mode==0 -> second SetMode unreachable
  (matters: DisplayDxe SetMode gate [ctx]==1 &&
  [ctx+0x30]==0 would fail a re-SetMode);
  InitializeGraphicsConsoleTextMode(4096,1080)
  -> 512x56 bounded. Loader GOP SCREEN fields
  (loader.c:97-100 width/height/ppl read shifted
  {4096,1080,0}) are read-only: grep shows zero
  FB writes in console.c, one cosmetic print;
  all loader output via ConOut. Cand11 build
  AutoGen confirms PcdVideoHorizontal {4096U} in
  PCD DB. Zero new hang mechanism; no code change.
- SETMODE GATE FUN_3328 semantics (host disasm
  this cycle; NOT a lock): lazy DAL-interface
  thunk. If global [0x44e88] null -> FUN_32e4
  (FUN_11b88() null -> error 0x8000..|6; else
  tail-call [obj+0x10](str@0x2a000+0xd90, 0,
  &global) = get-or-create interface), reload;
  still null -> return 0x8000..|6 fail-fast;
  else tail-call [obj+8](args). Straight-line,
  zero loops. Sibling FUN_338c slot+0x18 same
  shape (already called on entry path @0x1a40,
  fail-soft continue). SetMode FUN_3328 failure
  = instant error return, no spin; DAL inputs
  identical both chains (stock binary). If
  SetMode(0) nevertheless fails at runtime,
  CheckModeSupported would continue its loop -
  residual stays runtime-only, narrowed to
  MDP second-init.
- GRAPHICSCONSOLE glyph Blt errors (source
  re-read this cycle): OutputString scroll/
  blank-line Blt (:941/:957) returns ignored;
  DrawUnicodeWeightAtCursorN returns
  StringToImage status once, caller advances
  WString every iteration (recorded). Display-
  Dxe Blt rejects DestX beyond driver slot
  1080 once per glyph. No retry loop. Closed.
- SETMODE(0) EXIT ENUMERATION (host disasm this
  cycle, full 0x1d64-0x2098): only THREE error
  exits to epilogue 0x2060 - (1) This==NULL,
  (2) ModeIndex!=0, (3) FUN_3328 fail. State
  gate @0x1dec ([ctx]==1 && [ctx+0x30]==0) and
  refcount gate @0x1df8 (>1) branch to 0x2060
  with x0 still 0 = SUCCESS return, body
  skipped (terminates CheckModeSupported loop
  either way). Panel-callback failures
  (@0x1f80 w8=1) and per-display FUN_7160
  failures only set log code/recorded arrays;
  fall through @0x2000 memcpy+stores -> @0x205c
  x0=0 SUCCESS. Entry strb audit: only store
  @0x18f8 [x4,#0x184] = ctx+0x1b8; [ctx] byte
  stays BSS 0 -> state gate passes anyway.
  FUN_3328 chain: FUN_11b88 locates protocol
  GUID 92400C09-EC03-927C-2C34-40A9210009CB
  (FUN_4fac wrapper, returns [iface+0x18]);
  GUID byte census: exactly 1 hit in every
  Qcom Binaries driver in BOTH cand11 FV (32
  files) and stock FVMAIN (51 files) -
  publisher EnvDxe 90A49AFD (apriori early,
  present cand11). Gate (3) passes barring
  runtime. CONCLUSION: SetMode(0) SUCCESS is
  host-provable modulo bounded MDP hardware
  ops (rounds 1-33); cand11 GraphicsConsole
  loop terminates at iteration 0 by
  construction on every reachable path.
- CAND9->CAND11 SINGLE-VARIABLE PROOF (new
  permanent harness cand911_pcd_diff_test.py
  verdict ok, this cycle): FV file GUID sets
  identical; ALL common PE32 normalized
  identical (zero diff, 7 no-PE32 common);
  PcdDxe raw delta confined to sec0x19 PCD
  database (212B -> 220B) + sec0x10 PE32 build
  stamps (normalized identical; COFF ts + RSDS
  PDB GUID, nondeterminism 24d08772);
  sec0x13/sec0x15 byte-identical. First run
  FAIL on raw sec0x10 compare, harness fixed
  to normalized compare, rerun verdict ok.
  Cand11 display behaviour differs from cand9
  ONLY by PCD values {4096,1080} in PcdDxe DB
  by construction. Suite file count now 69
  (68 + cand911_pcd_diff_test.py).
- FULL HOST SUITE #9 (2026-12-10, after
  pcd_maxmode + cand911 harnesses added):
  OK=69 FAIL=0 verbatim (65 *_audit_test.py
  + display_candidate_diff + cand78_fd_diff
  + simplefb_cand9_diff + cand911_pcd_diff).
  Zero code changes since cand11 build
  (fa0c6756); docs-only commits since.
  Cand11 sha a8d4b927... unchanged, NOT
  flashed, awaiting explicit user go.
  SetMode(0) residual from automation text
  superseded by 4ccdb684 (host-provable
  success); sole remaining unknown =
  runtime MDP hardware behaviour on second
  init (bounded polls audited rounds 1-33).
- NEW BLOCKER found host-side (this cycle):
  cand11 would fault in kernel even after
  firmware loop fix. Loader SCREEN.stride =
  GOP PixelsPerScanLine*4; DisplayDxe external
  Info PPL slot = entry dword7 = mask0 (qwords
  @0x2a640 dwords {0xff0000,0xff00,0xff,0}
  re-measured) = 0. run.c filled boot_args
  video v_rowBytes=0, v_width=4096,
  v_height=1080. Kernel consumers traced:
  initialize_screen (video_console.c:2886)
  newMapSize=round_page(v_height*v_rowbytes)
  =0 (v_length never copied in PE_init_platform
  pe_init.c:464-475, stays 0); io_map size 0
  maps nothing (io_map.c:76,92-101); first
  vc glyph write faults. arm_vm_init.c:2282
  FB reserve also 0. Prior "SCREEN read-only"
  claim missed run.c ba->video (this cycle
  correction). ExitBootServices also checked:
  loader never calls it (declaration only
  efi.h:67, zero call sites loader.c/src) -
  DisplayDxe ExitBoot profile unreachable.
- FIX (hakios run.c): ba video block guarded
  SCREEN.base!=0 && SCREEN.stride!=0. Stride 0
  -> zeroed video block -> kernel serial
  fallback (video_console.c:2858-2864 no-video
  path; MiniIOMobileFramebuffer.c:818 graceful
  no-framebuffer). No invented geometry.
  Loader ConOut display unchanged. Loader
  rebuilt (A71 LOG_PARTITION flags, existing
  identity.h kept): 66b881cf..., 94720B,
  LOADER_START/ALIVE present, utf16 boot x2.
- CANDIDATE 12 boot-displaydxe12.img sha256
  8b1b536b532836a507ed891bbd1e7722b48d9cac2bfcd58d169232aba6d12425
  (8654848B = cand11 FD b6444955 unchanged +
  payload a71-6 d446fdde... only loader entry
  swapped vs a71-5, kernel/cmdline/identity/
  ramdisk byte-identical round-trip asserted +
  stock DTB): verify.py fd verdict ok,
  verify.py bootimg verdict ok, verify.py
  payload (explicit paths) verdict ok.
  Canonical hakios build/images/a71/a71.payload
  refreshed on disk to a71-6 (gitignored).
  pcd_maxmode_audit_test.py extended cand12
  pair-once check verdict ok. Targeted ok:
  displaydxe/mkboot/stock_fv/simplefb_cand9/
  cand78_fd_diff/display_candidate_diff/
  cand911_pcd_diff. CAND11 SUPERSEDED (kernel
  FB fault), DO NOT FLASH cand11. Cand12 NOT
  flashed - explicit user go for cand12 sha
  8b1b536b... required.
- COMMANDS.C SCREEN consumers under stride 0
  (host re-read this cycle): oem screenshot
  staged_len=stride*height=0, cache-clean loop
  zero iterations, OKAY reply with empty stage
  (kernel_live geometry override at :271-273
  requires gs>=4*gw, unaffected); oem
  clearscreen memset size 0 no-op; getvar
  screen returns {4096,1080,0} cosmetic.
  USB-command-only paths, bounded, no boot-path
  impact. No code change.
- FULL HOST SUITE #10 (2026-12-10, first run
  after loader stride guard hakios 599422c3 +
  cand12 build): OK=69 FAIL=0 verbatim (65
  *_audit_test.py + display_candidate_diff +
  cand78_fd_diff + simplefb_cand9_diff +
  cand911_pcd_diff). Cand12 sha 8b1b536b...
  unchanged, NOT flashed, awaiting explicit
  user go. Cand11 superseded do-not-flash.
- LOADER console_fullscreen re-read fresh
  (console.c:36-60): loops ST con_out TEXT
  MaxMode, not GOP MaxMode. Text MaxMode bound
  traced: GraphicsConsole Start assigns
  SimpleTextOutputMode.MaxMode =
  InitializeGraphicsConsoleTextMode count
  (GraphicsConsole.c:510-525); count =
  ValidCount <= 2 + predefined table (5 entries
  :42-52) = <=7; at shifted 4096x1080 all
  predefined fit (MaxCols 512, MaxRows 56) ->
  exactly 7. ConSplitter TextOutMode.MaxMode
  starts at first TextOut MaxMode (:2277) and
  intersection only decrements (:2390).
  Loader loop <=8 QueryMode (error -> continue
  :49-51), at most one SetMode (:57-59).
  Bounded; runs at console_banner (loader.c:87)
  between LOADER_START flush (:84) and
  LOADER_ALIVE (:119) - staged log with START
  but no ALIVE would indict here, firmware hang
  would show neither. No code change.
- CAND11->CAND12 PAYLOAD SINGLE-ENTRY PROOF
  (new permanent harness cand1112_payload_diff_
  test.py verdict ok): a71-5 (cand11) vs a71-6
  (cand12) entry names/order identical; only
  loader.efi differs (cd25b196... -> 66b881cf...,
  both 94720B, START/ALIVE markers + utf16 boot
  present in new); kernel 058e7139... / cmdline
  c0fe5f68... / identity 10fd20f7... / ramdisk
  c5f012f6... byte-identical. FD cand11==cand12
  same file b6444955 (sha-verified at pack).
  Cand12 behaviour delta vs cand11 = loader
  stride guard only, by construction.
- KERNEL NO-VIDEO fallback (cand12 stride-0
  path) traced host-side this cycle:
  initialize_screen no-FB branch
  (video_console.c:2858-2864) sets depth 0 +
  switch_to_serial_console (serial_general.c:
  114-126 straight-line flag set, no I/O/loop;
  serial=3 payload arg enables it, SimpleFb
  proven). vc_paint_char (:1619) and
  vc_blit_rect (:1914) both return immediately
  on v_depth==0 - zero FB writes. gc_initialize
  vc_initialize (:2785-2787) rows/cols 0 from
  zeroed dims, no loop. MiniIOMobileFramebuffer
  ::start (MiniIOMobileFramebuffer.cpp:818-822)
  v_baseaddr==0 -> log + return false at once.
  arm_vm_init FB reserve adds round_page(0).
  No kernel hang/fault mechanism on cand12
  no-video path. No code change.
- CAND12 ATTESTATION re-run (host, this cycle):
  img 8b1b536b... / payload a71-6 d446fdde... /
  FD b6444955... hashes unchanged on disk;
  verify.py fd verdict ok, bootimg verdict ok,
  payload verdict ok (explicit loader path);
  devices a71.dsc == uefi checkout copy
  (diff identical, install sync intact since
  fa0c6756); hakios + hakios-devices trees
  clean. Cand12 NOT flashed, awaiting explicit
  user go for sha 8b1b536b...
- PcdConOutColumn/Row check (host, this cycle):
  defaults 80/25 (MdeModulePkg.dec:1953-1958),
  no override in a71.dsc or SiliciumPkg.dsc.inc
  (grep zero hits either). GraphicsConsole
  PreferMode loop (GraphicsConsole.c:535-555)
  Index<MaxMode(<=7): first branch matches
  ModeData[0]={80,25} -> PreferMode=0 break
  iteration 0. Identical to SimpleFb-era proven
  behaviour. Loader console_fullscreen later
  SetMode(largest) bounded (<=7 modes, prior
  cycle). No code change.
- FULL HOST SUITE #11 (2026-12-10, incl new
  cand1112_payload_diff_test.py): OK=70 FAIL=0
  verbatim (65 *_audit_test.py + display_
  candidate_diff + cand78_fd_diff +
  simplefb_cand9_diff + cand911_pcd_diff +
  cand1112_payload_diff). Zero code/image
  changes since suite #10 except docs commits.
  Cand12 sha 8b1b536b... unchanged, NOT
  flashed, awaiting explicit user go.
- CANONICAL PAYLOAD default-path check (host,
  this cycle): from hakios-devices/a71,
  verify.py payload (board.toml [payload.hakios]
  paths, no explicit args) verdict ok -
  hakios/build/images/a71/a71.payload on disk
  is a71-6 (d446fdde...) and matches on-disk
  loader.efi 66b881cf... entry/geometry checks
  all ok. Earlier FAILs were cwd-relative path
  artifacts only (run from wrong dir), not
  image defects. No code change.
- DEVICEBOOTMANAGERLIB fresh full read (host,
  this cycle): linked instance in cand11/12
  build proven by BdsDxe static_library_files.
  lst:50 = a71Pkg/Library/DeviceBootManagerLib
  (devices canonical). Loops all bounded:
  FV handle scan Index<Count (:87, Count from
  LocateHandleBuffer), identical-option scan
  Index<OrderSize/2 && !Found (:177), free
  Boot#### scan Number<0xFFFF with break on
  first missing (:190-197, normally immediate),
  BootOrder copy Index<OrderSize/2 (:221).
  BeforeConsole registers HakiShim first then
  returns NULL consoles (:240-253). No hang
  mechanism; same source as device-proven
  SimpleFb boots. No code change.
- BOOTMANAGERLIB fresh full read (245 lines,
  host this cycle): zero loops in file.
  BeforeConsole signals EndOfDxe synchronously
  (:42) - delta drivers register NO EndOfDxe
  callback (GUID 7ce88fb3... byte hits 0 in
  DisplayDxe/CPRDxe/ClockDxe .efi re-measured);
  other drivers' callbacks identical to proven
  SimpleFb FD (PE32 identical). DefferedImages/
  RegisterDefaultBootOptions/UpdateConsoleVariable
  callees bounded lists (stock, proven era).
  AfterConsole: PostGopSetup protocol-only;
  XPos/YPos from shifted Info (4096x1080 ->
  1964,1036); WaitCallback AsciiPrintXY ->
  UefiLibPrint InternalPrintGraphic single
  StringToImage over 21-char buffer with CLIP
  flags (UefiLibPrint.c:610,343) - DisplayDxe
  Blt rejects out-of-slot dest once, error
  returns. With PcdPlatformBootTimeOut=0 direct
  boot, countdown loop does not iterate.
  No hang mechanism. No code change.
- BEFORECONSOLE callees scanned (host, this
  cycle): DispatchDeferredImages (BmMisc.c:
  515-645) outer Index<HandleCount from
  LocateHandleBuffer; inner for(;;ImageIndex++)
  breaks on GetImageInfo error (spec: no image
  at index -> error, DeferredImageLoad.h).
  DeferredImageLoad GUID 15853D7C-... raw hits
  cand12 FV=2, proven SimpleFb FV=2 identical;
  per-file: BdsDxe F80697E9 x1 + 6D33944A x1
  only - delta drivers 0 hits, no publisher
  delta. RegisterDefaultBootOptions = exactly
  4 RegisterFvBootOption calls, no loop
  (MsBootOptionsLib.c:478-488). No hang
  mechanism. Probes deleted after recording.
- USB CONTROLLER INIT event (BootManager.c:60
  signal in BeforeConsole) traced host-side:
  GUID 1C0CFFCE-FC8D-4E44-8C78-9C9E5B530D36
  (QcomPkg.dec:18); sole subscriber
  UsbfnDwc3Dxe StartPhyEvent -> one
  UsbfnPlatformPhyInit() call
  (UsbfnDwc3Dxe.c:909-915,1004). GUID byte
  hits: DisplayDxe/CPRDxe/ClockDxe = 0 each
  (re-measured); cand12 FV = 2 (BootManagerLib
  consumer + UsbfnDwc3 subscriber), proven
  SimpleFb FV = 2 identical; UsbfnDwc3 name
  hits 1==1. Subscriber binary PE32-identical
  proven era. No delta hang mechanism.
- BDSENTRY callees SetupSecureBoot + UpdateAcpiTables
  traced host-side (this cycle):
  SetupSecureBoot (SecureBootHandler.c:301-334 full
  read): ENABLE_SECUREBOOT=0 (fdbuild.sh:29) ->
  SetSecureBootConfig compiled out; body = CreateEvent
  + RegisterProtocolNotify + SignalEvent only.
  FileSystemCallback (:248-293): while(TRUE) drains
  ByRegisterNotify queue, breaks on Locate error;
  inner Index<SfsCount. ProcessFileSystem (:189-234)
  with =0: bootmgfw.efi missing -> return;
  SiPolicy.p7b missing -> return; else single Delete
  (ManageSiPolicy :178-185). No handle installs ->
  notify queue cannot refill.
  UpdateAcpiTables LINKED instance = MooreaPkg, not
  Null (MooreaPkg.dsc.inc:83 overrides
  SiliciumPkg.dsc.inc:316; BdsDxe
  static_library_files.lst proves MooreaPkg
  AcpiTableUpdateLib.lib + Silicium AslUpdateLib.lib).
  AcpiTableUpdate.c 133 lines, zero loops: DSDT locate
  fail or any of 3 protocol locates fail -> return;
  then exactly 24 fixed AslUpdateName calls + 1
  ReinstallTable. AslUpdateName scan bounded
  Current<TableEnd-5 (AslUpdateLib.c:182), first
  match returns; LocateTableBySignature i++ loop
  breaks on NOT_FOUND (:41-48).
  BdsDxe PE32 identical proven SimpleFb == cand12
  (simplefb_cand9_diff verdict ok + cand911_pcd_diff
  verdict ok, both re-run this cycle; cand11 FD ==
  cand12 FD same file). All above byte-identical to
  device-proven boots. No code change.
- KEYCALLBACK + BOOTMANAGER tail traced host-side
  (this cycle): KeyCallback.c full read (139 lines):
  KeyNotify straight-line flag set (:24-30);
  SetupKeypad loop Index<KeypadCount from
  LocateHandleBuffer, errors return (:44-57);
  Register/UnregisterKeyNotify straight-line.
  AfterConsole (BootManager.c:103-131):
  DisplayBootGraphic error -> DEBUG only;
  RegisterKeyCallback error does not abort (gates
  only XPos/YPos); DeviceBootManagerAfterConsole
  returns NULL dead (:257-262 devices).
  PriorityBoot (:150-175): flag FALSE -> return;
  menu option only after Volume-Up notify, so
  direct boot never enters BootManagerMenuApp.
  DeviceBootManager remaining hooks all no-op/NULL
  (devices :257-307): AfterConsole, OnDemandConIn,
  ProcessBootCompletion, PriorityBoot=SUCCESS,
  UnableToBoot, BdsEntry empty.
  CORRECTION to earlier XPos/YPos note: PostGopSetup
  (:75) HandleProtocol on ConsoleOutHandle resolves
  ConSplitter virtual GOP (installed on VirtualHandle
  ConSplitter.c:3107-3113 when exactly one physical
  GOP), so combo coords come from 800x600 fake mode,
  not DisplayDxe shifted Info. Either branch: one
  bounded clipped print or none. No code change.
- HAKISHIM fresh full read (612 lines, devices ==
  uefi checkout copy diff identical; last source
  change f8c8ede0): mkboot path =
  PayloadFromShim magic+size check (:560-567) ->
  FindPayloadEntry advance >=24/iter, Length
  bounds-checked break (:288-298) -> StartLoaderMapped:
  header/sectiontable fits validated (:366-381),
  section copies Index<NumberOfSections each
  bounds-checked (:409-427), reloc while advances
  SizeOfBlock>=8 validated <=remaining (:457-491),
  inner At<Count. Volume fallback bounded too:
  FindHakiosVolume Index<Count (:112); ReadPayload
  read loop breaks on error/Chunk==0, Off strictly
  grows to Size (:214-228). Trace: 224-char line,
  SerialPortWrite first (:81) then ConOut Print
  (source-closed bounded path) - sec_log marker
  survives even if print stalled. Entry direct call
  (:500-501), FreePages after return (:509) allows
  menu retry at fixed 0xC0000000. No hang mechanism
  on shim path. No code change.
- BOOTSHIM fresh full read (BootShim.S 152 lines):
  FD copy loop exact FD_SIZE/16 iterations
  (subs/b.ne :28-32); payload size word bounds-
  checked >64MiB or ==8 skips copy (:46-49, mkboot
  asserts field at pack), copy+tail loops decrease
  size to 0 (:52-65); sec_log marker NUL-terminated
  fixed string, idx>=0x1F0000 wraps to 0 (:78-88);
  cache-clean loops step ctr_el0 line size (16..128)
  to end bound (:115-134); br FD_BASE (:141), x0
  never written (entry arg preserved). Binary sha
  33465060... unchanged since proven boots.
- LOADER early order re-verified (loader.c:84-120):
  LOADER_START seeded + flush_log BEFORE watchdog-off
  and console_banner; GOP locate short-circuits on
  error (no deref), platform match loop bounded by
  table count; LOADER_ALIVE+flush after platform
  line. Staged-log separation intact: no START =
  firmware/BDS hang, START-no-ALIVE = loader console
  path, ALIVE = kernel-visible boot. No code change.
- CONPLATFORMDxe scan (host, this cycle): all loops
  are device-path walks bounded by path size
  (node/instance iterators advance to END/NULL:
  ConPlatform.c:734,747,1002,1111); no
  ConnectController in file - console connection
  runs in BdsDxe over DXE-core handle list,
  binary PE32-identical proven==cand12.
- KEY HARNESSES re-run fresh (host, this cycle):
  pcd_maxmode_audit_test.py verdict: ok
  (cand11/cand12 PCD pair-once, PcdDxe PE32
  normalized identical DB-only delta);
  gop_ref_audit_test.py verdict: ok (GOP GUID ref
  set == known consumers+producer; DisplayUtils
  GUID only in DisplayDxe);
  stock_fv_audit_test.py verdict: ok (FFS section
  multisets identical 68 common, DEPEX satisfiable
  both FVs). No images changed. No code change.
- TERMINAL + SERIAL output traced host-side (this
  cycle): TerminalConOutOutputString loops per char
  of caller string (TerminalConOut.c:219), each char
  one SerialIo->Write, error -> OutputError return
  (:268-275). SerialWrite = single SerialPortWrite,
  short count -> EFI_TIMEOUT (SerialIo.c:449-463),
  no retry/poll. Linked SerialPortLib =
  SecLogSerialPortLib (a71Pkg, devices canonical,
  135 lines full read): SerialPortWrite copies
  At<NumberOfBytes into sec_log ring with capacity
  wrap (:74-80), returns count always; Poll=FALSE,
  Read=0. SerialRead poll TimeOut<Timeout with
  Stall(10) increments, breaks on timeout
  (SerialIo.c:492-510). No hardware-UART wait
  anywhere on print path; identical proven binary.
  No code change.
- BOOT LOGO path traced host-side (this cycle):
  GetBootGraphic scan i<ARRAY_SIZE(BootGraphics)
  static table (BootGraphicsProvider.c:20-28 full
  read). DisplayBootGraphic GOP via ConsoleOutHandle
  (BootGraphicsLib.c:65-72) = ConSplitter virtual
  800x600: background VideoFill is one forwarded
  Blt inside DisplayDxe slot bounds; logo dims
  checked vs screen-percentage (oversize ->
  INVALID_PARAMETER cleanup :168-174), else one
  BltBufferToVideo at centered DestX/DestY (:179-192);
  BootLogo2 SetBootLogo error ignored (:205-210).
  TranslateBmpToGopBlt (BaseBmpSupportLib):
  header validation size/fields/compression
  (:116-131), conversion loops bounded by BMP
  PixelHeight x PixelWidth (:344-352) of fixed
  FV-resident asset, same in proven FD. No hang
  mechanism. No code change.
- HII FONT loop census (host, this cycle):
  HiiDatabaseDxe/Font.c loops are list walks over
  install-time lists (Database/Package/FontInfo,
  :119,201-237,1224), glyph-cell renders bounded
  by Cell Height/Width and RowHeight/RowWidth
  caps (:415-449), StringToImage bounded by
  NUL-terminated input + StrLength/MaxRowNum/
  Image->Width caps (:1830-1954,2044-2216).
  GIBT block parse (:709): BlockPtr advances by
  per-block sizes; DUPLICATE reset re-walks once
  per searched char then reaches END. Input is
  fixed FV font package; HiiDatabaseDxe PE32
  identical proven==cand12. No hang mechanism
  on GraphicsConsole glyph path. No code change.
- GRAPHICSCONSOLE Start branch re-read fresh
  (GraphicsConsole.c:417-502,697-751): pin nonzero
  -> branch2 CheckModeSupported(4096,1080) only;
  branch1 highest-res MaxMode loop (:426-455, the
  cand<10 hang) unreachable in cand12 by
  construction (PCD pair in FD DB, pcd harness ok).
  Match at ModeNumber 0 iteration 0 (QueryMode(0)
  == {4096,1080}); inner current-Info check
  (:724-738) either breaks pre-set or calls
  SetMode(0) itself - load-bearing call host-proven
  success (only 3 error exits; gate publisher EnvDxe
  apriori in FV, publisher census clean). Start
  second SetMode (:490) skipped when Mode==0 after.
  Latent trap noted honestly: if SetMode(0) ever
  errored, CheckModeSupported loop has no
  break-on-error and fallback 800x600 (:470-486)
  would spin toward MaxMode - unreachable while
  host-proof holds. No code change (stock driver).
- FULL HOST SUITE #12 (2026-12-10): OK=70 FAIL=0
  verbatim (65 *_audit_test.py + display_
  candidate_diff + cand78_fd_diff +
  simplefb_cand9_diff + cand911_pcd_diff +
  cand1112_payload_diff). Docs-only cycles since
  suite #11; zero code/image changes. Cand12 sha
  8b1b536b... unchanged, NOT flashed, awaiting
  explicit user go.
- AUTOMATION refreshed (host, this cycle): old
  aut_25f7e568a001hmE0gJGdi1VYIl (suite #10 text)
  replaced by aut_25fe395160014hZU37IR0SLu7O active
  every 5 min Europe/Chisinau with suite #12 /
  devices 1d43130c state. Exactly one
  hakios-display automation active (list-verified).
  Note: multi-line execute code strings hit a
  parser escape error; single-line code works.
- CAND12 BOOTIMG independent re-parse (new permanent
  harness cand12_bootimg_audit_test.py verdict ok,
  does not reuse verify.py): v1 header page 2048,
  kernel_addr 0x10008000, file 8654848 page-exact;
  gzip stream EOF clean, DTB after gzip byte-equal
  stock a71-stock-dtb.dtb (388050B, D00DFEED);
  blob = BootShim.bin exact (464B 33465060...) +
  cand12 FD exact (3145728B b6444955...) + a71-6
  payload exact (d446fdde..., XNUP size field ok)
  + 8B zero 16-align tail; header id sha1 recomputes;
  dummy ramdisk page + zero padding exact to EOF.
  Joins *_audit_test.py glob (suite becomes 71).
  EXPECTED boot-chain byte equality, not new proof
  of runtime behaviour. No code change.
- RUN.C guard block re-read fresh (run.c:263-300):
  ba memset whole page (:264) before any fill, so
  skipped video block is zeroed by construction.
  console_scale (:298, width>=1000 -> 3) sits
  INSIDE the stride guard - under cand12 stride 0
  the whole block incl v_depth is skipped, scale
  never computed. Exhaustive SCREEN consumer grep
  over loader sources: run.c (guarded), loader.c
  fill/print only, ramfb.c (QEMU-only path, sets
  own stride), commands.c 7 uses (prior cycle
  bounded no-ops under stride 0), othercore.c:262
  comment only. No other stride-0 consumer.
  No code change.
- KERNEL FB CONSUMER grep exhaustive (host, this
  cycle): v_rowBytes/v_baseAddr/v_width/v_height
  readers outside video_console.c +
  MiniIOMobileFramebuffer are exactly 3, all safe
  under zeroed video block: arm_vm_init.c:2282 and
  arm64/sptm/arm_init_sptm.c:2096 add
  round_page(v_height*v_rowBytes)=0 to va_l1_end
  (pure mem_segments sizing, no deref);
  IOHibernateIO.cpp:1205-1214 copies consoleInfo
  (zeroed dims under no-video) and guards
  ProgressInit on consoleMapping!=0, hibernate-
  preview path only, not boot. No other consumer
  in osfmk/iokit. No code change.
- INIT pid1 console dependence checked (host, this
  cycle): init.c main (:2484) opens /dev/console,
  dup2 to 0/1/2 unchecked (failure = prints lost,
  execution continues), no fb/video open anywhere
  (grep hits are comments only); sequence
  flash_root -> tests -> rc/launchd has no display
  gate. Kernel side either-path safe: serial ops
  if serial enabled, else VC ops where gc_putchar
  (video_console.c:502) clamps gc_x/gc_y for zero
  columns/rows (:538-552) and paint/scroll entry
  points return on v_depth==0 (:1335,1618,1706,
  1739,1773,1804,1914). Per-char bounded, output
  discarded, no hang. No code change.
- A71 PLAT uart resolved (host, this cycle): a71
  soc.dtsi platform node (soc.dtsi:49-65) has NO
  uart property, board.dts loader node only
  fb-base=0x9C000000 (:74-76) -> generated
  PLAT.uart==0. So loader adds NO serial=3
  (run.c:316) and no uart0 DT node (:716) on A71;
  kernel console = VC ops, and under cand12
  no-video the depth0 guards + zero-dim clamps
  (prior cycle) are the operative discard path.
  PLAT match by fb_base 0x9C000000 = stock FB
  region DisplayDxe reports. No code change.
- UART=0 generator-level proof (host, this cycle):
  boards.py platforms_text emits .uart field only
  if key present in platform node (boards.py:
  1273-1275); a71 soc.dtsi platform node has no
  uart -> omitted designated initializer -> 0.
  Schema marks uart optional (U64,False) :87.
  (A stray background grep hit an S931B kernel
  tree - wrong device, disregarded; this proof
  uses a71 soc.dtsi + boards.py directly.)
  No code change.
- LOADER DT display props checked (host, this cycle):
  run.c:471-476 writes display-scale/display-size
  (identity.h values) + display-rotation 0 into
  /chosen unconditionally. Kernel reader is only
  MiniIOMobileFramebuffer.cpp:852-862 (grep
  exhaustive in xnu tree, 5 hits): reads happen
  AFTER start() early-return at :818-822
  (v_baseaddr==0 / width==0 / height==0 /
  depth!=32 -> false), so under cand12 zeroed
  video block the DT props are never consumed.
  Hypothetical video-present path also safe:
  ownScale defaults kFBDefaultScale=3 (:849,123)
  and is only overwritten when prop length==4
  and value!=0 (:860-862), so the /ownScale
  divide at :877 cannot divide by zero.
  Show()/Panel() entry points independently
  guarded (:3337-3339 return, :3356-3359 0x0).
  No code change.
- GPU Show/Panel caller chain checked (host, this
  cycle): only two callers of MiniIOMobileFramebuffer-
  Show/Panel in xnu tree. BoardGPU.cpp
  HakiosGPUUserClient::show (:1990-2041): Panel()
  0x0 -> return SUCCESS no-op at :2012-2014 before
  any alloc/copyin; request dims validated
  (:1997-2000), copy loops bounded by rows/
  columns (:2029-2034). adreno.c step_frame
  (:2922, steps[] table :4029-4034, gated by
  cx_ready/core_runs :2926): calls Show at :2978
  but Show itself returns on base0/depth!=32
  (MiniIOMobileFramebuffer.cpp:3337-3339) with
  no deref; only its log line overclaims.
  Neither path hangs or faults under cand12
  zeroed video. No code change.
- FB publish-on-failure path checked (host, this
  cycle): MiniIOMobileFramebufferStart
  (:3363-3378) - start() false -> detach+release,
  publishDisplayNode/publishAccelerator skipped.
  Cand12 start() returns at first check (:818,
  before locks/threads alloc), so detach is
  trivial, no thread running, nothing leaked on
  this path. Downstream waits are userland-only
  and timeout-bounded per in-code comments:
  IOMobileFramebuffer.framework counts
  display-subsystem children (:3126-3128) and
  CoreAnimation waits ~30s for IOAcceleratorES
  then uses software renderer (:3163-3168).
  Kernel/init have no such wait (init.c prior
  cycle). Worst case under cand12: slower first
  graphics in userland, no boot block. No code
  change.
- FB DRIVER START call-site traced (host, this
  cycle): sole caller GenericARMPE.cpp:374 in
  platform-expert start, synchronous direct call
  with provider=this, no matching/wait-for-device
  step; surrounded by other Mini* stand-in starts
  (:373-378) all unconditional. Preceding
  MiniIOSurfaceStart (MiniIOSurface.cpp:1282-1304)
  never reads vinfo/v_baseaddr (grep: comment
  only) and starts independently, so surface root
  exists under cand12 while FB start cleanly
  returns false. No ordering dependence, no
  hang. No code change.
- INITIALIZE_SCREEN no-video branch re-read fresh
  (video_console.c:2799-2907): under cand12 zeroed
  boot_vinfo, copies at :2815-2818 are all 0,
  newVideoVirt=0 (:2845), physaddr=0&~3 (:2849).
  Branch :2858 (!newVideoVirt && !v_physaddr)
  taken: depth forced 0 (:2860), serial switch,
  gc flags set. The ONLY map call
  (ml_io_map_unmappable :2889) and v_offset add
  (:2892) sit in the else branch (:2865-2893),
  unreachable with zeroed video - cand11 fault
  chain closed at source. No code change.
- SERIAL SWITCH + progress task checked (host):
  switch_to_serial_console (serial_general.c:
  114-124) flag-only: sets SERIAL_CONS_OPS only
  if serial_console_enabled, which arm_init.c:
  644-646 sets only when serialmode output bit
  AND serial_exists. A71 has neither (no serial=
  cmdline, uart=0) -> no-op, VC ops stay.
  vc_progress_task (:2648) reaches vc_blit_rect
  whose dispatcher returns first on !v_depth
  (:1914-1916); its vc_progress_data index
  (:2666) is safe because vc_initialize clamps
  vc_uiscale to 1..kMaxProgressData (:2788-2793)
  and v_scale=0 defaults 1x in initialize_screen
  (:2834-2835). Zero rows/columns from :2785-2786
  are plain divisions by nonzero constants.
  No code change.
- CAND12 RE-ATTESTATION + SUITE #13 (2026-12-10):
  sha256 unchanged: img 8b1b536b532836a507ed891bb
  d1e7722b48d9cac2bfcd58d169232aba6d12425, FD
  b64449551fac...496ed7c, payload a71-6
  d446fdde...fedba. verify.py fd (--fd) verdict
  ok, bootimg (--image/--fd/--dtb) verdict ok,
  payload (--payload) verdict ok. FULL HOST
  SUITE #13: OK=71 FAIL=0 verbatim (66
  *_audit_test.py incl new cand12_bootimg +
  5 diff harnesses). Both repos clean. Cand12
  NOT flashed, awaiting explicit user go.
- PE CONSOLE CREATE traced (host, this cycle):
  PE_init_platform copies boot_args Video to
  PE_state.video (pe_init.c:464-474); cand12
  zeroed block gives depth 0, rotate (0)%4=0,
  scale ((0>>shift)&mask)+1=1, display 0 - all
  arithmetic safe. PE_create_console (:562-575):
  check_for_panic_log does NOT touch VRAM here -
  it maps DT pram/reg + embedded-panic-log-size
  (loader emits both, run.c:526,621-624,
  PANIC_LOG_BASE top of DRAM, 0x80000) and
  zeroes bounded 512K (:227-229), early-return
  if either prop missing (:159-173). v_display=0
  -> kPETextMode -> default case -> same
  initialize_screen no-video branch (:278-280).
  PE_init_iokit scale read (:326) = 1. No code
  change.
- USER CONDITION recorded verbatim (2026-12-10):
  "if this one boot img fails i am permanently
  banning you from flashing or testing on my a71"
  Effect: candidate 12 (8b1b536b...) still NOT
  flashed, flash only on explicit user go for
  that exact sha. If user reports cand12 fails
  to boot, assistant makes NO further flash or
  device-test attempt on the A71 (RZ8N71R3BSA) -
  permanent, no fallback-restore flash either
  unless user explicitly lifts it. Host-side
  work only until then.
- CAND12 FLASHED (2026-12-10, explicit user go
  "flash it"): device RZ8N71R3BSA (A71) in TWRP
  recovery, USB 04e8:6860. Host sha256 8b1b536b...
  matches expected. Pushed to /tmp/cand12.img,
  device-side sha256sum identical 8b1b536b...
  boot = /dev/block/by-name/boot -> sda21,
  67108864 B >= 8654848 B. dd bs=1048576
  conv=fsync copied 8654848 B. Read-back head
  (bs=8654848 count=1) sha256 = 8b1b536b...
  identical. NO reboot sent by assistant; manual
  reboot by user only. Per recorded user
  condition: if cand12 fails to boot, permanent
  ban on assistant flashing/testing this A71.
  Outcome pending user report.
- STALE REMINDER corrected (2026-12-10): 5-min
  automation fired with pre-flash text ("NOT
  flashed"). Actual state: cand12 flashed on
  explicit user go, device+read-back sha
  8b1b536b... identical (devices e51f2bf4), no
  reboot sent, manual reboot/outcome is user's.
  Automation replaced: aut_25fe395160014hZU37IR
  0SLu7O deleted, new aut_26023dc2b001JwL6Ao2j
  muhWg6 active every 5 min Europe/Chisinau
  carrying flashed state + permanent-ban-if-
  fails condition (devices 37eaa98e). Exactly
  one hakios-display automation active. NO
  further flash by assistant. Host-side only.
- USER CONFIRMED BAN (2026-12-10): "yep youre
  banned" - cand12 outcome is failure per user.
  Recorded condition (devices 37eaa98e) now in
  effect PERMANENTLY: assistant makes no further
  flash, restore, or test attempt on A71
  RZ8N71R3BSA, including fallback boot-dyldenv
  restore, unless user explicitly lifts ban in
  plain words. Assistant does not touch device
  again. Host-side records only. (Preceding
  stale-reminder correction in same append:
  automation aut_26023dc2b001JwL6Ao2jmuhWg6 replaced
  aut_25fe3951... with flashed state; now
  superseded by this ban - no flash path in any
  future reminder.)
- PHOENIX comparison + CAND13 built (2026-12-10,
  user directive "USE PHOENIX...MAKE IT WORK"):
  phoenix (Redmi K30/POCO X2) is SM7150, same
  SoC as A71. phoenixPkg/phoenix.dsc:26
  USE_CUSTOM_DISPLAY_DRIVER=0 -> SimpleFbDxe
  (SiliciumPkg.dsc.inc:464-466; a71 DXE.inc:
  66-70 same conditional, ==1 stock DisplayDxe).
  Phoenix display works because it never uses
  stock DisplayDxe. SimpleFb GOP sane:
  MaxMode=1, Info={PcdFrameBufferWidth/Height,
  PPL=Width} (SimpleFb.c:164-177). A71 stock
  DisplayDxe path (cand12) failed on device.
  CAND13 boot-phoenix13.img sha256 f190ee5c7f0d
  e777970e06c0cf4cbea707194c176503196510977c7b
  ec1edac9 (8556544 B): proven SimpleFb FD
  c7a3a0138d7b... extracted byte-exact from
  boot-dyldenv.img + payload a71-6 (dyld fix +
  stride guard) + stock DTB via mkboot.
  verify.py bootimg verdict ok, payload verdict
  ok; independent parse: gzip EOF, shim/FD/
  payload/DTB byte-exact, zero tail. verify fd:
  1 mismatch expected - compares against current
  build-tree FVMAIN (cand12 DisplayDxe FV);
  proven FD embeds SimpleFb FV by design.
  NOT flashed: standing exact-sha go rule +
  ban-lift scope still honored - flash only on
  explicit user go for f190ee5c... exact sha.
- STALE BAN REMINDER corrected (2026-12-10):
  5-min automation fired pre-Phoenix ban text.
  Current state: user Phoenix directive after
  ban -> cand13 f190ee5c... built+verified
  (devices 365a197c), NOT flashed, ban stands
  until explicit go for exact sha. Automation
  aut_26024837b001i0UogXQray3RBJ replaced by
  aut_260293e4b001wsM0YECvPlzB1n active every
  5 min Europe/Chisinau with Phoenix/cand13
  state. Host-side only, device untouched.
- CAND13 FLASHED (2026-12-10, user go "..go"
  after Phoenix directive; ban lifted by user
  for this Phoenix-path image only): device
  RZ8N71R3BSA recovery/TWRP a71. Host sha256
  f190ee5c7f0de777970e06c0cf4cbea707194c176503
  196510977c7bec1edac9. Pushed /tmp/cand13.img,
  device sha identical. boot sda21 67108864 B
  >= 8556544 B. dd bs=1048576 conv=fsync copied
  8556544 B. Read-back head sha256 identical
  f190ee5c... NO reboot sent; manual reboot by
  user. SimpleFbDxe display path (Phoenix
  config), payload a71-6 with dyld fix. Outcome
  pending user report; failure reinstates ban.
- CAND13 DEVICE LOG read (2026-12-10, user "go
  check logs", TWRP read-only dd): staged log at
  boot+0x3000000, 56142 B text (sha head
  2a9fbae3...), panic log 53154 B (b7fdc197...);
  pulled to tmp/work/staged13.log, panic13.log.
  DISPLAY OK: LOADER_START+LOADER_ALIVE present,
  "display 1080 x 2400 at 9c000000", platform
  a71, log flush readback ok. KERNEL OK: verbose
  boot, board a71 touch/rtc lines, APFS mount
  ok, init "=== 44 checks, 0 failed ===".
  FAILURE POINT (not display): init execs
  /sbin/launchd.darwin, launchd dies: PANIC
  initproc failed - Library not loaded:
  /usr/lib/libSystem.B.dylib; dyld tried default
  '/System/Library/Caches/com.apple.dyld/'
  (open =2 ENOENT, systrace), dyld_shared_cache
  arm64.development fstatat fails. DYLD_SHARED_
  CACHE_DIR env (hakios b236ad48) did NOT take
  effect for pid1 launchd (dyld restricted mode
  ignores DYLD_* env at pid1). Stackshot ok,
  core0 panicked thread pid1 launchd. Next fix
  host-side: make default dyld cache path exist
  (e.g. /System symlink to cryptex System in
  init before exec) - investigate ramdisk layout
  + init flash_root. NO flash without new go.
- CAND14 built (2026-12-10): Phoenix-mix per
  user. Firmware = proven SimpleFb FD c7a3a013
  (byte-exact from boot-dyldenv, as cand13).
  Kernel now names the XBL MDP scanout pipe
  (stock-DTB mdss_mdp offsets: intf1
  0xae6b800, vig0 0xae05000 flush bit 0, ctl0
  0xae02000) + screen flip-region 0x1700000
  (cont_splash_region) + display-scan feature:
  MiniIOMobileFramebuffer flipping/scanout then
  shows frames through the hardware pipe/scaler
  XBL left fetching 0x9C000000 instead of
  software-scaling 2048x2732 surface into panel
  memory (fail-soft: pipe-fetch check logs off).
  Board table verified in gen_headers output +
  kernel binary. Init: synthetic
  /System/Library/Caches/com.apple.dyld + bind
  of cryptex cache dir before launchd exec
  (hakios 7621a5c3) - fixes cand13 launchd
  death (pid1 dyld ignores env). Kernel rebuilt
  d6a5b10a..., ramdisk14 168795de... (new init
  c26dc12d...), payload a71-7 40203762...
  (only kernel+ramdisk swapped vs a71-6,
  loader/cmdline/identity byte-identical
  asserted). boot-phoenix14.img sha256
  30c04772e271096976bc6d0bbbd8318a65a68fc77500b
  893ed2d522961d1a30d (8556544 B).
  verify.py bootimg ok, payload ok; independent
  parse EOF/FD/payload/DTB byte-exact;
  ramdisk+init audit harnesses verdict ok.
  NOT flashed: needs explicit user go for
  30c04772 exact sha. Expected on device:
  flipStart log lines (pipe fetch check), then
  launchd past dyld cache.
- CAND14 FLASHED (2026-12-10, user go after
  cand14 report): device RZ8N71R3BSA TWRP.
  Host sha256 30c04772e271096976bc6d0bbbd8318a6
  5a68fc77500b893ed2d522961d1a30d. Pushed
  /tmp/cand14.img, device sha identical, boot
  67108864 B. dd bs=1048576 conv=fsync 8556544 B.
  Read-back head sha identical 30c04772...
  NO reboot sent. Payload a71-7: dyld-cache
  default-path bind + kernel MDP flip/scanout.
  Expected: flipping log lines, launchd past
  dyld. Outcome pending user report.
- CAND15 built (2026-12-10): kernel console
  scroll slowness root cause host-proven.
  gc_scroll_up/down buffered branch repainted
  EVERY cell (135x150 = ~20k glyph paints to
  uncached FB, ~1 s/line once screen fills);
  the pixel-copy branch (gc_ops.scroll_up =
  vc_scroll_up/video_scroll_up bcopy) was dead
  because gc_buffer_rows always == v_rows.
  Fix (xnu bcbc7ba): buffered scroll now
  memmoves the cell/attr/colorcode arrays,
  gc_ops pixel-copies rows, gc_clear_screen
  clears freed lines; repaint stays fallback.
  Firmware (Mu GraphicsConsole) scrolls by
  row copy, hence fast - same approach now in
  kernel. Kernel rebuilt 1dfaef32... EXIT=0.
  Payload a71-8 9056cee5... (only kernel
  swapped vs a71-7, rest byte-identical
  asserted). boot-phoenix15.img sha256
  b8a3f18fef2d29ccc6abf4d07eed978424c65e8075c
  cb562d6426591b9376736 (8556544 B), SimpleFb
  FD c7a3a013... unchanged. verify.py bootimg
  ok, payload ok; independent parse byte-exact.
  NOT flashed: awaiting explicit user go for
  b8a3f18f exact sha. Note: pixel copy still
  moves ~10 MB/line over uncached FB; speed
  gain is device-measurable only.
- CAND15 FLASHED (2026-12-10, user go): device
  RZ8N71R3BSA TWRP. Host sha256 b8a3f18fef2d29
  ccc6abf4d07eed978424c65e8075ccb562d6426591b9
  376736. Pushed /tmp/cand15.img, device sha
  identical, boot 67108864 B. dd bs=1048576
  conv=fsync 8556544 B. Read-back head sha
  identical b8a3f18f... NO reboot sent.
  Payload a71-8: cand14 (dyld bind + MDP
  flip naming) + kernel pixel-copy scroll
  (xnu bcbc7ba). Outcome pending user report:
  scroll speed after screen fills, flipping
  log lines, launchd past dyld.
- STALE automation text corrected again
  (2026-12-10): fired pre-cand14 ban/cand13
  text. Current: cand15 b8a3f18f flashed on
  user go (devices 416ceb78), awaiting user
  reboot report. Automation aut_260293e4...
  replaced by aut_2603716d2001mZU8ig49AqETl3
  active every 5 min Europe/Chisinau.
- CAND15 OUTCOME (2026-12-10, logs pulled\n  read-only from TWRP): dyld fix WORKED\n  (\"the dyld shared cache at its default\n  path\" ok, 45 checks 0 failed, exec\n  /sbin/launchd). launchd/libignition then\n  failed: \"preboot: failed to get preboot\n  device: 25\" -> \"ignition failed: 25\"\n  -> initproc exited PANIC. No flipping\n  lines; MiniIO one line. Next bug = preboot\n  lookup in launchd ignition.\n- CAND16 headless built then SUPERSEDED\n  (2026-12-10): payload minus \"-v\"\n  (bb3c2960...) built+verified, NOT flashed.\n  User clarified: logs still print to screen,\n  only the dash parts go. Cand16 discarded.\n- CAND17 built (2026-12-10): -v KEPT (screen\n  logs). Dash/equals decoration stripped,\n  text kept (hakios 9b666393): loader banner\n  +---+ box gone (plain HakiOS), init\n  \"-- devices --\"/\"=== N checks ===\" headings\n  plain, loader_return \"--- ... ---\" and\n  logstore/othercore \"== ... ==\" plain.\n  Assemble snag settled: tree had xnu pixel-\n  scroll commit bcbc7ba + repo changed ->\n  refused; patch saved, assemble --update\n  --discard (1 file: loader_return), patch\n  reapplied as xnu 045527d. Kernel rebuilt\n  e2bc0923..., loader rebuilt e082e1bc...,\n  init rebuilt 6278cf86..., ramdisk17\n  f7f620fd..., payload a71-10 9b40cb86...\n  (cmdline/identity same as a71-8).\n  boot-phoenix17.img sha256\n  1e29ea0beb29d3a23b41f0207b193e57878c5a3913c6\n  bdf8b9e02c653bf153a9 (8556544 B), SimpleFb\n  FD c7a3a013... Verify: bootimg ok, payload\n  ok (--loader explicit; default board loader\n  path stale), ramdisk+init audits ok,\n  independent parse EOF/FD/payload/DTB exact,\n  cmdline still starts -v. NOT flashed:\n  awaiting explicit user go for 1e29ea0b sha.\n- CAND17 FLASHED (2026-12-10, user go): device\n  RZ8N71R3BSA TWRP. Host sha256 1e29ea0beb29\n  d3a23b41f0207b193e57878c5a3913c6bdf8b9e02c6\n  53bf153a9. Pushed /tmp/cand17.img, device\n  sha identical, boot 67108864 B. dd\n  bs=1048576 conv=fsync 8556544 B. Read-back\n  head sha identical 1e29ea0b... NO reboot\n  sent. Payload a71-10: -v kept, plain log\n  headings (hakios 9b666393), kernel\n  loader_return headings plain. Outcome\n  pending user report: screen logs without\n  dash parts, launchd preboot 25 next.\n- STALE automation text corrected again\n  (2026-12-10): fired pre-cand17 cand15\n  text. Current: cand17 1e29ea0b flashed on\n  user go (devices 60d76689), awaiting user\n  reboot report. Automation aut_2603716d...\n  replaced by aut_2604057a1001u2LpHL0i0G1TeN\n  active every 5 min Europe/Chisinau.\n- CAND17 LOGS PULLED (2026-12-10, read-only
  from TWRP on user "in twrp"): staged sha
  c6842bb8... BYTE-IDENTICAL to staged15.log,
  panic sha f2392d46... identical to panic15:
  cand17 had not booted yet at pull time, so
  no cand17 outcome evidence yet. Device boot
  partition still holds cand17 (head sha was
  verified at flash). User display feedback
  (from cand15-class boots): scrolling logs
  "a bit faster" after pixel-copy scroll but
  still far slower than the early pre-fill
  lines; early lines fast, post-fill lines
  slow. That asymmetry is the scroll copy
  through uncached FB, addressed in cand18.
- CAND15 LOG FULL TRIAGE (2026-12-10, host):
  only fatal chain = ignition preboot ENOTTY
  25 + secondary coredump failures (error 2,
  /private/var/cores absent once launchd
  died). Minor lines, each inspected:
  * pe_arm_map_interrupt_controller failed:
    stock PE code wants an "interrupt-
    controller" DT node with "master" prop
    (pe_identify_machine.c:236); loader passes
    stock DTB, IOKit's own GIC driver handles
    interrupts (boot timestamps/systrace run).
    Benign on this path; fabricating the node
    needs device-validated reg offsets, not
    done blind. soc_phys logged 0x400000.
  * pe_arm_init_debug failed: cpu-debug-
    interface node only required when
    panic_trace/stop_clocks bootargs set
    (hwtrace.c:546-573); neither is set.
    Benign by code inspection.
  * devfs ufs_xbl / ufs_xbl_config EEXIST x2:
    REAL (cosmetic + second slot unreachable).
    Loader merges _a/_b slots under one
    reference name (ufs_survey.c), kernel made
    a node per table entry. Fixed in cand18
    (hakios 000237c6): first slot's node
    stands for both.
  * vm_pageout pset bind WARN: __AMP__ soft
    bind to 'E' pset type; no E pset in this
    topology, thread runs unbound. Benign.
  * "Unable to find vm tag for btlog": the
    vmtaglog bootarg names no known VM tag,
    btlog ring stays off (vm_resident.c).
    Benign.
  * preserved-mountpoint skips, first fsctl
    0x40084a6a ENOTTY: expected by design
    (stock volumes absent; dyld tolerates).
- CAND18 built (2026-12-10): kernel-only
  change vs cand17 (loader e082e1bc...,
  ramdisk17 f7f620fd..., cmdline/identity
  byte-identical to a71-10; payload a71-11
  5a3fb66e...). Kernel 58cf019a... fixes:
  * ignition preboot answers (hakios
    72f02a84+353254d9+b378ddf0): APFS
    vnop_ioctl answers fsctl 0xc1044a50
    (devnode by role; 0x10=preboot) and new
    sysctl vfs.generic.apfs.edt_fstab
    returns one 236-byte entry {devnode[32],
    "/private/preboot"@0x20, role 0x10@0xe8},
    both from the mount at /private/preboot
    (the ramdisk Boot volume hakios moved
    there). Ignition should then fmount it
    and take the EBUSY "already mounted"
    success path.
  * flipping silent-off root cause: none of
    flipStart's IOLogs appeared in cand15
    because its precondition branch returned
    silently; initialize_screen zeroed
    v_physaddr on every pass, so any later
    non-remapping pass forgot the firmware
    FB physical address the pipe check needs.
    Fixed (xnu, settled hakios 5ad823e2):
    v_physaddr preserved across passes, and
    the off branch now logs every value
    (hakios ab9e8532).
  * console scroll speed (same settlement):
    FB is DRAM; mapped inner-write-back
    instead of write-combine device memory
    (io_map + PMAP_MAP_BD_WRITEBACK 0x5 in
    both pmap copies, early and late paths).
    Every vc writer cleans its range
    (dc cvac + dsb sy: paint char/cell,
    reverse cursor, clear, blit rect, lzss
    icon); scrolls clean-and-invalidate
    before reading, clean after. Early-boot
    line speed should now match post-fill.
  * ufs a/b duplicate nodes (above).
  Settlement: kernel/export.sh folded the
  tree-local console/vm work into
  0002-platform-arm64.patch (hakios 5ad823e2);
  next assemble applies it from the series.
  boot-phoenix18.img sha256
  43aa2bc4f2d12fd2e62a3b596173140080659f4c2c8
  05aca66c3a408746ffa57 (8558592 B), SimpleFb
  FD c7a3a013... Verify: bootimg ok, payload
  ok (--loader explicit), independent parse
  all entries EXACT. NOT flashed: awaiting
  explicit user go for 43aa2bc4 exact sha.
  Device currently in TWRP holding cand17.
- CAND18 FLASHED (2026-12-10, user go): device
  RZ8N71R3BSA TWRP. Host sha256 43aa2bc4f2d1
  2fd2e62a3b596173140080659f4c2c805aca66c3a40
  8746ffa57 (8558592 B) re-verified before
  push. by-name/boot -> /dev/block/sda21,
  67108864 B. Pushed /tmp/cand18.img (60.7
  MB/s), device sha256 identical. dd
  bs=1048576 conv=fsync 8558592 B, DD_EXIT=0,
  sync. Read-back head sha256 identical
  43aa2bc4... NO reboot sent. Payload a71-11:
  kernel-only vs cand17 (loader e082e1bc...,
  ramdisk17, cmdline/identity same as a71-10).
  Outcome pending user manual reboot: ignition
  preboot lookups, flipping lines / off-branch
  diagnostic, post-fill scroll speed.
- CAND18 LOGS PULLED (2026-12-10, read-only
  from TWRP on user "in twrp"): staged sha
  c6842bb8... BYTE-IDENTICAL to staged15.log
  (cmp clean), panic sha f2392d46... identical
  to panic15. No flipping lines. Boot
  partition read-back head re-verified:
  43aa2bc4... = cand18 still in place.
  Verdict: cand18 has NOT booted yet (same
  as cand17 at its pull); logstore still
  holds cand15 ring. Duplicate staged18/
  panic18 scratch copies deleted.
- CAND18 USER REPORT (2026-12-10): user booted
  cand18 normally (after the identical-logs
  pull), saw a launchd panic on screen, and
  reports kernel logs still very slow once
  the screen fills (early pre-fill lines
  fast). Host re-pull after that boot: staged
  + panic regions STILL byte-identical to
  cand15 (sha c6842bb8/f2392d46) - write_logs
  to the boot partition did not happen for
  that boot (skipped or reset before return);
  partition-log capture is unreliable, screen
  report is the evidence. Boot partition
  re-verified cand18 43aa2bc4 at pull time.
- CAND18 DISPLAY POST-MORTEM (2026-12-10, host
  object disassembly): initialize_screen is
  passed flags 0x12 (VM_WIMG_INNERWBACK) in
  the object; early io_map path and late
  pmap_map wimg switch both handle it
  (PMAP_MAP_BD_WRITEBACK case -> attrindx 0 +
  SH_INNER, mov 0x300 in pmap.o); dc cvac
  present in video_console.o; later PE passes
  use NULL info and keep vinfo. So the
  cacheable mapping itself is in effect, yet
  post-fill lines stayed slow: the remaining
  per-line costs were the full-region dc
  civac sweep before each scroll copy and a
  dsb sy per painted character.
- CAND19 built (2026-12-10): kernel-only vs
  cand18 (loader e082e1bc..., ramdisk17,
  cmdline/identity same; payload a71-12
  ff3c39bc...). Kernel 405362da... EXIT=0:
  vc_scroll_up/down no longer dc civac the
  region before copying (vc ops are the only
  writers through the mapping in boot, lines
  already coherent; clean-after-copy kept so
  the panel sees fresh DRAM), vc_fb_clean_cell
  drops its per-char dsb sy (scroll clean
  follows every filled line). Settled into
  0002-platform-arm64.patch (hakios export).
  boot-phoenix19.img sha256
  0b266fe15907bdf479ae1a6e1d4443a1b5ff5185a1c
  bf01b0ede31a6f2990bcd (8558592 B), SimpleFb
  FD c7a3a013... Verify: bootimg ok, payload
  ok, independent parse ALL EXACT. NOT
  flashed: awaiting explicit user go for
  0b266fe1 exact sha. Expected: kernel scroll
  lines at early-line speed; launchd panic
  text still to capture (partition log write
  unreliable - screen report needed).
- CAND19 FLASHED (2026-12-10, user go): device
  RZ8N71R3BSA TWRP. Host sha256 re-verified
  0b266fe15907bdf479ae1a6e1d4443a1b5ff5185a1c
  bf01b0ede31a6f2990bcd (8558592 B). by-name/
  boot -> sda21 67108864 B. Pushed
  /tmp/cand19.img, device sha256 identical.
  dd bs=1048576 conv=fsync 8558592 B,
  DD_EXIT=0, sync. Read-back head sha256
  identical 0b266fe1... NO reboot sent.
  Payload a71-12: kernel-only vs cand18.
  Outcome pending user manual reboot: kernel
  post-fill scroll speed, launchd panic text.
- CAND19 USER PHOTO (2026-12-10,
  photo_2026-12-10_17-18-50.jpg): two text layers
  on screen. Bright text (kernel console) fast;
  dark doubled text updates ~1 fps, offset from
  the bright layer. Post-mortem (host source):
  MiniIOMobileFramebuffer::show writes frames to
  fBase = vinfo.v_baseaddr, the same cacheable
  inner-write-back DRAM mapping the kernel text
  console uses (initialize_screen), but never
  cleans caches after its writes (toPanel memcpy,
  drawRows direct stores). The panel reads DRAM,
  so driver frames reach it only as dirty lines
  evict: slow smearing driver surface over the
  text console's already-cleaned bright text.
  Kernel console cleans per char (dc cvac), hence
  bright/fast. No clean call existed anywhere in
  the driver file.
- CAND20 built (2026-12-10): driver-only vs
  cand19 (loader e082e1bc..., ramdisk17,
  cmdline/identity same; payload a71-13
  287b21c6...). Kernel 3f082078... EXIT=0
  (nice/-j2): MiniIOMobileFramebuffer gains
  fbClean() (dc cvac sweep + dsb sy, fb_clean
  tunable default on) called at the end of
  show() after copyBackBuffer() whenever the
  frame went to the boot framebuffer (not
  scanned out, not flipping's write-combine
  buffers). ponytail: whole-frame sweep per
  swap; written-row tracking only if profiling
  shows the cost. Host disassembly verified:
  dc cvac loop (+0x40, cmp/b.hs) inside
  IOMobileFramebuffer::show. Repack:
  tmp/work/repack20.py from a71-12 payload
  (kernel swapped, other entries byte-identical
  asserted) + boot_image_with on boot-phoenix19
  (front shim+SimpleFb FD and stock DTB
  byte-identical asserted on reparse).
  boot-phoenix20.img sha256
  7d6dc6afa7b9c001dd3357622bcc089973ac636601d56
  d0fe226f5d27cafda8f (8556544 B). Independent
  payload parse ALL EXACT. NOT flashed:
  awaiting explicit user go for 7d6dc6af exact
  sha. Expected: driver-presented text at full
  speed, no ghosting; kernel-vs-driver race
  gone once the driver owns the screen.
- CAND20 FLASHED (2026-12-10, user go): device
  RZ8N71R3BSA TWRP. Host sha256 re-verified
  7d6dc6afa7b9c001dd3357622bcc089973ac636601d56
  d0fe226f5d27cafda8f (8556544 B). by-name/
  boot -> sda21 67108864 B. Pushed
  /tmp/cand20.img, device sha256 identical.
  dd bs=1048576 conv=fsync 8556544 B,
  DD_EXIT=0, sync. Read-back head (8556544 B)
  sha256 identical 7d6dc6af... NO reboot sent.
  Payload a71-13: driver-only vs cand19
  (fb_clean sweep in show()). Outcome pending
  user manual reboot: driver text speed, no
  ghosting, launchd panic text.
- CAND20 USER REPORT (2026-12-10): "you fixed
  absolutely nothing" - screen unchanged after
  cand20 boot. Host post-mortem: A71 board.dts
  has flip-region but no scanout-pipe/ctl0, so
  flipping is off in flipStart and the sweep
  should run on every show(); gpu=0 makes
  MiniIOSurfaceDrawn return at once (BoardGPU),
  so the SWAP_GPU_MS wait is not it either.
  cmdline carries cpus=1: only one CPU runs, so
  the window server's software rendering (gpu=0)
  may itself swap at ~1 fps and the presenter
  was never the bottleneck. Unproven. Next:
  pull boot partition in TWRP after a cand20
  boot and read the driver's own fps/swap lines
  (show() logs frames + us-each every 5 s).
- CAND21 built (2026-12-10): loader-only vs
  cand20 (kernel 3f082078..., ramdisk17,
  cmdline/identity same; payload a71-14
  aa7fb777...). Loader rebuilt 364eccb8...
  (94720 B): echo_kernel_log now clears the
  screen via console_clear() before printing
  KERNEL LOG: (hakios 5284740c). Mechanism,
  host-proven from source: run.c prints
  "kernel returned" (894) then write_logs
  (916); A71 has no logdump partition, so
  write_logs takes the bio==NULL path and
  echoes (logstore.c:161). No clear_screen
  anywhere after jump_to_kernel. The kernel
  left its console glyphs in the GOP
  framebuffer (1080x2400 at 9c000000); the
  firmware ConOut echo draws a second text
  layer at its own offsets over them, and its
  scrolls pull the layers apart: the cand19
  photo's doubled/tripled text under the
  "kernel returned" / "KERNEL LOG:" header.
  Not WindowServer, not the presenter: the
  cand20 fbClean changed nothing because the
  garble is after kernel exit. Repack:
  tmp/work/repack21.py from a71-13 payload
  (loader swapped, other entries byte-identical
  asserted) + boot_image_with on boot-phoenix20
  (front shim+SimpleFb FD c7a3a013... and stock
  DTB byte-identical asserted on reparse).
  boot-phoenix21.img sha256
  b4870a0ac207a4a8d11b91e894ddf630ec47ca1fd31a
  877554fa09e7561e3cf7 (8556544 B). Verify:
  bootimg ok (simplefb_proven.fd), payload ok
  (--loader explicit), independent parse ALL
  EXACT. NOT flashed: awaiting explicit user
  go for b4870a0a exact sha. Expected: echoed
  kernel log single-layer and readable after
  kernel return; kernel-console slowness
  post-fill (cand18/cand19 report) unchanged
  by this, still open.
- CAND21 AUDIT (2026-12-10, two general
  subagents, host-only): loader fix complete
  on every reachable A71 path with a valid
  kernel log; bio==NULL always on A71
  (logdump absent, logfs never written), so
  all returns funnel through echo->clear.
  Remaining gaps only degenerate: null/bogus
  log (echo early-return, no clear, prints
  stay doubled), loader exception. Payload
  reparse: loader 364eccb8..., kernel/cmdline/
  identity/ramdisk identical to a71-13.
  Kernel-scroll audit: gc pixel-copy branch
  IS taken (enable after vcattach, buffer
  135x150 alloc succeeds or screen would not
  scroll at all); repaint fallback refuted.
  Per-line cost = copy + post-copy clean only,
  but executed copy volume is 4.0x nominal:
  stock video_scroll.c computes the bcopy
  length as a byte difference << 2, while
  vc_scroll_up/down pass end one scanline in
  longs past start, so each call copies 17280 B
  instead of 4320 B. Overlapping rewrites land
  on identical bytes (dst = src - constant),
  overshoot reads past the framebuffer end and
  writes into the freed bottom line that is
  cleared right after: picture stayed right,
  cost 41 MB copied per scrolled line. That is
  the post-fill slowness (pre-fill lines never
  scroll).
- CAND22 built (2026-12-10): cand21 loader
  (364eccb8...) + kernel video_scroll fix
  (hakios 215838c0, patch 0002; xnu tree
  2795af6). Kernel ccf05a29... EXIT=0
  (nice/-j2, THEOS/TOOLCHAIN=llvm). Repack:
  tmp/work/repack22.py from a71-14 payload
  (kernel swapped, other entries byte-identical
  asserted) + boot_image_with on boot-phoenix21
  (front shim+SimpleFb FD c7a3a013... and stock
  DTB byte-identical asserted on reparse).
  boot-phoenix22.img sha256
  33fa09b5a2ee1bc70754632b4f1ad54e3ec83f22d3f02
  e861d52b62481406330 (8556544 B). Verify:
  bootimg ok (simplefb_proven.fd), payload ok
  (--loader explicit), independent parse ALL
  EXACT. NOT flashed: awaiting explicit user
  go for 33fa09b5 exact sha. Expected: echoed
  log single-layer readable (cand21) and
  kernel scroll ~4x cheaper per line once the
  screen fills (10 MB copy + 10 MB clean).
  Supersedes cand21 unflashed.
- CAND22 USER TEST (2026-12-10, user flashed
  and booted it themselves): initial full
  screen write fast, scrolling ~1 fps. So the
  4x copy excess was not the main post-fill
  cost. Two further general-subagent audits
  (host-only): (1) presenter: no ~1 s sleep in
  show() on this config (flipping off, gpu=0
  fence skipped); ~1 fps = serialized CPU sum
  on cpus=1 (WS software render + drawLayer
  ~21 MB + copyBackBuffer + fbClean 162k dc
  cvac + ClearKept 11 MB bzero + 173k dc civac
  per frame), amplified by present() dropping
  swaps after 700 ms. Top removable cost:
  ClearKept write-back sweep is GPU-coherence
  only, pure overhead with gpu=0. (2) cache
  sweep codegen: vc_fb_cache_lines loop is
  tight (4 insns per 64 B line, inlined
  everywhere); ~1 s/line from the clean alone
  is implausible under normal timing (would
  need ~12k cycles/op); settlable only by the
  timing split below. CTR_EL0 line-size
  hygiene noted, expected zero effect here.
- CAND23 built (2026-12-10): loader degenerate
  clear fix (hakios 21670acc, loader d6a0e736...:
  clear once at same-core return merge and at
  run_on_other_cpu tail, screen_quiet-gated;
  echo clear kept) + kernel scroll timing
  diagnostic (hakios a969a0b7/43613161: branch
  counters pix/repaint/else, cntpct copy vs
  clean per scroll averaged over 60, one
  kprintf line per batch) + ClearKept civac
  skip when !hakios_gpu_ready() (hakios
  b5b0d739). Kernel ae6355eb... EXIT=0
  (nice/-j2; first build failed on counter
  declared after gc_scroll_down use, fixed).
  Repack: tmp/work/repack23.py from a71-15
  payload (loader+kernel swapped, other entries
  byte-identical asserted) + boot_image_with on
  boot-phoenix22 (front shim+SimpleFb FD
  c7a3a013... and stock DTB byte-identical
  asserted). boot-phoenix23.img sha256
  236fa296a81320578bd657a750dc6998ef71a4e9ceffa5
  ed36df7b806340f106 (8558592 B). Verify:
  bootimg ok (simplefb_proven.fd), payload ok
  (--loader explicit), independent parse ALL
  EXACT. NOT flashed by assistant: awaiting
  explicit user go for 236fa296 exact sha.
  Expected readouts: scrolltiming lines name
  the branch and split copy vs clean ticks;
  presenter fps line shows whether ClearKept
  skip changed frame rate. Supersedes cand22.
- CAND23 SUPERSEDED BEFORE FLASH (2026-12-10):
  host re-check caught the timing print
  deadlocking: vcputc_options holds vcputc_lock
  (non-recursive) across gc_putchar, which calls
  vc_scroll_up; the in-scroll kprintf would take
  the same lock on the same CPU and hang at the
  60th scroll. Fixed in cand24 by stashing the
  averaged batch and printing after unlock.
  Do not flash boot-phoenix23.img (236fa296...).
- CAND24 built (2026-12-10): cand23 loader
  (d6a0e736...) + kernel a4b82d83... EXIT=0
  (nice/-j2): deferred timing print (hakios
  eb6b2d73) + surfaceMemory write-back guards
  at kept-reuse and fresh-alloc sites (hakios
  5da87b57; both ordinary RAM, scanout slot
  reuse at MiniIOSurface.cpp:890 deliberately
  unguarded, surfaceSyncWithGPU already
  fence-gated). Repack: tmp/work/repack24.py
  from a71-16 payload (loader+kernel swapped,
  other entries byte-identical asserted) +
  boot_image_with on boot-phoenix23 (front
  shim+SimpleFb FD c7a3a013... and stock DTB
  byte-identical asserted). boot-phoenix24.img
  sha256
  bbda31642ec9eff0ac3ce5fd2764f276b63173e5864a
  60dcbd69920df4b6d89a (8558592 B). Verify:
  bootimg ok (simplefb_proven.fd), payload ok
  (--loader explicit), independent parse ALL
  EXACT. NOT flashed by assistant: awaiting
  explicit user go for bbda3164 exact sha.
  Supersedes cand23 (deadlock) and cand22.
- PRESENTER TUNABLES (2026-12-10, general
  subagent, host-only): fb_threads/fb_filter/
  fb_beat/fb_diff/fb_double/fb_queue/fb_clean
  are plain TUNABLE globals parsed at
  STARTUP_RANK_FIRST via PE_parse_boot_argn;
  payload cmdline reaches them verbatim
  (loader run.c commandLine build, 1024 cap;
  current cmdline 191 chars). Ranked for
  cpus=1/gpu=0: fb_filter=0 biggest saving
  (bilinear vertical+horizontal blend reads
  ~2x source rows; nearest halves it, visual
  only); fb_threads=1 free (default 4 spawns
  3 helpers on 1 CPU, joins pure overhead, no
  deadlock at 1); fb_clean=0 diagnostic only,
  NOT shippable (panel reads DRAM direct,
  dirty lines smear); fb_queue=1 halves
  pipelining (measured worse, never >2);
  fb_beat=1/fb_diff=1/fb_double=1 all harmful.
  Combined test cmdline appended after
  bootcpu=7: \" fb_threads=1 fb_filter=0\"
  (216 chars). Zero-code presenter test;
  attribute via driver 5s line \"us each in
  the driver\" (MiniIOMobileFramebuffer.cpp:
  2660-2665). Cand25 cmdline-only variant
  build delegated, sha pending.

- CAND25 built (2026-12-10): cmdline-only
  variant of cand24. Cmdline now ends
  bootcpu=7 fb_threads=1 fb_filter=0
  (216 chars). Repack: tmp/work/repack25.py
  from a71-17 payload (cmdline swapped,
  loader/kernel/identity/ramdisk asserted
  byte-identical) + boot_image_with on
  boot-phoenix24 (front shim+SimpleFb FD and
  stock DTB asserted byte-identical).
  boot-phoenix25.img sha256
  14f6889ed776237d6a87549b29cc4d0366f5cd7422
  ede5e0e82d740e94bd99cb (8558592 B). Payload
  a71-18 sha cc4eb52f... Verify: bootimg ok
  (simplefb_proven.fd), payload ok. NOT
  flashed by assistant: awaiting explicit user
  go for 14f6889e exact sha (alternative to
  cand24 bbda3164; cand25 adds only tunable
  test on top of cand24). Supersedes cand24
  if user prefers presenter test combined
  with scroll timing in one boot.

- CAND25 FB_FILTER AUDIT (2026-12-10, general
  subagent, host-only): NO BLOCKER, test as-is.
  Nearest math in bounds for 1125x2436 ->
  1080x2400 (last src col 1123, row 2434;
  trunc=floor both axes, strides not confused,
  blendRow NULL-safe in nearest). fb_filter
  scope = drawRows only (no other consumer;YUV
  path has own nearest). fb_threads=1: zero
  helpers spawned, all fHelperLock sleeps
  unreachable, no deadlock path. Visual risk:
  aliasing only (skip every ~24th col/~67th
  row), colours intact, no tearing structure.
  Caveat: scanout whole-screen frames bypass
  drawLayer (show 2427-2436) and both tunables
  (hardware QSEED bilinear) - if boot log shows
  scanout active, cand25 delta may be invisible
  on those frames by design. Scanout
  reachability audit delegated next.

- CAND24 TIMING AUDIT = BLOCKER (2026-12-10,
  general subagent, host-only): vcputc_lock
  deadlock fixed, but kprintf_lock deadlock
  remains. A71 has no PL011, so PE_kputc =
  console_write_unbuffered and kernel console
  defaults to video; a kprintf-originated
  scroll batch boundary reaches the deferred
  print while kprintf_lock is held
  (pe_kprintf.c:118-128) and the inner kprintf
  spins forever. DO NOT FLASH cand24/cand25
  kernels as-is if kprintf output is enabled;
  if suppressed, no deadlock but diagnostic
  invisible. Recursion/overflow/panic paths
  clean at cpus=1; multi-CPU pending race and
  branch-counter pollution during diagnostic
  print are cosmetic only. Smallest fix:
  snprintf to stack buffer + per-char
  console_write_unbuffered (misc_protos.h:247),
  bypassing kprintf_lock; guard branch[0..2]
  increments with !vc_t_printing. Fix delegated;
  cand26 rebuild to follow.

- SCANOUT REACHABILITY AUDIT (2026-12-10,
  general subagent, host-only): scanout
  UNREACHABLE on A71, 0% of frames. Double-
  locked: flipStart early-out (no scanout-pipe/
  ctl0 in board.dts, generator zeroes display
  table, flip_region dropped) so fFlipCount==0
  forever and MiniIOSurfaceSetScanout never
  called; plus gScanoutWidth stays 0 so no
  surface ever gets scanoutPhys. Cand25 delta
  fully interpretable: fb_filter/fb_threads
  apply to every WS frame. fbClean runs every
  frame on A71 (scanned always NULL). Watch-log
  strings: flipping off line (pipe 0x0 ctl 0x0
  region 0x0) expected; scanout pieces/flips
  lines must be absent. Compose-path audit
  delegated next.
- COMPOSE DIRECT-DST AUDIT (2026-12-10, general
  subagent, host-only): obstacle (a) stale
  device-memory readback assumption (FB:516-519)
  obsolete on A71 cacheable INNERWBACK fBase;
  (b) tearing residual bounded by scan pacing
  (fScanLate/lead counters are the proof);
  (c) fbClean ordering none; (d) fb_double/soft-
  light inactive on A71. 1-layer frames already
  direct today; >=2-layer compose+copy costs
  20.74 MB/frame extra (~39% of presenter
  traffic). Proposed gated experiment:
  fb_direct=1 skips compose only when whole &&
  !fDiff (persistent-buffer path untouched).
  Proof signals: panel scan boot line present,
  tl late counter baseline, 5s us/frame drop.
  Implementation delegated (default off).
- CAND26 KERNEL PATCH EXPORT AUDIT (2026-12-10,
  general subagent, host-only): c6aee225 export
  faithful. All 23 video_console.c hunks match
  current tree at stated offsets, no kprintf in
  timing block, snprintf+console_write_
  unbuffered present, branch guards present.
  No fresh-assemble drift risk. Kernel build
  pending fb_direct driver edit completion.
- CAND26 built (2026-12-10): kernel fix for
  kprintf_lock blocker (hakios c6aee225:
  snprintf+console_write_unbuffered timing
  print, branch guards) + fb_direct gated
  tunable default off (hakios 46a97b7f).
  Kernel 6a4beb39... EXIT=0 (nice/-j2).
  Repack: tmp/work/repack26.py from a71-18
  payload (kernel swapped only; cmdline
  fb_threads=1 fb_filter=0 kept, loader
  d6a0e736... unchanged) + boot_image_with
  on boot-phoenix25 (front shim+SimpleFb FD
  c7a3a013... and stock DTB asserted
  byte-identical). boot-phoenix26.img sha256
  e218f0a3da4e87d92dda3d44aa8e9481bfda5ce6e
  722f5a1dafcb9756019d740 (8558592 B). Payload
  a71-19 sha 61072e27... Verify: bootimg ok
  (simplefb_proven.fd), payload ok, parse ALL
  EXACT. NOT flashed by assistant: awaiting
  explicit user go for e218f0a3 exact sha.
  Supersedes cand24/cand25 (kprintf_lock
  deadlock kernels - do not flash those).
  Expected readouts: scrolltiming lines
  (branch + copy vs clean ticks), presenter
  5s us/frame with fb_filter=0/fb_threads=1,
  echoed kernel log single-layer (loader
  funnel clear, cand21+21670acc).
- CONSOLE_WRITE LOCK AUDIT (2026-12-10, general
  subagent, host-only): console_write_
  unbuffered SAFE for cand26 in all contexts
  (kprintf-origin, replay, panic, interrupt).
  Chain takes only vcputc_lock per char after
  outer unlock, never kprintf_lock/log locks,
  no sleep (poll=true), recursion depth <=2
  with vc_t_printing guard intact, emits after
  console_suspend in panic. Residuals all
  pre-existing (interrupt reentry, multi-CPU
  bool race cosmetic). No blocker to cand26.
  Cand27 fb_direct=1 cmdline variant build
  delegated as preparation only.
- CAND26 INDEPENDENT IMAGE AUDIT (2026-12-10,
  general subagent, host-only): YES = cand25 +
  kernel-only swap (+192 B). Front/FD and DTB
  byte-identical, loader/cmdline/identity/
  ramdisk identical, kernel26 strings:
  scrolltiming x1, fb_direct x1 (absent in
  cand25 kernel), fb_threads/fb_filter x1.
  Harness payload ok, bootimg ok (rerun).
  Ready for user go on e218f0a3 exact sha.
- CAND27 built (2026-12-10, preparation only):
  cand26 + cmdline fb_direct=1 appended (229 B
  incl NUL). Repack tmp/work/repack27.py from
  a71-19 payload (cmdline only swapped, others
  asserted identical) + boot_image_with on
  boot-phoenix26 (front/DTB asserted identical).
  boot-phoenix27.img sha256
  fffbf48ac41512b3cb700b143ab1a1e9a63ad9ecbbfa
  a8514d6d42145e3552a7 (8558592 B). Payload
  a71-20 sha 10959931... Verify payload ok,
  bootimg ok. NOT flashed: test only after
  cand26 outcome, awaiting explicit user go
  for fffbf48a exact sha at that time.
- CAND26 FLASHED (2026-12-10): user go given
  for cand26 e218f0a3... Flash via TWRP adb
  per boot-test.sh flash() pattern: serial
  RZ8N71R3BSA recovery, model a71, boot
  /dev/block/sda21 (64 MiB >= 8558592 B).
  adb push to /tmp, on-device sha256 matched,
  dd bs=1M + sync, readback sha256 identical
  e218f0a3... verified, temp removed. No reboot
  sent by assistant. Awaiting user manual
  reboot outcome: scrolltiming lines, scroll
  speed post-fill, echoed log single-layer,
  presenter fps with fb_filter=0/fb_threads=1,
  launchd panic text.
- FB_DIRECT STATE AUDIT (2026-12-10, general
  subagent, host-only): NO BLOCKER for cand27
  fb_direct=1. fBackBuffer/fComposing reset
  every show (tail restore), no stale leak
  direct-after-composing, alloc-after-direct
  safe (bzero full panel), no early return
  skips restore, single presenter thread under
  fLock, redrawForLight NULL-guarded and
  unreachable in A71 config. Optional hardening
  noted (head-reset fBackBuffer if fComposing),
  not required.
- CAND27 INDEPENDENT IMAGE AUDIT (2026-12-10,
  general subagent, host-only): YES = cand26 +
  cmdline-only (+12 B, fb_direct=1). Front/DTB
  identical, kernel/loader/identity/ramdisk
  identical. Harness payload ok, bootimg ok
  rerun. Ready when user asks.
- SCROLLTIMING READOUT GUIDE (2026-12-10, general
  subagent, host-only): CNTPCT raw 19.2 MHz
  (ms = ticks/19200; advertised 24 MHz is iOS
  compat fake, vc_t_now reads raw cntpct).
  Healthy total copy+clean 192k-576k ticks
  (10-30 ms); ~1 s/line = 19.2M ticks summed.
  >=80% share = copy-bound or clean-bound;
  T<=30 ms with slow wall = neither, cost
  outside timers (paint/producer/lock).
  Clean line pix=60 repaint=0 else=0; repaint>0
  flags fallback; zero lines + slow = repaint
  likely exclusive. Timers bracket inside
  vc_scroll_up only, producer gaps excluded.
  Presenter 5s line: us-each vs fps/gave-up/
  late-self distinguishes driver-bound from
  WM-render-bound; threads=1 may raise us-each
  yet raise fps (contention relief).
- USERSPACE LOG ON SCREEN - MECHANISM (2026-12-10,
  general subagent, host-only): same GOP FB, two
  writers, late handoff. Kernel printf and
  userspace /dev/console writes funnel into same
  vc text console (cnwrite->kmwrite->console_write
  ->vcputc_options->v_baseaddr). Presenter start()
  takes NO ownership; handoff (PE_initialize_
  console graphics+release screen, gc_enabled=FALSE)
  fires only at first drawn frame in show().
  Until then init pid1 dup2s /dev/console to 0/1/2
  and mkjobs.py gives EVERY Darwin job
  StandardOut/ErrorPath=/dev/console, so daemon
  flood paints over/interleaves kernel log on vc.
  After first frame both kernel and userspace
  screen output gated off (msgbuf/loader log only).
  No shared lock presenter vs vc; in-flight batch
  races handoff window. Fix delegated: job
  stdout/stderr off /dev/console (launchd own fd2
  stays), kernel log sole screen until WS frame.
- SCANOUT AUDIT CORRECTION (2026-12-10, general
  subagent, host-only): prior unreachable
  conclusion WRONG mechanism. MDP values exist:
  HD a71/soc.dtsi scanout-pipe VIG0 0xae05000,
  ctl0 0xae02000, intf1 0xae6b800 (stock DTB
  verified), flush-bit 0, dsi0 0xae94000;
  generated hakios board_table.h:22 carries
  .display{...flip_region=0x1700000}. Driver
  pipeScaled/flushAddress/QSEED code exists.
  Real blockers ranked: (1) fIntfIndex=55 UB
  shift FB:1051/1294 - needs measured stock
  INTF flush-bit enum, do not invent; (2)
  runtime gates device-only: GDSCR assumed on,
  MDP clocks firmware-left, SSPP fetch must
  equal 0x9C000000 (SimpleFb FD never inits MDP
  - custom DisplayDxe FD build is flashed-one
  difference); (3) MDSS SMMU/VBIF programming
  absent; (4) DSI/panel init absent by design.
  First proof needed: flipping-off log line
  values from a cand19+ boot echo. Gate
  reconciliation audit delegated.
- CONSOLE ROUTING FIX (2026-12-10): mkjobs.py
  job StandardOut/ErrorPath /dev/console ->
  /dev/null (hakios ba4da163; named + --rest
  jobs). launchd fd2 stays console; os_log/ASL
  unchanged; bare stdout/stderr dropped by
  design. No qualifying writable log file exists
  in-repo (checked varskel/init mounts). Mirror
  in hakios-devices/userland + hand plists
  completeness delegated. Needs userland plist
  regen + ramdisk repack for device (no kernel
  rebuild). Cand28 = cand26 kernel/loader +
  regenerated ramdisk with this fix, combined
  with fb_direct test decision after cand26
  outcome + flipStart gate verdict.
- FLIPSTART GATE RECONCILED (2026-12-10, general
  subagent, host-only): Audit B right. Built
  table (hakios/build/boards/board_table.h:22,
  sha 7ee0d58f all copies) has intf 0xae6b800
  pipe 0xae05000 ctl0 0xae02000 region
  0x1700000. Gate1 fb_flip/table PASS (default
  fb_flip=1, no token in cand26 cmdline). Gate3
  count=2 PASS. First possible fires: gate2
  clock (GDSC mdss read-only check adreno.c:
  4356-4358, never powered on) then gate5
  fetch-verify SSPP_SRC0_ADDR==v_physaddr -
  both device-only, depend on XBL DisplayDxe
  leftover state surviving SimpleFb FD (zero
  MDP/DSI/clock access) + loader. Custom-display
  FDs exist on disk: uefi Build b6444955
  (DisplayDxe+CPR, ==cand11/12), tmp displaydxe
  0e7d27eb/3fa55a2b/db92cd71. Decisive evidence:
  first flipping: line in boot echo (off operands
  / no clock / fetches-not-framebuffer / success
  frames shown through pipe). FD-swap cand28
  build delegated (host only, no flash).
- CONSOLE ROUTING COMPLETE (2026-12-10): hakios
  common authoritative for A71 payload (devices
  userland mirror does not feed it; sync via
  common->devices merge). Hand plists demo/wifi/
  thermald/varstore /dev/console->/dev/null
  (hakios f144195e). demo.plist ships in A71
  small image. Ramdisk regen delegated:
  mk-ramdisk-userdata.py + repack-userdata.py
  -> cand29 payload candidate (no kernel rebuild).
- CAND28 built (2026-12-10, preparation): cand26
  payload in DisplayDxe FD front. FD uefi Build
  SILICIUM_UEFI.fd sha b6444955... (DisplayDxe+
  CPR proven FVMAIN.inf:64,74; == cand11/12 uefi;
  verify.py fd ok). Swap via mkboot.pack(shim464,
  newFD, dtb26, payload26) inverse of boot_image_
  with. boot-phoenix28.img sha256
  100ba02acdbd477c8edd98c8435321fb3ed8fc0c216a1
  c2cb6de18ca08ca026e (8656896 B). Payload a71-19
  byte-identical, DTB identical, shim identical.
  Verify bootimg ok with b6444955 FD; with
  simplefb_proven.fd 4 mismatches (proves swap).
  NOT flashed: awaiting user decision/go for
  100ba02a exact sha. Risk: different firmware
  display path than proven SimpleFb - test only
  after cand26 outcome read.
- CAND28 INDEPENDENT FD AUDIT (2026-12-10, general
  subagent, host-only): YES = cand26 shim+payload
  +DTB identical, FD swap only (same 3145728 B,
  shim ARMd fd_base/size valid unchanged). Header
  kernel_size/id differ only (gzip-driven). Harness
  bootimg ok with DisplayDxe FD, 4 mismatches with
  SimpleFb; verify.py fd ok on chosen FD.
- CAND29 built (2026-12-10, preparation): cand26
  + regenerated ramdisk demo.plist off console.
  Ramdisk abb3d0e4... (8388608 B, deterministic:
  control run reproduced f7f620fd exactly; only
  demo plist 2 lines changed, extracted proof
  /dev/null x2 /dev/console x0). Payload a71-21
  sha 6a0ec16f... loader/kernel/cmdline/identity
  identical cand26. boot-phoenix29.img sha256
  e46959bc9d2f829da15397ca32e00811d6e0626747c861
  9e3d0944699f33291a (8558592 B), front/DTB
  identical. Verify payload ok, bootimg ok.
  NOT flashed: next safe incremental test after
  cand26 outcome (kernel log should stay sole
  screen until WS first frame).
- CAND28 DO NOT FLASH (2026-12-10, general
  subagent, host-only): DisplayDxe GOP mode
  info broken in stock binary - QueryMode/Mode
  copy shifted one dword (entry stride4096/
  w1080/h2400/PF1 read externally as 4096x1080,
  PF=2400, PPL=0). Loader reads current mode
  only -> SCREEN stride 0 -> kernel zeroed video,
  serial fallback, no UART on A71. flipStart
  never reached (start returns false first).
  Same FD b6444955 already failed on device as
  cand12 (user ban outcome, no resolution).
  ConOut also degraded (clear rejected, glyph
  clip). DisplayDxe does init MDP/DSI/GDSC, but
  geometry break makes cand28 untestable. Real
  fix alternatives audit delegated: (a) binary-
  patch DisplayDxe mode copy, (b) kernel-side
  GDSC-on + VIG0 fetch programming on SimpleFb
  path. Do not flash boot-phoenix28.img.
- CAND29 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand26 + ramdisk
  only. Boot container byte-identical; small
  container all files same except demo plist
  (/dev/null x2). Harness payload/bootimg ok
  rerun. Ready for user go on e46959bc.
- CAND30 built (2026-12-10, preparation): cand29
  + cmdline fb_direct=1 (229 B). Payload a71-22
  sha 0614d39a... only cmdline changed vs a71-21
  (ramdisk abb3d0e4 kept). boot-phoenix30.img
  sha256 2d8b31417b7d9a1ea88e6102ef207fe299e38
  209fab5635ff21cef3168ced198 (8558592 B). Verify
  payload ok, bootimg ok. NOT flashed: combined
  safe test (console routing + fb_direct +
  timing) for user go on 2d8b3141 exact sha.
- CAND30 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand29 + cmdline
  only (fb_direct=1). Front/DTB/other entries
  identical. Harness payload/bootimg ok rerun.
  Multi-core test next: cand31 = cand30 with
  cpus=1->cpus=8 single char (loader more_cores,
  kernel topology honors cpus=N; software render
  serialized on 1 core is main userspace cost).
- CAND31 built (2026-12-10, preparation): cand30
  + cpus=1->cpus=8 single char (229 B cmdline).
  Payload a71-23 sha f01590c7... only cmdline
  changed. boot-phoenix31.img sha256
  0bed858f4836c2d543742fc6f6eeb369c3aa80d4f133
  628526863176c5e5f010 (8558592 B). Preflight:
  loader more_cores run.c:169,357-362; kernel
  topology machine_routines.c:1215,1265-1270,
  cpus=8 comment :1156-1159. FLAG: SMP on A71
  untested on device (no cpus>=2 boot recorded).
  Verify payload/bootimg ok. NOT flashed:
- SCANOUT PATH DESIGN (2026-12-10, general subagent,
  host-only): Rank A kernel-side > B DisplayDxe > C loader.
  A1 GDSC-on measured: dispcc 0xaf00000 (stock DTB),
  GDSCR 0xaf03000 (ClockDxe table mdss_core_gdsc, cross-
  validated cx/gx offsets); on-seq clear bit0 + poll bit31
  (ClockDxe ops vtable, camera.c:804-822 precedent).
  Insert adreno.c:4356-4358 replace fail-if-off.
  A2 fetch-write FB:1056-1066: keep pre-read log, write
  SRC0_ADDR=v_physaddr, re-read verify. Guard: fIntfIndex
  computed 55 UB shift FB:1051 - add >31 off-guard until
  CTL_INTF_FLUSH bit measured (display_probe ctl read).
  FLAG dispute: shifted-GOP claim vs EFI ABI re-derivation
  (Version dword omitted earlier) - cand28 stays DO NOT
  FLASH until emulation/loader-print resolves. B patch
  premise flawed; pin {4096,1080} suspect instead.
  Implementation slice A delegated (no build/commit).
- CAND31 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand30 + 1 byte
  (cpus 1->8). Payload diff count 1, front/DTB/
  other entries identical. Harness payload/
  bootimg ok rerun. Ready for user go on
  0bed858f exact sha (SMP untested flag stands).
  GOP dispute resolution delegated: host
  emulation/disasm of DisplayDxe populate+
  QueryMode vs shifted-mode claim.
- CAND32 built (2026-12-10, preparation): cand31
  + slice A kernel c65ff20e... (hakios d1b9f5b0:
  GDSC-on adreno.c:4356-4362, intf>31 guard +
  SRC0_ADDR write FB). Build EXIT=0, assembled
  copy + strings unmeasured proof. Payload
  a71-24 sha 87124993... only kernel changed.
  boot-phoenix32.img sha256
  5025a53d30f7cac8478efc3c48116fb53e2f098d3d83
  ccd2395be4d4b1f61e2 (8558592 B). Verify ok.
  NOT flashed: expected flipping line = flush
  bit (55) unmeasured off if GDSC gate passes.
- CAND32 FLASHED (2026-12-10): user go, exact sha
  5025a53d... TWRP adb serial RZ8N71R3BSA
  (model a71, boot /dev/block/sda21): pushed
  /tmp/boot-a71.img device sha matched, dd
  bs=1M + sync, readback sha identical
  5025a53d..., temp removed. NO reboot sent.
  Independent audit still running at flash.
  Awaiting user manual reboot outcome: SMP
  boot (cpus=8) first - hang/panic there =
  SMP issue, fallback cand29/30. Then check:
  scrolltiming lines, flipping: line (expect
  flush bit (55) unmeasured: off if GDSC gate
  passed, else no clock: off), presenter fps
  line, launchd panic text.
- CAND32 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only, post-flash): YES = cand31
  + kernel-only slice A. Front/DTB/entries
  identical except kernel c65ff20e. Strings
  proof: unmeasured x1 in cand32 kernel, x0 in
  cand31 control. Assembled adreno.c == hakios
  canonical (38d185ac). Harness ok rerun.
  Next: intf flush-bit measurement prep audit
  delegated (display_probe ctl read check).
- CAND32 USER REPORT (2026-12-10): STUCK at boot
  on screen line: GenericARMCPU: cpu 0 (phys id
  0x700) registered. First cpus=8 boot ever;
  all cpus=1 boots reached userspace. Hang is
  at secondary-CPU bring-up, long before
  display/GDSC/fb code runs - slice A exoner-
  ated by position, cpus=8 implicated. Recovery
  path: user power-cycles to TWRP manually,
  flash cand30 (cpus=1, 2d8b3141...) on exact-
  sha go. SMP bring-up audit queued after
  running subagents finish.
- GOP DISPUTE RESOLVED (2026-12-10, general subagent,
  host-only disasm): Claim 2 survives, Claim 1 falls.
  DisplayDxe QueryMode copies 36B from entry+0x58:
  external = Version4096(garbage,unread) H1080 V2400
  PF1 masks{0xff0000,0xff00,0xff,0} PPL1080. Loader
  SCREEN={base,1080,2400,4320}, NO stride-0/zeroed
  video. cand28 zeroed-video conclusion FALLS.
  Real cand28/cand12 blocker: PCD pin {4096,1080}
  (a71.dsc:116-117) != QueryMode {1080,2400} ->
  GraphicsConsole CheckModeSupported loops ~4B vs
  MaxMode=-1 -> DXE hang before loader. Fix = pin
  {1080,2400} only, rebuild FD, no binary patch.
  cand28 as-built STILL do-not-flash (pin hang).
  Device: cand32 hung at cpus=8 bring-up, no adb
  in hung boot. Recovery: manual TWRP + cand30
  reflash on exact-sha go. SMP audit delegated.
- CAND32 SMP HANG - HOST CHAIN (2026-12-10, parent
  inline audit): GenericARMCPU::start prints at
  registration; DT order = boot core first
  (run.c:630-661: 7,6,5,4,3,2,1), so cpu0 line
  first, hang inside NEXT nub registration:
  ml_processor_register (machine_routines.c:1843)
  -> processor_boot -> psci_smp_start_cpu(1)
  -> SMC CPU_ON phys 0x600 to loader trampoline
  secondary_cpu_entry (othercore.c:48-127).
  MPIDR packing OK: loader+DT use Aff1 numbering
  (boot phys 0x700 proven), start.s compare
  MPIDR&0xFFFFFF matches. psci wait has 5s
  timeout+printf (psci_smp.c:287-320): no print
  on screen => SMC CPU_ON itself likely never
  returns under Gunyah, or secondary spins in
  trampoline/kernel-entry before RUNNING stage.
  Next isolation: cpus=2 candidate (only phys6
  secondary) after SMP subagent audit lands.
- INTF FLUSH BIT PREP (2026-12-10, general subagent,
  host-only): verdict (c) - bit in NO in-tree source.
  display_probe gated off (boot-arg opt-in), wrong
  ctl base hardcoded 0xae16000 vs real 0xae02000,
  trigger-bit read uninterpretable (consumed at
  frame start; >=120 frames later reads 0). Stock
  DTB: bases/types only, zero flush props. Need
  sm7150 dpu_catalog INTF enum, not vendored on
  disk. Slice B ready: board.h intf_flush_bit +
  boards.py emit + soc.dtsi prop, baseline record
  FIRST (measured-source rule), FB formula replaced,
  >31 guard kept. Cand33 cpus=2 isolation build
  delegated (cand30 base, no slice A kernel).
- CAND33 built (2026-12-10, preparation): cand30
  + cpus=1->cpus=2 single char. Tests ONE
  secondary: physical core6 only (loader order
  7,6,...; kernel cap reserves boot slot).
  Payload a71-25 sha 2edf8675... only cmdline
  changed (17af3177...). boot-phoenix33.img
  sha256 b0f1ccd6599c868f92e18c2bf16a57e8a915
  72de888dfe46d49178ec000c9053. Verify ok x2.
  NOT flashed: device still hung on cand32,
  TWRP rescue first, then go on exact sha.
- CAND33 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand30 + cpus=2
  single byte. Front/DTB/entries equal except
  cmdline. Harness ok rerun. Ready for exact-
  sha go from TWRP (device still hung on
  cand32). On-disk sm7150 dpu catalog search
  delegated for intf flush bit measured source.
- SMP AUDIT (2026-12-10, explore subagent, host-only):
  hang inside first secondary registration: SMC
  CPU_ON phys 0x600 never returns, or secondary
  wedges shared console before the 5s timeout
  print. Pure no-arrival cannot freeze (bounded
  poll+printf psci_smp.c:287-316). Loader admits
  cores on AFFINITY_INFO off OR not-supported
  (-1 blind admit, run.c:650). Cand33 cpus=2
  decisive next; diagnostic pre-SMC screen-
  printf candidate delegated (separates SMC
  hang vs console wedge in one boot).
- INTF FLUSH BIT FOUND (2026-12-10, general subagent,
  host-only): DSI0/intf1 = BIT(1) 0x2. Primary: stock
  downstream 4.14 A71 kernel on disk (enum INTF_1 +
  intf_flush_tbl index 1). Mainline sm7150 catalog
  corroborates. Caveat: stock-source not device-
  measured; recorded in hardware-baseline.md FIRST.
  Slice B queued after cand34 kernel build (same
  tree, no concurrent kernel builds).
- CAND34 built (2026-12-10, preparation): cand33
  payload + diagnostic kernel babbde74... (psci_smp.c
  +2 screen printf around SMC CPU_ON, xnu cf30ea9).
  Only kernel entry changed vs cand33. Image
  boot-phoenix34.img sha256 bc823fdd0041194975c3
  372b4e6be53bbbc7161ace5ea99ec568b43af13a4dda.
  Verify ok x2. Readout: freeze after "-> firmware"
  = SMC never returns; "returned" line = SMC back,
  hang later. NOT flashed (device still hung).
  Slice B (intf_flush_bit=1) build delegated next.
- SLICE B implemented (2026-12-10): intf_flush_bit
  board-named (field + boards.py fail-loud emit +
  FB use, >31 guard kept), A71 soc.dtsi prop = 1.
  Generated A71 table row .intf_flush_bit = 1.
  CAND35 built: cand30 payload (cpus=1) + slice
  A+B+diagnostic kernel 5bc6fb3a... only kernel
  entry changed. boot-phoenix35.img sha256
  d1bfbbbadcc21e8d77733367a33e56c7998d4eabad52abd1c491cc8d50380cad
  Payload a71-27 e302b24b... Verify ok x2. NOT
  flashed: device still hung on cand32. TWRP order:
  cand34 (SMP answer) then cand35 (flipping readout).
- CAND35 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand30 + kernel-only
  swap (5bc6fb3a...). Front/DTB/other entries
  identical. Generated board_table (deps+tree
  copies): A71 .intf_flush_bit = 1; hakios/build
  copy stale without field. Kernel strings:
  unmeasured guard 1x, psci CPU_ON prints 2x.
  Harness ok rerun. Cand36 prep delegated:
  cand35 kernel + cmdline cpus=8 (next step
  after cand34 readout). Device still hung.
- CAND36 built (2026-12-10, preparation): cand35
  + cmdline cpus=1->cpus=8 single byte. Kernel
  5bc6fb3a... (slice A+B+diagnostic) unchanged;
  only cmdline entry changed. Image
  boot-phoenix36.img sha256
  d51ce812f3580561229a694d4b0921007569408670a54afbea3eefdfc69d3f2e
  Payload a71-28 391bf512... Verify ok x2. NOT
  flashed: pending cand34 readout (SMC hang
  blocks cpus=8 until fixed). Audit delegated.
- CAND36 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand35 + cpus=8
  single byte. Front/DTB/entries equal except
  cmdline. Harness ok rerun. Host queue complete:
  cand34 (SMP diagnostic cpus=2), cand35 (flipping
  cpus=1), cand36 (cpus=8). All await user manual
  TWRP rescue from hung cand32; flash each only
  on exact-sha go, assistant never reboots.
- CAND34 FLASHED (2026-12-10): user go, TWRP adb
  RZ8N71R3BSA recovery confirmed (twrp_a71).
  Push sha, dd to boot, sync, readback sha all
  identical bc823fdd... Temp files removed.
  No reboot sent by assistant. Awaiting user
  manual reboot outcome: psci CPU_ON screen
  lines (freeze after "-> firmware" = SMC never
  returns; "returned" line = hang after SMC),
  cpu registered lines, how far boot reaches.
- CAND34 OUTCOME (2026-12-10, user report): screen
  frozen after psci CPU_ON "-> firmware" line, no
  "returned" line ever. H1 CONFIRMED: SMC CPU_ON
  to phys 0x600 never returns (or returned-printf
  wedged instantly; SMC hang primary). Next:
  cand37 diagnostic - AFFINITY_INFO + VERSION
  screen prints before CPU_ON (off-state of core6
  + kernel SMC conduit sanity in one boot).
- CAND37 built (2026-12-10, preparation): cand34
  payload (cpus=2) + kernel 300c0acd... (AFFINITY_INFO
  screen probe before CPU_ON, entry/context printed;
  slice B source also in this kernel). Only kernel
  entry changed vs cand34. Image boot-phoenix37.img
  sha256 904852360b86766ee9f05c0437e3d001ea9906b88a819c7c95ca175fc108af38
  Payload a71-29 a82e2b59... Verify ok x2. NOT
  flashed: device frozen on cand34 screen; needs
  manual TWRP + exact-sha go. Audit delegated.
  Note: xnu tree auto-committed affinity edit in
  overlay commit e6859d2 at build; repo copy
  committed hakios (see log).
- CAND37 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand34 + kernel-only
  swap (300c0acd...). Front/DTB/entries identical
  except kernel. Strings: AFFINITY_INFO prints 2x,
  CPU_ON entry/context format 1x, old plain format
  absent. Harness ok rerun. Device confirmed in
  TWRP via adb (RZ8N71R3BSA recovery) at audit end;
  flash on user exact-sha go only.
- CAND37 FLASHED (2026-12-10): user go, TWRP adb
  re-verified (RZ8N71R3BSA recovery, device a71).
  Push sha, dd to boot, sync, readback sha all
  identical 90485236... Temp removed. No reboot
  sent by assistant. Awaiting user manual reboot
  outcome: AFFINITY_INFO returned value (0=on,
  1=off, 2=on-pending, neg=error) or freeze line,
  then CPU_ON entry/context line + returned.
- CAND37 OUTCOME (2026-12-10, user report):
  AFFINITY_INFO returned 1 = PSCI_AFFINITY_OFF.
  Core6 IS off (loader admit correct) and kernel
  SMC conduit works (AFFINITY_INFO SMC returned).
  Hang isolated to CPU_ON call itself: entry/
  trampoline suspect. Next: cand38 direct kernel
  entry test (skip loader trampoline, CPU_ON to
  LowResetVectorBase ctx 0), prepared host-side.
- CAND38 built (2026-12-10, preparation): cand37
  payload (cpus=2) + kernel 49f67332... (loader
  trampoline bypassed: secondary-entry forced 0,
  CPU_ON direct to LowResetVectorBase ctx 0).
  Only kernel entry changed. Image sha256
  63fb1ed0447f80536a27e98c8942649cc7579462665c55149921dc9e23ff19be
  Payload a71-30 8171d5bd... Verify ok x2.
  Device already in TWRP (adb confirmed). Audit
  delegated; flash on exact-sha go after YES.
- CAND38 FLASHED (2026-12-10): user go, TWRP adb
  re-verified (RZ8N71R3BSA recovery a71). Push sha,
  dd, sync, readback sha identical 63fb1ed0...
  Temp removed. No reboot sent. Independent audit
  was still running at flash time (user go).
  Awaiting user manual reboot: AFFINITY_INFO 1,
  CPU_ON entry==context (kernel PA) ctx 0, CPU_ON
  returned line?, cpu 1 registered / not joined.
- CAND38 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only, completed after flash):
  YES = cand37 + kernel-only swap (49f67332...).
  Front/DTB/entries identical except kernel.
  AFFINITY_INFO strings 1x each. Harness ok.
  Flash integrity already proven by device-side
  push sha + readback sha identical at dd time.
- CAND38 OUTCOME (2026-12-10, user report):
  psci CPU_ON cpu 1 (MPIDR 0x600) entry
  0xf7572000 context 0x0 -> firmware, then
  returned 0. DIRECT kernel entry works at SMC
  level; loader trampoline entry was the hang
  (AFFINITY_INFO=1 off + conduit ok already proven).
  Awaiting: cpu1 registered / has-not-joined
  timeout / boot continues. Cand39 prep (cpus=8
  on cand38 kernel) delegated host-side.
- CAND38 OUTCOME 2 (2026-12-10, user report):
  screen FREEZES after CPU_ON returned 0. SMC
  direct-entry success, then secondary/boot wedge
  before any poll-timeout or cpu1-registered line
  (console lock wedge by starting secondary prime
  suspect; PAC-key setup was trampoline job).
  Next: cand40 = trampoline with CORRECT PA
  (loader VA->PA for secondary-entry DT prop) +
  restored loader-entry use in kernel. Loader PA
  mechanism inspection delegated parent-inline.
- CAND39 built (2026-12-10, prep, NOT flashed):
  cand38 + cpus=8 single byte. Image sha256
  7bbd4ba59a03702f13c898741587de21cdfe7561cc03e687c71452a04ecc29fc
  Verify ok x2. Next-step superseded by cand40
  diagnostic (cand38 froze after returned 0).
- LOADER ENTRY VA (2026-12-10, host objdump):
  loader.efi .text VMA 0xa1001000, .reloc present:
  runtime address is load-relocated VA. DT
  hakios,secondary-entry passes that VA; PA only
  if UEFI identity-maps. Trampoline SMC hang vs
  direct-entry freeze remain separate suspects.
- CAND40 delegated: poll-loop stage screen prints
  + bounded GICR_WAKER spin (gic_v3_irq.c:536).
- CAND40 built (2026-12-10, prep): cand38 payload
  (cpus=2) + kernel 0697d37c... (poll-loop stage
  screen prints + bounded GICR_WAKER spin with
  wake-timeout kprintf; direct-entry kept). Only
  kernel entry changed. Image sha256
  105d40a67e844dd47110ab7bfd78329797379b899f4cefd19f46bfe88944fb39
  Payload a71-32 ef2f4218... Verify ok x2.
  Device in TWRP (adb live RZ8N71R3BSA recovery).
  Audit delegated; flash on exact-sha go after YES.
- CAND40 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand38 + kernel-only
  swap (0697d37c...). Front/DTB/entries identical
  except kernel. New strings stage/timeout 1x each,
  AFFINITY_INFO 1x each. Harness ok x2. Ready for
  flash on user exact-sha go.
- CAND40 FLASHED (2026-12-10): user go, TWRP adb
  re-verified (RZ8N71R3BSA recovery a71). Push sha,
  dd, sync, readback sha identical 105d40a6...
  Temp removed. No reboot sent. Awaiting user
  manual reboot: psci stage lines, gic wake
  timeout?, cpu1 registered/not-joined, last line.
- CAND40 OUTCOME (2026-12-10, user report): screen
  shows psci cpu 1 stage 1 only so far. Stage 1 =
  PSCI_SMP_CPU_ASKED, stored by BOOT cpu before
  CPU_ON (psci_smp.c:260) - proves nothing about
  secondary. Stage 2 (IN_KERNEL, arm_init.c:818)
  NOT seen: secondary never reached arm_init_cpu
  C code via direct entry. No wake-timeout line,
  no fault line, no has-not-joined line reported
  yet. Clarification pending: frozen at stage 1
  vs poll timeout advancing boot.
- CAND40 OUTCOME 2 (2026-12-10, user clarified):
  screen FROZEN at psci cpu 1 stage 1. Boot cpu
  never prints has-not-joined after poll deadline
  and secondary never sets stage 2. Boot-cpu wedge
  after stage-1 printf (poll loop / next printf) +
  secondary never reaching arm_init_cpu:818 are
  the two facts to explain host-side. User directive:
  solve multi-cpu WITHOUT more flashes first;
  host source analysis only until a proven fix.
- STALE AUTOMATION PAUSED (2026-12-10, user directive):
  hakios-display-work-reminder-5min (aut_260883d8...,
  every 5 min) was the source of the repeated stale
  CAND19 state injections. Paused via automation.pause;
  status=paused, settings kept, resumable. No longer
  injects. Other projects automations untouched.
- SMP ENTRY CONTRACT AUDIT (2026-12-10, host-only
  subagent A, source evidence):
  (b) TRAMPOLINE hang mechanism: secondary_cpu_entry
  (othercore.c:112-123) makes nested PSCI_VERSION
  SMC/HVC from woken core while boot cpu CPU_ON SMC
  still in flight. Working other_cpu_entry makes NO
  firmware call. Matches cand37 never-returned SMC.
  (a) DIRECT hang mechanism: no PAC key preload on
  direct path (boot core pac.c:284, othercore_boot
  othercore.c:172-176 preload; direct: none,
  context 0). common_start loads keys late
  (start.s:974) after enabling PAC; signed/unsigned
  LR mismatch + post-VBAR-switch fault blind spot
  (start.s:933) = silent stage-1 freeze.
  Fix design: remove nested SMC block from
  trampoline; restore kernel loader-entry use
  (undo psci_smp.c:178 zeroing). Map/freeze
  audit (subagent B) still running.
- SMP MAP/FREEZE AUDIT (2026-12-10, host-only
  subagent B, source evidence): mapping CONFIRMED
  phys6=logical1 (run.c DT order boot-first,
  machine_routines.c:1265-1281, GenericARMPE). No
  numbering fix warranted. Boot freeze top cause:
  poll-loop delay_for_interval (psci_smp.c:315)
  thread-blocks (cpu_idle_latency=0, clock.c:1584)
  holding updown locks; virtual-timer wake never
  fires under QHEE => no stage2/timeout print ever.
  Secondary may even have arrived (RAM-only proof).
  CAND41 design (host fixes only): (1) loader
  trampoline nested SMC removed (othercore.c:
  112-123), (2) kernel loader-entry restored
  (undo psci_smp.c:178 zeroing; PAC preload via
  trampoline probe_keys_pa filled run.c:781 after
  kernel_pac_setup run.c:137), (3) poll loop
  busy-wait on mach_absolute_time, no
  delay_for_interval/thread_block. cpus=2 first.
- CAND41 built (2026-12-10, prep): cand40 payload
  (cpus=2) + loader 40d31457... (nested PSCI_VERSION
  SMC removed from secondary_cpu_entry; disasm
  verified no smc/hvc in trampoline) + kernel
  fb533f3c... (loader-entry restored, poll loop
  busy-wait no delay_for_interval). Only loader+
  kernel entries changed. Image sha256
  09c2d239ef1bc8d97e51b09cceac9f2e2bc980a60b1955a81136d617e73f7313
  Payload a71-33 157b31e8... Verify ok x2. Audit
  delegated; flash on exact-sha go after YES.
- CAND41 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only): YES = cand40 + loader+
  kernel swap only. Front/DTB/cmdline/identity/
  ramdisk identical. Trampoline disasm: no smc/
  hvc in secondary_cpu_entry. delay_for_interval
  absent in psci_smp.c. Harness ok x2. Ready for
  flash on user exact-sha go.
- CAND41 FLASHED (2026-12-10): user go, TWRP adb
  re-verified live (RZ8N71R3BSA recovery a71,
  transport 54; earlier empty adb listing was a
  transient USB re-enumeration). Push sha, dd,
  sync, readback sha identical 09c2d239... Temp
  removed. No reboot sent. Awaiting user manual
  reboot: AFFINITY_INFO/CPU_ON returned, stage
  1/2/3 lines, cpu 1 registered or has-not-joined
  or fault line, last screen line.
- CAND41 OUTCOME (2026-12-10, user report): boot
  passed kernel SMP stage into userspace: last
  screen lines from launchd + darwin bootstrapper
  + boot args, then HANG. No freeze at psci stage
  1 (cand40 failure gone). Still unconfirmed from
  report: cpu1 registered vs has-not-joined
  (both paths continue boot). Exact launchd lines
  + stage/registered lines requested from user.
- CAND41 OUTCOME 2 (2026-12-10, user clarified):
  psci/stage/cpu1 lines do NOT appear at hang
  time - scrolled off (se duce dupa). Joined vs
  has-not-joined indistinguishable from this boot.
  Host suspect for secondary never reaching
  stage 3: unbounded GICD_CTLR RWP spin
  (gic_v3_irq.c:571, left untouched cand40) in
  secondary PE_init_cpu/gic_v3_irq_cpu_init.
  CAND42 design: bound GICD spin (mirror GICR
  bound) + cpus=8 on cand41 loader/kernel base.
  Readout: photo EARLY at registration lines.
- CAND42 built (2026-12-10, prep): cand41 + kernel
  ab157a94... (GICD_CTLR RWP spin bounded,
  distributor-enable timeout kprintf) + cmdline
  cpus=8 single byte. Loader unchanged 40d31457...
  Image sha256
  5d8aeb2f43f5258d7c2ca710190639da6e796ed5e83f57204442070f68b0a4da
  Payload a71-34 1ef9266f... Verify ok x2. Audit
  delegated; flash on exact-sha go after YES.
- CAND42 FLASHED (2026-12-10): user go (cpus=8
  approved), TWRP adb re-verified live (RZ8N71R3BSA
  recovery a71 transport 55). Push sha, dd, sync,
  readback sha identical 5d8aeb2f... Temp removed.
  No reboot sent. Independent audit still running
  at flash time (user go). Awaiting manual reboot:
  EARLY photo of stage logs cpu 1-7 (1/2/3),
  registered vs has-not-joined per cpu, any gic
  timeout lines, then launchd/hang state.
- CAND42 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only, after flash): YES = cand41
  + kernel/cmdline only. distributor-timeout
  string 1x new. Harness ok x2.
- REPO PUSH (2026-12-10, user directive): hakios
  common pushed 4e77fac5..939e1432 (90 commits),
  hakios-devices devices pushed ce1004d1..58bb90d8
  (446 commits) to NoNameBuilder/hakios. Both ok.
- CAND42 OUTCOME (2026-12-10, user report,
  corrections): (1) LOGS ARE ON SEPARATE SCREENS
  (user-visible truth; retract same-log claim).
  Assistant had done nothing about the separate-
  screens issue. (2) User saw cpu 6 (cred) still
  constantly active, but software render uses
  ONLY 1 core despite cpus=8. Suspect host-side:
  cmdline fb_threads=1 (our tunable) caps presenter
  render threads; and/or a secondary spins (b .)
  showing active forever. Presenter threading
  audit delegated host-only.
- PRESENTER THREAD AUDIT (2026-12-10, host-only):
  fb_threads default 4 (MiniIOMobileFramebuffer
  .cpp:194), clamp 1..8 else 1 (:861). Our cmdline
  fb_threads=1 => presenter alone, zero helpers
  spawned (:866-873). Helpers never take fLock;
  deadlock-free by construction. Caveat: if MDP
  scanout bypass active, presenter draws zero
  pixels and fb_threads is irrelevant (backboardd
  CA render not in tree, undecidable here).
  CAND43 design: cand42 minus fb_threads=1 token
  (default 4 drawers). Cmdline-only change.
- CAND43 built (2026-12-10, prep, user directive
  fb_threads=8): cand42 + cmdline 1-byte change
  fb_threads=1->8. Loader/kernel/identity/ramdisk
  unchanged. Image sha256
  2732561ef788719c1a3d16d6bd3d96debd262581b1242510d3973181f3f131c1
  Payload a71-35 68b53fcd... Verify ok x2. Audit
  delegated; flash on exact-sha go after YES.
- CAND43 FLASHED (2026-12-10): user go, TWRP adb
  live (RZ8N71R3BSA recovery a71 transport 56).
  Push sha, dd, sync, readback sha identical
  2732561e... Temp removed. No reboot sent.
  Independent audit still running at flash time
  (user go). Awaiting manual reboot: software
  render core count (fb_threads=8), fps/us line,
  any UI starvation, last screen line.
- CAND43 INDEPENDENT AUDIT (2026-12-10, general
  subagent, host-only, after flash): YES = cand42
  + cmdline 1 byte only (offset 203, fb_threads
  1->8). All other entries/front/DTB identical.
  Harness ok x2.
