# Galaxy A71 bring-up status

Date: 2026-12-11.

Scope: host-only status. Device experiments stopped by user order; the phone
is resting. Nothing here is device-proven beyond the cand60 boot residue
class. Cand64-cand66 below are host images only; none was flashed. Cand65
PASS and cand66 VERIFIED PASS are host verification only; the boot
partition still carries cand60.
Git heads snapshot at writing (2026-12-11; concurrent agents were still
landing, so these move): hakios `common` ahead 16 (`fe3c1087`, working
tree dirty — regulator/PDC work in flight), devices `devices` ahead 30
(`732392bb`, dirty only by this file), xnu `hakios` branch `ed4ee3b`
(clean). Pushes blocked on credentials.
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
- Loader mirror: `hakios-devices/arch/arm64/boot/src` is now fully
  identical to `hakios/arch/arm64/boot/src` (`diff -rq` empty, re-verified;
  commits through `21a3a238` incl. `loader.c` LOADER_START/ALIVE sync, and
  `6a3c5c6` incl. logstore `console_clear` declaration, hakios `7438745`).

### Host-proven
- `tmp/harness-hc/harness2.py` (v2, exact cand64 take-back code):
  `RESULT: ALL PASS` A1-A7 (16 combos known=1 + 1 known=0). Oracle:
  `gate == early-return or BA-sticks`; the pre-loop gate makes the retry
  loop unreachable when BA sticks. (v1 `harness.py` A1-A6 superseded.)
  Hardware-only objections below are unchanged.
- `make check` docs-check FIXED: `Documentation/boot-args.md` regenerated
  (322 args incl. `fb_clean`/`fb_direct`; hakios `ac30bd0`, devices
  `a7d3482`). The earlier `tmp/hakios-check/make-check.log` failure at
  `docs-check` is superseded.
- Loader tests fixed stale (hakios `582af6c7`, devices `d6da9814`): clock
  tz sign, `format_lines` `%u`; logstore test 10/10
  (`tmp/logpartfix/run2.log`, `SCENARIOS_FAILED=0`). PSCI test now expects
  the AFFINITY_INFO probe (2 HVC; hakios `985b1b16`) — the diagnostic probe
  is KEPT by decision. `init_test` unmount stub (hakios `6617bc92`):
  1910 checks PASS (`tmp/initfix/`).
- Remaining `make test` failures (boards / porting / drivers_list / mkboot)
  were untrusted — concurrent edits in flight, notably the regulator
  agent still landing in the hakios working tree. Rerun PENDING; the
  `tmp/hakios-check/make-test.log` mixed result is not a pass and not
  citable either way.

### Blocked on
- Slack-gate objections, hardware-only: S1 BA rewritten while controller
  running (halt_poll result ignored); S2 doorbell bits set relied on inert
  under UEFI 1-slot list, controller masking unmodelled (harness S1/S2).
- Runtime unknowns: `UTRLCNR` write effect, DSP carve-outs needed before
  either DSP is started (baseline: Memory map, Vendor cross-check).
- Guard disposition: a third-restriction audit is RUNNING. Do not claim
  cand66's two exemptions are sufficient (or insufficient) until it lands.

### Next host step
Re-run `make test` once the regulator agent lands, so the boards /
porting / drivers_list / mkboot results are citable. No device run.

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
- Panel DCS table extracted host-only to `tmp/paneldcs/s6e3fa9_init.inc`:
  TX-ON 15 cmds / 158 B (`dsi_hs_mode`), TX-OFF 2 cmds / 18 B
  (`dsi_lp_mode`). Sleep-out row encodes a 10 ms delay vs its source
  comment 120 ms; the discrepancy is preserved, not resolved. Source is
  GPLv2-only (`ss_dsi_panel_S6E3FA9_AMB667UM06.c:17-19`); the extraction
  stays in `tmp/`, not imported into a shipped tree.
- DCS export DONE: `hakios_dsi_send` (HS/LP) + pure `dsi_dcs_words`
  packing (hakios `c3d28ab`, devices `9d0c436`).
- DSI clocks-off: skeleton in `tmp/paneldcs/dsi_clocksoff_skeleton.c`
  plus `tmp/clockofftest/` PASS; in-tree impl since landed
  (`hakios_dsi_clocks_off`, hakios `fe3c1087`, devices `f9b4af6f` —
  snapshot at writing).
