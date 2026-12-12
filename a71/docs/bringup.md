# Galaxy A71 bring-up status

Date: 2026-12-11.

Scope: host-only docs status. Loader no-second-screen fix hakios
`fa4afb1f` / devices `789276b1` (boot-slack defines, device
`echo_kernel_log` removed) proven cand70+ (user-confirmed NO second
screen, slack fresh writes verified; cand70 fresh `cbf8463d...` =
3x4096 B; ns7 launchd abort after hello is the cand70 failure).
Parser53 (`tmp/parsefix/`) corrects kernel-copy classification; old
hunt52 parser misclassifies it. Cand71: init stall pre-launchd-exec
(fresh ends after audio device, `32 applications waiting` absent),
INHERITDIAG raw 0 fresh; hello/ns7 in slack71 are cand70 residue,
prev-identical (`tmp/hangwhy/`, `tmp/initstall/`); frequency across
informative boots 3/4 pass, nondeterministic (`tmp/initfreq/`).
INHERITDIAG guaranteed capture committed: diagmirror xnu `23bcd67`
(`hakios_tl->loader_log_line` ring) + heartbeat KERNEL-priority
1-line xnu `800c627d` (`loader_return.c:981`). Framefix selector74
SupportedFrameInfo count1/{1,1} committed hakios `540a7061` /
devices `47602022` (`tmp/framefix/`, `tmp/frameR1/`). MIG fix
`ipc_kmsg` OOL expansion +38/-1 built scratch-only (`tmp/migfix2/` on
`23bcd67`; combined `tmp/kall/` kernel `fabd510c...`, evidence PASS
a-d, NOT committed to xnu main). Boot partition NOW: cand83
`0750f0f4...` flashed exact-sha (user DOWNLOAD), BOOTED
(prefix readback proven: boot81rb/boot82rb head-sha ==
`0750f0f4...`). Prior cand80v2 `cf32d50d...` panic record:
flashed heimdall `--BOOT` user-go exact-sha and PANICKED on
boot (prefix readback proven:
boot80rb head-sha == `cf32d50d...`; fresh slack80
`3ee4c23d...`, harvest4 device-side dd file pull
`skip=48 count=4` -> `/tmp/slack80.bin` then pull, no
exec-out tail, `tmp/harvest4/out/summary.txt`; parse
`tmp/slack80parse/VERDICT.md`). Fresh (staged abs=3845,
kernel mirror abs=2097776):
`== PANIC: thread_call.c:2096 Assertion failed: ml_timer_forced_evaluation() == TRUE at pc 0xfffffff0073c0f38, lr 0xfffffff0073c0f28`
Fresh counts all ZERO: heartbeat/HUNG line, HBEAT fire, HBEAT2
timer, LWAIT, REPLYDIAG, ENTERDIAG (panic pre-register3/
pre-heartbeat, early thread_call promotion; THE KERNEL HUNG 0,
PANIC path not hang-detector). Verdict: timerfix-v2 DO NOT
FLASH, panic-proven. Corrected root cause (`tmp/timerfix2review/`
v3): parent hypothesis right in effect, wrong in mechanism —
not expire_local encoding; compiler eliminated both
`os_atomic_store`s to `in_progress`, forced loaded permanent-0
BSS so FALSE always, first rescan asserts at
thread_call.c:2096. Parse footnote: parse53 fresh_end=24583,
kernel fresh=21349, common_prefix=21349; parser exit 1 at
timestamps section (bytes/str ljust bug `parse_slack53.py:353`;
signatures complete before crash). Cand83 built host-only
PACK PASS (`tmp/cand83pack/`): image
`0750f0f4f248ae9f1a14b503b4a6aadd9ecdcb8769ccddbea4b6e6a9885a6706`
(9056256 B), kernel
`3aee972a4d6e2fdb35238051c5d757aadd5ad7ffb3b167042fb46d8ba582a161`
(timerfix-v3 + unfix + cand81-diag + hostport-diag, 18461336 B),
pinned loader/cmdline/identity/ramdisk byte-identical vs
cand82/cand79/cand78b, verify PASS kernel-only. Disasm gate
PASS on stripped cand83 kernel: forced returns rescue-only
(no in_progress load), `stlr` stores materialized before
rescan_all and on exit. Cand82 image `6910ee00...` SUPERSEDED
by cand83, never substitute. Flash landed exact-sha (user
DOWNLOAD; initial go attempt found phone in TWRP, heimdall
detect pty-wedged — later flash prefix-readback proven).
Slack81 verdict (`e563449948a10328dcfdc7b6f5a215b3e100a16d2a95233f50b8bccc5a815cc6`,
`tmp/harvest5/out/slack81-fresh.txt`): breakthrough no-panic —
timerfix-v3 proven, no `thread_call.c:2096` panic; HBEAT x2
pre=[0,1]; trap3 `kr=0`/`mr=0` 8/8; fsck[4] 46.063s skipped OS
container; mount[5] 46.322s stopped post-sysctl; ustacks
44.535s no backboardd; errnos `stat64=2` ENOENT /
`getattrlist=22` EINVAL (`tmp/mountaudit/report.md`); cut
48.006s.
Slack82 (`92a41559c6af781780df1c88ce0ead308a1a284d4564cd538f501b3d665e770e`,
`tmp/harvest7/out/slack82-fresh.txt`): no panic, HBEAT x4
pre=[0,1,2,3], cut 47.136s at launchd `fsctl` after `sysctl
mib 6 143=22`, just before fsck/mount spawn phase (slack81
pace equivalent); LWAIT/CONSTRUCT absent this capture (loader
kept-lines empty, cut before construct phase); ustacks
no-backboardd x4 to 38.625s.
Cand79 rollback image host-preserved (primary rollback).
Earlier
host-only candidates unchanged:
cand72cheap `cc16004e...` (`apfs_cheap=0` cmdline append only;
token `tmp/cheaparg/`, audit `tmp/apfslock/`), cand73
`0f9f3876...` (MIG kernel), cand74 `87763ddc...` (framefix
kernel `e5a1ee51...`), cand75all `d0b041ce...` (verify PASS, not
flashed itself; cand76 = cand75all kernel/loader + applog
cmdline append, BOOTED, see lineage; cand77 = cand76 + diag77
kernel/loader, BOOTED; cand78b = cand77 + gatefix3403/replydiag2
kernel `4ce85789...`, BOOTED; cand79 = cand78b + hbstall diag
kernel `4a9d1592...`, loader/cmdline/identity/ramdisk carried;
cand80v2 = cand79 + timerfix-v2 kernel `9da1fa34...`,
loader/cmdline/identity/ramdisk carried; cand83 = cand82 FINAL
(timerfix-v3+unfix+cand81-diag kernel) + hostport-diag kernel
`3aee972a...`, image `0750f0f4...` flashed exact-sha,
BOOTED slack81/slack82, see verdict above).
Mu-Silicium/UEFI-PC:
user-tested black screen, track dropped. Linux mainline prep cancelled (user own test
failed; do not revive). History: Cand67 built host-only PASS
(`tmp/cand67/boot-phoenix67.img`, sha `fc565f744ffe...`, 9052160 B; kernel
`fb9dd825...` from hakios `aceada23` + xnu `ed4ee3b` + surface try-lock
`36096ab` + touch aggregator `aceada23` + scratch `sched_prim` include;
loader unchanged `b65b12a1...`, cmdline = cand66, no `ipc_legacy`; runbook
`tmp/cand67/runbook-cand67.txt`). Cand68 host-only PASS, cmdline-only vs
cand67 (`fb_flip=0 fb_scanout=0` appended; kernel/loader identical); runbook
`tmp/cand68/runbook-cand68.txt`. Cand69 host-only PASS, supersedes cand68
as preferred candidate: reproducibility build from committed hakios
`bb3c466f` + xnu `ed4ee3b` with zero scratch source tweaks (only mandated
guard diff `ipc_policy.c` `398fa57..ed4ee3b`); kernel `e3e875e1...`,
18460112 B (wifi3990 symbols 8 present uncalled, sec_ts aggregator,
`_IOLockTryLock`, AppleM2CLCD 23); image `tmp/cand69/boot-phoenix69.img`
sha `bd727499...`, 9054208 B, vs cand68 diff = kernel only, loader
`b65b12a1...` + cmdline cand68 exact (`.. fb_flip=0 fb_scanout=0`, no
`ipc_legacy`) unchanged, verify PASS incl. 9MiB readback; runbook
`tmp/cand69/runbook-cand69.txt`. Tarball
`/home/signalss/work/upstream/linux-6.12.119.tar.xz` sha `143b2879...`
verified in build. Rollback: cand79 `1d929e23...` (host
image preserved, primary rollback), cand78b `ccb139c3...`,
cand77 `0535fb3c...`, cand76 `d8566f0c...`, cand68
`9840736c...`, cand67 `fc565f74...`, cand66 `0a45056d...`.
Device boot partition NOW holds cand83 `0750f0f4...`
(flashed exact-sha, BOOTED; prefix readback boot81rb/
boot82rb head-sha == image). Cand83 is the current boot
image, not a rollback target; cand80v2 `cf32d50d...` panic
image DO NOT FLASH / not a rollback target. Upstream `sec_ts` fix committed
(hakios `6fa914d6` / devices `471bbb98`, `#include <kern/sched_prim.h>`;
syntax+touch tests PASS) — cand69 proves the committed-tree rebuild needs
no scratch include (cand67/cand68 kernels still carry the scratch-built
one).
Framepath audit (`tmp/framepath/report.md`): post-Open clean with `gpu=0` /
`metal=0`; top hypothesis flip/scanout fetch never takes; cand68 tests it.
WiFi minimal build wiring committed (hakios `bb3c466f` / devices
`b3956297`): `wifi3990.c` + platform `standard` in `0001-build.patch`,
header gen in `kernel/build.sh` from pinned 6.12.119 tarball (sha
`143b2879...`; 7.2.6 proven missing `WLFW_SERVICE_ID_V01`), generated header
31443 B sha `3bb39db8...` not committed; `WIFI_WCN3990` default y but unset
in bringup/qemu, no `drivers.c` call/bootarg; tests wifi3990 16/16,
platform 7/7, kconfig OK; device call still blocked on readbacks/blobs.
Bdapt committed: bdwlan variant-by-board_id (CAP resp
`wifi3990.c:508`) + generic fallback + `build.sh` gate, hakios
`63c9071b` / devices `5b2aa945`; wifi tests 17/17, NO kernel build
yet (`tmp/bdadapt/`). Firmware host (`tmp/fwpull/`): `bdwlan.bin`,
`wlanmdsp.mbn`, `a615_zap.*`; GMU/SQE ABSENT from `firmware_mnt`
listing (gmuwhere running at brief time); zapadapt scratch patch
`tmp/zapadapt/` NOT applied. Wifigaps (`tmp/wifigaps/`): ranked #1
modem MSS transport absent (mssport design running), rail cmd-db
addrs device-only (one dump closes all), rfclka/XO stock optional,
MSA `secure_flag` gap. Panelplan (`tmp/panelplan/`): LCDB TWRP
readback = true-hardware vs RPMh sysfs cached-request-only; fill
matrix lab/ibb ec46+ec10+decoded+no-consumer, l13 never on TWRP
evidence alone, l18 conditional; lcdbprobe design running.
Git heads snapshot at writing (2026-12-11, verified before edit):
hakios `9892046e0edd3344f03f065637d23e407aa32043`, devices
`0a1908fb3ea6fd01603d83a62f15eeb42f5bb2f6` (plus this docs
commit), xnu `c88bd807` (mssport `5763d106`/`7e0e4cba`, GMU
`ac1c1ceb`/`bb0352d5` in chain); refresh this snapshot at apply
time (applier job). `make test` exit 0, 207 sections
(`tmp/maketest8/`). Mirror 1504 identical (`tmp/mirrorrecount/`).
Hardware values come from `hardware-baseline.md`; **UNKNOWN** means the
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
  (323 args incl. `fb_clean`/`fb_direct`/`touch_irq`; hakios `ac30bd0`,
  devices `a7d3482`, `59420e3` for `touch_irq`). The earlier
  `tmp/hakios-check/make-check.log` failure at `docs-check` is superseded.
