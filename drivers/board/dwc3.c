/*
 * The USB DWC3 controller (soc: usb { }): a probe, not a gadget.
 *
 * usb=1    the clocks on (below), the core reset pulsed, and the controller's
 *          version and parameter registers read and said. Nothing else: no
 *          endpoint is programmed and no interrupt is taken.
 *
 * Why probe only: there is no UDC (USB device controller) core in this tree
 * -- no gadget layer, no queue-pair helpers, nothing for a dwc3 gadget driver
 * to register endpoints with -- and no PHY drivers for the QUSB2 or QMP USB3
 * PHYs either. Inventing a UDC core is a second driver, not part of this one.
 *   ponytail: gadget endpoints when a UDC core exists (the dwc3 gadget driver
 *   is gadget.c in Linux's drivers/usb/dwc3, on a core this tree has not got);
 *   PHY init (the QUSB2/QMP register sequences) when a PHY driver exists --
 *   their bases are already in usb { } for it.
 *
 * What is turned on, in the order Linux's dwc3-qcom probe turns it on
 * (drivers/usb/dwc3/dwc3-qcom.c: reset assert, deassert, clocks on):
 * the USB3 GDSC raised, the GCC USB30_PRIM_BCR core reset pulsed, the master
 * clock's rate generator set to GPLL0 at pre_div 4.5 (133333333 Hz, the
 * assigned rate sm7150.dtsi gives GCC_USB30_PRIM_MASTER_CLK) and the mock UTMI
 * one to the TCXO at pre_div 1 (19200000 Hz, likewise assigned), then the
 * master, aggregate, cfg-NOC, mock UTMI and sleep branches. Every offset is
 * the SoC file's usb { } (gcc-sm7150.c; gcc-sdmmagpie.c, the stock 4.14
 * driver, has the same offsets word for word), and the register map is
 * Linux's drivers/usb/dwc3/core.h. The QSCRATCH PIPE/UTMI clock select of
 * dwc3-qcom.c is not done: both glues do it only when the controller works
 * without its SS PHY at high/full speed (dwc3-msm.c's post-reset event;
 * "qcom,select-utmi-as-pipe-clk"), and this controller is super-speed.
 *
 * The controller's own numbers, from the running tree (live.dts): the base
 * 0xa600000, the DWC3 window 0xcd00 inside a 0x100000 core window, the QUSB2
 * PHY at 0x88e2000 and the QMP USB3/DP PHY at 0x88e8000, dr_mode "otg".
 *
 * Nothing here is done unless usb=1 asks for it, and every failure is said
 * and left there: the boot carries on (the phone charges through the
 * loader's UEFI charger either way; this probe changes no charging path).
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

/* the DWC3 core registers (drivers/usb/dwc3/core.h) */
#define DWC3_GSBUSCFG0          0xc100
#define DWC3_GCTL               0xc110
#define DWC3_GSTS               0xc118
#define DWC3_GSNPSID            0xc120
#define DWC3_GHWPARAMS0         0xc140
#define DWC3_GUSB2PHYCFG0       0xc200
#define DWC3_GUSB3PIPECTL0      0xc2c0
#define DWC3_DSTS               0xc70c
#define DWC3_GSNPSID_MASK       0xffff0000u   /* the version is its top half */
#define DWC3_GCTL_PRTCAP_SHIFT  12            /* 1: host, 2: device, 3: otg */

#define CBCR_ENABLE             (1u << 0)
#define CBCR_OFF                (1u << 31)
#define GDSC_POWER_ON           (1u << 31)
#define GDSC_SW_COLLAPSE        (1u << 0)
#define GCC_SIZE                0x1f0000      /* gcc-sm7150's reg size (sm7150.dtsi) */

/* a branch on, its halt bit clear within 10 ms; the adreno/backlight idiom */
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
	wr(base + cmd, rd(base + cmd) | 1u);      /* RCG_UPDATE (clk-rcg2.c) */
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* the USB3 GDSC raised: SW_COLLAPSE cleared, POWER_ON polled (the gdsc idiom) */
static bool
gdsc_on(vm_offset_t base, uint32_t off)
{
	uint32_t gdscr = rd(base + off);

	if (gdscr & GDSC_POWER_ON) {
		return true;
	}
	wr(base + off, gdscr & ~GDSC_SW_COLLAPSE);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (rd(base + off) & GDSC_POWER_ON) {
			return true;
		}
		delay(100);
	}
	return false;
}

