# Samsung Galaxy A71 (`a71`)

| | |
| --- | --- |
| Device | Samsung Galaxy A71, SM-A715F (`a71q`), SM7150 |
| SoC | `qcom,sm7150`; `soc.dtsi` |
| State | Boots HakiOS to the XNU text console on the phone's own panel; stops after 30 s on "waiting for root device". Last seen on the phone 2026-12-02 (iPadOS 17.7.11 donor kernel). |

This package describes the phone to the loader and the kernel. The boot image that carries it is
built in `NoNameBuilder/UniXNU-a71` (`hakios-a71` branch): that repository also has the firmware
platform, the panel, the memory map and the evidence for every value here. Nothing in it is
installed: the boot image is flashed to `boot` only, and a reboot brings Android back while the
`boot` backup is restored.

## State

Seen on the phone means RZ8N71R3BSA, 2026-12-02. "Passes the host check" and "seen on the phone"
are kept apart.

| What | Feature / boot argument | State |
| --- | --- | --- |
| Text console on the panel | — | seen: `MiniIOMobileFramebuffer` reports 1080x2400, 4320 bytes per row; XNU log fills the screen |
| Boot to Darwin user space | — | not reached: no root device |
| Brightness | `backlight { }` | host check only: DCS path and the stock range 1..425 from `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD`; not sent on the phone |
| Touch | `touchscreen=` | no board section, not verified |
| Buttons | `buttons-pmic` / `buttons=1` | no board section, not verified |
| CPU frequency | `cpufreq-epss` / `cpufreq=1` | no board section, not verified |
| Temperature | `thermal { }` / `thermal=` | no board section, not verified |
| GPU | `gpu-a660` / `gpu=1` | disabled in the boot arguments; not verified |
| Sound, camera, Wi-Fi, haptics | | no board section, not verified |
| Storage | `ufs=2`, `ufs_shared_pa=` | no UFS block device in the firmware: `UFSDxe` faults with `TZBSP_ERR_FATAL_SMMU_FAULT`, so it is disabled |

`tools/boards.py status a71` on the main branch lists every feature with what it still needs.

## Where the values come from

| Section | Source |
| --- | --- |
| `memory`, `io-base`/`io-size` | live device tree of the phone (LineageOS 4.14.336 boot image for SM-A715F) |
| `clocks` (`gcc-disp-ahb-cbcr`, `dispcc-mdss-gdscr`, `dispcc-mdss-ahb-cbcr`) | vendor 4.14 `drivers/clk/qcom/gcc-sdmmagpie.c` and `dispcc-sdmmagpie.c`, plus mainline `dispcc-sm7150.c` |
| `panel` / `backlight` | `ss_dsi_panel_S6E3FA9_AMB667UM06_FHD` of the live tree, and the panel XML of the same phone |
| CPU IDs, PON/volume keys | SM7150 vendor sources under `arch/arm64/boot/dts/qcom/atoll*` |
| `adsp` comment | stock boot tree `0x95700000+0x1e00000`, but the live bootloader-relocated value is `0x97f00000+0x2800000`; not enabled |

The device tree itself is never committed: `tools/device.py update a71` brings the package back
from where it came.

## What a boot needs besides this package

The UEFI platform and boot image in `NoNameBuilder/UniXNU-a71` (`hakios-a71`), the iPadOS
17.7.11 (21H461) donor tree and identity made from files you own, and a bootloader that can flash
`boot` (Odin or TWRP). The Darwin user-space image is not published: the kernel stops before it
without one.

## Notes

- The firmware has no `logfs` block device, so the loader's and the kernel's logs go to the
  `logfs` partition by name but never land until a UFS block device exists. Capture the console
  with a camera until then.
- `UFSDxe` is the next gate. The phoenix binary in the tree has its UFS IOMMU create stubbed
  (`UFSDxe.patched.efi`, RVA `0x2488`), so the attempt-5 fault is not explained by that code; a
  test firmware with the driver enabled is built in `UniXNU-a71` (`ufsdxe-test`) and not flashed.
- Do not use the microSD slot for the Darwin root: the phone's UFS is the plan, and the slot is
  slower.
- Touch, audio, cameras, Wi-Fi, GPU and thermal are left alone on purpose. The touch controller
  is `sec,sec_ts` at i2c `0x48` (fw `y771_a71_1l.bin`, dmesg `sec_ts 1-0048:`); the other
  `touchscreen` nodes in the live tree (`st,fts`, `synaptics`, `melfas`) never probe because
  their drivers are not built, so there is no conflict to resolve. HakiOS has no `sec_ts`
  driver, which is the real gap.