- Loader tests fixed stale (hakios `582af6c7`, devices `d6da9814`): clock
  tz sign, `format_lines` `%u`; logstore test 10/10
  (`tmp/logpartfix/run2.log`, `SCENARIOS_FAILED=0`). PSCI test now expects
  the AFFINITY_INFO probe (2 HVC; hakios `985b1b16`) — the diagnostic probe
  is KEPT by decision. `init_test` unmount stub (hakios `6617bc92`):
  1910 checks PASS (`tmp/initfix/`).
- Loader rebuild at current HEAD reproduces cand66's `loader.efi`
  byte-identical (sha256 `b65b12a1...`; proved via `git archive` rebuild —
  the intervening logstore change is a +1 declaration, zero codegen).
  Cand66 image sha `0a45056d...` reconfirmed on disk.
- `make test` rerun8 (`tmp/maketest8/`, head hakios `fa4afb1f`): exit 0,
  207 sections, 0 FAIL. Rerun5 (`tmp/maketest5/`, head hakios `afb6d995`)
  superseded: 205 sections, exit 0, 0 FAIL (WiFi rail33 `afb6d995` +
  surface try-lock `36096ab` included; rerun4 exit 0 at `064e251`
  superseded). Rerun3 (`tmp/maketest3/`, head `99df841`) had
  exactly 1 FAIL = `touch_sec_ts` aarch64 `irq_initialized` publish race
  (test line 965, values matched mid-init), fixed before rerun4: flag
  published last via seq_cst store, single `done:` point (hakios `064e251` /
  devices `12557df`); touch 24/24 host+aarch64. Includes
  `panel_s6e3fa9_test` 14x2, `wifi3990_platform_test` 6x2, maintainers 14,
  docs-check. Rerun2 exit 0 (`tmp/maketest2/`, 201 sections) superseded.

### Blocked on
- Slack-gate objections, hardware-only: S1 BA rewritten while controller
  running (halt_poll result ignored); S2 doorbell bits set relied on inert
  under UEFI 1-slot list, controller masking unmodelled (harness S1/S2).
- Runtime unknowns: `UTRLCNR` write effect, DSP carve-outs needed before
  either DSP is started (baseline: Memory map, Vendor cross-check).
- Guard disposition: third-restriction audit DONE. Cand66's two exemptions
  are sufficient *inferred*: launchd sends with disposition COPY_SEND (19)
  via the MIG types (`task.defs`/`std_types.defs`), so the disposition check
  at `osfmk/ipc/ipc_kmsg.c:2492-2494` does not fire for it, and that check
  carries no dest exemption. Discriminator if wrong: `EXC_GUARD` death with
  subcode flag `0x01<<56` (disposition fired). A third-exemption recipe is
  ready if needed (runbook section 5(c)/6). Still not device-proven.

