# Galaxy A71 bring-up status

Date: 2026-12-11.

Scope: host-only status. Device experiments stopped by user order; the phone
is resting. Nothing here is device-proven beyond the cand60 boot residue
class. Cand64-cand66 below are host images only; none was flashed.
Hardware values come from `docs/hardware-baseline.md`; **UNKNOWN** means the
audits found no reliable value. Test results cite host logs in
`/home/signalss/a71/tmp/` only where they exist.

## Boot

### Hardware
- SoC SM7150-AA (Snapdragon 730), 6 GiB DRAM described; 8 GiB SKU pending
  measurement (baseline: Identity, Memory map).
- Stock XBL memory map is authoritative and copied verbatim into
  `uefi/Platforms/Samsung/a71Pkg/Library/MemoryMapLib` (64 non-Kernel entries
  re-checked by `scripts/verify.py map`).
- UFS host `0x1D84000` (PHY `0x1D87000`), SPI 265, HS-G3 1 lane; no UFS entry
  in the apps SMMU (baseline: Peripherals, SMMU users, UFS driver).

### Implemented
- `MemoryMapLib.c`: XBL descriptors verbatim, plus derived
  `DRAM Above Kernel` / `Payload` split at HakiOS `PAYLOAD_BASE` /
  `PAYLOAD_MAX_SIZE` (`hakios/arch/arm64/boot/src/conventions.h`).
- `ConfigurationMapLib.c`: stock A71 XBL values (`TzAppsRegnSize 0x04B00000`,
  `DDRInfoNotifyFlag 0`, `EnableUfsIOC`/`UfsSmmuConfigForOtherBootDev` 0).
- Stock A71 `UFSDxe.efi` (GUID `0D35CD8E-97EA-4F9A-96AF-0F0D89F76567`) at
  `uefi/Binaries/a71/QcomPkg/Drivers/UFSDxe/`; phoenix binary rejected after
  the 2026-12-03 `TZBSP_ERR_FATAL_SMMU_FAULT` stop (baseline: The UFS driver).
- Loader stack in `a71Pkg/Include/DXE.inc`: `DecompressDxe`, `UniXNURamDiskDxe`,
  `UniXNUDxe`, `UniXNU`, `DarwinBoot`; `verify.py fw` resolved 75 modules with
  `UFSDxe` the only disabled one (baseline: Loader stack; flashed image
  predates that change).
- HakiOS loader UFS gate: `hakios/arch/arm64/boot/src/ufs_block.c`,
  `logstore.c` write gate `hc_list_is_uefis()`.

### Host-proven
- `tmp/harness-hc/harness.py`: 16 combos x 2 semantics (cand60 vs cand63
  gate), `RESULT: ALL PASS` A1-A6. DBR>=1 latches cand60 stuck/write-off;
  cand63 writes only when BA/RSR read back UEFI, fail-closed on BA corrupt.
- `tmp/hakios-check/make-check.log`: lint, links (51 docs), boards check,
  kconfig and gen_headers passed; then FAILED at `docs-check`
  (`Documentation/boot-args.md` stale, `make docs` needed), Error 1.
- `tmp/hakios-check/make-test.log` is mixed (several suites `OK`, boards /
  mkboot / boot-args / porting / init / loader failures recorded). Not a pass.

### Blocked on
- Slack-gate objections, hardware-only: S1 BA rewritten while controller
  running (halt_poll result ignored); S2 doorbell bits set relied on inert
  under UEFI 1-slot list, controller masking unmodelled (harness S1/S2).
- Runtime unknowns: `UTRLCNR` write effect, DSP carve-outs needed before
  either DSP is started (baseline: Memory map, Vendor cross-check).

### Next host step
Re-run `verify.py fw` / `payload` / `map` on the current tree and refresh
`boot-args.md` (`make docs`) so `make check` is citable. No device run.

## Display