void
hakios_dwc3_init(void)
{
	const struct hakios_board *board;
	static int32_t asked;
	vm_offset_t gcc, dwc3;
	uint32_t size, gctl;

	if (!PE_parse_boot_argn("usb", &asked, sizeof(asked)) || asked == 0) {
		return;
	}
	board = hakios_board();
	if (board == NULL || board->usb.dwc3 == 0) {
		say("usb: disabled: the SoC file does not say where the DWC3 controller is (usb { })\n");
		return;
	}
	if (board->clocks.gcc == 0 || board->usb.gcc_usb30_gdscr == 0 || board->usb.gcc_usb30_bcr == 0 ||
	    board->usb.gcc_usb30_master_cbcr == 0 || board->usb.gcc_usb30_master_src == 0 ||
	    board->usb.gcc_usb30_mock_cbcr == 0 || board->usb.gcc_usb30_mock_src == 0 ||
	    board->usb.gcc_usb30_sleep_cbcr == 0 || board->usb.gcc_cfg_noc_usb3_cbcr == 0 ||
	    board->usb.gcc_aggre_usb3_cbcr == 0) {
		say("usb: disabled: the SoC file's usb { } does not describe the GCC USB clocks\n");
		return;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("usb: the clock controller could not be mapped\n");
		return;
	}
	size = board->usb.dwc3_size != 0 ? board->usb.dwc3_size : 0x100000; /* the DT core_base window */
	dwc3 = ml_io_map(board->usb.dwc3, size);
	if (dwc3 == 0) {
		say("usb: the DWC3 controller could not be mapped\n");
		return;
	}
	if (!gdsc_on(gcc, board->usb.gcc_usb30_gdscr)) {
		say("usb: the USB3 power domain did not come on\n");
		return;
	}
	/* the core reset, asserted then deasserted (dwc3-qcom.c's probe order) */
	wr(gcc + board->usb.gcc_usb30_bcr, rd(gcc + board->usb.gcc_usb30_bcr) | 1u);
	delay(1000);
	wr(gcc + board->usb.gcc_usb30_bcr, rd(gcc + board->usb.gcc_usb30_bcr) & ~1u);
	delay(1000);
	/* master: GPLL0 main (source 1 in gcc_parent_map_0) at pre_div 4.5 -> reg 8 (sm7150.dtsi's 133333333) */
	if (!rcgr_set(gcc, board->usb.gcc_usb30_master_src, (1u << 8) | 8u)) {
		say("usb: the master clock did not take\n");
		return;
	}
	/* mock UTMI: TCXO (source 0) at pre_div 1 -> reg 1 (19.2 MHz) */
	if (!rcgr_set(gcc, board->usb.gcc_usb30_mock_src, 1u)) {
		say("usb: the mock UTMI clock did not take\n");
		return;
	}
	if (!cbcr_on(gcc, board->usb.gcc_usb30_master_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_aggre_usb3_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_cfg_noc_usb3_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_usb30_mock_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_usb30_sleep_cbcr)) {
		say("usb: a USB clock stays off\n");
		return;
	}
	gctl = rd(dwc3 + DWC3_GCTL);
	say("usb: DWC3 at %#x: version %#x, GHWPA0 %#x GHWPA1 %#x GHWPA2 %#x, GSTS %#x, GCTL %#x "
	    "(port capability %u: %s), DSTS %#x, GSBUSCFG0 %#x, GUSB2PHYCFG0 %#x, GUSB3PIPECTL0 %#x\n",
	    board->usb.dwc3, (rd(dwc3 + DWC3_GSNPSID) & DWC3_GSNPSID_MASK) >> 16,
	    rd(dwc3 + DWC3_GHWPARAMS0), rd(dwc3 + DWC3_GHWPARAMS0 + 4), rd(dwc3 + DWC3_GHWPARAMS0 + 8),
	    rd(dwc3 + DWC3_GSTS), gctl, (gctl >> DWC3_GCTL_PRTCAP_SHIFT) & 3u,
	    ((gctl >> DWC3_GCTL_PRTCAP_SHIFT) & 3u) == 1 ? "host" :
	    ((gctl >> DWC3_GCTL_PRTCAP_SHIFT) & 3u) == 2 ? "device" :
	    ((gctl >> DWC3_GCTL_PRTCAP_SHIFT) & 3u) == 3 ? "otg" : "none",
	    rd(dwc3 + DWC3_DSTS), rd(dwc3 + DWC3_GSBUSCFG0),
	    rd(dwc3 + DWC3_GUSB2PHYCFG0), rd(dwc3 + DWC3_GUSB3PIPECTL0));
	say("usb: probe done: clocks on and registers read; no gadget or host (no UDC core in this tree, "
	    "and no PHY driver for the QUSB2 at %#x or the QMP USB3 at %#x)\n",
	    board->usb.usb2_phy, board->usb.usb3_phy);
}