- `panel {}` schema DESIGNED, not implemented: feature bit 25
  (`panel-s6e3fa9`), RPMh supply names `ldoa13`/`ldoa18` for
  pm6150_l13/l18; lab/ibb are SPMI-LCDB (`lcdb_ldo`/`lcdb_ncp`), not RPMh.
  Implementation pending after the regulator helper lands. SPMI LCDB
  design audit RUNNING.

### Host-proven
- Candidate with `USE_CUSTOM_DISPLAY_DRIVER = 1` built 2026-12-09, not
  flashed (baseline: Display).
- Generic `backlight_test: 10180 checks, 0 failed` + 33 driver scenarios
  (`tmp/dcstest/`, re-run live; generic driver, not A71 panel proof).
- `tmp/paneldcs/verify_s6e3fa9_init.py`: `RESULT: MATCH` vs DTSI +
  stock overlay, byte-for-byte. `tmp/paneldcs/panel_state_harness.py`:
  `RESULT: PASS` (22 pass/warn, 0 fail; sleep-out 10-vs-120 WARN),
  host-only panel state machine over fake supplies/GPIO.
- `verify.py panel` passed historically against the live tree; that tree is
  lost (baseline: Display).

### Blocked on
- lab/ibb min **UNKNOWN**; cmd-mode auto-refresh / GOP op1 flush skip
  unproven host-side; first device bootlog (`found supported panel` vs
  `choose last panel`) is the evidence (baseline: Display).
- Vendor gamma table / HBM above level 255 not encoded; reset/TE not driven,
  relies on bootloader splash state (baseline: Vendor cross-check).

### Next host step
Implement the designed `panel {}` (bit 25) once the regulator helper
lands; produce the panel XML from the embedded stock DisplayDxe XML
(authoritative) and diff it host-side against the hand XML; keep
lab/ibb min **UNKNOWN**.

## Touch

### Hardware
- SEC Y771 `sec,sec_ts` on `qupv3_se7_i2c` (GENI `0xA84000`), I2C `0x48`,
  SDA/SCL gpio 6/7, IRQ gpio 9, AVDD gpio 56 (3.3 V), DVDD PM6150 gpio 4,
  no reset pin, 4096x4096 (baseline: Touch controller).

### Implemented
- `hakios/drivers/board/sec_ts.c`, feature `touch-sec-ts`, listed in
  `board.dts` (`touch-i2c {}` mirrors the baseline values; driver active
  only with `touchscreen=1`). Latch-gated polling DONE (hakios `2e9410a`:
  level gate + 80 ms fallback): reads touches, never uploads firmware,
  so it works iff the resident flash firmware is valid.
- IRQ type level-low in baseline (`irq_type 0x2008`, devices `ebde236`).
- TLMM interrupt helpers host-only (hakios `6ee4681`, devices `9b4b045`:
  route / level-low / enable / ack); `tlmm_test` 8/8 (`tmp/tlmmtest/`).

### Host-proven
- `tmp/touchtest2/` + `tmp/tlmmtest/`: `touch_sec_ts_test` 15/15 and
  `tlmm_test` 8/8, ALL PASS on host. Model of the chip only.

### Blocked on
- Firmware `tsp_sec/y771_a71_1l.bin` lives in chip flash; no upload path.
  Chip in boot mode (`0x10`) is reported and not used (baseline).
- Real I2C/power/IRQ behaviour is runtime-only; no device run since cand60.
- IRQ routing via PDC undecided: stock-exact dirconn pin 57 -> INTID 569
  vs aggregator INTID 240 passthrough; pick after device readback. PDC
  dirconn helpers RUNNING host-only (pending).

### Next host step
Keep the 15-scenario model green on any `sec_ts.c` change. Nothing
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
- Adreno 618 fail-closed profile gate: chip `0x06010800` gets no profile
  (NULL), committed in both repos (hakios `b96c549`, devices `69609be`).

### Host-proven
- `tmp/adrenotest/build.log`: `PASS=12 FAIL=0` (12 scenarios, sanitizers).
- `board_test` `gpu_a618_rejected` scenario passes in both trees
  (hakios `403394e4` suite 11/11; devices suite 12/12, see WiFi).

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
- Schema DONE and live in both repos (hakios `2d2f61e`, devices
  `5df496b`): feature `wifi-wcn3990` (`HAKIOS_HAS_WIFI_WCN3990`,
  `1u << 24`), `radio-model` 2, MSA `msa-memory 0x97500000` /
  `msa-memory-size 0x180000`; A71 `board.dts` carries the live `wifi {}`
  and the feature. NO driver: `hakios/drivers/board/wifi.c` (and
  `wlfw.c`, QMI WLFW) remain WCN6750-only, gated on
  `HAKIOS_HAS_WIFI_WCN6750`; the boot-arg text says so honestly
  (`wifi=1` on a non-WCN6750 board refuses). SNOC reg / SID / regulator
  voltages are still omitted-from-schema (no keys).