### Hardware
- Panel `S6E3FA9_AMB667UM06_FHD`, 1080x2400, `dsi_cmd_mode`, 4 lanes,
  reset TLMM 11, TE TLMM 10, backlight `bl_ctrl_dcs` min 1 / max `0x1a9` /
  default `0xff`, DCS 0x51 two-byte big-endian (baseline: Panel supplies,
  Vendor cross-check).
- MDSS `0x0AE00000`; DSI0 `0xAE94000`; first DSI intf index 1 `0xAE6B800`,
  CTL_INTF_FLUSH BIT(1); CTL0 `0xAE02000`, VIG0 `0xAE05000`.
- Supplies (`pm6150_l13` vddio 1.696-1.904 V; `pm6150_l18` vdda 2.80-3.00 V;
  fixed `vddi` gpio 69, `vddr` gpio 64). `lab-supply`/`ibb-supply`
  (`lcdb_ldo`/`lcdb_ncp`): min **UNKNOWN** (malformed in decompile), max
  6000000 uV both.

### Implemented
- `a71Pkg/a71.dsc`: `USE_CUSTOM_DISPLAY_DRIVER = 1` (stock `DisplayDxe`
  path via `APRIORI.inc`/`DXE.inc`); `0` selects `SimpleFbDxe` GOP only.
- Hand panel XML `uefi/Platforms/Samsung/a71Pkg/RawFiles/Panel_ss_a71_S6E3FA9_fhd_cmd.xml`
  present but not wired in; authoritative XML is embedded in stock
  `DisplayDxe.efi` sha256 `d4c6d9b0...dde6` (baseline: Display).
- `board.dts`: `display-scan` feature, `backlight {}` (dcs, command, 1..0x1a9,
  2 bytes MSB-first), `screen { flip-region = <0x1700000> }`.

### Host-proven
- Candidate with `USE_CUSTOM_DISPLAY_DRIVER = 1` built 2026-12-09, not
  flashed (baseline: Display).
- Generic `backlight_test: 10164 checks, 0 failed` in
  `tmp/hakios-check/make-test.log` (generic driver, not A71 panel proof).
- `verify.py panel` passed historically against the live tree; that tree is
  lost (baseline: Display). No A71 panel host log in `tmp/` cited here.

### Blocked on
- lab/ibb min **UNKNOWN**; cmd-mode auto-refresh / GOP op1 flush skip
  unproven host-side; first device bootlog (`found supported panel` vs
  `choose last panel`) is the evidence (baseline: Display).
- Vendor gamma table / HBM above level 255 not encoded; reset/TE not driven,
  relies on bootloader splash state (baseline: Vendor cross-check).

### Next host step
Produce the panel XML from the embedded stock DisplayDxe XML (authoritative)
and diff it host-side against the hand XML; keep lab/ibb min **UNKNOWN**.

## Touch

### Hardware
- SEC Y771 `sec,sec_ts` on `qupv3_se7_i2c` (GENI `0xA84000`), I2C `0x48`,
  SDA/SCL gpio 6/7, IRQ gpio 9, AVDD gpio 56 (3.3 V), DVDD PM6150 gpio 4,
  no reset pin, 4096x4096 (baseline: Touch controller).

### Implemented
- `hakios/drivers/board/sec_ts.c`, feature `touch-sec-ts`, listed in
  `board.dts` (`touch-i2c {}` mirrors the baseline values; driver active
  only with `touchscreen=1`). Reads touches, uploads no firmware.

### Host-proven
- `tmp/touchtest/`: `touch_sec_ts_test` 12 scenarios listed in `build.log`,
  each reproduced rc=0 on host (12/12). Model of the chip only.

### Blocked on
- Firmware `tsp_sec/y771_a71_1l.bin` lives in chip flash; no upload path.
  Chip in boot mode (`0x10`) is reported and not used (baseline).
- Real I2C/power/IRQ behaviour is runtime-only; no device run since cand60.

### Next host step
Keep the 12-scenario model green on any `sec_ts.c` change. Nothing
host-side proves the physical chip.

## GPU

### Hardware
- Adreno 618, chipid `0x6010800`, IRQ SPI `0x12c`,
  `gpu_region@97715000` removed-dma-pool, KGSL SMMU `0x5040000`,
  `gfx3d_user` CB `0x1c5` (baseline: GPU).
