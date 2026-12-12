/*
 * The USB DWC3 controller (soc: usb { }): a probe (usb=1) and an EP0-only
 * gadget (usb=2).
 *
 * usb=1    the clocks on (below), the core reset pulsed, and the controller's
 *          version and parameter registers read and said. Nothing else.
 * usb=2    the same, then EP0 alone brought up as a USB device: a host
 *          enumerates it (device and configuration descriptors; every other
 *          class/vendor request is stalled) -- no bulk endpoint exists yet.
 *
 * Why EP0 only, and why polling: there is no UDC core in this tree (nothing
 * for endpoints to register with), and no driver here takes a hardware
 * interrupt ("This kernel has no driver that takes a hardware interrupt
 * other than the timer's so far; that is the first thing to add" --
 * board/buttons.c). So a thread polls the event buffer, as the touch and
 * buttons drivers poll their parts, and the register/TRB/event layout is
 * Linux's drivers/usb/dwc3 (core.h, gadget.c, ep0.c) reduced to EP0:
 * DEPSTARTCFG, SETEPCONFIG and SETTRANSFRESOURCE for ep0/ep1, DALEPENA,
 * DCTL RUN_STOP, then the SETUP/DATA/STATUS control phases.
 *   ponytail: bulk endpoints when a UDC core exists; interrupt delivery
 *   when a driver first registers one with the GIC. The PHYs are init'd
 *   in this file for usb=2 (dwc3_phy_init, below); the rails feeding
 *   them are assumed up from the loader, there being no regulator API.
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
 * Nothing here is done unless usb= asks for it, and every failure is said
 * and left there: the boot carries on (the phone charges through the
 * loader's UEFI charger either way; this probe changes no charging path).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>  /* xnu-12377: the KMA flags and kmem_alloc_contig (board/lx.c) */

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "sdhci.h"				/* hakios_sdhci_read_sectors(): the MSC backing store */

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
#define DWC3_GEVNTADRLO         0xc400
#define DWC3_GEVNTADRHI         0xc404
#define DWC3_GEVNTSIZ           0xc408
#define DWC3_GEVNTCOUNT         0xc40c
#define DWC3_DCFG               0xc700
#define DWC3_DCTL               0xc704
#define DWC3_DEVTEN             0xc708
#define DWC3_DSTS               0xc70c
#define DWC3_DALEPENA           0xc720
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

/* ---- usb=2: EP0 only, polled (above: why no interrupt is taken yet) ------- */

/* endpoint commands (core.h) and TRB control types (core.h: TRBCTL) */
#define DWC3_DEPCMD_SETEPCONFIG     0x01
#define DWC3_DEPCMD_SETTRANSFRESOURCE 0x02
#define DWC3_DEPCMD_SETSTALL        0x04
#define DWC3_DEPCMD_CLEARSTALL      0x05
#define DWC3_DEPCMD_STARTTRANSFER   0x06
#define DWC3_DEPCMD_DEPSTARTCFG     0x09
#define DWC3_DEPCMD_CMDACT          (1u << 10)
#define DWC3_TRBCTL(n)              (((n) & 0x3f) << 4)
#define DWC3_TRB_SETUP              DWC3_TRBCTL(2)
#define DWC3_TRB_STATUS2            DWC3_TRBCTL(3)
#define DWC3_TRB_STATUS3            DWC3_TRBCTL(4)
#define DWC3_TRB_DATA               DWC3_TRBCTL(5)
#define DWC3_TRBSTS_SETUP_PENDING   2       /* a SETUP packet is in the buffer */

#define GAD_PAGE                    4096
#define GAD_EVENTS                  512             /* 4 bytes each: 0x800 bytes */
#define GAD_TRB_OFF                 0x800
#define GAD_BUF_OFF                 0x900           /* the SETUP-sized EP0 buffer, and descriptors */
#define GAD_EP0_MPS                 512             /* super-speed EP0 packet size */
#define MSC_TRB_CBW                 2               /* EP0 keeps slots 0/1; bulk slots follow */
#define MSC_TRB_IN                  3
#define MSC_TRB_OUT                 4
#define MSC_CBW_OFF                 0xb00           /* 31-byte CBW, free page tail past the EP0 buffer */
#define MSC_DATA_OFF                0xc00           /* 512-byte bounce block, then responses/CSW */

struct dwc3_trb {
	uint32_t bpl, bph, size, ctrl;
};

/* the one page the controller DMAs into and out of: events, TRBs, EP0 buffer */
static vm_offset_t g_dwc3;
static volatile uint32_t *g_events;          /* the uncached view, as in board/lx.c */
static struct dwc3_trb *g_trbs;
static uint8_t *g_ep0_buf;
static uint64_t g_trbs_phys, g_buf_phys;     /* the same page by its physical address */
static uint32_t g_evt_pos;
static int g_ep0_phase;
static bool g_configured, g_have_addr;
static uint32_t g_pending_addr;

/* MSC (bulk-only) state: one command in flight, moved on XferComplete only */
static uint8_t *g_msc_cbw, *g_msc_data;
static uint64_t g_msc_cbw_phys, g_msc_data_phys;
static int g_msc_state;
static bool g_msc_ignore;
static uint8_t g_msc_opcode, g_msc_status, g_sense_key, g_sense_asc, g_sense_ascq;
static uint32_t g_msc_tag, g_msc_xfer, g_msc_done, g_msc_chunk, g_msc_lba, g_msc_left;

enum { MSC_OFF, MSC_IDLE, MSC_DATA_IN, MSC_DATA_OUT, MSC_CSW, MSC_IGNORE };

enum { EP0_SETUP, EP0_DATA_IN, EP0_STATUS_IN, EP0_STATUS_OUT };

/* an endpoint command, its CMDACT clear within 10 ms (gadget.c: dwc3_send_gadget_ep_cmd) */
static bool
dep_cmd(uint32_t ep, uint32_t cmd, uint32_t p0, uint32_t p1, uint32_t p2)
{
	vm_offset_t dep = g_dwc3 + 0xc800 + ep * 0x10;   /* DEP_BASE(ep): PAR2, PAR1, PAR0, CMD */

	wr(dep + 8, p0);
	wr(dep + 4, p1);
	wr(dep + 0, p2);
	wr(dep + 0xc, cmd | DWC3_DEPCMD_CMDACT);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(dep + 0xc) & DWC3_DEPCMD_CMDACT)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* one TRB, last and interrupting, as dwc3_ep0_prepare_one_trb leaves it */
static void
prepare_trb(uint32_t slot, uint64_t buf_phys, uint32_t len, uint32_t type)
{
	struct dwc3_trb *trb = &g_trbs[slot];

	trb->bpl = (uint32_t)buf_phys;
	trb->bph = (uint32_t)(buf_phys >> 32);
	trb->size = len;
	trb->ctrl = type | 1u << 0 | 1u << 1 | 1u << 10 | 1u << 11;  /* HWO | LST | ISP_IMI | IOC */
}

/* the SETUP packet's TRB armed on ep0-out (ep0.c: dwc3_ep0_out_start) */
static bool
arm_setup(void)
{
	prepare_trb(0, g_buf_phys, 8, DWC3_TRB_SETUP);
	g_ep0_phase = EP0_SETUP;
	return dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
	    (uint32_t)g_trbs_phys, 0);
}

/* a refused request: stall EP0, then listen for the next SETUP (ep0_stall_and_restart) */
static void
stall_ep0(void)
{
	if (!dep_cmd(0, DWC3_DEPCMD_SETSTALL, 0, 0, 0)) {
		say("usb: gadget: EP0 stall did not take\n");
	}
	if (!arm_setup()) {
		say("usb: gadget: EP0 setup did not rearm after a stall\n");
	}
}

/* data in from the buffer already filled (slot 1, ep1-in) */
static bool
queue_in(uint32_t len, int phase)
{
	prepare_trb(1, g_buf_phys, len, DWC3_TRB_DATA);
	g_ep0_phase = phase;
	return dep_cmd(1, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)((g_trbs_phys + 16) >> 32),
	    (uint32_t)(g_trbs_phys + 16), 0);
}

