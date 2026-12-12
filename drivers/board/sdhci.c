/*
 * The microSD SDHCI host (soc: sdhci { }, SDCC2): a probe, not a card driver.
 *
 * sdmmc=1    the GCC SDCC2 clocks on (below) and the host controller's
 *            version and capability registers read and said. Nothing else:
 *            no card is initialised, no command is sent, no interrupt taken.
 *
 * Why probe only: there is no MMC/SD core in this tree -- no mmc host API,
 * no block layer under it, nothing for a card init (CMD0/CMD8/ACMD41) to
 * register with. Inventing that core is a second driver, not part of this one.
 *   ponytail: card init, the SDHCI clock divider and bus power (PWRCTL), and
 *   data transfer when an MMC core exists (it is sdhci-msm.c + sdhci.c in
 *   Linux's drivers/mmc/host, on a core this tree has not got); card detect
 *   on the GPIO in sdhci { } when a card driver exists to care.
 *
 * What is turned on, in the order Linux's sdhci-msm probe turns it on
 * (drivers/mmc/host/sdhci-msm.c: core reset, then the iface and core clocks):
 * the SDCC2 apps clock's rate generator set to the TCXO (source 0 in
 * gcc_parent_map_6, pre_div 1 -> 19200000 Hz, gcc_sdcc2_apps_clk_src's table),
 * then the AHB (iface) and apps (core) branches. Every offset is the SoC
 * file's sdhci { } (gcc-sm7150.c; gcc-sdmmagpie.c, the stock 4.14 driver, has
 * the same offsets word for word). No GCC BCR is pulsed: neither reset list
 * has an SDCC entry (gcc_sm7150_resets / gcc_sdmmagpie_resets), and
 * sdhci_msm_gcc_reset takes its reset as optional.
 *
 * The controller's own numbers, from the running tree (live.dts): SDCC2 at
 * 0x8804000, window 0x1000, bus width 4, hc_irq SPI 204, pwr_irq SPI 222,
 * clocks iface/core; and from the A71 overlay, card detect on TLMM GPIO 88
 * (the final overlay revision; an earlier fragment uses GPIO 69). The
 * register map is the SDCC v5 one (live.dts compatible "qcom,sdhci-msm-v5";
 * sdhci_msm_v5_offset in sdhci-msm.c) plus the standard SDHCI capability and
 * version registers (sdhci.h).
 *
 * Nothing here is done unless sdmmc=1 asks for it, and every failure is said
 * and left there: the boot carries on.
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

HAKIOS_DEFINE_SAY(ml_get_interrupts_enabled())

#include "mmio.h"

/* the standard SDHCI registers (drivers/mmc/host/sdhci.h) */
#define SDHCI_CAPABILITIES	0x40
#define SDHCI_CAPABILITIES_1	0x44
#define SDHCI_HOST_VERSION	0xfe

/* the SDCC v5 vendor registers (sdhci_msm_v5_offset, drivers/mmc/host/sdhci-msm.c) */
#define SDCC_MCI_VERSION	0x318	/* core_mci_version */
#define SDCC_GENERICS		0x320	/* core_generics */
#define SDCC_DLL_CONFIG		0x200	/* core_dll_config */
#define SDCC_DLL_STATUS		0x208	/* core_dll_status */
#define SDCC_VENDOR_SPEC	0x20c	/* core_vendor_spec */
#define SDCC_VENDOR_SPEC2	0x210	/* core_vendor_spec_func2 */
#define SDCC_VENDOR_CAPS0	0x21c	/* core_vendor_spec_capabilities0 */
#define SDCC_PWRCTL_STATUS	0x240	/* core_pwrctl_status */
#define SDCC_PWRCTL_CTL		0x24c	/* core_pwrctl_ctl */
#define SDCC_VENDOR_SPEC3	0x250	/* core_vendor_spec3 */

/* the MCI version's majors and minor (CORE_MCI_VERSION's fields, sdhci-msm.c) */
#define SDCC_VERSION_MAJOR_SHIFT	28
#define SDCC_VERSION_MAJOR_MASK		(0xfu << SDCC_VERSION_MAJOR_SHIFT)
#define SDCC_VERSION_MINOR_MASK		0xffu

#define CBCR_ENABLE		(1u << 0)
#define CBCR_OFF		(1u << 31)
#define GCC_SIZE		0x1f0000	/* gcc-sm7150's reg size (sm7150.dtsi) */

