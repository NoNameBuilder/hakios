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
 *   when a driver first registers one with the GIC; PHY init (the QUSB2/QMP
 *   register sequences) when a PHY driver exists -- their bases are already
 *   in usb { } for it, and until then a super-speed link depends on the
 *   firmware having left the PHYs alive.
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
 * The two descriptors a host needs to enumerate this device, and no more.
 *
 * ponytail: idVendor 0x0000 and idProduct 0x0001 are placeholders -- no VID
 * is assigned to this project, and 0x0000 is not a real vendor ID; hosts
 * enumerate it for testing. Ceiling: replace both with a real VID/PID
 * before anything ships. The BOS descriptor (USB 3.0 containers) is not
 * served: hosts that ask are stalled and carry on without it.
 */
static const uint8_t dwc3_device_desc[] = {
	18, 1, 0x00, 0x03, 0, 0, 0, 9, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0, 0, 0, 1,
};
static const uint8_t dwc3_config_desc[] = {
	9, 2, 18, 0, 1, 1, 0, 0x80, 50,   /* wTotalLength 18, one interface, 50 x 8 mA (super-speed units) */
	9, 4, 0, 0, 0, 0, 0, 0, 0,        /* interface 0, alternate 0, no endpoints */
};

/* a SETUP packet has landed in g_ep0_buf: answer it, or stall it */
static void
ep0_handle_setup(void)
{
	uint8_t req_type = g_ep0_buf[0], req = g_ep0_buf[1];
	uint32_t wvalue = g_ep0_buf[2] | ((uint32_t)g_ep0_buf[3] << 8);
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
		if ((wvalue >> 8) == 1) {     /* device */
			desc = dwc3_device_desc;
			desc_len = sizeof(dwc3_device_desc);
		} else if ((wvalue >> 8) == 2) {  /* configuration */
			desc = dwc3_config_desc;
			desc_len = sizeof(dwc3_config_desc);
		}
		if (desc == NULL) {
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
	case 9:                               /* SET_CONFIGURATION: no endpoint exists to enable */
		if (in) {
			goto stall;
		}
		g_configured = (wvalue & 0xff) != 0;
		break;
	case 1:                               /* CLEAR_FEATURE */
	case 3:                               /* SET_FEATURE */
	case 11:                              /* SET_INTERFACE */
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

	if (type != 1) {                      /* not XferComplete */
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
		break;
	case 1:                               /* bus reset */
		say("usb: gadget: bus reset\n");
		g_configured = false;
		g_have_addr = false;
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
	say("usb: gadget: EP0 armed (super-speed, %u-byte packets); the PHYs at %#x and %#x are not "
	    "driven (no PHY driver yet)\n", GAD_EP0_MPS, board->usb.usb2_phy, board->usb.usb3_phy);
	if (kernel_thread_start(gadget_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		say("usb: gadget: no poll thread: EP0 will not answer\n");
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
	say("usb: probe done: clocks on and registers read; usb=2 brings up EP0 only (no bulk "
	    "endpoints, and no PHY driver for the QUSB2 at %#x or the QMP USB3 at %#x)\n",
	    board->usb.usb2_phy, board->usb.usb3_phy);
}