/* the status stage of a no-data request: a zero-length IN (STATUS2) */
static bool
queue_status_in(void)
{
	prepare_trb(1, g_buf_phys, 0, DWC3_TRB_STATUS2);
	g_ep0_phase = EP0_STATUS_IN;
	return dep_cmd(1, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)((g_trbs_phys + 16) >> 32),
	    (uint32_t)(g_trbs_phys + 16), 0);
}

/* the status stage of a data request: a zero-length OUT (STATUS3) */
static bool
queue_status_out(void)
{
	prepare_trb(0, g_buf_phys, 0, DWC3_TRB_STATUS3);
	g_ep0_phase = EP0_STATUS_OUT;
	return dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
	    (uint32_t)g_trbs_phys, 0);
}

static void
dwc3_set_address(uint32_t addr)
{
	uint32_t dcfg = rd(g_dwc3 + DWC3_DCFG);   /* ep0.c: dwc3_ep0_set_address */

	dcfg &= ~(0x7fu << 3);
	dcfg |= (addr & 0x7fu) << 3;
	wr(g_dwc3 + DWC3_DCFG, dcfg);
}

/*
 * The descriptors a host needs to enumerate this device: device, config
 * (super-speed form, and the high-speed/other-speed pair below), strings,
 * qualifier and BOS.
 *
 * ponytail: idVendor 0x0000 and idProduct 0x0001 are placeholders -- no VID
 * is assigned to this project, and 0x0000 is not a real vendor ID; hosts
 * enumerate it for testing. Ceiling: replace both with a real VID/PID
 * before anything ships. The strings are fixed text: nothing in this tree
 * exposes a device serial (drivers/board has no serial source), so the
 * serial below is a placeholder like the VID. The BOS subset claims no
 * LPM/BESL and no LTM (bmAttributes 0, as composite.c leaves
 * LTM); bulk burst is 1 (companion bMaxBurst 0, as f_ecm's SS bulk pair).
 * Configs carry the bulk pair EP1IN (0x81) / EP2OUT (0x02): 1024-byte
 * super-speed packets with SS companions, 512-byte high-speed ones
 * without (other-speed form serves the same HS bytes, type 7).
 */
static const uint8_t dwc3_device_desc[] = {
	18, 1, 0x00, 0x03, 0, 0, 0, 9, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 1, 2, 3, 1,
};
static const uint8_t dwc3_config_desc[] = {
	9, 2, 46, 0, 2, 1, 0, 0x80, 50,   /* wTotalLength 46, one interface, 50 x 8 mA (SS units) */
	9, 4, 0, 0, 2, 0, 0, 0, 0,        /* interface 0, alternate 0, bulk in + out below */
	7, 2, 0x81, 2, 0x00, 0x04, 0,     /* EP1IN bulk, wMaxPacketSize 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,             /* SS companion: bMaxBurst 0 (burst 1) */
	7, 2, 0x02, 2, 0x00, 0x04, 0,     /* EP2OUT bulk, wMaxPacketSize 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_config_hs_desc[] = {
	9, 2, 32, 0, 2, 1, 0, 0x80, 50,   /* wTotalLength 32; HS units: 50 x 2 mA */
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 2, 0x81, 2, 0x00, 0x02, 0,     /* EP1IN bulk, wMaxPacketSize 512 (HS) */
	7, 2, 0x02, 2, 0x00, 0x02, 0,     /* EP2OUT bulk, wMaxPacketSize 512 (HS) */
};
static const uint8_t dwc3_other_desc[] = {
	9, 7, 32, 0, 2, 1, 0, 0x80, 50,   /* OTHER_SPEED_CONFIG: the HS bytes, type 7 */
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 2, 0x81, 2, 0x00, 0x02, 0,
	7, 2, 0x02, 2, 0x00, 0x02, 0,
};
static const uint8_t dwc3_qualifier_desc[] = {
	10, 6, 0x00, 0x03, 0, 0, 0, 64, 1, 0,   /* bMaxPacketSize0 64: the HS EP0 size */
};
static const uint8_t dwc3_bos_desc[] = {
	5, 15, 22, 0, 2,                    /* BOS header: 22 bytes, 2 capabilities (ch9.h:874) */
	7, 16, 2, 0, 0, 0, 0,               /* USB2.0 extension: bmAttributes 0 -- no LPM/BESL claimed */
	10, 16, 3, 0, 0x0f, 0x00, 1, 0x01, 0xf4, 0x01,  /* SS cap: speeds LS|FS|HS|5Gbps (ch9.h:946-949),
	                                functionality LS, U1 exit 0x01, U2 exit 0x01f4 (gadget.h:321-324),
	                                bmAttributes 0: no LTM (composite.c bos_desc) */
};
static const uint8_t dwc3_langid_desc[] = {
	4, 3, 0x09, 0x04,                   /* one language: en-US 0x0409 */
};
static const char dwc3_str_mfr[] = "Hakios";
static const char dwc3_str_product[] = "DWC3 gadget";
static const char dwc3_str_serial[] = "0000001";   /* placeholder: no device serial in this tree */

/* the link speed as the controller reports it (core.h:532 DWC3_DSTS_CONNECTSPD;
 * 4 = super-speed, 5 = super-speed-plus, 0 = high-speed, 1 = full-speed) */
static uint32_t dwc3_speed(void)
{
	return rd(g_dwc3 + DWC3_DSTS) & 7u;
}

/* a string descriptor (type 3) built UTF-16LE into the EP0 buffer */
static uint32_t
dwc3_desc_string(const char *s)
{
	uint32_t len = 0;

	while (s[len] != '\0' && len < 120) {
		len++;
	}
	g_ep0_buf[0] = (uint8_t)(2 + 2 * len);
	g_ep0_buf[1] = 3;
	for (uint32_t i = 0; i < len; i++) {
		g_ep0_buf[2 + 2 * i] = (uint8_t)s[i];
		g_ep0_buf[3 + 2 * i] = 0;
	}
	return 2 + 2 * len;
}

/*
 * Bulk-only mass storage on EP1IN/EP2OUT (dep 3/4): CBW in, one data phase,
 * CSW out, back to idle -- Linux f_mass_storage.c's shape
 * (drivers/usb/gadget/function/f_mass_storage.c received_cbw/send_csw;
 * wrappers in include/linux/usb/storage.h: CBW 31 bytes 'USBC' 0x43425355,
 * CSW 13 bytes 'USBS' 0x53425355, status 0 ok / 1 fail / 2 phase).
 *
 * SCSI subset: TEST UNIT READY, INQUIRY, REQUEST SENSE, READ CAPACITY(10),
 * READ(10); anything else fails with CSW status 1 and NOT READY sense.
 * Responses follow f_mass_storage.c's fills (do_inquiry/do_request_sense/
 * do_read_capacity). A CBW with a bad signature or length wedges EP1IN
 * (SETSTALL) and discards OUT data until the next bus reset -- the
 * bulk-only spec behaviour fsg implements (received_cbw: "MUST stall the
 * IN endpoint (6.6.1) ... accept and discard any data received").
 *
 * The page's free tail holds the CBW (0xb00) and one 512-byte bounce block
 * (0xc00, also the response/CSW scratch); TRB slots 2/3/4 follow EP0's 0/1.
 * One TRB is in flight per endpoint; the poll thread advances the FSM on
 * XferComplete events, exactly as it advances EP0.
 *   ponytail: the backing store. dwc3_msc_read below calls the sdhci
 *   worker's exported sector API (board/sdhci.h, CMD17 PIO per sector,
 *   sdmmc>=2 identified card or -1); READ(10) reads block by block
 *   through the bounce buffer unchanged. dwc3_msc_capacity returns
 *   hakios_sdhci_sector_count() (0 = no identified card, still a fail
 *   rather than an invented size).
 */

/* the backing-store seam (above): -1 = nothing behind the LUN yet */
static int
dwc3_msc_read(uint32_t lba, uint32_t count, uint8_t *buf)
{
	return hakios_sdhci_read_sectors(lba, count, buf);
}