### Next host step
Device boot partition NOW holds cand83 `0750f0f4...` (flashed
exact-sha user DOWNLOAD, BOOTED slack81/slack82; prefix
readback boot81rb/boot82rb head-sha == `0750f0f4...`). Prior
cand80v2 `cf32d50d0af1474174cb63a691f1b19da6debeded2b1d69e096024d65a2e04c5`
(flashed heimdall `--BOOT` user-go exact-sha, PANICKED on
boot; prefix readback proven: boot80rb head-sha ==
`cf32d50d...`; fresh slack80
`3ee4c23d9a2edd6b340c63d32f5f7719d22b300d540523470a4a718292030017`,
harvest4 device-side dd file pull (`bs=1M skip=48 count=4` ->
`/tmp/slack80.bin`, then pull; no exec-out tail),
`tmp/harvest4/out/summary.txt`, verdict
`tmp/slack80parse/VERDICT.md`). Parse53: fresh_end=24583,
kernel fresh=21349, common_prefix=21349
(COPY_COMPARE_STAGED_SECTION); parser exit 1 at timestamps
section (bytes/str ljust bug `parse_slack53.py:353`;
signatures section complete before crash). Fresh PANIC
(staged abs=3845, kernel mirror abs=2097776):
`== PANIC: thread_call.c:2096 Assertion failed: ml_timer_forced_evaluation() == TRUE at pc 0xfffffff0073c0f38, lr 0xfffffff0073c0f28`
Fresh counts all ZERO: heartbeat/HUNG line, HBEAT fire, HBEAT2
timer, LWAIT, REPLYDIAG, ENTERDIAG — panic pre-register3/
pre-heartbeat during early thread_call promotion; THE KERNEL
HUNG 0 hits (PANIC path, not hang-detector). Verdict:
timerfix-v2 (kernel `9da1fa34...`) DO NOT FLASH, panic-proven.
Root cause corrected (timerfix2review v3): store elimination
in built v2 binary, not expire_local encoding; v3 forced
returns `hakios_timer_rescue` only, plain-assigned in_progress
stores, expire_local split retained (thread path no local
expire, idle-only local expire, rescue=0 stock).
Cand83 built (`tmp/cand83pack/`): image
`0750f0f4f248ae9f1a14b503b4a6aadd9ecdcb8769ccddbea4b6e6a9885a6706`
(9056256 B), kernel
`3aee972a4d6e2fdb35238051c5d757aadd5ad7ffb3b167042fb46d8ba582a161`
(18461336 B, cand82 FINAL + hostport-diag), pinned
loader/cmdline/identity/ramdisk byte-identical, verify PASS
kernel-only vs cand82/cand79/cand78b. Disasm gate PASS:
`_ml_timer_forced_evaluation` rescue-only load+ret;
`stlr` in_progress stores before rescan_all and on exit.
Flash landed exact-sha (user DOWNLOAD; initial go attempt
found phone in TWRP, heimdall detect pty-wedged — later
flash prefix-readback proven, BOOTED).
Slack81 verdict (`e563449948a10328dcfdc7b6f5a215b3e100a16d2a95233f50b8bccc5a815cc6`,
`tmp/harvest5/out/slack81-fresh.txt`): breakthrough no-panic —
timerfix-v3 proven, no `thread_call.c:2096` panic; HBEAT x2
pre=[0,1]; trap3 `kr=0`/`mr=0` 8/8; fsck[4] 46.063s skipped OS
container; mount[5] 46.322s stopped post-sysctl; ustacks
44.535s no backboardd; errnos `stat64=2` ENOENT /
`getattrlist=22` EINVAL (`tmp/mountaudit/report.md`); cut
48.006s.
Slack82 (`92a41559c6af781780df1c88ce0ead308a1a284d4564cd538f501b3d665e770e`,
`tmp/harvest7/out/slack82-fresh.txt`): no panic, HBEAT x4
pre=[0,1,2,3], cut 47.136s at launchd `fsctl` after `sysctl
mib 6 143=22`, just before fsck/mount spawn phase (slack81
pace equivalent); LWAIT/CONSTRUCT absent this capture (loader
kept-lines empty, cut before construct phase); ustacks
no-backboardd x4 to 38.625s.
Do-not-flash lineage retained: cand80v2 `cf32d50d...`
panic-proven, alt-v2 `833dc2fc...`, v1 `f074ec42...`
(same v1/v2 lineage); cand82 `6910ee00...` SUPERSEDED by
cand83, never substitute; v2-lineage kernel `943541ad...`
never target. Loaderonly cand81 `e90d957a...` held after
slack80, NOT flashed. Modem B-hunt negative: harvest4
section B found no modem_pr/mcfg on /firmware (list-only,
no pull). Launchd branch: trap#3 sync-MIG block Fork C
rank 1 hypothesis (`tmp/lwait79/`); unfix now in cand83
kernel but mirror-useless per xpctrigger (`tmp/xpctrigger/`):
pid1 libxpc `ctx[0]` branch never reads special4 and
send-core refuses `0x8d` before port use, so
`UNFIXDIAG mirrored=1` proves mirror-installed ONLY, not
uncork/curative. Cand79 rollback image `1d929e23...`
host-preserved (primary); phone in TWRP (user), TWRP
unaffected. No device run by assistant.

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
  (`lcdb_ldo`/`lcdb_ncp`): min 4000000 uV both (baseline; devices `be2b5bcb`
  supersedes the malformed decompile min), max 6000000 uV both.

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
  GPLv2-only (`ss_dsi_panel_S6E3FA9_AMB667UM06.c:17-19`). Applied
  (`tmp/panelapply/`, hakios `47922274` / devices `9b55af1e`): inc
  promoted verbatim in-tree as `drivers/board/panel_s6e3fa9_init.inc`
  (cmp identical, byte-verify vs stock still MATCH 15 ON + 2 OFF,
  176 B) and wired in new `drivers/board/panel_s6e3fa9_dcs.c`
  (`hakios_panel_tx_on/off_cmds`, payload `bytes+7`, delay byte 4,
  HS on / LP off). BE-length correction (load-bearing): design
  formula `bytes[5] | bytes[6] << 8` is byte-swapped vs stock
  `((data[5] << 8) | data[6])` (`dsi_panel.c:2599`); every row has
  `bytes[5]=0`, so design yields 512-2560 (refused) while stock
  yields 2-10. Implemented `(bytes[5] << 8) | bytes[6]`; scratch
  self-check asserts all 17 rows, `dcs_check PASS on=15 off=2`.
- DCS export DONE: `hakios_dsi_send` (HS/LP) + pure `dsi_dcs_words`
  packing (hakios `c3d28ab`, devices `9d0c436`).
- DSI clocks-off: skeleton in `tmp/paneldcs/dsi_clocksoff_skeleton.c`
  plus `tmp/clockofftest/` PASS; in-tree impl landed (`hakios_dsi_clocks_off`,
  hakios `fe3c1087`, devices `f9b4af6f`).