### Host-proven
- Devices `workbench/board_test.c` `a71_wifi_profile` scenario asserts
  radio-model 2, the MSA region, board data `bdwlan.bin`, feature
  `wifi-wcn3990` listed, and no WCN6750 driver claimed (suite 12/12).
  Generic QMI suite results in `tmp/hakios-check/make-test.log` are not
  A71 proof.

### Blocked on
- Blobs absent on host: `wlanmdsp.mbn`, `bdwlan.bin` (baseline WLAN;
  `proprietary-files.txt:18`).
- SNOC/QMI runtime path unproven.

### Next host step
Write `scripts/extract-files.py` (pending; pull list prepared, see
Cross-cutting) host-side; no WiFi enable claim until blobs exist and
the SNOC schema keys land with a driver.

## Cross-cutting blockers

- Firmware blobs not on host (`/vendor/firmware_mnt/image` on device only);
  `scripts/extract-files.py` pending. Pull list prepared:
  `tmp/fwextract/-needed.txt` — 18 blobs (11 under
  `/vendor/firmware_mnt/image/`, rest UNKNOWN-dir, no dir invented);
  absence re-verified on host 2026-12-11 (0 hits). Extraction is
  device-gated (revoked). Affects GPU, WiFi, ADSP/CDSP/modem.
- Panel lab/ibb min **UNKNOWN** (malformed in decompile).
- Guard: both Enhanced-V2 restrictions exempted host-side (xnu
  `ed4ee3b` extends the task-control exemption to the OOL array count
  check); kernel relinked `ab7021db5b0f...1bda73`, packed into cand66
  host image, VERIFIED PASS host-side. A third-restriction audit is
  RUNNING — sufficiency of the two exemptions is pending their verdict;
  no device proof.
- Slack gate hardware-only objections: BA-write-while-running (S1) and
  doorbell masking (S2) above.
- `make check` docs-check FIXED (322 args; see Boot). `make test` rerun
  PENDING until the regulator agent lands (see Boot).
- Mirrors: libmini + `init.c` + `init_test.c` synced identical
  (devices `53dc5fa`, `5d006de`; `usleep` busy-wait deliberate);
  `boards.py`/`board.h` synced identical (devices `b19f6292`, re-verified
  `diff -q` empty). Mirror build equivalence retry RUNNING — pending.

## Candidate lineage

Images in `/home/signalss/a71/tmp/work/` (`boot-phoenixNN.img`).
No claim any image past cand60 was flashed.

| Cand | sha256 (prefix) | Delta |
| --- | --- | --- |
| cand60 | `a3414431a26b` | On boot partition; base for cand64+ (residue class only). |
| cand64 | `0d1cea51801c` | Loader swap only (`loader.efi`), from cand60. |
| cand65 | `6f956eb0e54a` | Guard kernel v1 (`525af282dd72...`) + drop `ipc_legacy=1`; PASS (host). |
| cand66 | `0a45056daf56` | Guard2 kernel (`ab7021db...`, both guard exemptions), from cand65; VERIFIED PASS (host-only, not flashed). |

## Sources

`docs/hardware-baseline.md` (all hardware values above),
`docs/darwin-root.md` (neighbour style), HakiOS
`Documentation/architecture.md` / `boot-args.md` (framing only),
`proprietary-files.txt`, `tmp/harness-hc/harness.py`,
`tmp/touchtest/build.log`, `tmp/adrenotest/build.log`,
`tmp/hakios-check/make-check.log`, `tmp/hakios-check/make-test.log`,
`tmp/mk64.py` / `mk65.py` / `mk66.py`, `tmp/harness-hc/harness2.py`,
`tmp/paneldcs/s6e3fa9_init.inc` / `verify_s6e3fa9_init.py` /
`panel_state_harness.py`, `tmp/fwextract/-needed.txt`,
`tmp/dcstest/`, `tmp/clockofftest/`, `tmp/tlmmtest/run.log`,
`tmp/touchtest2/`, `tmp/logpartfix/run2.log`, `tmp/initfix/`,
`tmp/pscifix2/run.log`.