static int
dwc3_msc_capacity(uint32_t *blocks, uint32_t *block_size)
{
	uint32_t sectors = hakios_sdhci_sector_count();

	if (sectors == 0) {                  /* no identified card: never fake a capacity */
		return -1;
	}
	*blocks = sectors;                   /* total 512-byte blocks; caller writes blocks-1 as last LBA */
	*block_size = 512;
	return 0;
}

static uint32_t
msc_get32le(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
msc_put32le(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void
msc_put32be(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* one TRB started on a bulk endpoint (the EP0 STARTTRANSFER idiom, slot-scaled) */
static bool
msc_start(uint32_t dep, uint32_t slot, uint64_t buf_phys, uint32_t len)
{
	prepare_trb(slot, buf_phys, len, DWC3_TRB_DATA);
	return dep_cmd(dep, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)((g_trbs_phys + slot * 16) >> 32),
	    (uint32_t)(g_trbs_phys + slot * 16), 0);
}

/* the next CBW listened for on EP2OUT, exactly 31 bytes (fsg queues CB_WRAP_LEN) */
static void
msc_arm_cbw(void)
{
	if (g_msc_ignore) {
		g_msc_state = MSC_IGNORE;
	} else {
		g_msc_state = MSC_IDLE;
	}
	if (!msc_start(4, MSC_TRB_CBW, g_msc_cbw_phys, 31)) {
		say("usb: msc: the CBW TRB did not start\n");
	}
}

/* the CSW (13 bytes, tag echoed) on EP1IN; residue is data not transferred */
static void
msc_send_csw(void)
{
	msc_put32le(g_msc_data, 0x53425355u);        /* 'USBS' */
	msc_put32le(g_msc_data + 4, g_msc_tag);
	msc_put32le(g_msc_data + 8, g_msc_xfer - g_msc_done);
	g_msc_data[12] = g_msc_status;
	g_msc_state = MSC_CSW;
	if (!msc_start(3, MSC_TRB_IN, g_msc_data_phys, 13)) {
		say("usb: msc: the CSW TRB did not start\n");
	}
}

/* a fixed response (INQUIRY/sense/capacity) clipped to the CBW transfer length */
static void
msc_queue_resp(uint32_t len)
{
	uint32_t n = len;

	if (g_msc_xfer != 0 && g_msc_xfer < n) {
		n = g_msc_xfer;
	}
	g_msc_chunk = n;
	g_msc_state = MSC_DATA_IN;
	if (!msc_start(3, MSC_TRB_IN, g_msc_data_phys, n)) {
		say("usb: msc: the response TRB did not start\n");
		g_msc_status = 1;
		msc_send_csw();
	}
}

/* next READ(10) block through the bounce buffer, or the CSW when none are left */
static void
msc_read_next(void)
{
	uint32_t chunk;

	if (g_msc_left == 0 || g_msc_done >= g_msc_xfer) {
		msc_send_csw();
		return;
	}
	if (dwc3_msc_read(g_msc_lba, 1, g_msc_data) != 0) {
		say("usb: msc: READ block %u could not be read (no backing store)\n", g_msc_lba);
		g_msc_status = 1;
		g_sense_key = 0x02;
		g_sense_asc = 0x3a;
		g_sense_ascq = 0x00;
		msc_send_csw();
		return;
	}
	chunk = 512;
	if (g_msc_xfer - g_msc_done < chunk) {
		chunk = g_msc_xfer - g_msc_done;
	}
	g_msc_chunk = chunk;
	g_msc_state = MSC_DATA_IN;
	if (!msc_start(3, MSC_TRB_IN, g_msc_data_phys, chunk)) {
		say("usb: msc: the data TRB did not start\n");
		g_msc_status = 1;
		msc_send_csw();
	}
}

/* an OUT data phase nobody wants (unknown opcode): swallowed, then the CSW */
static void
msc_discard_out(void)
{
	g_msc_chunk = g_msc_xfer;
	g_msc_state = MSC_DATA_OUT;
	if (!msc_start(4, MSC_TRB_OUT, g_msc_data_phys, g_msc_xfer)) {
		say("usb: msc: the discard TRB did not start\n");
		msc_send_csw();
	}
}

/* a CBW has landed on EP2OUT: validate, dispatch, start its data phase */
static void
msc_handle_cbw(void)
{
	uint32_t actual = 31 - (g_trbs[MSC_TRB_CBW].size & 0x00ffffff);
	uint32_t sig = msc_get32le(g_msc_cbw);
	uint32_t blocks, bsize;
	const uint8_t *cdb = g_msc_cbw + 15;

	if (actual != 31 || sig != 0x43425355u) {    /* not a 31-byte 'USBC' (received_cbw) */
		say("usb: msc: invalid CBW (len %u sig %#x): EP1IN wedged, OUT discarded until reset\n",
		    actual, sig);
		if (!dep_cmd(3, DWC3_DEPCMD_SETSTALL, 0, 0, 0)) {
			say("usb: msc: EP1IN stall did not take\n");
		}
		g_msc_ignore = true;
		msc_arm_cbw();
		return;
	}
	g_msc_tag = msc_get32le(g_msc_cbw + 4);
	g_msc_xfer = msc_get32le(g_msc_cbw + 8);
	g_msc_done = 0;
	g_msc_status = 0;
	g_msc_opcode = cdb[0];
	say("usb: msc: CBW tag %#x len %u flags %#x lun %u opcode %#x\n", g_msc_tag, g_msc_xfer,
	    g_msc_cbw[12], g_msc_cbw[13], g_msc_opcode);
	if (g_msc_cbw[13] != 0 || g_msc_cbw[14] == 0 || g_msc_cbw[14] > 16) {
		/* fsg stalls both pipes here; a CSW fail says the same with less state */
		say("usb: msc: non-meaningful CBW (lun %u cmdlen %u): CSW fail\n",
		    g_msc_cbw[13], g_msc_cbw[14]);
		g_msc_status = 1;
		g_sense_key = 0x05;
		g_sense_asc = 0x24;
		g_sense_ascq = 0x00;
		msc_send_csw();
		return;
	}
	switch (g_msc_opcode) {
	case 0x00:                            /* TEST UNIT READY */
		if (dwc3_msc_capacity(&blocks, &bsize) != 0) {
			g_msc_status = 1;
			g_sense_key = 0x02;
			g_sense_asc = 0x3a;
			g_sense_ascq = 0x00;
		}
		msc_send_csw();
		break;
	case 0x12:                            /* INQUIRY (do_inquiry's field layout) */
		memset(g_msc_data, 0, 36);
		g_msc_data[0] = 0x00;             /* TYPE_DISK: direct-access */
		g_msc_data[1] = 0x80;             /* removable */
		g_msc_data[2] = 2;                /* ANSI SCSI level 2 */
		g_msc_data[3] = 2;                /* SCSI-2 INQUIRY format */
		g_msc_data[4] = 31;               /* additional length */
		memcpy(g_msc_data + 8, "Hakios  ", 8);
		memcpy(g_msc_data + 16, "DWC3 MSC gadget ", 16);
		memcpy(g_msc_data + 32, "1.0 ", 4);
		msc_queue_resp(36);
		break;
	case 0x03:                            /* REQUEST SENSE (do_request_sense's shape) */
		memset(g_msc_data, 0, 18);
		g_msc_data[0] = 0x70;             /* valid, current error */
		g_msc_data[2] = g_sense_key;
		g_msc_data[7] = 10;               /* additional sense length (18 - 8) */
		g_msc_data[12] = g_sense_asc;
		g_msc_data[13] = g_sense_ascq;
		g_sense_key = 0;
		g_sense_asc = 0;
		g_sense_ascq = 0;
		msc_queue_resp(18);
		break;
	case 0x25:                            /* READ CAPACITY(10) (do_read_capacity) */
		if (dwc3_msc_capacity(&blocks, &bsize) != 0) {
			g_msc_status = 1;             /* never fake a capacity */
			g_sense_key = 0x02;
			g_sense_asc = 0x3a;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		msc_put32be(g_msc_data, blocks - 1);   /* last LBA */
		msc_put32be(g_msc_data + 4, bsize);    /* block length */
		msc_queue_resp(8);
		break;
	case 0x28:                            /* READ(10): LBA at cdb[2..5], blocks at cdb[7..8] */
		g_msc_lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
		    ((uint32_t)cdb[4] << 8) | cdb[5];
		g_msc_left = ((uint32_t)cdb[7] << 8) | cdb[8];
		if (g_msc_xfer == 0 || g_msc_left == 0) {
			msc_send_csw();
		} else {
			msc_read_next();
		}
		break;
	default:                              /* unknown opcode: fail, NOT READY sense */
		say("usb: msc: unknown opcode %#x: CSW fail\n", g_msc_opcode);
		g_msc_status = 1;
		g_sense_key = 0x02;
		g_sense_asc = 0x3a;
		g_sense_ascq = 0x00;
		if ((g_msc_cbw[12] & 0x80) == 0 && g_msc_xfer != 0) {
			msc_discard_out();
		} else if (g_msc_xfer != 0) {
			g_msc_done = 0;               /* residue reports the whole transfer */
			msc_send_csw();
		} else {
			msc_send_csw();
		}
		break;
	}
}

/* EP1IN XferComplete: data phase advanced, CSW sent, or back to listening */
static void
msc_ep_in_event(void)
{
	if (g_msc_state == MSC_CSW) {
		msc_arm_cbw();
		return;
	}
	if (g_msc_state != MSC_DATA_IN) {
		return;
	}
	g_msc_done += g_msc_chunk;
	if (g_msc_opcode == 0x28) {
		g_msc_left--;
		g_msc_lba++;
		msc_read_next();
	} else {
		msc_send_csw();
	}
}

/* EP2OUT XferComplete: CBW handled, discard finished, or ignored bytes swallowed */
static void
msc_ep_out_event(void)
{
	if (g_msc_state == MSC_IGNORE) {
		msc_arm_cbw();
		return;
	}
	if (g_msc_state == MSC_DATA_OUT) {
		g_msc_done += g_msc_chunk;
		msc_send_csw();
		return;
	}
	if (g_msc_state == MSC_IDLE) {
		msc_handle_cbw();
	}
}

/* bus reset / disconnect: wedge and FSM cleared (bulk_disable clears the config) */
static void
msc_on_reset(void)
{
	g_msc_ignore = false;
	g_msc_state = MSC_OFF;
	if (!dep_cmd(3, DWC3_DEPCMD_CLEARSTALL, 0, 0, 0)) {
		say("usb: msc: EP1IN stall did not clear\n");
	}
}

/* the bulk pair off: their DALEPENA bits (dep 3 and 4) cleared */
static void
dwc3_bulk_disable(void)
{
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) & ~0x18u);
	g_msc_state = MSC_OFF;
}

/*
 * The bulk pair on (gadget.c dwc3_gadget_set_ep_config, dwc3_gadget_ep_enable):
 * dep 3 is USB EP1IN, dep 4 is EP2OUT (1:1 mapping, direction in the number,
 * gadget.c: "USB endpoint 0x81 is 0x03"). param0: bulk type (2 << 1), MPS
 * (1024 SS / 512 HS by the DSTS readback, as gadget.c branches on
 * gadget->speed >= SUPER for burst/MPS), burst 0 (maxburst 1), and for the
 * IN endpoint FIFO_NUMBER(dep >> 1) (gadget.c). param1: XFER_NOT_READY_EN |
 * XFER_IN_PROGRESS_EN | EP_NUMBER -- mainline sets NOT_READY only for
 * control/isoc; it is set here too so the poll thread sees (and tokens)
 * bulk not-ready events until the data phase queues TRBs.
 */
static void
dwc3_bulk_enable(void)
{
	uint32_t mps = dwc3_speed() >= 4 ? 1024 : 512;

	if (!dep_cmd(3, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3) | (1u << 17),
	    (1u << 9) | (1u << 10) | (3u << 25), 0) ||
	    !dep_cmd(3, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    !dep_cmd(4, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3),
	    (1u << 9) | (1u << 10) | (4u << 25), 0) ||
	    !dep_cmd(4, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: gadget: the bulk endpoints did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) | 0x18u);
	say("usb: gadget: bulk EP1IN/EP2OUT enabled (MPS %u, %s)\n", mps,
	    dwc3_speed() >= 4 ? "super-speed" : "high/full-speed");
	msc_arm_cbw();   /* MSC idle: a CBW TRB is listening on EP2OUT */
}