- `panel {}` schema IMPLEMENTED: feature bit 25 (`panel-s6e3fa9`, hakios
  `7a3d212d`, devices `45887cd2`); A71 `panel {}` supplies
  `ldoa13`, `""`, `""`, `ldoa18` (vddio, lab, ibb, vdda; lab/ibb are
  SPMI-LCDB, not RPMh) with `supply-mv` now `<1696 0 0 3000>` stock-init
  (see supply bullet below). RPMh need deferred: A71 soc
  has pins+display only for this feature (`tools/boards.py` comment).
- SPMI LCDB helper landed (hakios `8c9426aa`, devices `33893e77`;
  `lcdb_test` 10/10, `spmi_test` 17/17; registered in MAINTAINERS hakios
  `0953abbe` / devices `3288a1ad`, maintainers 14 OK).
- RPMh regulator helper landed (hakios `455f00cd`, devices `3288a1ad`):
  shared helper, ft5x06/fts/goodix converted, 116 touch scenarios PASS;
  devices mirror complete incl. goodix bounds + 0001 patch lines for
  `regulator.c`/`sec_ts.c`.
- Panel supply vote audit DONE: stock S6E vote **UNKNOWN**. Stock panel
  supply entries list `vddi`/`vddr` only (both min/max `<0x0>`), so the
  four rails (vddio/lab/ibb/vdda) stay firmware-left-on. Pool candidate
  `supply-mv = <1800 4600 4600 3000>` is unproven for S6E (baseline,
  devices `08bb1f8a`). Round-2 (`tmp/panelsupply2/`): panel votes absent.
  Supplies now FILLED stock-init (`tmp/panelapply/`, hakios `47922274` /
  devices `9b55af1e`, mirrored cmp=0): `supply-mv = <1696 0 0 3000>`
  (slot order vddio, lab, ibb, vdda; vddio 1696 = ldoa13
  `qcom,init-voltage` range 1696-1904, vdda 3000 = ldoa18 XOB-fixed
  min=max 3000, checker range 2800-3000; lab/ibb 0 adopted at
  validate-time by lcdb2). Values are stock-init inside checker ranges,
  NOT proven panel votes (panelready: NONE FOUND).
- LCDB2 adopt left-on applied (`tmp/panelapply/`, same commits):
  `drivers/board/lcdb.{c,h}` + `panel_s6e3fa9.{c,h}` adopt gates /
  read-only semantics; lab/ibb adopted per-boot at validate-time.
- Panel driver IN-TREE uncalled (hakios `a24bc3c`, reg `095589b`;
  DCS applied above): `drivers/board/panel_s6e3fa9.{c,h}` +
  `panel_s6e3fa9_dcs.c` + in-tree inc, host test 14 scenarios,
  `supply-mv = <1696 0 0 3000>` (lab/ibb adopted), no wiring
  (`drivers.c`/Kconfig untouched), nothing calls the driver yet,
  NOT RUN ON A PHONE, on-device validation pending.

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
- Panel driver SKELETON `tmp/paneldrv/` ALL PASS: `mv=0` fail-closed per
  supply, clocks-present precondition (no in-tree clocks-on export; clocks
  are firmware-left-on). Superseded by in-tree uncalled driver (hakios
  `a24bc3c`, 14 scenarios); DCS now applied in-tree (above).
- Panelapply tests PASS both trees (`tmp/panelapply/`): features cmp=0,
  boards check ok (hakios 3 boards/3 SoCs, devices 2/2 + `--devices .`),
  `boards_test` 86 OK both, `tools_test` 22 OK both, `lcdb_test`
  10 scenarios ok, `panel_s6e3fa9_test` 14 scenarios ok,
  `targeted_failed=0` (sanitizers, aarch64/qemu legs omitted host-only);
  mirror cmp post-commit 8/8 IDENTICAL. Host-only, not on-device proof.

### Blocked on
- Panel supply vote for vddio/lab/ibb/vdda **UNKNOWN** (stock votes only
  `vddi`/`vddr`; `supply-mv = <1696 0 0 3000>` are stock-init values
  inside checker ranges, not proven votes; lab/ibb adopted at
  validate-time; lab/ibb LCDB regulator min itself is recorded, see
  Hardware); on-device validation pending (driver uncalled, NOT RUN ON
  A PHONE); cmd-mode auto-refresh / GOP op1 flush skip unproven
  host-side; first device bootlog (`found supported panel` vs
  `choose last panel`) is the evidence (baseline: Display).
- Vendor gamma table / HBM above level 255 not encoded; reset/TE not driven,
  relies on bootloader splash state (baseline: Vendor cross-check).

### Next host step
Panel driver in-tree uncalled; GPL DCS table applied and `supply-mv`
filled stock-init (above) — decisions done, NOT proven votes. Next:
on-device validation pending (nothing calls the driver yet); produce
the panel XML from the embedded stock DisplayDxe XML (authoritative)
and diff it host-side against the hand XML.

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
- PDC dirconn helpers IN-TREE (hakios `94dcf9a6`, devices `3d9b0db0`;
  `pdc_test` 5/5, registered in `run.sh` hakios `021e67be` / devices
  `357dac5d`; SCM io wrappers in `scm.h`).
- `sec_ts` wiring in devices COMPLETE (mirror batch C `ba1490ee`:
  Kconfig `TOUCH_SEC_TS` + `drivers.c` init branch; `kconfig_test` in
  devices 5/5 with `HAKIOS_DEVICES` env).
- Touch IRQ complete default-off (hakios `4bf837c` routes aggregator/dirconn
  in `sec_ts.c`; `59420e3` bootarg `touch_irq=` 0/1/2, docs 323 args):
  missing tile/PDC bases fail-closed to polling, polling byte-unchanged
  when NONE.

### Host-proven
- `tmp/touchtest2/` + `tmp/tlmmtest/`: `touch_sec_ts_test` 24/24
  host+aarch64 loop x5 PASS after race fix (hakios `064e251`), `tlmm_test`
  8/8, ALL PASS on host. Model of the chip only.
- Touch IRQ wiring SKELETON `tmp/touchirq/` ALL PASS superseded by in-tree
  default-off implementation (hakios `4bf837c`/`59420e3`): route switch
  NONE / AGGREGATOR INTID 240 / DIRCONN INTID 569 via `touch_irq=`.
  Device readback must still pick the route.
- Touch READY audit (`tmp/touchready/`): ready for opt-in device test
  (`touchscreen=1 touch_irq=1`, then separately `touch_irq=2`); polling
  rescues known gaps. Still unproven on device (no `touch_irq` boot yet).

### Blocked on
- Firmware `tsp_sec/y771_a71_1l.bin` lives in chip flash; no upload path.
  Chip in boot mode (`0x10`) is reported and not used (baseline).
- Real I2C/power/IRQ behaviour is runtime-only; no device run since cand60.
- IRQ routing via PDC implemented default-off (`touch_irq=` 0/1/2), route
  undecided device-side: stock-exact dirconn pin 57 -> INTID 569 vs
  aggregator INTID 240 passthrough; pick after device readback. Missing
  tile/PDC bases fail-closed to polling.

### Next host step
Keep the 24-scenario model green on any `sec_ts.c` change. Nothing
host-side proves the physical chip; touch IRQ route device readback gated.

## GPU

### Hardware
- Adreno 618, chipid `0x6010800`, IRQ SPI `0x12c`,
  `gpu_region@97715000` removed-dma-pool, KGSL SMMU `0x5040000`,
  `gfx3d_user` CB `0x1c5` (baseline: GPU).