/* a branch on, its halt bit clear within 10 ms; the dwc3/adreno idiom */
static bool
cbcr_on(vm_offset_t base, uint32_t off)
{
	wr(base + off, rd(base + off) | CBCR_ENABLE);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + off) & CBCR_OFF)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* an RCG's cfg written (cmd+4) and the update taken, its bit clear in 10 ms */
static bool
rcgr_set(vm_offset_t base, uint32_t cmd, uint32_t cfg)
{
	wr(base + cmd + 4, cfg);
	wr(base + cmd, rd(base + cmd) | 1u);		/* RCG_UPDATE (clk-rcg2.c) */
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}

void
hakios_sdhci_init(void)
{
	const struct hakios_board *board;
	static int32_t asked;
	vm_offset_t gcc, sdhc;
	uint32_t size, version;

	if (!PE_parse_boot_argn("sdmmc", &asked, sizeof(asked)) || asked == 0) {
		return;
	}
	board = hakios_board();
	if (board == NULL || board->sdhci.sdhc2 == 0) {
		say("sdmmc: disabled: the SoC file does not say where the SDCC2 host is (sdhci { })\n");
		return;
	}
	if (board->clocks.gcc == 0 || board->sdhci.gcc_sdcc2_ahb_cbcr == 0 ||
	    board->sdhci.gcc_sdcc2_apps_cbcr == 0 || board->sdhci.gcc_sdcc2_apps_src == 0) {
		say("sdmmc: disabled: the SoC file's sdhci { } does not describe the GCC SDCC2 clocks\n");
		return;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("sdmmc: the clock controller could not be mapped\n");
		return;
	}
	size = board->sdhci.sdhc2_size != 0 ? board->sdhci.sdhc2_size : 0x1000; /* the DT hc_mem window */
	sdhc = ml_io_map(board->sdhci.sdhc2, size);
	if (sdhc == 0) {
		say("sdmmc: the SDCC2 host could not be mapped\n");
		return;
	}
	/* apps (core): TCXO (source 0 in gcc_parent_map_6) at pre_div 1 -> reg 1 (19.2 MHz) */
	if (!rcgr_set(gcc, board->sdhci.gcc_sdcc2_apps_src, 1u)) {
		say("sdmmc: the SDCC2 core clock did not take\n");
		return;
	}
	if (!cbcr_on(gcc, board->sdhci.gcc_sdcc2_ahb_cbcr) ||
	    !cbcr_on(gcc, board->sdhci.gcc_sdcc2_apps_cbcr)) {
		say("sdmmc: a SDCC2 clock stays off\n");
		return;
	}
	version = rd(sdhc + SDCC_MCI_VERSION);
	say("sdmmc: SDCC2 at %#x: MCI version %#x (major %u minor %#x), HOST_VERSION %#x, "
	    "CAPABILITIES %#x %#x, GENERICS %#x, DLL cfg %#x status %#x, vendor spec %#x %#x caps0 %#x spec3 %#x, "
	    "PWRCTL status %#x ctl %#x\n",
	    board->sdhci.sdhc2, version,
	    (version & SDCC_VERSION_MAJOR_MASK) >> SDCC_VERSION_MAJOR_SHIFT,
	    version & SDCC_VERSION_MINOR_MASK,
	    rd(sdhc + SDHCI_HOST_VERSION),
	    rd(sdhc + SDHCI_CAPABILITIES), rd(sdhc + SDHCI_CAPABILITIES_1),
	    rd(sdhc + SDCC_GENERICS),
	    rd(sdhc + SDCC_DLL_CONFIG), rd(sdhc + SDCC_DLL_STATUS),
	    rd(sdhc + SDCC_VENDOR_SPEC), rd(sdhc + SDCC_VENDOR_SPEC2),
	    rd(sdhc + SDCC_VENDOR_CAPS0), rd(sdhc + SDCC_VENDOR_SPEC3),
	    rd(sdhc + SDCC_PWRCTL_STATUS), rd(sdhc + SDCC_PWRCTL_CTL));
	say("sdmmc: probe done: clocks on and registers read; no card init (no MMC core in this tree); "
	    "bus width %u, hc_irq %u, card detect GPIO %u recorded in sdhci { }\n",
	    board->sdhci.bus_width, board->sdhci.hc_irq, board->sdhci.cd_gpio);
}