/* a SETUP packet has landed in g_ep0_buf: answer it, or stall it */
static void
ep0_handle_setup(void)
{
	uint8_t req_type = g_ep0_buf[0], req = g_ep0_buf[1];
	uint32_t wvalue = g_ep0_buf[2] | ((uint32_t)g_ep0_buf[3] << 8);
	uint32_t windex = g_ep0_buf[6] | ((uint32_t)g_ep0_buf[7] << 8);
	uint32_t wlength = g_ep0_buf[4] | ((uint32_t)g_ep0_buf[5] << 8);
	const uint8_t *desc = NULL;
	uint32_t desc_len = 0, n;
	bool in = (req_type & 0x80) != 0;

	if ((req_type & 0x60) != 0) {          /* not a standard request (ep0.c: inspect_setup) */
		goto stall;
	}
	switch (req) {
	case 6:                               /* GET_DESCRIPTOR */
		if (!in) {
			goto stall;
		}
		switch (wvalue >> 8) {
		case 1:                           /* device */
			desc = dwc3_device_desc;
			desc_len = sizeof(dwc3_device_desc);
			break;
		case 2:                           /* configuration: form follows the link speed */
			if (dwc3_speed() >= 4) {
				desc = dwc3_config_desc;
				desc_len = sizeof(dwc3_config_desc);
			} else {
				desc = dwc3_config_hs_desc;
				desc_len = sizeof(dwc3_config_hs_desc);
			}
			break;
		case 3:                           /* string: 0 = langid list, 1/2/3 = mfr/product/serial */
			if ((wvalue & 0xff) == 0) {
				desc = dwc3_langid_desc;
				desc_len = sizeof(dwc3_langid_desc);
				break;
			}
			if ((wvalue & 0xff) == 1) {
				desc_len = dwc3_desc_string(dwc3_str_mfr);
			} else if ((wvalue & 0xff) == 2) {
				desc_len = dwc3_desc_string(dwc3_str_product);
			} else if ((wvalue & 0xff) == 3) {
				desc_len = dwc3_desc_string(dwc3_str_serial);
			} else {
				goto stall;
			}
			n = desc_len;
			if (wlength != 0 && wlength < n) {
				n = wlength;
			}
			if (!queue_in(n, EP0_DATA_IN)) {
				say("usb: gadget: the string did not start\n");
			}
			return;
		case 6:                           /* device qualifier: dual-speed only, below SS */
			if (dwc3_speed() >= 4) {  /* composite.c: >= SUPER stalls it */
				goto stall;
			}
			desc = dwc3_qualifier_desc;
			desc_len = sizeof(dwc3_qualifier_desc);
			break;
		case 7:                           /* other-speed configuration: same gate */
			if (dwc3_speed() >= 4) {
				goto stall;
			}
			desc = dwc3_other_desc;
			desc_len = sizeof(dwc3_other_desc);
			break;
		case 15:                          /* BOS: a superspeed gadget serves it at any speed */
			desc = dwc3_bos_desc;
			desc_len = sizeof(dwc3_bos_desc);
			break;
		default:
			goto stall;
		}
		n = desc_len;
		if (wlength != 0 && wlength < n) {
			n = wlength;
		}
		memcpy(g_ep0_buf, desc, n);
		if (!queue_in(n, EP0_DATA_IN)) {
			say("usb: gadget: the descriptor did not start\n");
		}
		return;
	case 0:                               /* GET_STATUS: nothing is set or remote-woken */
		if (!in) {
			goto stall;
		}
		g_ep0_buf[0] = 0;
		g_ep0_buf[1] = 0;
		if (!queue_in(2, EP0_DATA_IN)) {
			say("usb: gadget: the status did not start\n");
		}
		return;
	case 8:                               /* GET_CONFIGURATION */
		if (!in) {
			goto stall;
		}
		g_ep0_buf[0] = g_configured ? 1 : 0;
		if (!queue_in(1, EP0_DATA_IN)) {
			say("usb: gadget: the configuration did not start\n");
		}
		return;
	case 10:                              /* GET_INTERFACE: alternate 0 is the only one */
		if (!in) {
			goto stall;
		}
		g_ep0_buf[0] = 0;
		if (!queue_in(1, EP0_DATA_IN)) {
			say("usb: gadget: the interface did not start\n");
		}
		return;
	case 5:                               /* SET_ADDRESS: taken after the status stage (ep0.c) */
		if (in || wvalue > 127) {
			goto stall;
		}
		g_pending_addr = wvalue;
		g_have_addr = true;
		break;
	case 9:                               /* SET_CONFIGURATION: the bulk pair on (or off at 0) */
		if (in) {
			goto stall;
		}
		g_configured = (wvalue & 0xff) != 0;
		if (g_configured) {
			dwc3_bulk_enable();
		} else {
			dwc3_bulk_disable();
		}
		break;
	case 11:                              /* SET_INTERFACE: alternate 0 is the only one */
		if (in || (wvalue & 0xff) != 0 || (windex & 0xff) != 0) {
			goto stall;
		}
		say("usb: gadget: SET_INTERFACE interface 0 alt 0 accepted (no-op)\n");
		break;
	case 1:                               /* CLEAR_FEATURE */
	case 3:                               /* SET_FEATURE */
		if (in) {
			goto stall;
		}
		break;
	default:
		goto stall;
	}
	if (!queue_status_in()) {
		say("usb: gadget: the status stage did not start\n");
	}
	return;
stall:
	say("usb: gadget: stall: type %#x request %#x\n", req_type, req);
	stall_ep0();
}