- Zap blob pinned by firmware paths audit (`tmp/fwpaths/paths.md`):
  `a615_zap` (.mdt+.b*) under `/vendor/firmware_mnt/image` HIGH;
  `a630_zap.mbn` name LOW/conflicting. GMU name corrected to `a618_gmu.bin`
  (pull both a618/a630).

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
- Blobs absent on host (paths audit DONE): `a618_gmu.bin` added (a630_gmu
  conflict, pull both), `a630_sqe.fw` confirmed, `a615_zap` pinned;
  all under firmware dir, extraction device-gated.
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
  and the feature. Legacy `hakios/drivers/board/wifi.c`/`wlfw.c` remain
  WCN6750-only (`wifi=1` on a non-WCN6750 board refuses); new WCN3990
  driver/platform below are in-tree uncalled. SNOC reg / SID / regulator
  voltages still omitted-from-schema (no keys).
- Generator `tools/mk-wlfw3990.sh` (hakios `650ecff`, 19 ei tables
  build-time).
- Driver `drivers/board/wifi3990.{c,h}` uncalled (hakios `d98be40`, 16
  scenarios incl. rail33 + hyp_release); hyp_release wired once-only in
  `wifi3990.c` (hakios `9489d99`).
- Platform `drivers/board/wifi3990_platform.{c,h}` (hakios `2e871e9` +
  hyp SMC extra-buffer fix `3a90206` — call7 REMOVED, mpss model x5 extra
  buffer; XO rfclka1 cmd-db fail-closed). MP_ASSIGN discrepancy note:
  mpss.c model correct per `qcom_scm.c` evidence.
- Registrations hakios `774a2bb`/`5866b20` (`wifi3990_test` outside
  `run.sh` loop, needs generated header + per-TU flags; platform test IN
  loop).

### Host-proven
- Devices `workbench/board_test.c` `a71_wifi_profile` scenario asserts
  radio-model 2, the MSA region, board data `bdwlan.bin`, feature
  `wifi-wcn3990` listed, and no WCN6750 driver claimed (suite 12/12).
  Generic QMI suite results in `tmp/hakios-check/make-test.log` are not
  A71 proof.
- `wifi3990_test` 16 scenarios (incl. rail33 + hyp_release, per-TU flags,
  outside `run.sh` loop) and `wifi3990_platform_test` 6x2 host+aarch64
  PASS in rerun3 (`tmp/maketest3/`); platform test IN loop.

### Blocked on
- Blobs absent on host: `wlanmdsp.mbn`, `bdwlan.bin` (paths audit:
  `bdwlan` subdir + `wlanmdsp` still LOW/UNKNOWN; baseline WLAN).
  Gap #1 (`tmp/wifiblock/`): firmware sweep-proven absent on host.
- SNOC/QMI runtime path unproven; driver/platform in-tree uncalled.
- Device readbacks pending: rfclka1 cmd-db presence, SMC hyp status.
  `rfclka1` addr absent host-locally (`tmp/rfclka/`): no proven numeric
  cmd-db address; runtime name lookup only, test fake uncorroborated.

### Next host step
Write `scripts/extract-files.py` (pending; pull list prepared, see
Cross-cutting) host-side; no WiFi enable claim until blobs exist, device
readbacks pass, and SNOC schema keys land.

## Cross-cutting blockers

- Firmware blobs not on host; paths audit DONE (`tmp/fwpaths/paths.md`):
  `a615_zap`/`venus`/`npu`/`tsp_sec` paths pinned under
  `/vendor/firmware_mnt/image`, `a618_gmu.bin` added (a630 names conflict,
  pull both), `ipa_fws` both dirs (`firmware_mnt/image` + `/vendor/firmware`
  yupik), `bdwlan` subdir + `wlanmdsp` still LOW/UNKNOWN.
  `scripts/extract-files.py` pending; pull list `tmp/fwextract/-needed.txt`.
  Extraction device-gated (revocation ACTIVE). Affects GPU, WiFi,
  ADSP/CDSP/modem.
- Panel supply vote **UNKNOWN** (stock votes `vddi`/`vddr` only; see
  Display — `supply-mv = <1696 0 0 3000>` stock-init, not proven votes,
  lab/ibb adopted by lcdb2, on-device validation pending).
- Darwin165 inputs recreated (`tmp/fetchAexec/`): `darwin165/` tree
  KEPT 6.3G (6516708586 B), cache 43 files, rootfs 43410 files /
  cryptex 1457 / cryptex-app 884, sentinel `.done-rootfs` present
  (same-second as copied `select-system.py`), manifest 59854 lines,
  EXIT=0 attempt 3 (2 scratch bugfixes: symlink-aware size sweep,
  manifest `[ -s ]` check). No volume build (`mkapfs` not run);
  candidate build blocked F/S decision + lane (main decides
  retention). Rollback: `rm -rf …/darwin165`, recreate from
  `/home/signalss/a71/tmp/ios-check/` inputs (permanent on host).
- Guard: both Enhanced-V2 restrictions exempted host-side (xnu
  `ed4ee3b` extends the task-control exemption to the OOL array count
  check); kernel relinked `ab7021db5b0f...1bda73`, packed into cand66
  host image, VERIFIED PASS host-side. Third-restriction audit DONE:
  cand66 sufficient inferred (launchd COPY_SEND 19 via MIG types; no dest
  exemption at `ipc_kmsg.c:2492-2494`); discriminator `EXC_GUARD` flag
  `0x01<<56` if wrong, recipe ready. No device proof. Kernel guard2
  rebuild check DONE: NOT byte-identical (fresh `c3ef398f...` same size;
  with date/objroot pinning only 3928B differ = LC_UUID + `__FILE__`
  prefixes; nm count identical 68088) — source-identical verdict,
  `tmp/krebuild` deleted.
- Slack gate hardware-only objections: BA-write-while-running (S1) and
  doorbell masking (S2) above.
- `make check` docs-check FIXED (323 args; see Boot). `make test` rerun8
  (`tmp/maketest8/`, head `fa4afb1f`): exit 0, 207 sections, 0 FAIL
  (rerun5 205 superseded; rerun3's touch publish-race FAIL fixed
  `064e251`/`12557df`).
- Watchdog unarmed (`tmp/watchdog/`): Haven virt-wdt SMCs return -1 on
  SM7150 (feature absent), `wdt_armed=0`, nobody pets; HW wdt untouched.
- PSCI benign + 7-core math keep 7+1 (`tmp/psciwarn/`, `tmp/core0/`):
  `secondary-entry not found` expected on cand71; core0 stays loader,
  kernel gets 7 cores (external hung watcher vs `cpus=8` exclusive).
- Mirrors CONVERGED: recount of tracked files (mode+sha via `ls-files
  -s`) — 1504 common files identical, 0 differ / 0 only-one-side (devices
  1674 tracked = 1504 common + 170 `a71/` excluded; `tmp/mirrorrecount/`
  at hakios `fa4afb1f` / devices `9e2e6e7b`, drift `a71/` docs only;
  prior recount `tmp/mirrorcheck/report.md`). Both clean at
  recount apart from this file in devices. History: libmini + `init.c` +
  `init_test.c` synced identical (devices `53dc5fa`, `5d006de`; `usleep`
  busy-wait deliberate); `boards.py`/`board.h` synced identical (devices
  `b19f6292`); sync batches A (`732392bb`), B (`dbeb4175`), C
  (`ba1490ee`) + `input.c` (`e811254f`) + template intf-flush-bit
  (hakios `bf44dfd7` / devices `a47fb3ea`). `boards_test` 86 OK in both
  trees (`intf_flush_bit` fixed).