- Zap blob `a630_zap.mbn` vs `a615_zap.mbn`: **UNKNOWN** (conflicting
  listings, pending).

### Implemented
- Generic `hakios/drivers/board/adreno.c` (+ `adreno_profile.h`); boot-args
  `gpu=`, `adreno=N`, `adreno_keep=1` etc. documented in HakiOS
  `Documentation/boot-args.md`. No `gpu` feature listed in A71 `board.dts`.

### Host-proven
- `tmp/adrenotest/build.log`: `PASS=12 FAIL=0` (12 scenarios, sanitizers).

### Blocked on
- Blobs absent on host: `a630_gmu.bin`, `a630_sqe.fw`, `a630_zap.mbn`
  (`proprietary-files.txt`); zap filename **UNKNOWN**.
- Power/clock/SMMU behaviour runtime-only.

### Next host step
After `extract-files.py` exists, header-check the zap blob on host
(existing `zap_header_short` scenario) before any GPU enable claim.

## WiFi

### Hardware
- WCN3990 (`qca,wcn3990`), SNOC bus reg `0x18800000`, IOMMU SID `0x240`
  `smmu-s1-bypass`, MSA `wlan_msa_region@97500000` size `0x180000`,
  four regulators per `ath10k snoc.c:54-57` (baseline: WLAN).

### Implemented
- Generic `hakios/drivers/board/wifi.c` and `wlfw.c` (QMI WLFW) present in
  HakiOS. No WiFi feature/node for A71 in `board.dts`/`soc.dtsi`.

### Host-proven
- No A71-specific WiFi host test log in `tmp/` is cited. Generic QMI suite
  results in `tmp/hakios-check/make-test.log` are not A71 proof.

### Blocked on
- Blobs absent on host: `wlanmdsp.mbn`, `bdwlan.bin` (baseline WLAN;
  `proprietary-files.txt:18`).
- SNOC/QMI runtime path unproven.

### Next host step
Write `scripts/extract-files.py` (pending, list in
`proprietary-files.txt`) host-side; no WiFi enable claim until blobs exist.

## Cross-cutting blockers

- Firmware blobs not on host (`/vendor/firmware_mnt/image` on device only);
  `scripts/extract-files.py` pending. Affects GPU, WiFi, ADSP/CDSP/modem.
- Panel lab/ibb min **UNKNOWN** (malformed in decompile).
- Guard second-branch fix is host-side in kernel
  `ab7021db5b0f...1bda73`, packed into cand66 host image; no device proof.
- Slack gate hardware-only objections: BA-write-while-running (S1) and
  doorbell masking (S2) above.
- `make check` currently blocked host-side by stale generated
  `Documentation/boot-args.md` (see Boot).

## Candidate lineage

Images in `/home/signalss/a71/tmp/work/` (`boot-phoenixNN.img`).
No claim any image past cand60 was flashed.

| Cand | sha256 (prefix) | Delta |
| --- | --- | --- |
| cand60 | `a3414431a26b` | On boot partition; base for cand64+ (residue class only). |
| cand64 | `0d1cea51801c` | Loader swap only (`loader.efi`), from cand60. |
| cand65 | `6f956eb0e54a` | Guard kernel v1 (`525af282dd72...`) + drop `ipc_legacy=1`. |
| cand66 | `0a45056daf56` | Guard2 kernel (`ab7021db5b0f...`) only, from cand65. |

## Sources

`docs/hardware-baseline.md` (all hardware values above),
`docs/darwin-root.md` (neighbour style), HakiOS
`Documentation/architecture.md` / `boot-args.md` (framing only),
`proprietary-files.txt`, `tmp/harness-hc/harness.py`,
`tmp/touchtest/build.log`, `tmp/adrenotest/build.log`,
`tmp/hakios-check/make-check.log`, `tmp/hakios-check/make-test.log`,
`tmp/mk64.py` / `mk65.py` / `mk66.py`.