/* one endpoint event (core.h: dwc3_event_depevt; only XferComplete matters here) */
static void
gadget_ep_event(uint32_t ev)
{
	uint32_t ep = (ev >> 1) & 0x1f, type = (ev >> 6) & 0xf;

	if (type == 3) {                      /* XferNotReady (no TRB queued yet: data phase is later) */
		say("usb: gadget: bulk endpoint %u not ready (status %#x)\n", ep, (ev >> 12) & 0xf);
		return;
	}
	if (type != 1) {                      /* not XferComplete */
		return;
	}
	if (ep == 3) {                        /* EP1IN: MSC data/CSW completions */
		msc_ep_in_event();
		return;
	}
	if (ep == 4) {                        /* EP2OUT: CBW / discard completions */
		msc_ep_out_event();
		return;
	}
	if (ep == 0) {
		if (g_ep0_phase == EP0_SETUP) {
			if (((g_trbs[0].size >> 28) & 0xf) == DWC3_TRBSTS_SETUP_PENDING) {
				ep0_handle_setup();
			}
		} else if (g_ep0_phase == EP0_STATUS_OUT) {
			if (!arm_setup()) {
				say("usb: gadget: EP0 setup did not rearm\n");
			}
		}
	} else if (ep == 1) {
		if (g_ep0_phase == EP0_DATA_IN) {
			if (!queue_status_out()) {
				say("usb: gadget: the status stage did not start\n");
			}
		} else if (g_ep0_phase == EP0_STATUS_IN) {
			if (g_have_addr) {        /* SET_ADDRESS lands here, after the status stage */
				dwc3_set_address(g_pending_addr);
				g_have_addr = false;
			}
			if (!arm_setup()) {
				say("usb: gadget: EP0 setup did not rearm\n");
			}
		}
	}
}

/* one device event (core.h: dwc3_event_devt) */
static void
gadget_dev_event(uint32_t ev)
{
	switch ((ev >> 8) & 0xf) {
	case 0:                               /* disconnect */
		say("usb: gadget: disconnected\n");
		g_configured = false;
		g_have_addr = false;
		dwc3_bulk_disable();
		msc_on_reset();
		break;
	case 1:                               /* bus reset */
		say("usb: gadget: bus reset\n");
		g_configured = false;
		g_have_addr = false;
		dwc3_bulk_disable();
		msc_on_reset();
		dwc3_set_address(0);
		if (!arm_setup()) {
			say("usb: gadget: EP0 setup did not rearm after a reset\n");
		}
		break;
	case 2:                               /* connect done */
		say("usb: gadget: connected: DSTS %#x\n", rd(g_dwc3 + DWC3_DSTS));
		break;
	default:
		break;
	}
}

/* the events the controller has queued, taken and written back (gadget.c: check_event_buf) */
static void
gadget_poll(void)
{
	uint32_t count = rd(g_dwc3 + DWC3_GEVNTCOUNT) & 0xfffc, n, i;

	if (count == 0) {
		return;
	}
	if (count > GAD_EVENTS * 4) {
		say("usb: gadget: event count %#x is out of range\n", count);
		wr(g_dwc3 + DWC3_GEVNTCOUNT, count);
		return;
	}
	n = count / 4;
	for (i = 0; i < n; i++) {
		uint32_t ev = g_events[g_evt_pos];

		g_evt_pos = (g_evt_pos + 1) % GAD_EVENTS;
		if (ev & 1) {
			gadget_ep_event(ev);
		} else {
			gadget_dev_event(ev);
		}
	}
	wr(g_dwc3 + DWC3_GEVNTCOUNT, count);
}

/* the events are looked for, not delivered: no interrupt reaches this kernel yet */
static void
gadget_thread(void *arg)
{
	(void)arg;
	for (;;) {
		gadget_poll();
		IOSleep(2);
	}
}