- Scratch cleanup (main agent): deleted `tmp/loaderrebuild` (58M) +
  `tmp/work/a71.payload.bak-*` (591M); payload backups regenerable.
  `tmp/work/darwin-cand20.bin` + `tmp/hunt51cache` DELETED by user
  decision (was pending in pass4); `tmp/maketest3/` logs kept,
  `tmp/krebuild` deleted (see Guard).

## Candidate lineage

Images in `/home/signalss/a71/tmp/work/` (`boot-phoenixNN.img`) and
per-candidate scratch dirs. Device boot partition NOW holds
cand83 `0750f0f4...` (flashed exact-sha, BOOTED slack81/
slack82; prefix readback boot81rb/boot82rb head-sha == image;
cand79 `1d929e23...` host-preserved primary rollback). Prior
cand80v2 `cf32d50d...` panic image superseded on device.
Cand72cheap/cand73/cand74/cand75all host-only, NOT flashed
(each needs user exact-sha go).

| Cand | sha256 (prefix) | Delta |
| --- | --- | --- |
| cand60 | `a3414431a26b` | On boot partition; base for cand64+ (residue class only). |
| cand64 | `0d1cea51801c` | Loader swap only (`loader.efi`), from cand60. |
| cand65 | `6f956eb0e54a` | Guard kernel v1 (`525af282dd72...`) + drop `ipc_legacy=1`; PASS (host). |
| cand66 | `0a45056daf56` | Guard2 kernel (`ab7021db...`, both guard exemptions), from cand65; VERIFIED PASS (host-only, not flashed). Reconfirmed on disk; HEAD `loader.efi` byte-identical (`b65b12a1...`); runbook `tmp/fwextract/runbook-cand66.txt` (146 lines). |
| cand67 | `fc565f744ffe` | Kernel `fb9dd825...` (hakios `aceada23` + xnu `ed4ee3b` + surface try-lock `36096ab` + touch aggregator `aceada23` + scratch `sched_prim` include), from cand66; loader `b65b12a1...` unchanged, cmdline = cand66 (no `ipc_legacy`); PASS (host-only, not flashed; 9052160 B). Runbook `tmp/cand67/runbook-cand67.txt`. |
| cand68 | `9840736c67cc` | Cmdline-only vs cand67: appends `fb_flip=0 fb_scanout=0` (framepath top hypothesis); kernel `fb9dd825...` + loader `b65b12a1...` identical to cand67; PASS (host-only, not flashed; 9052160 B). Runbook `tmp/cand68/runbook-cand68.txt`. |
| cand69 | `bd727499ba9a` | Reproducibility vs cand68: kernel only replaced; kernel `e3e875e1...` 18460112 B from committed hakios `bb3c466f` + xnu `ed4ee3b` (guard `ipc_policy.c` `398fa57..ed4ee3b` only, zero scratch tweaks; wifi3990 8 symbols uncalled, sec_ts aggregator, `_IOLockTryLock`, AppleM2CLCD 23); loader `b65b12a1...` + cmdline cand68 exact (no `ipc_legacy`) identical; PASS (host-only, not flashed; 9054208 B, verify incl. 9MiB readback); supersedes cand68 as preferred. Runbook `tmp/cand69/runbook-cand69.txt`. |
| cand70 | `1c223e8a` | Loader rebuilt with boot slack defines (hakios `fa4afb1f` / devices `789276b1`; no device `echo_kernel_log`); flashed exact-sha. User boot: NO second screen, slack fresh `cbf8463d...` = 3x4096 B verified writes, namespace 23 `EXC_GUARD` 0 fresh; launchd abort ns7 `could not set up inheritance port` at `mach_ports_register` after hello. |
| cand71 | `1ca5cb2b` | INHERITDIAG kprintf diag kernel only vs cand70 (xnu `5328f65` sites A/B/C); loader/cmdline identical to cand70. Boot: init stall pre-launchd-exec, INHERITDIAG raw 0 fresh; hello/ns7 hits are cand70 residue (parse53, `tmp/hangwhy/`, `tmp/initstall/`). |
| cand72 | `4c5000fa` | Diagmirror kernel only vs cand71 (xnu `23bcd67` `hakios_tl` ring mirror, hakios `40ed49e1`); loader/cmdline identical to cand71. Flashed exact-sha, NOW on boot partition; not yet booted by user at last check (slack72 == slack71 `02254c07...`). |
| cand72cheap | `cc16004e` | Cmdline append only vs cand72: `apfs_cheap=0` (verified token `tmp/cheaparg/`; cheap-fill/`am_lock` audit `tmp/apfslock/`); kernel/loader identical to cand72. Host-only, NOT flashed. |
| cand73 | `0f9f3876` | MIG scratch kernel `ae381271...` only vs cand71 (xnu `23bcd67` diagmirror + `ipc_kmsg` OOL expansion +38/-1, `tmp/migfix2/`, NOT committed to xnu main); loader/cmdline cand71. Host-only, NOT flashed. |
| cand74 | `87763ddc` | Framefix kernel only vs cand72: kernel `e5a1ee51...` (hakios `540a7061` selector74 count1/{1,1} + xnu `23bcd67`); loader/cmdline cand72. Host-only, NOT flashed. |
| cand75all | `d0b041ce` | Packing at task brief; kall 4-fix kernel `fabd510c...` (xnu `800c627d` heartbeat + diagmirror + framefix + MIG scratch-only, evidence PASS a-d in `tmp/kall/`, MIG NOT committed to xnu main) vs cand72 kernel only; image appeared host-only during this edit, verify PASS. NOT flashed. |
| cand76 | `d8566f0c` | Cand75all kernel/loader + applog cmdline append (`applog_name=backboardd exec_log=backboardd`, verify PASS `tmp/cand76applog/`); flashed exact-sha, BOOTED user manual 2+min. Fresh slack76 `abe371ae...`: init PASSED stall, hello from launchd.1 fresh, ns7 panic inheritance port, INHERITDIAG 0 raw, HUNG post-panic (heartbeat unproven), no spawned/opened-by. |
| cand77 | `0535fb3c` | Diag77 kernel `ae423064...` + heartbeat-print loader `8f74ace0...` only vs cand76 `d8566f0c...`; cmdline 401 B/identity/ramdisk byte-identical, verify PASS `tmp/cand77pack/`; flashed heimdall `--BOOT` exact-sha, BOOTED. Fresh slack77 `a509ec36486fb64a29f7428e86fc78e8ffcd64c1c2d98966fa2305a76c194422` (`tmp/cand77pack/parse77.txt`, `tmp/timeline77/`): init PASSED, hello fresh, `MIGDIAG copyin id=3403 size=64 dcnt=1 type0=2 aux0=1` / `MIGDIAG stub3403 check=-304 size=64 dcnt=1 bits=0x80001211` / `REPLYDIAG id=3503 size=44 dcnt=0` (no `ret=`), ENTERDIAG/INHERITDIAG 0 raw, heartbeat 1, ns7 panic pre-spawn. B2a: gate size equality `ipc_kmsg.c:2944`, kernel 64 vs required 52. Next cand78v2 gatefix3403 bounded+normalize. |
| cand78b | `ccb139c3` | Gatefix3403+replydiag2 kernel `4ce85789...` only vs cand77 `0535fb3c...`; loader `8f74ace0...` + cmdline 401 B/identity/ramdisk carried byte-identical, verify PASS `tmp/cand78bpack/`; flashed heimdall `--BOOT` exact-sha, BOOTED, boot-prefix readback match `ccb139c3...`. Fresh slack78 `b674243a2aa31613658471d481f22d9a44388a721392b459f8c086aaa29814e5` (`tmp/cand78bpack/parse78.txt`, `tmp/timeline78/`): init PASSED, hello fresh, `MIGDIAG copyin id=3403 size=64 dcnt=1 type0=2 aux0=1` / `ENTERDIAG register3 task=0xfffffff50fece838 p1=0x100b4fe0 p2=0x0 p3=0x0 self=1` / `REPLYDIAG id=3503 size=44 dcnt=0 ret=0 (0x0)`, success combo S0, INHERITDIAG/stub3403/ns7 0 raw; post-ret=0 `Darwin Bootstrapper Version 7.0.0` + boot-args Notice incl. `applog_name=backboardd exec_log=backboardd`, zero spawn/exec; HUNG `heartbeat 1` hang-detector, no PANIC. Next blocker: launchd wedge post-boot-args pre-exec (hypothesis rank 1); cand78c injection DEFERRED. |
| cand79 | `1d929e23` | Hbstall diag kernel `4a9d15923a1835f23d368191fd89a6bb1559fb5040a70b23e01c55464c33159d` only vs cand78b `ccb139c3...`; loader `8f74ace0...` + cmdline 401 B `b1f4c54a...`/identity/ramdisk carried byte-identical, verify PASS `tmp/cand79pack/`; flashed heimdall `--BOOT` user-go exact-sha, BOOTED, prefix readback exact `1d929e23...`. Fresh slack79 `6b4f2f17f6807aefd5da237a0ecc9ff1e91e027add80de5109f6d882dde5d332` (`tmp/cand79pack/parse79.txt`, `tmp/lwait79/`): `MIGDIAG copyin id=3403 size=64 dcnt=1 type0=2 aux0=1` / `ENTERDIAG register3 task=0xfffffff4300cf7f0 p1=0x6348e700 p2=0x0 p3=0x0 self=1` / `REPLYDIAG id=3503 size=44 dcnt=0 ret=0 (0x0)`, `HBEAT fire pre=0 en=0` x1 fresh, `HBEAT2` 0 raw, `LWAIT trap#1 rcv_name=0x50f timeout=0 opt=0x8004070200000003` / trap#2 same / trap#3 `rcv_name=0xe03` same timeout/opt, INHERITDIAG/stub3403/ns7 0 raw; HUNG `heartbeat 1` hang-detector, no PANIC. Timer-death confirmed (promotion entry never reached); trap#3 sync-MIG block Fork C rank 1 hypothesis (entry-only). Next cand80 timerfix HOLD v2 pending, review must-fix 1-2, NOT flashed, no sha claimed. |
| cand80v2 | `cf32d50d` | Timerfix-v2 kernel `9da1fa34cd3c0e681cf4edce99df0e2ee3bda14d4a5a4027571f3722c80c9b9e` only vs cand79 `1d929e23...`; loader `8f74ace0...` + cmdline 401 B `b1f4c54a...`/identity/ramdisk carried byte-identical, verify PASS `tmp/cand80v2pack/`; flashed heimdall `--BOOT` user-go, prefix readback proven (boot80rb head-sha == `cf32d50d...`). Fresh slack80 `3ee4c23d9a2edd6b340c63d32f5f7719d22b300d540523470a4a718292030017` (harvest4 device-side dd file pull, no exec-out tail; `tmp/slack80parse/VERDICT.md`): `== PANIC: thread_call.c:2096 Assertion failed: ml_timer_forced_evaluation() == TRUE at pc 0xfffffff0073c0f38, lr 0xfffffff0073c0f28` (staged abs=3845), all diag counts 0 (panic pre-register3/pre-heartbeat); parse53 timestamps bug footnote (exit 1, signatures complete). Verdict DO NOT FLASH panic-proven (forced_evaluation TRUE return contract). Root cause corrected: v2 store elimination, not expire_local encoding. Superseded on device by cand83 (timerfix-v3 flashed exact-sha, BOOTED slack81/slack82, no panic). |
| cand83 | `0750f0f4` | Timerfix-v3+unfix+cand81-diag+hostport-diag kernel `3aee972a4d6e2fdb35238051c5d757aadd5ad7ffb3b167042fb46d8ba582a161` (18461336 B) only vs cand82 `6910ee00...` (superseded, never substitute); loader `8f74ace0...` + cmdline 401 B `b1f4c54a...`/identity/ramdisk carried byte-identical, verify PASS `tmp/cand83pack/` incl. 9MiB (image `0750f0f4f248ae9f1a14b503b4a6aadd9ecdcb8769ccddbea4b6e6a9885a6706`, 9056256 B). Disasm gate PASS: forced rescue-only, `stlr` in_progress stores materialized. FLASHED exact-sha (user DOWNLOAD; initial go attempt TWRP/pty-wedged, later prefix readback boot81rb/boot82rb == `0750f0f4...`), BOOTED. Slack81 verdict (`e563449948a10328dcfdc7b6f5a215b3e100a16d2a95233f50b8bccc5a815cc6`, cut 48.006s): breakthrough no-panic v3 proven, HBEAT x2 pre=[0,1], trap3 kr=0/mr=0 8/8, fsck[4] 46.063s skipped OS container, mount[5] 46.322s stopped post-sysctl, ustacks 44.535s no backboardd, stat64=2 ENOENT/getattrlist=22 EINVAL (`tmp/mountaudit/report.md`). Slack82 (`92a41559c6af781780df1c88ce0ead308a1a284d4564cd538f501b3d665e770e`, cut 47.136s): no panic, HBEAT x4 pre=[0,1,2,3], cut at launchd fsctl after sysctl mib 6 143=22 just before fsck/mount spawn (slack81 pace equivalent), LWAIT/CONSTRUCT absent (loader kept-lines empty, cut before construct phase), ustacks no-backboardd x4 to 38.625s. Do-not-flash retained: `cf32d50d...`/`833dc2fc...`/`f074ec42...`. |