/* usb=2's second half: EP0 configured, the core running, a thread polling it */
static void
dwc3_gadget_start(const struct hakios_board *board, vm_offset_t dwc3)
{
	vm_offset_t cached = 0, uncached;
	uint64_t phys;
	uint32_t reg;
	thread_t thread;

	g_dwc3 = dwc3;
	(void)board;   /* the profile is read in dwc3_power_on / dwc3_phy_init */
	if (kmem_alloc_contig(kernel_map, &cached, GAD_PAGE, 0, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		say("usb: gadget: no page in one piece for the event buffer\n");
		return;
	}
	phys = kvtophys(cached);
	if (phys == 0) {
		say("usb: gadget: the event page has no physical address\n");
		return;
	}
	uncached = ml_io_map_unmappable((vm_offset_t)phys, GAD_PAGE, VM_WIMG_WCOMB);
	if (uncached == 0) {
		say("usb: gadget: the event page could not be mapped\n");
		return;
	}
	memset((void *)uncached, 0, GAD_PAGE);
	g_events = (volatile uint32_t *)uncached;
	g_trbs = (struct dwc3_trb *)(uncached + GAD_TRB_OFF);
	g_ep0_buf = (uint8_t *)(uncached + GAD_BUF_OFF);
	g_trbs_phys = phys + GAD_TRB_OFF;
	g_buf_phys = phys + GAD_BUF_OFF;
	g_msc_cbw = (uint8_t *)(uncached + MSC_CBW_OFF);
	g_msc_data = (uint8_t *)(uncached + MSC_DATA_OFF);
	g_msc_cbw_phys = phys + MSC_CBW_OFF;
	g_msc_data_phys = phys + MSC_DATA_OFF;
	g_msc_state = MSC_OFF;
	g_msc_ignore = false;
	g_sense_key = 0;
	g_sense_asc = 0;
	g_sense_ascq = 0;
	g_evt_pos = 0;
	g_configured = false;
	g_have_addr = false;
	/* super-speed and the device role, before the core runs (gadget.c) */
	reg = rd(dwc3 + DWC3_DCFG);
	wr(dwc3 + DWC3_DCFG, (reg & ~7u) | 4u);            /* DCFG_SUPERSPEED */
	reg = rd(dwc3 + DWC3_GCTL);
	wr(dwc3 + DWC3_GCTL, (reg & ~(3u << DWC3_GCTL_PRTCAP_SHIFT)) | (2u << DWC3_GCTL_PRTCAP_SHIFT));
	/* the event buffer (core.c: dwc3_event_buffers_setup), stale events cleared */
	wr(dwc3 + DWC3_GEVNTADRLO, (uint32_t)phys);
	wr(dwc3 + DWC3_GEVNTADRHI, (uint32_t)(phys >> 32));
	wr(dwc3 + DWC3_GEVNTSIZ, GAD_EVENTS * 4);
	reg = rd(dwc3 + DWC3_GEVNTCOUNT);
	wr(dwc3 + DWC3_GEVNTCOUNT, reg);
	/* device events on: disconnect, reset, connect done, link change, wakeup,
	   suspend, erratic error, command complete, overflow (gadget_enable_irq) */
	wr(dwc3 + DWC3_DEVTEN, (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) |
	    (1u << 6) | (1u << 9) | (1u << 10) | (1u << 11));
	wr(dwc3 + DWC3_DCTL, rd(dwc3 + DWC3_DCTL) | (1u << 31));   /* DCTL_RUN_STOP */
	for (unsigned w = 0; w < 2000; w++) {
		if (!(rd(dwc3 + DWC3_DSTS) & (1u << 22))) {          /* DEVCTRLHLT clear: running */
			goto running;
		}
		delay(1000);
	}
	say("usb: gadget: the controller did not run (DSTS %#x)\n", rd(dwc3 + DWC3_DSTS));
	return;
running:
	if (!dep_cmd(0, DWC3_DEPCMD_DEPSTARTCFG, 0, 0, 0)) {
		say("usb: gadget: endpoint resources did not reset\n");
		return;
	}
	/* EP0 in and out: control type, 512-byte packets, completion and not-ready
	   events on (gadget.c: dwc3_gadget_set_ep_config), one transfer resource each */
	if (!dep_cmd(0, DWC3_DEPCMD_SETEPCONFIG, (GAD_EP0_MPS << 3),
	    (1u << 8) | (1u << 10), 0) ||
	    !dep_cmd(0, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    !dep_cmd(1, DWC3_DEPCMD_SETEPCONFIG, (GAD_EP0_MPS << 3),
	    (1u << 8) | (1u << 10) | (1u << 25), 0) ||
	    !dep_cmd(1, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: gadget: EP0 did not configure\n");
		return;
	}
	wr(dwc3 + DWC3_DALEPENA, rd(dwc3 + DWC3_DALEPENA) | 3u);
	if (!arm_setup()) {
		say("usb: gadget: EP0 setup did not arm\n");
		return;
	}
	say("usb: gadget: EP0 armed (super-speed, %u-byte packets)\n", GAD_EP0_MPS);
	if (kernel_thread_start(gadget_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		say("usb: gadget: no poll thread: EP0 will not answer\n");
	}
}

/* ---- usb=2: the PHYs -- QUSB2 (HS) and QMP USB3/DP (SS) --------------------
 *
 * dwc3-qcom.c's order is glue resets+clocks first (dwc3_power_on above),
 * then dwc3_core_probe calls phy_init on both PHYs before the core runs
 * (dwc3_core_init_phy); dwc3_phy_init slots the same way -- after
 * dwc3_power_on, before dwc3_gadget_start sets RUN_STOP. The QSCRATCH
 * UTMI-as-PIPE select stays undone: super-speed only (header).
 *
 * Values are Linux's sm7150 tables flattened to absolute offsets from
 * each PHY base: QMP (phy-qcom-qmp-combo.c sm7150_usb3dpphy_cfg -- bank
 * offsets qmp_combo_offsets_v3, flow qmp_combo_com_init +
 * qmp_combo_usb_power_on, default mode USB3DP) and QUSB2 v2
 * (phy-qcom-qusb2.c qusb2_v2_phy_cfg + qusb2_phy_init, which sm7150's
 * compatible selects). GCC offsets are gcc-sm7150.c's (branches
 * :2487-2560, resets :2916-2920) -- silicon constants in the driver;
 * the PHY bases come from usb { }, as the DWC3 clock offsets did not
 * (they are board-profiled; these are not board choices).
 *   ponytail: regulator enables (no regulator API in this tree -- the
 *   loader's rails are assumed up, as the GDSC raise assumed its domain),
 *   QUSB2 efuse tuning + its power_on PLL-override/autoresume bits, QMP
 *   Type-C orientation (normal lane; no typec driver here), the stock
 *   DT seqs' DP/link-training entries. Add when a rail/efuse map exists
 *   or HS fallback / DP is actually driven.
 */

#define GCC_USB3_PRIM_CLKREF_CLK_CBCR      0x8c010   /* gcc-sm7150.c:2489 */
#define GCC_USB3_PRIM_PHY_AUX_CLK_CBCR     0x0f050   /* gcc-sm7150.c:2502 */
#define GCC_USB3_PRIM_PHY_AUX_CLK_SRC_CMD  0x0f060   /* gcc-sm7150.c:920 (cmd_rcgr) */
#define GCC_USB3_PRIM_PHY_COM_AUX_CLK_CBCR 0x0f054   /* gcc-sm7150.c:2520 */
#define GCC_USB3_PRIM_PHY_PIPE_CLK_CBCR    0x0f058   /* gcc-sm7150.c:2538 (halt-check skipped) */
#define GCC_USB_PHY_CFG_AHB2PHY_CLK_CBCR   0x06a004  /* gcc-sm7150.c:2550 */
#define GCC_USB3_PHY_PRIM_BCR              0x50000   /* gcc-sm7150.c:2918 */
#define GCC_USB3_DP_PHY_PRIM_BCR           0x50008   /* gcc-sm7150.c:2916 */
#define GCC_QUSB2PHY_PRIM_BCR              0x26000   /* gcc-sm7150.c:2920 */

#define QMP_COM_MODE_CTRL   0x00    /* QPHY_V3_DP_COM_PHY_MODE_CTRL (dp-com-v3.h:10) */
#define QMP_COM_SW_RESET    0x04
#define QMP_COM_POWER_DOWN  0x08
#define QMP_COM_SWI_CTRL    0x0c
#define QMP_COM_TYPEC_CTRL  0x10
#define QMP_COM_RESET_OVRD  0x1c
#define QMP_PCS             0x1c00  /* qmp_combo_offsets_v3.usb3_pcs */
#define QMP_PCS_SW_RESET    0x000   /* QPHY_V4_PCS_SW_RESET (pcs-v4.h:10) */
#define QMP_PCS_STATUS1     0x014
#define QMP_PCS_POWER_DOWN  0x040
#define QMP_PCS_START_CTRL  0x044
#define QMP_PHYSTATUS       (1u << 6)   /* phy-qcom-qmp.h:74 */

#define QUSB2_POWER_DOWN    0x210   /* qusb2_v2_regs_layout[PORT_POWERDOWN] */
#define QUSB2_PLL_STATUS    0x1a0   /* regs[PLL_STATUS]; CORE_READY_STATUS is bit 0 */

struct phy_reg_val {
	uint32_t off, val;
};

#define PHY_TBL_LEN(t) (sizeof(t) / sizeof((t)[0]))

static const struct phy_reg_val dwc3_qmp_serdes_tbl[] = {
	{ 0x1048, 0x07 }, { 0x1080, 0x14 }, { 0x1034, 0x08 }, { 0x1138, 0x30 },
	{ 0x103c, 0x02 }, { 0x108c, 0x08 }, { 0x115c, 0x16 }, { 0x1164, 0x01 },
	{ 0x113c, 0x80 }, { 0x10b0, 0x82 }, { 0x10b8, 0xab }, { 0x10bc, 0xea },
	{ 0x10c0, 0x02 }, { 0x1060, 0x06 }, { 0x1068, 0x16 }, { 0x1070, 0x36 },
	{ 0x10dc, 0x00 }, { 0x10d8, 0x3f }, { 0x10f8, 0x01 }, { 0x10f4, 0xc9 },
	{ 0x1148, 0x0a }, { 0x10a0, 0x00 }, { 0x109c, 0x34 }, { 0x1098, 0x15 },
	{ 0x1090, 0x04 }, { 0x1154, 0x00 }, { 0x1094, 0x00 }, { 0x10f0, 0x00 },
	{ 0x1040, 0x0a }, { 0x1010, 0x01 }, { 0x101c, 0x31 }, { 0x1020, 0x01 },
	{ 0x1014, 0x00 }, { 0x1018, 0x00 }, { 0x1024, 0x85 }, { 0x1028, 0x07 },
};

static const struct phy_reg_val dwc3_qmp_tx_tbl[] = {
	{ 0x1260, 0x10 }, { 0x12a4, 0x12 }, { 0x128c, 0x16 }, { 0x1248, 0x09 },
	{ 0x1244, 0x06 },
};

static const struct phy_reg_val dwc3_qmp_rx_tbl[] = {
	{ 0x1430, 0x0b }, { 0x14d4, 0x0f }, { 0x14d8, 0x4e }, { 0x14dc, 0x18 },
	{ 0x14f8, 0x77 }, { 0x14fc, 0x80 }, { 0x1504, 0x03 }, { 0x150c, 0x16 },
	{ 0x1564, 0x05 }, { 0x14c0, 0x03 }, { 0x1434, 0x75 },
};

static const struct phy_reg_val dwc3_qmp_pcs_tbl[] = {
	{ 0x1cc8, 0x83 }, { 0x1ccc, 0x09 }, { 0x1cd0, 0xa2 }, { 0x1cd4, 0x40 },
	{ 0x1cc4, 0x02 }, { 0x1c80, 0xd1 }, { 0x1c84, 0x1f }, { 0x1c88, 0x47 },
	{ 0x1c64, 0x1b }, { 0x1dd8, 0xba }, { 0x1c0c, 0x9f }, { 0x1c10, 0x9f },
	{ 0x1c14, 0xb7 }, { 0x1c18, 0x4e }, { 0x1c1c, 0x65 }, { 0x1c20, 0x6b },
	{ 0x1c24, 0x15 }, { 0x1c28, 0x0d }, { 0x1c2c, 0x15 }, { 0x1c30, 0x0d },
	{ 0x1c34, 0x15 }, { 0x1c38, 0x0d }, { 0x1c3c, 0x15 }, { 0x1c40, 0x1d },
	{ 0x1c44, 0x15 }, { 0x1c48, 0x0d }, { 0x1c4c, 0x15 }, { 0x1c50, 0x0d },
	{ 0x1c5c, 0x02 }, { 0x1ca0, 0x04 }, { 0x1c8c, 0x44 }, { 0x1c70, 0xe7 },
	{ 0x1c74, 0x03 }, { 0x1c78, 0x40 }, { 0x1c7c, 0x00 }, { 0x1cb8, 0x75 },
	{ 0x1cb0, 0x86 }, { 0x1cbc, 0x13 }, { 0x1cac, 0x04 },
};

static const struct phy_reg_val dwc3_qmp_pcs_usb_tbl[] = {
	{ 0x1f18, 0xf8 }, { 0x1f38, 0x07 },
};

static const struct phy_reg_val dwc3_qusb2_tbl[] = {
	{ 0x004, 0x03 }, { 0x18c, 0x7c }, { 0x02c, 0x80 }, { 0x184, 0x0a },
	{ 0x0b4, 0x19 }, { 0x194, 0x40 }, { 0x198, 0x20 }, { 0x214, 0x21 },
	{ 0x220, 0x00 }, { 0x224, 0x58 }, { 0x240, 0x30 }, { 0x244, 0x29 },
	{ 0x248, 0xca }, { 0x24c, 0x04 }, { 0x250, 0x03 }, { 0x23c, 0x00 },
};

static void
phy_setbits(vm_offset_t base, uint32_t off, uint32_t val)
{
	wr(base + off, rd(base + off) | val);
}

static void
phy_clrbits(vm_offset_t base, uint32_t off, uint32_t val)
{
	wr(base + off, rd(base + off) & ~val);
}

static void
phy_write_tbl(vm_offset_t base, const struct phy_reg_val *tbl, uint32_t n, uint32_t delta)
{
	for (uint32_t i = 0; i < n; i++) {
		wr(base + tbl[i].off + delta, tbl[i].val);
	}
}

/* the QMP USB3 PHY: com init, then serdes/lanes/pcs, out of reset, polled ready */
static bool
dwc3_qmp_init(const struct hakios_board *board, vm_offset_t gcc)
{
	vm_offset_t phy;

	phy = ml_io_map(board->usb.usb3_phy, 0x3000);   /* live.dts ssphy reg size */
	if (phy == 0) {
		say("usb: phy: the QMP USB3 PHY could not be mapped\n");
		return false;
	}
	/* both BCRs asserted then released (qmp_combo_com_init's reset bulk) */
	wr(gcc + GCC_USB3_PHY_PRIM_BCR, rd(gcc + GCC_USB3_PHY_PRIM_BCR) | 1u);
	wr(gcc + GCC_USB3_DP_PHY_PRIM_BCR, rd(gcc + GCC_USB3_DP_PHY_PRIM_BCR) | 1u);
	delay(1000);
	wr(gcc + GCC_USB3_PHY_PRIM_BCR, rd(gcc + GCC_USB3_PHY_PRIM_BCR) & ~1u);
	wr(gcc + GCC_USB3_DP_PHY_PRIM_BCR, rd(gcc + GCC_USB3_DP_PHY_PRIM_BCR) & ~1u);
	delay(1000);
	/* aux source: TCXO (parent_map_3 source 0, its only freq) at pre_div 1 */
	if (!rcgr_set(gcc, GCC_USB3_PRIM_PHY_AUX_CLK_SRC_CMD, 1u)) {
		say("usb: phy: the QMP aux clock did not take\n");
		return false;
	}
	if (!cbcr_on(gcc, GCC_USB3_PRIM_PHY_AUX_CLK_CBCR) ||
	    !cbcr_on(gcc, GCC_USB3_PRIM_PHY_COM_AUX_CLK_CBCR) ||
	    !cbcr_on(gcc, GCC_USB3_PRIM_CLKREF_CLK_CBCR)) {
		say("usb: phy: a QMP clock stays off\n");
		return false;
	}
	/* common block (qmp_combo_com_init, USB3DP mode: its cfg default) */
	phy_setbits(phy, QMP_COM_POWER_DOWN, 1u);            /* SW_PWRDN */
	phy_setbits(phy, QMP_COM_RESET_OVRD, 0xfu);          /* SW reset mux+reset, DP and USB3 */
	wr(phy + QMP_COM_TYPEC_CTRL, 1u << 1);               /* SW_PORTSELECT_MUX, normal lane */
	wr(phy + QMP_COM_MODE_CTRL, 0x3u);                   /* USB3_MODE | DP_MODE */
	phy_clrbits(phy, QMP_COM_RESET_OVRD, 0xfu);          /* both PCS blocks out of reset */
	phy_clrbits(phy, QMP_COM_SWI_CTRL, 0x03u);
	phy_clrbits(phy, QMP_COM_SW_RESET, 1u);
	phy_setbits(phy, QMP_PCS + QMP_PCS_POWER_DOWN, 1u);  /* SW_PWRDN */
	/* serdes tuning, the pipe branch on, then both lanes and the PCS blocks */
	phy_write_tbl(phy, dwc3_qmp_serdes_tbl, PHY_TBL_LEN(dwc3_qmp_serdes_tbl), 0);
	wr(gcc + GCC_USB3_PRIM_PHY_PIPE_CLK_CBCR, rd(gcc + GCC_USB3_PRIM_PHY_PIPE_CLK_CBCR) | 1u);
	phy_write_tbl(phy, dwc3_qmp_tx_tbl, PHY_TBL_LEN(dwc3_qmp_tx_tbl), 0);
	phy_write_tbl(phy, dwc3_qmp_tx_tbl, PHY_TBL_LEN(dwc3_qmp_tx_tbl), 0x400);  /* lane 2: txb */
	phy_write_tbl(phy, dwc3_qmp_rx_tbl, PHY_TBL_LEN(dwc3_qmp_rx_tbl), 0);
	phy_write_tbl(phy, dwc3_qmp_rx_tbl, PHY_TBL_LEN(dwc3_qmp_rx_tbl), 0x400);  /* lane 2: rxb */
	phy_write_tbl(phy, dwc3_qmp_pcs_tbl, PHY_TBL_LEN(dwc3_qmp_pcs_tbl), 0);
	phy_write_tbl(phy, dwc3_qmp_pcs_usb_tbl, PHY_TBL_LEN(dwc3_qmp_pcs_usb_tbl), 0);
	delay(20);                                           /* has_pwrdn_delay */
	phy_clrbits(phy, QMP_PCS + QMP_PCS_SW_RESET, 1u);    /* out of reset */
	phy_setbits(phy, QMP_PCS + QMP_PCS_START_CTRL, 0x3u); /* SERDES_START | PCS_START */
	for (unsigned w = 0; w <= 10000; w += 200) {
		if (!(rd(phy + QMP_PCS + QMP_PCS_STATUS1) & QMP_PHYSTATUS)) {
			say("usb: phy: QMP USB3 PHY ready (PCS_STATUS %#x)\n",
			    rd(phy + QMP_PCS + QMP_PCS_STATUS1));
			return true;
		}
		delay(200);
	}
	say("usb: phy: the QMP USB3 PHY did not come ready (PCS_STATUS %#x)\n",
	    rd(phy + QMP_PCS + QMP_PCS_STATUS1));
	return false;
}

/* the QUSB2 PHY: config clock, reset, v2 table, PLL lock polled */
static bool
dwc3_qusb2_init(const struct hakios_board *board, vm_offset_t gcc)
{
	vm_offset_t phy;

	phy = ml_io_map(board->usb.usb2_phy, 0x400);   /* live.dts qusb reg size */
	if (phy == 0) {
		say("usb: phy: the QUSB2 PHY could not be mapped\n");
		return false;
	}
	if (!cbcr_on(gcc, GCC_USB_PHY_CFG_AHB2PHY_CLK_CBCR)) {
		say("usb: phy: the QUSB2 config clock stays off\n");
		return false;
	}
	wr(gcc + GCC_QUSB2PHY_PRIM_BCR, rd(gcc + GCC_QUSB2PHY_PRIM_BCR) | 1u);
	delay(100);
	wr(gcc + GCC_QUSB2PHY_PRIM_BCR, rd(gcc + GCC_QUSB2PHY_PRIM_BCR) & ~1u);
	delay(100);
	phy_setbits(phy, QUSB2_POWER_DOWN, 0x23u);   /* v2 cfg disable_ctrl, before tuning */
	phy_write_tbl(phy, dwc3_qusb2_tbl, PHY_TBL_LEN(dwc3_qusb2_tbl), 0);
	phy_clrbits(phy, QUSB2_POWER_DOWN, 1u);      /* POWER_DOWN clear: PHY on */
	delay(150);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (rd(phy + QUSB2_PLL_STATUS) & 1u) {   /* CORE_READY_STATUS */
			say("usb: phy: QUSB2 PHY ready (PLL_STATUS %#x)\n",
			    rd(phy + QUSB2_PLL_STATUS) & 0xffu);
			return true;
		}
		delay(100);
	}
	say("usb: phy: the QUSB2 PLL did not lock (PLL_STATUS %#x)\n",
	    rd(phy + QUSB2_PLL_STATUS) & 0xffu);
	return false;
}

/* both PHYs, each fail-soft: a missing base is said and skipped */
static void
dwc3_phy_init(const struct hakios_board *board, vm_offset_t gcc)
{
	if (board->usb.usb2_phy != 0) {
		(void)dwc3_qusb2_init(board, gcc);
	} else {
		say("usb: phy: disabled: the SoC file does not say where the QUSB2 PHY is (usb { })\n");
	}
	if (board->usb.usb3_phy != 0) {
		(void)dwc3_qmp_init(board, gcc);
	} else {
		say("usb: phy: disabled: the SoC file does not say where the QMP USB3 PHY is (usb { })\n");
	}
}

/* the clock and power half shared by the probe (usb=1) and the gadget (usb=2) */
static bool
dwc3_power_on(const struct hakios_board *board, vm_offset_t *gcc_out, vm_offset_t *dwc3_out)
{
	vm_offset_t gcc, dwc3;
	uint32_t size;

	if (board == NULL || board->usb.dwc3 == 0) {
		say("usb: disabled: the SoC file does not say where the DWC3 controller is (usb { })\n");
		return false;
	}
	if (board->clocks.gcc == 0 || board->usb.gcc_usb30_gdscr == 0 || board->usb.gcc_usb30_bcr == 0 ||
	    board->usb.gcc_usb30_master_cbcr == 0 || board->usb.gcc_usb30_master_src == 0 ||
	    board->usb.gcc_usb30_mock_cbcr == 0 || board->usb.gcc_usb30_mock_src == 0 ||
	    board->usb.gcc_usb30_sleep_cbcr == 0 || board->usb.gcc_cfg_noc_usb3_cbcr == 0 ||
	    board->usb.gcc_aggre_usb3_cbcr == 0) {
		say("usb: disabled: the SoC file's usb { } does not describe the GCC USB clocks\n");
		return false;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("usb: the clock controller could not be mapped\n");
		return false;
	}
	size = board->usb.dwc3_size != 0 ? board->usb.dwc3_size : 0x100000; /* the DT core_base window */
	dwc3 = ml_io_map(board->usb.dwc3, size);
	if (dwc3 == 0) {
		say("usb: the DWC3 controller could not be mapped\n");
		return false;
	}
	if (!gdsc_on(gcc, board->usb.gcc_usb30_gdscr)) {
		say("usb: the USB3 power domain did not come on\n");
		return false;
	}
	/* the core reset, asserted then deasserted (dwc3-qcom.c's probe order) */
	wr(gcc + board->usb.gcc_usb30_bcr, rd(gcc + board->usb.gcc_usb30_bcr) | 1u);
	delay(1000);
	wr(gcc + board->usb.gcc_usb30_bcr, rd(gcc + board->usb.gcc_usb30_bcr) & ~1u);
	delay(1000);
	/* master: GPLL0 main (source 1 in gcc_parent_map_0) at pre_div 4.5 -> reg 8 (sm7150.dtsi's 133333333) */
	if (!rcgr_set(gcc, board->usb.gcc_usb30_master_src, (1u << 8) | 8u)) {
		say("usb: the master clock did not take\n");
		return false;
	}
	/* mock UTMI: TCXO (source 0) at pre_div 1 -> reg 1 (19.2 MHz) */
	if (!rcgr_set(gcc, board->usb.gcc_usb30_mock_src, 1u)) {
		say("usb: the mock UTMI clock did not take\n");
		return false;
	}
	if (!cbcr_on(gcc, board->usb.gcc_usb30_master_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_aggre_usb3_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_cfg_noc_usb3_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_usb30_mock_cbcr) ||
	    !cbcr_on(gcc, board->usb.gcc_usb30_sleep_cbcr)) {
		say("usb: a USB clock stays off\n");
		return false;
	}
	*gcc_out = gcc;
	*dwc3_out = dwc3;
	return true;
}

void
hakios_dwc3_init(void)
{
	const struct hakios_board *board;
	static int32_t asked;
	vm_offset_t gcc, dwc3;
	uint32_t gctl;

	if (!PE_parse_boot_argn("usb", &asked, sizeof(asked)) || asked == 0) {
		return;
	}
	board = hakios_board();
	if (!dwc3_power_on(board, &gcc, &dwc3)) {
		return;
	}
	if (asked >= 2) {   /* usb=1 stays read-only: clocks, reset, registers said */
		dwc3_phy_init(board, gcc);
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
	if (asked >= 2) {
		dwc3_gadget_start(board, dwc3);
		return;
	}
	say("usb: probe done: clocks on and registers read; usb=2 also inits the PHYs at %#x and "
	    "%#x and brings up EP0 only (no bulk endpoints)\n",
	    board->usb.usb2_phy, board->usb.usb3_phy);
}