## Status 2026-12-12 (panel/wifi/DSI/cand88)

Update 2026-12-12 superseding cand83 stopping point above; `## Sources` below unchanged. Basis `tmp/bringupaudit/report.md` (0/6 stale tokens at devices `e16149a9`).

- Panel chain landed (xnu, local): dsiextra `b46254574f2e1b3ead598b15f82ef43a1ceaba44` `[PANEL]` DSI FIFO/packer API (`tmp/dsiextraexec/report.md`); board.h `00ad4ca9c7127f8d0ae67462d06241c7ace0f196` `[PANEL]` S6E3FA9 feature bit + panel struct (`tmp/boardpanelexec/report.md`).
- Platform landed (xnu, local): tlmm `767286e067f81c9a280dce36b7f445b53cb00ef8` `[PLATFORM]` tlmm TLMM_INTR defines+helpers (`tmp/tlmexec/report.md`; also `tmp/cand88plan/report.md` SS0); board_table `4593744bd73096d2ff2021063de27097361742e0` `[PLATFORM]` landed BUT generated/gitignored force-add caveat - durability trace `tmp/board-tablegen` pending main reset-vs-keep verdict, do not treat as resolved (`tmp/boardtableexec/report.md`, `tmp/statusnow/report.md` SS13).
- Wifi landed earlier (xnu, local): `33a9a598fb8b511536b0ca7ced619f6376d94ad3` `[WIFI]` wifi3990 board driver + scm/board deps (`tmp/wifiimportexec/report.md`).
- Hakios DSI-read v2: local `892324b76b2c6a59184343d2fbfea23f55f8e9d2` `[PANEL]`, ahead 1 vs `origin/common` `9892046e`, NOT pushed; syntax PASS, cand88 link + device proof pending (`tmp/dsireadv2exec/report.md`; push verdict NO `tmp/hakiospush/report.md`).
- cand88: Option A plan (`tmp/cand88plan/report.md`); build in flight, pins TBD - no `tmp/cand88pack/report.md` at write time, no image sha/size claimed.
- Next boot: B87b `1278998340ae2d7af57e7e444d7c805695105ea8b2ff6a02f317e8f46a3ed8e1` (9066496 B) - user exact-sha go pending (`tmp/flash87bprep/report.md`); cand88 separate go after, own exact sha.
- Queue (`tmp/statusnow/report.md` SS13): scm (held pending board_table verdict) -> sec_ts(+pdc) -> modemguard guard-only -> adreno inert.

## Update 2026-12-12 (cand88 landed)

- cand88 LANDED BUILD+PACK PASS both passes EXIT:0 (`tmp/cand88pack/report.md` §3/§5); img `9454470f4bf9cb37cde935f02e612f7bed04f9e031090c1352de8023857ca79f` 9066496 B, kernel `951c249e7cef…074b` 18479688 B; kernel-only diff vs B87b.
- Unflashed; separate user exact-sha go required (`tmp/cand88pack/report.md` §7), no go carries over.
- Supersedes line 671 above: "build in flight, pins TBD" is stale.

## Update 2026-12-12 (queue closed / cand89 gates-ready)

- Queue closed: `767286e06` [PLATFORM] tlmm: TLMM_INTR defines+helpers (sec_ts prerequisite) -> `117c44e9b` [PLATFORM] scm: hakios_scm_io read/write (sec_ts prerequisite) -> `dd709e025` [TOUCH] sec_ts: Samsung sec touchscreen IRQ/polling + pdc.h (src87 lineage) -> `ecd9e28fb` [MODEM] guard modem init for SM7325 || SM7150 -> `c9faff69f` [GPU] adreno_profile: Adreno-618 refusal (`tmp/queueclosed/report.md`); link/device NONE.
- Remaining delta only: generated `board_table.h`/`kconfig.h` (+ `wlfw_wcn3990.h` absent-real/src87-disk-only) / keep-real ft trio differ expected / `drivers.c` modemguard-ahead-of-src87 intentional.
- cand89 real-lineage build gates-ready (`tmp/cand89gates`), unflashed; separate own-go exact-sha required, no go carries over.
- Hakios ahead1 NO-push (DSI-read v2, line 670 pin); device `panel:id` pending.

## Sources

`hardware-baseline.md` (all hardware values above),
`darwin-root.md` (neighbour style), HakiOS
`Documentation/architecture.md` / `boot-args.md` (framing only),
`proprietary-files.txt`, `tmp/harness-hc/harness.py`,
`tmp/touchtest/build.log`, `tmp/adrenotest/build.log`,
`tmp/hakios-check/make-check.log`, `tmp/hakios-check/make-test.log`,
`tmp/mk64.py` / `mk65.py` / `mk66.py`, `tmp/harness-hc/harness2.py`,
`tmp/paneldcs/s6e3fa9_init.inc` / `verify_s6e3fa9_init.py` /
`panel_state_harness.py`, `tmp/fwextract/-needed.txt`,
`tmp/fwextract/runbook-cand66.txt`, `tmp/paneldrv/`, `tmp/touchirq/`,
`tmp/dcstest/`, `tmp/clockofftest/`, `tmp/tlmmtest/run.log`,
`tmp/touchtest2/`, `tmp/logpartfix/run2.log`, `tmp/initfix/`,
`tmp/pscifix2/run.log`, `tmp/maketest2/make-test.log` (prior rerun exit 0,
superseded), `tmp/maketest2/docs-check.log`, `tmp/maketest3/make-test.log`
(rerun3, exit 2, 1 FAIL, since fixed), `tmp/maketest4/make-test.log`
(rerun4, exit 0, 0 FAIL), `tmp/maketest5/make-test.log` (rerun5, exit 0,
0 FAIL), `tmp/maketest8/report.md`, `tmp/fwpaths/paths.md`,
`tmp/mirrorrecount/report.md`, `tmp/parsefix/report.md`,
`tmp/hangwhy/report.md`, `tmp/initstall/report.md`, `tmp/initfreq/report.md`,
`tmp/diagmirror/report.md`, `tmp/hbeatfix/report.md`, `tmp/framefix/report.md`,
`tmp/frameR1/report.md`, `tmp/migfix2/report.md`, `tmp/kall/report.md`,
`tmp/cheaparg/report.md`, `tmp/apfslock/report.md`,
`tmp/cand72/runbook-cand72.txt`, `tmp/cand72cheap/runbook-cand72cheap.txt`,
`tmp/cand73/runbook-cand73.txt`, `tmp/cand74/runbook-cand74.txt`,
`tmp/cand75all/runbook-cand75all.txt`, `tmp/watchdog/report.md`,
`tmp/panelsupply2/report.md`, `tmp/rfclka/report.md`, `tmp/wifiblock/report.md`,
`tmp/psciwarn/report.md`, `tmp/core0/report.md`, `tmp/touchready/`,
`tmp/cand76applog/parse76.txt`, `tmp/cand77diag/report.md`,
`tmp/bdadapt/report.md`, `tmp/fwpull/`, `tmp/zapadapt/report.md`,
`tmp/wifigaps/report.md`, `tmp/panelplan/report.md`,
`tmp/cand77pack/parse77.txt`, `tmp/timeline77/report.md`,
`tmp/gatefix3403/report.md`, `tmp/cand78bpack/parse78.txt`,
`tmp/cand78bpack/report.md`, `tmp/timeline78/report.md`,
`tmp/injectfold/report.md`, `tmp/cand79pack/parse79.txt`,
`tmp/cand79pack/report.md`, `tmp/lwait79/report.md`,
`tmp/hbstall/report.md`, `tmp/timerprom/report.md`,
`tmp/timerfixreview/report.md`, `tmp/mssportexec/report.md`,
`tmp/gmuapplyexec/report.md`, `tmp/cand80v2pack/report.md`,
`tmp/slack80parse/VERDICT.md`, `tmp/slack80parse/parse80.txt`,
`tmp/harvest4/out/summary.txt`, `tmp/loaderonly/report.md`,
`tmp/unfix/report.md`, `tmp/senderhunt/report.md`,
`tmp/xpctrigger/scan_out.txt`, `tmp/xpctrigger/report.md`,
`tmp/timerfix2review/report.md`, `tmp/cand83pack/report.md`,
`tmp/cand83pack/runbook-cand83pack.txt`,
`tmp/cand83pack/disasm-gate.txt`, `tmp/panelapply/report.md`,
`tmp/fetchAexec/report.md`, `tmp/mountaudit/report.md`,
`tmp/harvest5/out/slack81-fresh.txt`,
`tmp/harvest7/out/slack82-fresh.txt`.
