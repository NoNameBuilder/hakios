/*
 * The USB DWC3 controller (soc: usb { }): a probe (usb=1) and an EP0-only
 * gadget (usb=2).
 *
 * boot-arg usb=N selects the DWC3 gadget mode: 1 probe, 2 EP0-only,
 * 3 CDC-ACM, 4 HID keyboard, 5 MSC+ACM+HID composite, 6 UAC1 OUT,
 * 7 composite+audio, 8 UAC1 duplex, 9 CDC-ECM (en2), 10 next free;
 * absent or 0, the driver stays off, and values above 9 clamp to 9
 * until mode 10 lands.
 *
 * usb=1    the clocks on (below), the core reset pulsed, and the controller's
 *          version and parameter registers read and said. Nothing else.
 * usb=2    the same, then EP0 alone brought up as a USB device: a host
 *          enumerates it (device and configuration descriptors; every other
 *          class/vendor request is stalled) -- no bulk endpoint exists yet.
 * usb=3    the gadget as CDC-ACM instead of MSC (below): IAD + control/data
 *          interfaces, bulk plus a notification interrupt endpoint, class
 *          requests answered, bytes through /dev/dwc3-acm.
 * usb=4    the gadget as a boot keyboard (HID class, subclass 1,
 *          protocol 1): one interrupt-IN endpoint (EP1IN, dep 3),
 *          8-byte reports written to /dev/hakios-hidg.
 * usb=5    composite: MSC + CDC-ACM + HID in one configuration
 *          (disjoint physical endpoints, below), all three seams live.
 * usb=6    the gadget as UAC1 audio OUT only (host playback -> device):
 *          AC + AS interfaces, one isochronous OUT endpoint, PCM read
 *          from /dev/hakios-usbaudio. Composite inclusion deferred.
 * usb=7    composite + audio: usb=5's four interfaces plus AC (iface 4)
 *          and AS (iface 5) appended; the iso chain rides TRB slots
 *          10..13 (composite pool ends at 9), dep 2, its own buffer page.
 * usb=8    UAC1 duplex, standalone: usb=6's OUT plus a capture (IN)
 *          AS interface (iface 2, EP1IN iso async), fed by the mic path
 *          (mic=4; hakios_uac_in_feed). usb=6/7 descriptors unchanged.
 * usb=9    the gadget as CDC-ECM network (f_ecm model): IAD control +
 *          data interfaces, bulk IN/OUT frames via the en2 net link
 *          (board/net.c, sys/board/net.h; needs HAKIOS_NET_UNITS 3).
 *          Registry: modes 1..9 assigned above; 10 is next free. The
 *          parse clamp (asked >= highest) absorbs larger values into
 *          the highest landed mode -- extend it when 10 lands.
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
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>  /* xnu-12377: the KMA flags and kmem_alloc_contig (board/lx.c) */

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "sdhci.h"				/* hakios_sdhci_read_sectors(): the MSC backing store */
#include <sys/board/audio.h>
#include <sys/board/net.h>		/* hakios_net_attach(): the ECM link (board/net.c) */	/* hakios_uac_in_feed(): the mic path feeds USB IN (usb=8) */
#include "typec.h"				/* hakios_typec_orientation(): the QMP lane flip below */
extern uint32_t loader_log_drain(char *dst, uint32_t maxlen);   /* osfmk/arm64/loader_return.c */
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>   /* devfs_make_node (board/hid.c) */
#include <sys/conf.h>             /* struct cdevsw, eno_* */
#include <sys/errno.h>
#include <sys/uio.h>
#include <sys/systm.h>            /* msleep, wakeup */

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
#define DWC3_DEPCMD_ENDTRANSFER     0x08            /* core.h: DWC3_DEPCMD_ENDTRANSFER (0x08 << 0) */
#define DWC3_DEPCMD_PARAM(x)        (((x) & 0xfffff) << 16)   /* core.h:570-571 */
#define DWC3_DEPCMD_DEPSTARTCFG     0x09
#define DWC3_DEPCMD_CMDACT          (1u << 10)
#define DWC3_TRBCTL(n)              (((n) & 0x3f) << 4)
#define DWC3_TRB_SETUP              DWC3_TRBCTL(2)
#define DWC3_TRB_STATUS2            DWC3_TRBCTL(3)
#define DWC3_TRB_STATUS3            DWC3_TRBCTL(4)
#define DWC3_TRB_DATA               DWC3_TRBCTL(5)
#define DWC3_TRBSTS_SETUP_PENDING   2       /* a SETUP packet is in the buffer */
#define DWC3_TRB_ISOC_FIRST         DWC3_TRBCTL(6)  /* core.h:881 DWC3_TRBCTL_ISOCHRONOUS_FIRST */
#define DWC3_TRB_ISOC               DWC3_TRBCTL(7)  /* core.h:882 DWC3_TRBCTL_ISOCHRONOUS */
#define DWC3_TRBSTS_MISSED_ISOC     1       /* core.h:860 */

#define GAD_PAGE                    4096
#define GAD_EVENTS                  512             /* 4 bytes each: 0x800 bytes */
#define GAD_TRB_OFF                 0x800
#define GAD_BUF_OFF                 0x900           /* the SETUP-sized EP0 buffer, and descriptors */
#define GAD_EP0_MPS                 512             /* super-speed EP0 packet size */
#define MSC_TRB_CBW                 2               /* EP0 keeps slots 0/1; bulk slots follow */
#define MSC_TRB_IN                  3
#define MSC_TRB_OUT                 4
#define ECM_TRB_RX                  MSC_TRB_CBW     /* usb=9 single-mode aliases (slots 2/3) */
#define ECM_TRB_TX                  MSC_TRB_IN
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

enum { MSC_OFF, MSC_IDLE, MSC_DATA_IN, MSC_DATA_OUT, MSC_CSW, MSC_IGNORE, MSC_WRITE_OUT };

/* gadget mode: 2 = MSC, 3 = CDC-ACM, 4 = HID, 5 = composite, 6 = UAC1 OUT, 7 = composite+audio, 8 = UAC1 duplex, 9 = CDC-ECM; bit set at init */
static int g_usb_mode = 2;
static bool g_ep_halted[16];            /* per-dep ENDPOINT_HALT flags; GET_STATUS bit 0 reads these */
static bool g_remote_wakeup;            /* DEVICE_REMOTE_WAKEUP feature flag (dwc3_remote_wakeup) */
static bool g_suspended;                /* link suspended (U1/U2/U3): endpoint events not decoded */
static bool g_wakeup_pending;           /* remote-wakeup RECOV requested, resume not yet seen */
static int32_t g_acm_console;           /* acm_console=1: mirror the kernel log to the TX ring */
static uint32_t g_acm_console_dropped;
#define ACM_TRB_NOTIFY              5               /* EP0 0/1, bulk 2/3/4 (MSC slots, reused) */
#define ACM_RX_OFF                  0xe00           /* page tail halves: TX bounce 0xc00, RX 0xe00 */
#define ACM_RING                    2048u

static uint8_t *g_acm_rx;
static uint64_t g_acm_rx_phys;
static bool g_acm_on, g_acm_tx_busy, g_acm_notify_busy, g_acm_notify_pending;
static uint16_t g_acm_line_state;
static uint8_t g_acm_coding[7] = { 0x80, 0x25, 0x00, 0x00, 0, 0, 8 };  /* 9600 8N1 (f_acm default) */
static uint8_t g_acm_tx_ring[ACM_RING], g_acm_rx_ring[ACM_RING];
static unsigned g_acm_tx_head, g_acm_tx_tail, g_acm_rx_head, g_acm_rx_tail;
static int g_acm_rx_chan;
/* per-function endpoint/TRB/buffer assignment (dep = epnum*2 + IN, the
 * 0x81->3 / 0x02->4 / 0x83->7 mapping this file already uses). Single
 * modes keep the historical numbers (ACM/HID share dep 3 and the MSC
 * bounce/CBW buffers and TRB slots); composite (usb=5) splits them:
 * MSC dep3/4 slots 2/3/4 (unchanged), ACM IN dep9 (0x84), OUT dep10
 * (0x05), notify dep7 (0x83, unchanged), HID dep13 (0x86), on a second
 * buffer page -- see dwc3_gadget_start. */
static uint32_t g_dep_acm_in = 3, g_dep_acm_out = 4, g_dep_acm_notify = 7;
static uint32_t g_dep_hid_in = 3;
static uint32_t g_slot_acm_rx = MSC_TRB_CBW, g_slot_acm_tx = MSC_TRB_IN;
static uint32_t g_slot_acm_notify = ACM_TRB_NOTIFY, g_slot_hid = MSC_TRB_IN;
static uint8_t *g_acm_tx_buf, *g_hid_buf, *g_acm_notify_buf, *g_acm_scratch;
static uint64_t g_acm_tx_phys, g_hid_phys, g_acm_notify_phys;
#define HID_REPORT_LEN          8u      /* boot keyboard report: modifier, reserved, 6 keys */
static bool g_hid_on, g_hid_tx_busy, g_hid_pending;
static uint8_t g_hid_pending_report[HID_REPORT_LEN];
static uint8_t g_hid_last_report[HID_REPORT_LEN];    /* last sent: GET_REPORT answers this */
static uint8_t g_hid_protocol = 1;    /* HID_REPORT_PROTOCOL (f_hid bind default) */
static uint8_t g_hid_idle = 1;        /* f_hid bind default */
static uint8_t g_hid_leds;            /* last SET_REPORT output byte (LEDs), discard-kept */
static uint32_t g_hid_dropped;        /* busy-write drops, read back from /dev/hakios-hidg */
/* UAC1 OUT (usb=6): EP1OUT (0x01 = dep 2, f_uac1's OUT allocation), MPS 200
 * (u_uac1.h:14 UAC1_OUT_EP_MAX_PACKET_SIZE), bInterval 4 (f_uac1.c as_out_ep_desc).
 * 48 kHz stereo s16 = 192 B per 1 ms frame fits the 200-byte packet. TRB slots
 * g_uac_slot_base..+3 on the first page (6 in usb=6; 10 in usb=7, after the
 * composite pool 6..9), buffers on their own contig page (dwc3_gadget_start,
 * the composite idiom). g_mode_audio set at init for usb=6|7 (the comp
 * pattern: per-function vars default to single-mode values). */
#define UAC_DEP                     2u
static bool g_mode_audio;
static uint32_t g_uac_slot_base = 6, g_uac_ac_iface = 0, g_uac_as_iface = 1;
#define UAC_EP_MPS                  200u
#define UAC_ISO_TRBS                4u
#define UAC_RING                    8192u
static uint8_t *g_uac_bufs[UAC_ISO_TRBS];
static uint64_t g_uac_bufs_phys[UAC_ISO_TRBS];
static bool g_uac_on, g_uac_chain_busy;
static uint32_t g_uac_alt, g_uac_rate = 48000;
static int16_t g_uac_volume;
static uint8_t g_uac_mute, g_uac_fu_sel;
static uint8_t g_uac_ring[UAC_RING];
static unsigned g_uac_head, g_uac_tail;
static int g_uac_rx_chan;
static uint32_t g_uac_dropped, g_uac_missed;
/* UAC1 IN (usb=8 duplex): EP1IN (0x81 = dep 3 in standalone) iso ASYNC
 * (f_uac1 as_in_ep_desc SYNC_ASYNC|XFER_ISOC, MPS UAC1_OUT_EP_MAX_PACKET_SIZE
 * reused at its :247, bInterval 4; SS companion wBytesPerInterval dynamic/0
 * :325-331). No feedback EP: UAC1 async IN syncs by variable packet size
 * (the OUT comment above); always-192B packets below are the fixed-rate
 * case of that. 48 kHz stereo s16 = 192 B/ms packet. Source: mic.c's
 * listen loop pushes mono 48 kHz frames (MIC_RATE); hakios_uac_in_feed
 * stereo-duplicates (mic.c's recording feed shape) into the ring.
 * TRBs/buffers share the UAC page (OUT bufs 0x000, IN bufs 0x400, IN TRBs
 * 0x800): the first page's 16 TRB slots (0x800-0x900) fill in composite.
 * ponytail: usb=9 (composite duplex) is the mechanical follow-on -- IN dep
 * 5 (0x82, first free IN dep beside MSC 3 / ACM notify 7,IN 9 / HID 13)
 * and this page's TRBs already fit it; add when usb=8 proves on device. */
#define UAC_IN_RING					32768u
#define UAC_IN_PACKET			192u       /* 48000/1000 frames x 2ch x 2B */
static uint32_t g_uac_in_dep = 3, g_uac_in_as_iface = 2;
static bool g_uac_in_on, g_uac_in_chain_busy;
static uint32_t g_uac_in_alt, g_uac_in_rate = 48000;
static int16_t g_uac_in_volume;
static uint8_t g_uac_in_mute;
static bool g_uac_fu_in, g_uac_rate_in_sel;
static uint8_t g_uac_in_ring[UAC_IN_RING];
static unsigned g_uac_in_head, g_uac_in_tail;
static uint32_t g_uac_in_dropped, g_uac_in_underrun, g_uac_in_missed;
static uint8_t *g_uac_in_bufs[UAC_ISO_TRBS];
static uint64_t g_uac_in_bufs_phys[UAC_ISO_TRBS];
static struct dwc3_trb *g_uac_in_trbs;
static uint64_t g_uac_in_trbs_phys;
LCK_GRP_DECLARE(uac_lck_grp, "dwc3-usbaudio");
static LCK_MTX_DECLARE(uac_lock, &uac_lck_grp);
/* CDC-ECM (usb=9): f_ecm model, single mode on the MSC/ACM bulk pair
 * (dep3 IN / dep4 OUT, alias slots 2/3 above). Frames are <=1514B
 * (ETH_FRAME_LEN, if_ether.h:37; f_ecm wMaxSegmentSize) -- too big for
 * the page-1 bounce (0xc00, 512B), so rx/tx bounce ride their own contig
 * page (dwc3_gadget_start, the comp/uac idiom). RX frames queue in fixed
 * slots (8 x 1514B static -- the ACM byte ring cannot keep frame
 * boundaries); full queue drops tail frames counted. TX depth 1:
 * pending slot + in-flight (HID pump shape), busy write drops counted. */
#define ECM_FRAME_MAX               1514u
#define ECM_RX_SLOTS                8u
#define ECM_DEV_MAC_STR             "02:50:f3:f4:f5:f6"
static bool g_mode_ecm;
static void ecm_rx_stop(void);          /* fwd: dwc3_bulk_disable mode-exit stop (D2a) */
static void uac_stop_chain(void);       /* fwd: dwc3_bulk_disable mode-exit stop (D3) */
static void uac_in_stop_chain(void);    /* fwd: dwc3_bulk_disable mode-exit stop (D3) */
static uint8_t *g_ecm_rx_buf, *g_ecm_tx_buf;
static uint64_t g_ecm_rx_phys, g_ecm_tx_phys;
static bool g_ecm_on, g_ecm_rx_armed, g_ecm_tx_busy, g_ecm_tx_pending;
static uint32_t g_ecm_alt, g_ecm_tx_len;
static uint16_t g_ecm_filter;
static uint8_t g_ecm_rx_frames[ECM_RX_SLOTS][ECM_FRAME_MAX];
static uint16_t g_ecm_rx_lens[ECM_RX_SLOTS];
static unsigned g_ecm_rx_head, g_ecm_rx_tail;
static uint8_t g_ecm_in_frame[ECM_FRAME_MAX];   /* poll(): RX frame-out scratch (input after unlock) */
#define ECM_NET_UNIT                2u       /* en2: needs HAKIOS_NET_UNITS 3 (net.h) */
static uint32_t g_ecm_rx_dropped, g_ecm_tx_dropped;
LCK_GRP_DECLARE(ecm_lck_grp, "dwc3-net");
static LCK_MTX_DECLARE(ecm_lock, &ecm_lck_grp);

LCK_GRP_DECLARE(acm_lck_grp, "dwc3-acm");
static LCK_MTX_DECLARE(acm_lock, &acm_lck_grp);
LCK_GRP_DECLARE(hidg_lck_grp, "dwc3-hidg");
static LCK_MTX_DECLARE(hid_lock, &hidg_lck_grp);

enum { EP0_SETUP, EP0_DATA_IN, EP0_STATUS_IN, EP0_STATUS_OUT, EP0_OUT_DATA, EP0_OUT_HID_REPORT,
	EP0_OUT_UAC_RATE, EP0_OUT_UAC_FU };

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
	7, 5, 0x81, 2, 0x00, 0x04, 0,     /* EP1IN bulk, wMaxPacketSize 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,             /* SS companion: bMaxBurst 0 (burst 1) */
	7, 5, 0x02, 2, 0x00, 0x04, 0,     /* EP2OUT bulk, wMaxPacketSize 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_config_hs_desc[] = {
	9, 2, 32, 0, 2, 1, 0, 0x80, 50,   /* wTotalLength 32; HS units: 50 x 2 mA */
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 0x81, 2, 0x00, 0x02, 0,     /* EP1IN bulk, wMaxPacketSize 512 (HS) */
	7, 5, 0x02, 2, 0x00, 0x02, 0,     /* EP2OUT bulk, wMaxPacketSize 512 (HS) */
};
static const uint8_t dwc3_other_desc[] = {
	9, 7, 32, 0, 2, 1, 0, 0x80, 50,   /* OTHER_SPEED_CONFIG: the HS bytes, type 7 */
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 0x81, 2, 0x00, 0x02, 0,
	7, 5, 0x02, 2, 0x00, 0x02, 0,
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
/* f_ecm device MAC string (iMACAddress): mainline parses a configfs
 * string else eth_random_addr() (u_ether.c get_ether_addr) -- this tree
 * has neither source at probe, so a fixed locally-administered
 * placeholder (02:50:...) stands in; swap when a device MAC source exists. */
static const char dwc3_str_ecm_mac[] = ECM_DEV_MAC_STR;

/*
 * CDC-ACM configuration (usb=3), f_acm.c's layout (acm_ss/acm_hs_function):
 * IAD (comm+data, iFunction string 4 "CDC Serial"), control interface with
 * header/call-mgmt/ACM/union functional descriptors and the EP3IN interrupt
 * notification endpoint (0x83 = dep 7, wMaxPacketSize 10, the
 * GS_NOTIFY_MAXPACKET; 32 ms FS interval), data interface with EP1IN/EP2OUT
 * bulk (the MSC pair's addresses). SS form adds the bulk companions
 * (bMaxBurst 0, f_acm's acm_ss_bulk_comp_desc); HS form does not.
 */
static const uint8_t dwc3_acm_config_desc[] = {
	9, 2, 89, 0, 2, 1, 0, 0x80, 50,       /* wTotalLength 89, 2 interfaces */
	8, 11, 0, 2, 2, 2, 1, 4,              /* IAD: first 0, comm+data, ACM, iFunction 4 */
	9, 4, 0, 0, 1, 2, 2, 1, 4,            /* control interface 0, 1 endpoint, iInterface 4 */
	5, 0x24, 0, 0x10, 0x01,               /* header: bcdCDC 0x0110 */
	5, 0x24, 1, 0, 1,                     /* call management: caps 0, data interface 1 */
	4, 0x24, 2, 0x02,                     /* ACM: USB_CDC_CAP_LINE */
	5, 0x24, 6, 0, 1,                     /* union: master 0, subordinate 1 */
	7, 5, 0x83, 3, 10, 0, 32,             /* EP3IN interrupt, notify, 32 ms */
	9, 4, 1, 0, 2, 0x0a, 0, 0, 0,         /* data interface 1, 2 endpoints */
	7, 5, 0x81, 2, 0x00, 0x04, 0,         /* EP1IN bulk 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,                 /* SS companion: bMaxBurst 0 */
	7, 5, 0x02, 2, 0x00, 0x04, 0,         /* EP2OUT bulk 1024 (SS) */
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_acm_config_hs_desc[] = {
	9, 2, 75, 0, 2, 1, 0, 0x80, 50,
	8, 11, 0, 2, 2, 2, 1, 4,
	9, 4, 0, 0, 1, 2, 2, 1, 4,
	5, 0x24, 0, 0x10, 0x01,
	5, 0x24, 1, 0, 1,
	4, 0x24, 2, 0x02,
	5, 0x24, 6, 0, 1,
	7, 5, 0x83, 3, 10, 0, 32,
	9, 4, 1, 0, 2, 0x0a, 0, 0, 0,
	7, 5, 0x81, 2, 0x00, 0x02, 0,         /* bulk 512 (HS), no companions */
	7, 5, 0x02, 2, 0x00, 0x02, 0,
};
static const uint8_t dwc3_acm_other_desc[] = {
	9, 7, 75, 0, 2, 1, 0, 0x80, 50,       /* OTHER_SPEED_CONFIG: the HS bytes, type 7 */
	8, 11, 0, 2, 2, 2, 1, 4,
	9, 4, 0, 0, 1, 2, 2, 1, 4,
	5, 0x24, 0, 0x10, 0x01,
	5, 0x24, 1, 0, 1,
	4, 0x24, 2, 0x02,
	5, 0x24, 6, 0, 1,
	7, 5, 0x83, 3, 10, 0, 32,
	9, 4, 1, 0, 2, 0x0a, 0, 0, 0,
	7, 5, 0x81, 2, 0x00, 0x02, 0,
	7, 5, 0x02, 2, 0x00, 0x02, 0,
};

/*
 * HID boot keyboard (usb=4), f_hid.c's layout (report-only variant): one
 * interface (class 3, subclass 1 BOOT, protocol 1 keyboard, iInterface
 * string 5), the HID descriptor (type 0x21, bcdHID 0x0101, one report
 * descriptor at type 0x22 -- f_hid.c:145-153, hidg_setup :929-952), and
 * EP1IN (0x81 = dep 3) interrupt-IN only: wMaxPacketSize = report_length
 * (8) and bInterval 4 on HS/SS (f_hid.c hidg_bind), SS companion
 * wBytesPerInterval 8. The report map is the standard boot-keyboard
 * descriptor (63 bytes: 8 modifier bits, 1 reserved byte, 5 LED bits +
 * 3 pad, 6 keycode bytes, Usage Page 0x07 min 0 max 0x65): f_hid itself
 * takes its map from configfs, and board/hid.c is the IOHIDUserDevice
 * property sink (no fixed map), so the spec's boot template is the
 * source here. No OUT endpoint: SET_REPORT (LEDs) rides EP0.
 */
static const uint8_t dwc3_hid_report_desc[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0,
};
static const uint8_t dwc3_hid_desc[] = {
	9, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 63, 0,   /* HID: bcdHID 0x0101, 1 report desc, 63 bytes */
};
static const uint8_t dwc3_hid_config_desc[] = {
	9, 2, 40, 0, 1, 1, 0, 0x80, 50,       /* wTotalLength 40 (SS), 1 interface */
	9, 4, 0, 0, 1, 3, 1, 1, 5,            /* interface 0: HID, boot subclass, keyboard, iInterface 5 */
	9, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 63, 0,   /* HID descriptor */
	7, 5, 0x81, 3, 8, 0, 4,               /* EP1IN interrupt, MPS 8 (report_length), interval 4 */
	6, 48, 0, 0, 8, 0,                    /* SS companion: wBytesPerInterval 8 */
};
static const uint8_t dwc3_hid_config_hs_desc[] = {
	9, 2, 34, 0, 1, 1, 0, 0x80, 50,
	9, 4, 0, 0, 1, 3, 1, 1, 5,
	9, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 63, 0,
	7, 5, 0x81, 3, 8, 0, 4,
};
static const uint8_t dwc3_hid_other_desc[] = {
	9, 7, 34, 0, 1, 1, 0, 0x80, 50,       /* OTHER_SPEED_CONFIG: the HS bytes, type 7 */
	9, 4, 0, 0, 1, 3, 1, 1, 5,
	9, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 63, 0,
	7, 5, 0x81, 3, 8, 0, 4,
};

/*
 * UAC1 audio OUT (usb=6), f_uac1.c's OUT-only subset: AC interface 0
 * (header bcdADC 0x0100, wTotalLength 43 = header+IT+FU+OT; IT id1
 * streaming, FU id3 mute|volume master-only as f_uac1 builds it, OT id2
 * speaker; IDs per setup_descriptor's OUT+FUOUT assignment order) and AS
 * interface 1 (alt0 no EP; alt1: AS header link IT1, format I discrete
 * 48 kHz stereo 2x16, EP1OUT 0x01 isochronous ADAPTIVE (f_uac1 as_out_ep:
 * SYNC_ADAPTIVE|XFER_ISOC -- adaptive OUT needs no feedback EP; the
 * ASYNC+feedback shape is f_uac1's IN direction, not built here), MPS 200,
 * bInterval 4, CS EP general lock-delay 1). No AC interrupt EP (f_uac1
 * adds one only to notify FU changes -- noted gap). SS companion bytes
 * zero as f_uac1 leaves wBytesPerInterval dynamic/0.
 */
static const uint8_t dwc3_uac_config_desc[] = {
	9, 2, 120, 0, 2, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 1,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_uac_config_hs_desc[] = {
	9, 2, 113, 0, 2, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 1,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
};
static const uint8_t dwc3_uac_other_desc[] = {
	9, 7, 113, 0, 2, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 1,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
};

/*
 * UAC1 duplex (usb=8): usb=6's OUT slices (AC iface 0, AS OUT iface 1)
 * plus f_uac1's IN slices as a second AS interface (iface 2), not an
 * altsetting of the OUT interface (setup_descriptor appends a whole
 * as_in block :1168-1175; build_ac_header_desc counts both collections
 * :1059-1064). IN terminal IDs continue the OUT assignment order
 * (:1089-1100): IT4 microphone (0x0201) -> FU5 (mute|volume master,
 * mirror of FU3) -> OT6 streaming (0x0101); AS IN header links OT6.
 * Format I discrete 48 kHz stereo 2x16 both directions; IN EP1IN
 * 0x81 iso ASYNC MPS 200 bInterval 4, CS EP lock-delay 0 (as_iso_in_desc
 * :252-259). AC wTotalLength 78 = header10+IT12+FU13+OT9 (OUT) +
 * IT12+FU13+OT9 (IN). New mode, not a usb=6/7 extension: 6 and 7 keep
 * their landed descriptors byte-identical (the tree's per-combo mode
 * pattern: 3,5,6,7). SS companions zero (dynamic wBytesPerInterval).
 */
static const uint8_t dwc3_uacdup_config_desc[] = {
	9, 2, 214, 0, 3, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	10, 36, 1, 0, 1, 78, 0, 2, 1, 2,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	12, 36, 2, 4, 1, 2, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 5, 4, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 6, 1, 1, 0, 5, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
	7, 48, 0, 0, 0, 0, 0,
	9, 4, 2, 0, 0, 1, 2, 0, 0,
	9, 4, 2, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 6, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 129, 5, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 0, 0, 0,
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_uacdup_config_hs_desc[] = {
	9, 2, 200, 0, 3, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	10, 36, 1, 0, 1, 78, 0, 2, 1, 2,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	12, 36, 2, 4, 1, 2, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 5, 4, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 6, 1, 1, 0, 5, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
	9, 4, 2, 0, 0, 1, 2, 0, 0,
	9, 4, 2, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 6, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 129, 5, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 0, 0, 0,
};
static const uint8_t dwc3_uacdup_other_desc[] = {
	9, 7, 200, 0, 3, 1, 0, 128, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,
	10, 36, 1, 0, 1, 78, 0, 2, 1, 2,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	12, 36, 2, 4, 1, 2, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 5, 4, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 6, 1, 1, 0, 5, 0,
	9, 4, 1, 0, 0, 1, 2, 0, 0,
	9, 4, 1, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
	9, 4, 2, 0, 0, 1, 2, 0, 0,
	9, 4, 2, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 6, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 129, 5, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 0, 0, 0,
};

/*
 * Composite configuration (usb=5): the three single-mode builders'
 * descriptors in one config, IAD-less, interfaces renumbered:
 * 0 MSC (EP1IN 0x81 bulk / EP2OUT 0x02 bulk), 1 ACM control (EP3IN 0x83
 * notify) + 2 ACM data (EP4IN 0x84 bulk / EP5OUT 0x05 bulk), 3 HID
 * (EP6IN 0x86 interrupt). Four interfaces, not three: CDC-ACM is
 * structurally control+data, so the brief's "bNumInterfaces=3" with ACM
 * counted as one function becomes 4 on the wire. String indices reused:
 * ACM control iInterface 4, HID iInterface 5, MSC/data 0.
 */
static const uint8_t dwc3_comp_config_desc[] = {
	9, 2, 149, 0, 4, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 5, 2, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 5, 5, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
	6, 48, 0, 0, 8, 0,
};
static const uint8_t dwc3_comp_config_hs_desc[] = {
	9, 2, 115, 0, 4, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 2, 0,
	7, 5, 5, 2, 0, 2, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
};
static const uint8_t dwc3_comp_other_desc[] = {
	9, 7, 115, 0, 4, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 2, 0,
	7, 5, 5, 2, 0, 2, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
};

/* composite+audio (usb=7): usb=5's descriptors (149 SS / 115 HS, quoted
 * in dwc3comp) plus the usb=6 UAC slices renumbered: AC iface 4 (header
 * collection points at AS 5), AS iface 5 alt0/alt1. 6 interfaces; terminal
 * ids unchanged (IT1 OT2 FU3); iInterface 0 as in usb=6 (no new string:
 * 4 = CDC Serial, 5 = HID stay composite-only). Lengths computed: SS
 * 9+140+104+7 = 260, HS 9+106+104 = 219. */
static const uint8_t dwc3_compau_config_desc[] = {
	9, 2, 260, 0, 6, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 5, 2, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 5, 5, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
	6, 48, 0, 0, 8, 0,
	9, 4, 4, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 5,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 5, 0, 0, 1, 2, 0, 0,
	9, 4, 5, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
};
static const uint8_t dwc3_compau_config_hs_desc[] = {
	9, 2, 219, 0, 6, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 2, 0,
	7, 5, 5, 2, 0, 2, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
	9, 4, 4, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 5,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 5, 0, 0, 1, 2, 0, 0,
	9, 4, 5, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
};
static const uint8_t dwc3_compau_other_desc[] = {
	9, 7, 219, 0, 6, 1, 0, 128, 50,
	9, 4, 0, 0, 2, 0, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
	9, 4, 1, 0, 1, 2, 2, 1, 4,
	5, 36, 0, 16, 1,
	5, 36, 1, 0, 1,
	4, 36, 2, 2,
	5, 36, 6, 0, 1,
	7, 5, 131, 3, 10, 0, 32,
	9, 4, 2, 0, 2, 10, 0, 0, 0,
	7, 5, 132, 2, 0, 2, 0,
	7, 5, 5, 2, 0, 2, 0,
	9, 4, 3, 0, 1, 3, 1, 1, 5,
	9, 33, 1, 1, 0, 1, 34, 63, 0,
	7, 5, 134, 3, 8, 0, 4,
	9, 4, 4, 0, 0, 1, 1, 0, 0,
	9, 36, 1, 0, 1, 43, 0, 1, 5,
	12, 36, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
	13, 36, 6, 3, 1, 2, 3, 0, 0, 0, 0, 0, 0,
	9, 36, 3, 2, 1, 3, 0, 3, 0,
	9, 4, 5, 0, 0, 1, 2, 0, 0,
	9, 4, 5, 1, 1, 1, 2, 0, 0,
	7, 36, 1, 1, 1, 1, 0,
	11, 36, 2, 1, 2, 2, 16, 1, 128, 187, 0,
	9, 5, 1, 9, 200, 0, 4, 0, 0,
	7, 37, 1, 1, 1, 1, 0,
};

/* CDC-ECM configuration (usb=9), f_ecm.c's layout without its optional
 * notify endpoint: IAD (COMM/ECM class 2 subclass 10), control iface 0
 * (header bcdCDC 0x0110, union 0->1, ether functional: iMACAddress 7,
 * bmEthernetStatistics 0, wMaxSegmentSize 1514 (0x05ea), MC filters 0,
 * power filters 0), data iface 1 alt0 (no EP) / alt1 (bulk EP1IN/EP2OUT:
 * SS MPS 1024 + companions, HS MPS 512 -- f_ecm hs/ss descs). Lengths
 * computed: SS 95B, HS+other 81B. Strings: 6 = "ECM" (ctrl iInterface,
 * next free after 4 CDC Serial / 5 HID), 7 = device MAC (iMACAddress). */
static const uint8_t dwc3_ecm_config_desc[] = {
	9, 2, 95, 0, 2, 1, 0, 128, 50,
	8, 11, 0, 2, 2, 6, 0, 0,
	9, 4, 0, 0, 0, 2, 6, 0, 6,
	5, 36, 0, 16, 1,
	5, 36, 6, 0, 1,
	13, 36, 15, 7, 0, 0, 0, 0, 234, 5, 0, 0, 0,
	9, 4, 1, 0, 0, 10, 0, 0, 0,
	9, 4, 1, 1, 2, 10, 0, 0, 0,
	7, 5, 129, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
	7, 5, 2, 2, 0, 4, 0,
	7, 48, 0, 0, 0, 0, 0,
};
static const uint8_t dwc3_ecm_config_hs_desc[] = {
	9, 2, 81, 0, 2, 1, 0, 128, 50,
	8, 11, 0, 2, 2, 6, 0, 0,
	9, 4, 0, 0, 0, 2, 6, 0, 6,
	5, 36, 0, 16, 1,
	5, 36, 6, 0, 1,
	13, 36, 15, 7, 0, 0, 0, 0, 234, 5, 0, 0, 0,
	9, 4, 1, 0, 0, 10, 0, 0, 0,
	9, 4, 1, 1, 2, 10, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
};
static const uint8_t dwc3_ecm_other_desc[] = {
	9, 7, 81, 0, 2, 1, 0, 128, 50,
	8, 11, 0, 2, 2, 6, 0, 0,
	9, 4, 0, 0, 0, 2, 6, 0, 6,
	5, 36, 0, 16, 1,
	5, 36, 6, 0, 1,
	13, 36, 15, 7, 0, 0, 0, 0, 234, 5, 0, 0, 0,
	9, 4, 1, 0, 0, 10, 0, 0, 0,
	9, 4, 1, 1, 2, 10, 0, 0, 0,
	7, 5, 129, 2, 0, 2, 0,
	7, 5, 2, 2, 0, 2, 0,
};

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
 * SCSI subset: TEST UNIT READY, INQUIRY, REQUEST SENSE, READ CAPACITY(10)/(16),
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

static void
msc_put64be(uint8_t *p, uint64_t v)
{
	p[0] = (uint8_t)(v >> 56);
	p[1] = (uint8_t)(v >> 48);
	p[2] = (uint8_t)(v >> 40);
	p[3] = (uint8_t)(v >> 32);
	p[4] = (uint8_t)(v >> 24);
	p[5] = (uint8_t)(v >> 16);
	p[6] = (uint8_t)(v >> 8);
	p[7] = (uint8_t)v;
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

	if (g_msc_xfer == 0) {	/* host asked for no data: CSW only */
		msc_send_csw();
		return;
	}
	if (g_msc_xfer < n) {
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


/* next WRITE(10) block expected on EP2OUT through the bounce buffer, or
 * the CSW when no blocks are left to receive (the msc_read_next mirror,
 * direction reversed; the per-sector loop below is what lands it) */
static void
msc_write_next(void)
{
	uint32_t chunk;

	if (g_msc_left == 0 || g_msc_done >= g_msc_xfer) {
		msc_send_csw();
		return;
	}
	chunk = 512;
	if (g_msc_xfer - g_msc_done < chunk) {
		chunk = g_msc_xfer - g_msc_done;
	}
	g_msc_chunk = chunk;
	g_msc_state = MSC_WRITE_OUT;
	if (!msc_start(4, MSC_TRB_OUT, g_msc_data_phys, chunk)) {
		say("usb: msc: the data TRB did not start\n");
		g_msc_status = 1;
		msc_send_csw();
	}
}

/* one more discard chunk of an OUT phase being swallowed (512 at a time,
 * so a mid-WRITE failure can drain what is left of a long transfer) */
static void
msc_discard_next(void)
{
	uint32_t chunk = 512;

	if (g_msc_xfer - g_msc_done < chunk) {
		chunk = g_msc_xfer - g_msc_done;
	}
	g_msc_chunk = chunk;
	g_msc_state = MSC_DATA_OUT;
	if (!msc_start(4, MSC_TRB_OUT, g_msc_data_phys, chunk)) {
		say("usb: msc: the discard TRB did not start\n");
		msc_send_csw();
	}
}

/* an OUT data phase nobody wants (unknown opcode): swallowed, then the CSW */
static void
msc_discard_out(void)
{
	/* chunked swallow: xfer is a raw host-declared length and the
	 * bounce holds one 512B block -- a single full-length TRB would
	 * DMA past the page. DATA_OUT completion re-arms to the CSW. */
	msc_discard_next();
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
		} else {
			g_ep_halted[3] = true;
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
		if ((g_msc_cbw[12] & 0x80) == 0) {	/* INQUIRY/SENSE/CAPACITY are IN-only */
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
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
		if ((g_msc_cbw[12] & 0x80) == 0) {	/* INQUIRY/SENSE/CAPACITY are IN-only */
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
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
		if ((g_msc_cbw[12] & 0x80) == 0) {	/* INQUIRY/SENSE/CAPACITY are IN-only */
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		if (dwc3_msc_capacity(&blocks, &bsize) != 0) {
			g_msc_status = 1;             /* never fake a capacity */
			g_sense_key = 0x02;
			g_sense_asc = 0x3a;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		/* fsg saturates at 0xffffffff when num_sectors >= 2^32 (do_read_capacity
		 * :1156-1159); blocks here is u32 by construction (sd_state.sectors),
		 * so the saturated case is unreachable until that count widens. */
		msc_put32be(g_msc_data, blocks - 1);   /* last LBA */
		msc_put32be(g_msc_data + 4, bsize);    /* block length */
		msc_queue_resp(8);
		break;
	case 0x9e:                            /* READ CAPACITY(16) (do_read_capacity_16 :1165) */
		if ((g_msc_cbw[12] & 0x80) == 0) {	/* INQUIRY/SENSE/CAPACITY are IN-only */
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		if (g_msc_cbw[14] < 16 || (cdb[1] & 0x1f) != 0x10 || cdb[14] > 1 ||
			(cdb[14] == 0 && (cdb[2] | cdb[3] | cdb[4] | cdb[5] |
				cdb[6] | cdb[7] | cdb[8] | cdb[9]) != 0)) {
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		if (dwc3_msc_capacity(&blocks, &bsize) != 0) {
			g_msc_status = 1;             /* never fake a capacity */
			g_sense_key = 0x02;
			g_sense_asc = 0x3a;
			g_sense_ascq = 0x00;
			msc_send_csw();
			break;
		}
		/* ponytail: (uint64_t)blocks - 1 is exact for every count this stack
		 * can name (u32 sectors, CMD17 32-bit argument); a true >2 TiB LUN
		 * needs the u64 count at the CSD decode + READ/WRITE(16) with it. */
		memset(g_msc_data, 0, 32);
		msc_put64be(g_msc_data, (uint64_t)blocks - 1);
		msc_put32be(g_msc_data + 8, bsize);
		msc_queue_resp(32);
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
	case 0x2a:                            /* WRITE(10): LBA at cdb[2..5], blocks at cdb[7..8] */
		g_msc_lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
		    ((uint32_t)cdb[4] << 8) | cdb[5];
		g_msc_left = ((uint32_t)cdb[7] << 8) | cdb[8];
		if (g_msc_cbw[12] & 0x80) {         /* flags bit 7: CBW claims IN, WRITE(10) is OUT */
			say("usb: msc: WRITE(10) with IN direction flag: CSW fail\n");
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x24;
			g_sense_ascq = 0x00;
			msc_send_csw();
		} else if (g_msc_xfer == 0 || g_msc_left == 0) {
			say("usb: msc: WRITE(10) zero blocks/length (blocks %u len %u)\n",
			    g_msc_left, g_msc_xfer);
			msc_send_csw();
		} else if ((uint64_t)g_msc_lba + g_msc_left > hakios_sdhci_sector_count()) {
			/* fsg checks the same bound per buffer (f_mass_storage.c:815-824,
			 * SS_LOGICAL_BLOCK_ADDRESS_OUT_OF_RANGE): never write past the
			 * identified card -- swallow the OUT phase, CSW fail */
			say("usb: msc: WRITE(10) lba %u blocks %u past card end (%u sectors): refused\n",
			    g_msc_lba, g_msc_left, hakios_sdhci_sector_count());
			g_msc_status = 1;
			g_sense_key = 0x05;
			g_sense_asc = 0x21;
			g_sense_ascq = 0x00;
			msc_discard_out();
		} else {
			if (g_msc_xfer != (uint64_t)g_msc_left * 512) {
				say("usb: msc: WRITE(10) length mismatch (len %u, blocks %u): "
				    "only complete received sectors are written\n",
				    g_msc_xfer, g_msc_left);
			}
			msc_write_next();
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
	if (g_msc_state == MSC_WRITE_OUT) {
		if (g_msc_chunk != 512) {         /* host sent less than a sector: never pad it */
			say("usb: msc: WRITE short block %u bytes at lba %u: not written\n",
			    g_msc_chunk, g_msc_lba);
			g_msc_done += g_msc_chunk;
			g_msc_status = 1;
			g_sense_key = 0x03;
			g_sense_asc = 0x0c;
			g_sense_ascq = 0x00;
			msc_send_csw();
			return;
		}
		if (hakios_sdhci_write_sectors(g_msc_lba, 1, g_msc_data) != 0) {
			say("usb: msc: WRITE block %u could not be written\n", g_msc_lba);
			g_msc_status = 1;
			g_sense_key = 0x03;           /* medium error / write error (fsg SS_WRITE_ERROR) */
			g_sense_asc = 0x0c;
			g_sense_ascq = 0x00;
			g_msc_done += g_msc_chunk;
			if (g_msc_done < g_msc_xfer) {
				msc_discard_next();     /* swallow the rest, CSW fail after */
			} else {
				msc_send_csw();
			}
			return;
		}
		g_msc_done += g_msc_chunk;
		g_msc_lba++;
		g_msc_left--;
		msc_write_next();
		return;
	}
	if (g_msc_state == MSC_DATA_OUT) {
		g_msc_done += g_msc_chunk;
		if (g_msc_done < g_msc_xfer) {
			msc_discard_next();
		} else {
			msc_send_csw();
		}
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
	memset(g_ep_halted, 0, sizeof(g_ep_halted));
	g_remote_wakeup = false;
	g_msc_ignore = false;
	g_msc_state = MSC_OFF;
	if (!dep_cmd(3, DWC3_DEPCMD_CLEARSTALL, 0, 0, 0)) {
		say("usb: msc: EP1IN stall did not clear\n");
	}
}

/* device-initiated resume (__dwc3_gadget_wakeup gadget.c:2421-2472):
 * refused unless suspended, the DEVICE_REMOTE_WAKEUP feature is set, and
 * DSTS says a wakeable link state (RESET/RX_DET/U3/U2/U1/RESUME --
 * gadget.c:2438-2448). Waits out DCNRD (gadget.c:98-109), then the
 * two-write ULSTCHNGREQ (clear field, then RECOVERY, gadget.c:111-119).
 * No DEVTEN fiddling: gadget_start already enables ULSTCNGEN (bit 3) and
 * the suspend/wakeup event bits, so the U0/WAKEUP event that lands the
 * resume is already delivered. One token per attempt; repeat calls
 * while a request is pending are silent. */
static void
dwc3_remote_wakeup(void)
{
	uint32_t link = (rd(g_dwc3 + DWC3_DSTS) >> 18) & 0xf;   /* DWC3_DSTS_USBLNKST */
	uint32_t dctl;
	unsigned w;

	if (g_wakeup_pending) {
		return;
	}
	if (!g_suspended) {
		say("usb: gadget: remote wakeup refused: not suspended\n");
		return;
	}
	if (!g_remote_wakeup) {
		say("usb: gadget: remote wakeup refused: DEVICE_REMOTE_WAKEUP not set\n");
		return;
	}
	switch (link) {
	case 0x0e:                            /* RESET */
	case 0x05:                            /* RX_DET (HS early suspend) */
	case 0x03:                            /* U3 (HS suspend) */
	case 0x02:                            /* U2 (HS sleep/L1) */
	case 0x01:                            /* U1 */
	case 0x0f:                            /* RESUME */
		break;
	default:
		say("usb: gadget: remote wakeup refused: link state %#x not wakeable\n", link);
		return;
	}
	for (w = 0; w <= 10000; w += 100) {
		if (!(rd(g_dwc3 + DWC3_DSTS) & (1u << 29))) {   /* DCNRD clear */
			break;
		}
		delay(100);
	}
	if (w > 10000) {
		say("usb: gadget: remote wakeup refused: DCNRD never cleared\n");
		return;
	}
	dctl = rd(g_dwc3 + DWC3_DCTL) & ~(0xfu << 5);          /* ULSTCHNGREQ lift */
	wr(g_dwc3 + DWC3_DCTL, dctl);
	wr(g_dwc3 + DWC3_DCTL, dctl | (0x08u << 5));           /* RECOVERY */
	g_wakeup_pending = true;
	say("usb: gadget: remote wakeup requested (link %#x -> RECOVERY)\n", link);
}

/*
 * CDC-ACM data plane (usb=3): EP1IN bulk carries /dev/dwc3-acm writes to
 * the host, EP2OUT bulk carries host bytes to reads, EP3IN interrupt
 * carries SerialState notifications (f_acm.c acm_cdc_notify: bmRequestType
 * IN|CLASS|INTERFACE, bNotification SERIAL_STATE 0x20, wLength 8, data a
 * le16 bitmap, DCD|DSR while DTR is asserted). Consumer ceiling: the tree
 * has a devfs char idiom (board/hid.c: cdevsw + devfs_make_node), so this
 * is wired for real, minimally: two 2048-byte static rings under one lock,
 * write() appends TX, the poll thread pumps TX chunks (<=512, the bounce
 * block) to EP1IN, read() blocks on the RX ring like hid_read.
 *   ponytail: one TRB per endpoint (TX chunk 512 follow-on: queue depth);
 *   rings drop nothing silently -- RX push truncates with a say, TX write
 *   returns ENOSPC when full.
 */

static uint32_t
acm_ring_put(uint8_t *ring, unsigned *head, unsigned *tail, const uint8_t *src, uint32_t n)
{
	uint32_t i, free;

	free = ACM_RING - (*head - *tail) - 1;
	if (n > free) {
		n = free;
	}
	for (i = 0; i < n; i++) {
		ring[(*head + i) % ACM_RING] = src[i];
	}
	*head += n;
	return n;
}

static uint32_t
acm_ring_get(uint8_t *ring, unsigned *head, unsigned *tail, uint8_t *dst, uint32_t n)
{
	uint32_t i;

	if (n > *head - *tail) {
		n = *head - *tail;
	}
	for (i = 0; i < n; i++) {
		dst[i] = ring[(*tail + i) % ACM_RING];
	}
	*tail += n;
	return n;
}

/*
 * Kernel-console mirror (acm_console=1, usb=3): copy newly logged bytes
 * from the loader log ring (loader_log_drain, under the log's own lock)
 * into the TX ring, from the poll thread. Never blocks the logger: the
 * drain only reads, and a full TX ring drops with a counter -- the mirror
 * is lossy by design, the loader log keeps the whole stream.
 */
static void
acm_console_drain(void)
{
	uint32_t dropped_before = g_acm_console_dropped;

	if ((g_usb_mode != 3 && g_usb_mode != 5 && g_usb_mode != 7) || !g_acm_console) {
		return;
	}
	for (int i = 0; i < 8; i++) {
		uint32_t n = loader_log_drain((char *)g_acm_scratch, 512);
		uint32_t put;

		if (n == 0) {
			break;
		}
		lck_mtx_lock(&acm_lock);
		put = acm_ring_put(g_acm_tx_ring, &g_acm_tx_head, &g_acm_tx_tail, g_acm_scratch, n);
		lck_mtx_unlock(&acm_lock);
		g_acm_console_dropped += n - put;
	}
	if (g_acm_console_dropped != dropped_before) {
		say("usb: acm: console mirror dropped %u bytes total (TX ring full)\n",
		    g_acm_console_dropped);
	}
}

/* pump queued TX bytes to EP1IN when it is idle (called from the poll loop) */
static void
acm_tx_pump(void)
{
	uint32_t n;

	if (!g_acm_on) {
		return;
	}
	if (g_suspended) {
		/* link asleep: queued device TX is the one legitimate wake
		 * source from this side (console output nobody can see yet);
		 * host-to-device data can never wake -- wrong direction */
		bool pending;

		lck_mtx_lock(&acm_lock);
		pending = g_acm_tx_head != g_acm_tx_tail;
		lck_mtx_unlock(&acm_lock);
		if (pending && g_remote_wakeup && !g_wakeup_pending) {
			dwc3_remote_wakeup();
		}
		return;
	}
	if (g_acm_tx_busy) {
		return;
	}
	lck_mtx_lock(&acm_lock);
	/* peek without advancing tail: acm_ring_get advances at copy
	 * time, so a failed start below would lose the chunk. Advance
	 * only once the TRB is in (TX tail moves nowhere else). */
	n = g_acm_tx_head - g_acm_tx_tail;
	if (n > 512) {
		n = 512;
	}
	for (uint32_t i = 0; i < n; i++) {
		g_acm_tx_buf[i] = g_acm_tx_ring[(g_acm_tx_tail + i) % ACM_RING];
	}
	lck_mtx_unlock(&acm_lock);
	if (n == 0) {
		return;
	}
	g_acm_tx_busy = true;
	if (!msc_start(g_dep_acm_in, g_slot_acm_tx, g_acm_tx_phys, n)) {
		say("usb: acm: the TX TRB did not start\n");
		g_acm_tx_busy = false;
		return;
	}
	lck_mtx_lock(&acm_lock);
	g_acm_tx_tail += n;
	lck_mtx_unlock(&acm_lock);
}

/* EP1IN complete: token, then pump any queued remainder */
static void
acm_ep_in_event(void)
{
	if (!g_acm_on) {
		return;          /* stale completion after unconfigure: drop (D4) */
	}
	say("usb: acm: tx complete\n");
	g_acm_tx_busy = false;
	acm_tx_pump();
}

/* EP2OUT complete: hex token (first 16 bytes), queue for read(), re-arm */
static void
acm_ep_out_event(void)
{
	uint32_t actual = 512 - (g_trbs[g_slot_acm_rx].size & 0x00ffffff);
	uint32_t put;

	if (!g_acm_on) {
		return;          /* stale completion after unconfigure: drop, do not rearm */
	}

	say("usb: acm: rx %u bytes: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
	    actual, g_acm_rx[0], g_acm_rx[1], g_acm_rx[2], g_acm_rx[3], g_acm_rx[4], g_acm_rx[5],
	    g_acm_rx[6], g_acm_rx[7], g_acm_rx[8], g_acm_rx[9], g_acm_rx[10], g_acm_rx[11],
	    g_acm_rx[12], g_acm_rx[13], g_acm_rx[14], g_acm_rx[15]);
	lck_mtx_lock(&acm_lock);
	put = acm_ring_put(g_acm_rx_ring, &g_acm_rx_head, &g_acm_rx_tail, g_acm_rx, actual);
	lck_mtx_unlock(&acm_lock);
	if (put < actual) {
		say("usb: acm: rx ring full, %u bytes dropped\n", actual - put);
	}
	wakeup(&g_acm_rx_chan);
	if (!msc_start(g_dep_acm_out, g_slot_acm_rx, g_acm_rx_phys, 512)) {
		say("usb: acm: the RX TRB did not rearm\n");
	}
}

/* SerialState notification on EP3IN (dep 7): DCD|DSR while DTR asserted */
static void
acm_send_notify(void)
{
	uint16_t bitmap = (g_acm_line_state & 1) ? 0x03 : 0x00;

	if (g_acm_notify_busy) {
		g_acm_notify_pending = true;   /* re-sent on completion (latest state wins) */
		return;
	}
	g_acm_notify_buf[0] = 0xa1;
	g_acm_notify_buf[1] = 0x20;
	g_acm_notify_buf[2] = 0;
	g_acm_notify_buf[3] = 0;
	g_acm_notify_buf[4] = 0;
	g_acm_notify_buf[5] = 0;
	g_acm_notify_buf[6] = 8;
	g_acm_notify_buf[7] = 0;
	g_acm_notify_buf[8] = (uint8_t)bitmap;
	g_acm_notify_buf[9] = (uint8_t)(bitmap >> 8);
	g_acm_notify_busy = true;
	if (!msc_start(g_dep_acm_notify, g_slot_acm_notify, g_acm_notify_phys, 10)) {
		say("usb: acm: the notify TRB did not start\n");
		g_acm_notify_busy = false;
	}
}

/* /dev/dwc3-acm: write() feeds EP1IN, read() drains EP2OUT (hid.c idiom) */
static int
acm_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
acm_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
acm_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0, moved = 0;

	lck_mtx_lock(&acm_lock);
	while (g_acm_rx_head == g_acm_rx_tail) {
		if (!g_acm_on) {
			lck_mtx_unlock(&acm_lock);
			return ENXIO;   /* unconfigured under us: bulk_disable woke us */
		}
		error = msleep(&g_acm_rx_chan, &acm_lock, PZERO | PCATCH, "dwc3-acm", NULL);
		if (error) {
			lck_mtx_unlock(&acm_lock);
			return error;
		}
	}
	while (g_acm_rx_head != g_acm_rx_tail && uio_resid(uio) > 0) {
		uint32_t seg = g_acm_rx_head - g_acm_rx_tail;

		if (seg > ACM_RING - (g_acm_rx_tail % ACM_RING)) {
			seg = ACM_RING - (g_acm_rx_tail % ACM_RING);
		}
		if ((long)uio_resid(uio) < (long)seg) {
			seg = (uint32_t)uio_resid(uio);
		}
		error = uiomove((caddr_t)&g_acm_rx_ring[g_acm_rx_tail % ACM_RING], (int)seg, uio);
		if (error) {
			break;
		}
		g_acm_rx_tail += seg;
		moved += (int)seg;
	}
	lck_mtx_unlock(&acm_lock);
	return moved ? 0 : error;
}

static int
acm_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0, moved = 0;

	lck_mtx_lock(&acm_lock);
	while (uio_resid(uio) > 0) {
		uint32_t free = ACM_RING - (g_acm_tx_head - g_acm_tx_tail) - 1;
		uint32_t seg;

		if (free == 0) {
			if (moved == 0) {
				error = ENOSPC;
			}
			break;
		}
		seg = ACM_RING - (g_acm_tx_head % ACM_RING);
		if (seg > free) {
			seg = free;
		}
		if ((long)uio_resid(uio) < (long)seg) {
			seg = (uint32_t)uio_resid(uio);
		}
		error = uiomove((caddr_t)&g_acm_tx_ring[g_acm_tx_head % ACM_RING], (int)seg, uio);
		if (error) {
			break;
		}
		g_acm_tx_head += seg;
		moved += (int)seg;
	}
	lck_mtx_unlock(&acm_lock);
	return moved ? 0 : error;
}

static const struct cdevsw acm_cdevsw = {
	.d_open = acm_open, .d_close = acm_close, .d_read = acm_read, .d_write = acm_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
acm_devfs_init(void)
{
	int major = cdevsw_add(-1, &acm_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, 501, 501, 0600, "dwc3-acm") == NULL) {
		say("usb: acm: cannot create /dev/dwc3-acm\n");
	}
}

/*
 * CDC endpoints on (dwc3_gadget_set_ep_config idiom, as dwc3_bulk_enable):
 * dep 3 EP1IN bulk, dep 4 EP2OUT bulk (MPS by DSTS readback), dep 7 EP3IN
 * interrupt (type 3, MPS 10, FIFO_NUMBER 3). One transfer resource each,
 * DALEPENA bits 3/4/7, then the first RX TRB armed on EP2OUT.
 */
static void
dwc3_acm_enable(void)
{
	uint32_t mps = dwc3_speed() >= 4 ? 1024 : 512;

	if (!dep_cmd(g_dep_acm_in, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3) | ((g_dep_acm_in >> 1) << 17),
	    (1u << 9) | (1u << 10) | (g_dep_acm_in << 25), 0) ||
	    !dep_cmd(g_dep_acm_in, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    !dep_cmd(g_dep_acm_out, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3),
	    (1u << 9) | (1u << 10) | (g_dep_acm_out << 25), 0) ||
	    !dep_cmd(g_dep_acm_out, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    !dep_cmd(g_dep_acm_notify, DWC3_DEPCMD_SETEPCONFIG, (3u << 1) | (10u << 3) | ((g_dep_acm_notify >> 1) << 17),
	    (1u << 9) | (1u << 10) | (g_dep_acm_notify << 25), 0) ||
	    !dep_cmd(g_dep_acm_notify, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: acm: the endpoints did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) |
		(1u << g_dep_acm_in) | (1u << g_dep_acm_out) | (1u << g_dep_acm_notify));
	g_acm_on = true;
	g_acm_tx_busy = false;
	g_acm_notify_busy = false;
	g_acm_notify_pending = false;
	if (g_usb_mode == 5 || g_usb_mode == 7) {
		say("usb: acm: bulk dep %u/%u + notify dep %u enabled (MPS %u, %s); writes via /dev/dwc3-acm\n",
			g_dep_acm_in, g_dep_acm_out, g_dep_acm_notify, mps, dwc3_speed() >= 4 ? "super-speed" : "high/full-speed");
	} else say("usb: acm: EP1IN/EP2OUT bulk + EP3IN notify enabled (MPS %u, %s); writes via /dev/dwc3-acm\n",
	    mps, dwc3_speed() >= 4 ? "super-speed" : "high/full-speed");
	if (!msc_start(g_dep_acm_out, g_slot_acm_rx, g_acm_rx_phys, 512)) {
		say("usb: acm: the RX TRB did not start\n");
	}
}

/* the bulk pair off: their DALEPENA bits (dep 3, 4 and ACM notify 7) cleared */
static void
dwc3_bulk_disable(void)
{
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) & ~(g_usb_mode == 7 ? 0x269cu : g_usb_mode == 5 ? 0x2698u : (g_usb_mode == 6 || g_usb_mode == 8) ? 0x9cu : 0x98u));
	g_msc_state = MSC_OFF;
	g_acm_on = false;
	wakeup(&g_acm_rx_chan);   /* blocked acm_read re-checks and exits ENXIO */
	g_acm_tx_busy = false;
	g_acm_notify_busy = false;
	g_acm_notify_pending = false;
	g_hid_on = false;
	g_hid_tx_busy = false;
	g_hid_pending = false;
	if (g_mode_audio) {
		uac_stop_chain();   /* D3: END_TRANSFER the iso chain before flags clear (alt0/suspend parity) */
	}
	if (g_usb_mode == 8) {
		uac_in_stop_chain();   /* D3: same for the capture chain */
	}
	g_uac_on = false;
	g_uac_alt = 0;
	g_uac_chain_busy = false;
	if (g_mode_ecm) {
		ecm_rx_stop();   /* D2a: END_TRANSFER the RX TRB before flags clear (alt0 parity) */
	}
	g_ecm_on = false;
	g_ecm_alt = 0;
	g_ecm_rx_armed = false;
	g_ecm_tx_busy = false;
	g_ecm_tx_pending = false;
	if (g_mode_ecm) {
		hakios_net_link_state_unit(ECM_NET_UNIT, false);
	}
	g_uac_in_on = false;
	g_uac_in_alt = 0;
	g_uac_in_chain_busy = false;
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


/*
 * HID data plane (usb=4): one 8-byte boot report in flight at most.
 * /dev/hakios-hidg write() takes one report (the first 8 bytes, mainline
 * f_hidg_write clamps count to report_length and blocks until the
 * previous request completes -- f_hid.c:451-510); here the writer never
 * blocks: a busy slot drops the report with a token and bumps
 * g_hid_dropped (read back as the one-word state, the torch.c shape).
 * The poll thread arms the interrupt-IN TRB when a report is pending
 * and re-arms for the next on XferComplete (hidg's req/complete cycle,
 * f_hidg_req_complete). While suspended a pending report is a
 * legitimate remote-wakeup source, as with ACM TX.
 */
static void
hid_tx_pump(void)
{
	if (!g_hid_on) {
		return;
	}
	if (g_suspended) {
		bool pending;

		lck_mtx_lock(&hid_lock);
		pending = g_hid_pending;
		lck_mtx_unlock(&hid_lock);
		if (pending && g_remote_wakeup && !g_wakeup_pending) {
			dwc3_remote_wakeup();
		}
		return;
	}
	lck_mtx_lock(&hid_lock);
	if (g_hid_tx_busy || !g_hid_pending) {
		lck_mtx_unlock(&hid_lock);
		return;
	}
	memcpy(g_hid_buf, g_hid_pending_report, HID_REPORT_LEN);
	memcpy(g_hid_last_report, g_hid_pending_report, HID_REPORT_LEN);
	g_hid_pending = false;
	g_hid_tx_busy = true;
	lck_mtx_unlock(&hid_lock);
	if (!msc_start(g_dep_hid_in, g_slot_hid, g_hid_phys, HID_REPORT_LEN)) {
		say("usb: hid: the report TRB did not start\n");
		lck_mtx_lock(&hid_lock);
		g_hid_tx_busy = false;
		memcpy(g_hid_pending_report, g_hid_last_report, HID_REPORT_LEN);
		g_hid_pending = true;
		lck_mtx_unlock(&hid_lock);
	}
}

/* EP1IN interrupt complete: the report went out, pump any next one */
static void
hid_ep_in_event(void)
{
	if (!g_hid_on) {
		return;          /* stale completion after unconfigure: drop */
	}
	g_hid_tx_busy = false;
	say("usb: hid: report sent: modifier %#x, key %#x\n",
	    g_hid_last_report[0], g_hid_last_report[2]);
	hid_tx_pump();
}

static int
hid_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
hid_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

/* one-word state (torch_read's shape): the dropped-report count */
static int
hid_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t value, n;

	lck_mtx_lock(&hid_lock);
	value = g_hid_dropped;
	lck_mtx_unlock(&hid_lock);
	if (uio_offset(uio) != 0) {
		return 0;               /* the word once a read: then EOF */
	}
	n = (uint32_t)uio_resid(uio);
	if (n > sizeof(value)) {
		n = sizeof(value);
	}
	return uiomove((caddr_t)&value, (int)n, uio);
}

static int
hid_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint8_t report[HID_REPORT_LEN];
	uint8_t discard[8];
	uint32_t stored = 0;
	int error = 0;

	memset(report, 0, sizeof(report));
	lck_mtx_lock(&hid_lock);
	if (!g_hid_on) {
		lck_mtx_unlock(&hid_lock);
		return ENXIO;           /* not configured: no endpoint to take it */
	}
	lck_mtx_unlock(&hid_lock);
	while (uio_resid(uio) > 0 && stored < HID_REPORT_LEN) {
		uint32_t seg = (uint32_t)uio_resid(uio);

		if (seg > HID_REPORT_LEN - stored) {
			seg = HID_REPORT_LEN - stored;
		}
		error = uiomove((caddr_t)&report[stored], (int)seg, uio);
		if (error) {
			break;
		}
		stored += seg;
	}
	while (!error && uio_resid(uio) > 0) {   /* past the first report: consumed, unused */
		uint32_t seg = (uint32_t)uio_resid(uio);

		if (seg > sizeof(discard)) {
			seg = sizeof(discard);
		}
		error = uiomove((caddr_t)discard, (int)seg, uio);
	}
	if (error) {
		return error;
	}
	lck_mtx_lock(&hid_lock);
	if (g_hid_pending || g_hid_tx_busy) {
		g_hid_dropped++;
		say("usb: hid: report dropped, endpoint busy (%u dropped total)\n",
		    g_hid_dropped);
	} else {
		memcpy(g_hid_pending_report, report, HID_REPORT_LEN);
		g_hid_pending = true;
	}
	lck_mtx_unlock(&hid_lock);
	return 0;
}

static const struct cdevsw hidg_cdevsw = {
	.d_open = hid_open, .d_close = hid_close, .d_read = hid_read, .d_write = hid_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
hid_devfs_init(void)
{
	int major = cdevsw_add(-1, &hidg_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, 501, 501, 0600, "hakios-hidg") == NULL) {
		say("usb: hid: cannot create /dev/hakios-hidg\n");
	}
}

/*
 * The interrupt-IN endpoint on (f_hid's single IN endpoint, allocated to
 * dep 3): type interrupt (3 << 1), MPS 8, FIFO_NUMBER 1 -- the ACM
 * notify endpoint's SETEPCONFIG shape with the report length as MPS.
 * No TRB is armed here: hid_tx_pump arms one only when a report is
 * pending (an idle interrupt TRB would re-send a stale report).
 */
static void
dwc3_hid_enable(void)
{
	if (!dep_cmd(g_dep_hid_in, DWC3_DEPCMD_SETEPCONFIG, (3u << 1) | (HID_REPORT_LEN << 3) | ((g_dep_hid_in >> 1) << 17),
	    (1u << 9) | (1u << 10) | (g_dep_hid_in << 25), 0) ||
	    !dep_cmd(g_dep_hid_in, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: hid: the interrupt endpoint did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) | (1u << g_dep_hid_in));
	g_hid_on = true;
	g_hid_tx_busy = false;
	g_hid_pending = false;
	g_hid_protocol = 1;
	g_hid_idle = 1;
	say("usb: hid: EP1IN interrupt enabled (MPS %u, interval 4); reports via /dev/hakios-hidg\n",
	    HID_REPORT_LEN);
}

/* composite (usb=5): all three enables; each ORs its own DALEPENA bits;
 * MSC/ACM arm their first TRB (CBW listen, RX), HID arms on first report */
static void
dwc3_comp_enable(void)
{
	dwc3_bulk_enable();
	dwc3_acm_enable();
	dwc3_hid_enable();
	say("usb: comp: MSC + ACM + HID enabled (deps 3/4, %u/%u/%u, %u)\n",
		g_dep_acm_in, g_dep_acm_out, g_dep_acm_notify, g_dep_hid_in);
}

/*
 * UAC1 OUT data plane (usb=6): alt1 queues a chain of UAC_ISO_TRBS iso TRBs
 * (contiguous slots 6..9; first ISOCHRONOUS_FIRST, rest ISOCHRONOUS,
 * CHN on all but last, IOC|ISP_IMI on last -- dwc3_prepare_one_trb,
 * gadget.c:1346,1384,1421-1425; CSP on OUT, gadget.c:1403-1405). One
 * STARTTRANSFER carries DEPCMD_PARAM(frame) in the command word for iso
 * (gadget.c:1740; frame aligned via DWC3_ALIGN_FRAME shape, gadget.c:30,
 * interval 1<<(4-1)=8 microframes per gadget.c:658, SOFN from DSTS
 * core.h:529-530). On XferComplete every slot's payload is copied to the
 * ring (actual from remaining size, the ACM RX idiom); a slot whose TRB
 * status is MISSED_ISOC (core.h:860) is counted and skipped. The whole
 * chain is then requeued -- ponytail: requeue latency is bounded by the
 * 2 ms poll thread, so gaps between 4 ms chains can drop a packet;
 * per-TRB UPDATE_TRANSFER replenishment (gadget.c:1743) is the upgrade.
 * Overrun drops tail bytes with a counter, never blocks the poll thread.
 */
static uint32_t
uac_ring_put(const uint8_t *src, uint32_t n)
{
	uint32_t i, free = UAC_RING - (g_uac_head - g_uac_tail) - 1;

	if (n > free) {
		n = free;
	}
	for (i = 0; i < n; i++) {
		g_uac_ring[(g_uac_head + i) % UAC_RING] = src[i];
	}
	g_uac_head += n;
	return n;
}

static void
uac_start_chain(void)
{
	uint32_t soffn, frame;

	if (!g_uac_on || g_uac_alt != 1 || g_suspended || g_uac_chain_busy) {
		return;
	}
	soffn = (rd(g_dwc3 + DWC3_DSTS) >> 3) & 0x3fffu;   /* DSTS_SOFFN (core.h:530) */
	frame = (soffn + 16) & ~7u;                         /* align +2 intervals (gadget.c:30,658) */
	for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
		struct dwc3_trb *trb = &g_trbs[g_uac_slot_base + i];

		trb->bpl = (uint32_t)g_uac_bufs_phys[i];
		trb->bph = (uint32_t)(g_uac_bufs_phys[i] >> 32);
		trb->size = UAC_EP_MPS;
		trb->ctrl = (i == 0 ? DWC3_TRB_ISOC_FIRST : DWC3_TRB_ISOC) | (1u << 3) | (1u << 0);
		if (i + 1 < UAC_ISO_TRBS) {
			trb->ctrl |= 1u << 2;        /* CHN */
		} else {
			trb->ctrl |= (1u << 10) | (1u << 11);   /* ISP_IMI | IOC on last (gadget.c:1421-1425) */
		}
	}
	g_uac_chain_busy = true;
	if (!dep_cmd(UAC_DEP, DWC3_DEPCMD_STARTTRANSFER | DWC3_DEPCMD_PARAM(frame),
			(uint32_t)((g_trbs_phys + g_uac_slot_base * 16) >> 32),
			(uint32_t)(g_trbs_phys + g_uac_slot_base * 16), 0)) {
		say("usb: uac: the iso chain did not start (frame %#x)\n", frame);
		g_uac_chain_busy = false;
	}
}

/* alt0 / suspend / clear-halt restart: END_TRANSFER with the resource index
 * in PARAM (gadget.c __dwc3_stop_active_transfer:1802, resource 1 here) */
static void
uac_stop_chain(void)
{
	if (!g_uac_chain_busy) {
		return;
	}
	g_uac_chain_busy = false;
	if (!dep_cmd(UAC_DEP, DWC3_DEPCMD_ENDTRANSFER | DWC3_DEPCMD_PARAM(1), 0, 0, 0)) {
		say("usb: uac: END_TRANSFER on the iso endpoint did not take\n");
	}
}

static void
uac_ep_event(void)
{
	uint32_t moved = 0;

	if (!g_uac_on || g_uac_alt != 1) {
		return;          /* stale completion after alt0/disconnect: no ring write (D4) */
	}

	for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
		struct dwc3_trb *trb = &g_trbs[g_uac_slot_base + i];
		uint32_t sts = (trb->size >> 28) & 0xf;
		uint32_t rem = trb->size & 0x00ffffff;
		uint32_t actual, put;

		if (sts == DWC3_TRBSTS_MISSED_ISOC) {
			g_uac_missed++;
			continue;
		}
		if (rem > UAC_EP_MPS) {
			say("usb: uac: slot %u size %#x out of range\n", i, rem);
			continue;
		}
		actual = UAC_EP_MPS - rem;
		lck_mtx_lock(&uac_lock);
		put = uac_ring_put(g_uac_bufs[i], actual);
		lck_mtx_unlock(&uac_lock);
		g_uac_dropped += actual - put;
		moved += put;
	}
	g_uac_chain_busy = false;
	if (moved > 0 || g_uac_missed > 0) {
		say("usb: uac: iso chain done: %u bytes to ring, %u missed, %u dropped total\n",
			moved, g_uac_missed, g_uac_dropped);
	}
	wakeup(&g_uac_rx_chan);
	uac_start_chain();
}

/* /dev/hakios-usbaudio: read() streams s16le PCM off the ring (acm_read's
 * blocking shape); write() discards and says the state -- a playback
 * sink has no device-side writer, so the state rides the token. */
static int
uac_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
uac_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
uac_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0, moved = 0;

	lck_mtx_lock(&uac_lock);
	while (g_uac_head == g_uac_tail) {
		if (!g_uac_on) {
			lck_mtx_unlock(&uac_lock);
			return ENXIO;
		}
		error = msleep(&g_uac_rx_chan, &uac_lock, PZERO | PCATCH, "dwc3-usbaudio", NULL);
		if (error) {
			lck_mtx_unlock(&uac_lock);
			return error;
		}
	}
	while (g_uac_head != g_uac_tail && uio_resid(uio) > 0) {
		uint32_t seg = g_uac_head - g_uac_tail;

		if (seg > UAC_RING - (g_uac_tail % UAC_RING)) {
			seg = UAC_RING - (g_uac_tail % UAC_RING);
		}
		if ((long)uio_resid(uio) < (long)seg) {
			seg = (uint32_t)uio_resid(uio);
		}
		error = uiomove((caddr_t)&g_uac_ring[g_uac_tail % UAC_RING], (int)seg, uio);
		if (error) {
			break;
		}
		g_uac_tail += seg;
		moved += (int)seg;
	}
	lck_mtx_unlock(&uac_lock);
	return moved ? 0 : error;
}

static int
uac_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint8_t discard[8];
	int error = 0;
	uint32_t buffered, rate;

	while (!error && uio_resid(uio) > 0) {
		uint32_t seg = (uint32_t)uio_resid(uio);

		if (seg > sizeof(discard)) {
			seg = sizeof(discard);
		}
		error = uiomove((caddr_t)discard, (int)seg, uio);
	}
	if (error) {
		return error;
	}
	lck_mtx_lock(&uac_lock);
	buffered = g_uac_head - g_uac_tail;
	rate = g_uac_rate;
	lck_mtx_unlock(&uac_lock);
	say("usb: uac: write state: rate %u, %u bytes buffered, %u dropped, %u missed\n",
		rate, buffered, g_uac_dropped, g_uac_missed);
	return 0;
}

static const struct cdevsw uac_cdevsw = {
	.d_open = uac_open, .d_close = uac_close, .d_read = uac_read, .d_write = uac_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
uac_devfs_init(void)
{
	int major = cdevsw_add(-1, &uac_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, 501, 501, 0600, "hakios-usbaudio") == NULL) {
		say("usb: uac: cannot create /dev/hakios-usbaudio\n");
	}
}

/* the iso OUT endpoint on (dwc3_gadget_set_ep_config for iso: type
 * ISOC(1)<<1, MPS 200, no FIFO_NUMBER (OUT), NOT_READY|IN_PROGRESS|
 * BINTERVAL_M1(3)<<16 for bInterval 4|EP_NUMBER -- gadget.c:596-660).
 * No TRB armed here: alt0 is the configured default; SET_INTERFACE alt1
 * starts the chain (f_uac1 f_audio_set_alt: alt -> start playback). */
static void
dwc3_uac_enable(void)
{
	if (!dep_cmd(UAC_DEP, DWC3_DEPCMD_SETEPCONFIG, (1u << 1) | (UAC_EP_MPS << 3),
			(1u << 9) | (1u << 10) | (3u << 16) | (UAC_DEP << 25), 0) ||
			!dep_cmd(UAC_DEP, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: uac: the iso endpoint did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) | (1u << UAC_DEP));
	g_uac_on = true;
	g_uac_alt = 0;
	g_uac_chain_busy = false;
	g_uac_rate = 48000;
	g_uac_volume = 0;
	g_uac_mute = 0;
	say("usb: uac: EP1OUT iso enabled (MPS %u, bInterval 4, adaptive); PCM via /dev/hakios-usbaudio\n",
		UAC_EP_MPS);
}

/*
 * UAC1 IN data plane (usb=8): alt1 on the IN AS interface queues a chain
 * of UAC_ISO_TRBS iso TRBs on the UAC page (see globals); each TRB is one
 * fixed 192-byte packet (no CSP: that bit is OUT-only, gadget.c:1403-1405;
 * CHN/IOC|ISP_IMI and frame alignment as the OUT chain). The mic path
 * pushes mono frames; the chain copies stereo-duplicated frames out of
 * the ring, silence when the ring runs dry (underrun counted -- an async
 * host takes pacing from packet sizes, silence keeps the rate honest).
 *   ponytail: whole-chain requeue on the 2 ms poll thread, OUT's ceiling.
 */
void
hakios_uac_in_feed(const int16_t *mono, uint32_t frames)
{
	uint32_t i;

	if (!g_uac_in_on || g_uac_in_alt != 1 || mono == NULL) {
		return;
	}
	lck_mtx_lock(&uac_lock);
	for (i = 0; i < frames; i++) {
		uint32_t freeb = UAC_IN_RING - (g_uac_in_head - g_uac_in_tail) - 1;
		int16_t s = mono[i];

		if (freeb < 4) {
			g_uac_in_dropped += frames - i;
			break;
		}
		g_uac_in_ring[g_uac_in_head % UAC_IN_RING] = (uint8_t)s;
		g_uac_in_ring[(g_uac_in_head + 1) % UAC_IN_RING] = (uint8_t)(s >> 8);
		g_uac_in_ring[(g_uac_in_head + 2) % UAC_IN_RING] = (uint8_t)s;
		g_uac_in_ring[(g_uac_in_head + 3) % UAC_IN_RING] = (uint8_t)(s >> 8);
		g_uac_in_head += 4;
	}
	lck_mtx_unlock(&uac_lock);
}

static void
uac_in_start_chain(void)
{
	uint32_t soffn, frame;

	if (!g_uac_in_on || g_uac_in_alt != 1 || g_suspended || g_uac_in_chain_busy) {
		return;
	}
	soffn = (rd(g_dwc3 + DWC3_DSTS) >> 3) & 0x3fffu;
	frame = (soffn + 16) & ~7u;
	lck_mtx_lock(&uac_lock);
	for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
		struct dwc3_trb *trb = &g_uac_in_trbs[i];
		uint32_t avail = g_uac_in_head - g_uac_in_tail, n = avail < UAC_IN_PACKET ? avail : UAC_IN_PACKET, off = 0;

		while (off < n) {
			uint32_t seg = n - off;

			if (seg > UAC_IN_RING - (g_uac_in_tail % UAC_IN_RING)) {
				seg = UAC_IN_RING - (g_uac_in_tail % UAC_IN_RING);
			}
			memcpy(g_uac_in_bufs[i] + off, &g_uac_in_ring[g_uac_in_tail % UAC_IN_RING], seg);
			g_uac_in_tail += seg;
			off += seg;
		}
		if (n < UAC_IN_PACKET) {
			memset(g_uac_in_bufs[i] + n, 0, UAC_IN_PACKET - n);
			g_uac_in_underrun++;
		}
		trb->bpl = (uint32_t)g_uac_in_bufs_phys[i];
		trb->bph = (uint32_t)(g_uac_in_bufs_phys[i] >> 32);
		trb->size = UAC_IN_PACKET;
		trb->ctrl = i == 0 ? DWC3_TRB_ISOC_FIRST : DWC3_TRB_ISOC;
		if (i + 1 < UAC_ISO_TRBS) {
			trb->ctrl |= 1u << 2;
		} else {
			trb->ctrl |= (1u << 10) | (1u << 11);
		}
	}
	lck_mtx_unlock(&uac_lock);
	g_uac_in_chain_busy = true;
	if (!dep_cmd(g_uac_in_dep, DWC3_DEPCMD_STARTTRANSFER | DWC3_DEPCMD_PARAM(frame),
			(uint32_t)(g_uac_in_trbs_phys >> 32), (uint32_t)g_uac_in_trbs_phys, 0)) {
		say("usb: uac: the capture chain did not start (frame %#x)\n", frame);
		g_uac_in_chain_busy = false;
	}
}

static void
uac_in_stop_chain(void)
{
	if (!g_uac_in_chain_busy) {
		return;
	}
	g_uac_in_chain_busy = false;
	if (!dep_cmd(g_uac_in_dep, DWC3_DEPCMD_ENDTRANSFER | DWC3_DEPCMD_PARAM(1), 0, 0, 0)) {
		say("usb: uac: END_TRANSFER on the capture endpoint did not take\n");
	}
}

static void
uac_in_ep_event(void)
{
	if (!g_uac_in_on || g_uac_in_alt != 1) {
		return;          /* stale completion after alt0/disconnect: drop (D4) */
	}
	for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
		if (((g_uac_in_trbs[i].size >> 28) & 0xf) == DWC3_TRBSTS_MISSED_ISOC) {
			g_uac_in_missed++;
		}
	}
	g_uac_in_chain_busy = false;
	if (g_uac_in_missed > 0) {
		say("usb: uac: capture missed %u, underrun %u, dropped %u frames total\n",
			g_uac_in_missed, g_uac_in_underrun, g_uac_in_dropped);
	}
	uac_in_start_chain();
}

/* the iso IN endpoint on (dwc3_gadget_set_ep_config for iso IN:
 * ISOC(1)<<1, MPS 200, FIFO_NUMBER(dep>>1) as the IN endpoints here)
 * No TRB armed: SET_INTERFACE alt1 on the IN AS interface starts it
 * (f_audio_set_alt capture side, u_audio_start_capture). */
static void
dwc3_uac_in_enable(void)
{
	if (!dep_cmd(g_uac_in_dep, DWC3_DEPCMD_SETEPCONFIG,
			(1u << 1) | (UAC_EP_MPS << 3) | ((g_uac_in_dep >> 1) << 17),
			(1u << 9) | (1u << 10) | (3u << 16) | (g_uac_in_dep << 25), 0) ||
			!dep_cmd(g_uac_in_dep, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: uac: the capture endpoint did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) | (1u << g_uac_in_dep));
	g_uac_in_on = true;
	g_uac_in_alt = 0;
	g_uac_in_chain_busy = false;
	g_uac_in_rate = 48000;
	g_uac_in_volume = 0;
	g_uac_in_mute = 0;
	say("usb: uac: EP1IN iso capture enabled (MPS %u, bInterval 4, async); mic=4 feeds it\n",
		UAC_EP_MPS);
}

/*
 * CDC-ECM data plane (usb=9): data alt1 arms one 1514B bulk-OUT TRB
 * (ecm_set_alt activates the link, f_ecm.c); each completion queues the
 * frame (actual from remaining size, the ACM RX idiom), wakes a reader
 * and re-arms. TX: write() stages one frame in the tx bounce (busy =
 * drop counted, the HID deviation -- never blocks the writer); the poll
 * thread pumps it (gadget_poll head, the ACM/HID pump shape) and the
 * dep3 completion frees the slot. Packets pass through unfiltered:
 * SET_ETHERNET_PACKET_FILTER is stored + tokened only (f_ecm stores
 * cdc_filter and u_ether filters; no filter engine here -- honest gap).
 */
static void
ecm_rx_arm(void)
{
	if (!g_ecm_on || g_ecm_alt != 1 || g_suspended || g_ecm_rx_armed) {
		return;
	}
	if (!msc_start(4, ECM_TRB_RX, g_ecm_rx_phys, ECM_FRAME_MAX)) {
		say("usb: ecm: the RX frame TRB did not start\n");
		return;
	}
	g_ecm_rx_armed = true;
}

/* data alt0: END_TRANSFER stops the armed RX TRB (uac_stop_chain shape) */
static void
ecm_rx_stop(void)
{
	if (!g_ecm_rx_armed) {
		return;
	}
	g_ecm_rx_armed = false;
	if (!dep_cmd(4, DWC3_DEPCMD_ENDTRANSFER | DWC3_DEPCMD_PARAM(1), 0, 0, 0)) {
		say("usb: ecm: END_TRANSFER on EP2OUT did not take\n");
	}
}

static void
ecm_tx_pump(void)
{
	if (!g_ecm_on || g_ecm_alt != 1 || g_suspended || !g_ecm_tx_pending || g_ecm_tx_busy) {
		return;
	}
	if (!msc_start(3, ECM_TRB_TX, g_ecm_tx_phys, g_ecm_tx_len)) {
		say("usb: ecm: the TX frame TRB did not start\n");
		return;
	}
	g_ecm_tx_pending = false;
	g_ecm_tx_busy = true;
}

static void
ecm_ep_in_event(void)                     /* dep3: TX frame sent */
{
	if (!g_ecm_on || g_ecm_alt != 1) {
		return;          /* stale completion after alt0/disconnect: drop (D4) */
	}
	g_ecm_tx_busy = false;
	say("usb: ecm: tx frame %u bytes sent\n", g_ecm_tx_len);
}

static void
ecm_ep_out_event(void)                    /* dep4: one RX frame landed in the bounce */
{
	uint32_t rem = g_trbs[ECM_TRB_RX].size & 0x00ffffff;
	uint32_t actual, slot;

	if (!g_ecm_on || g_ecm_alt != 1) {
		return;          /* D2b: stale completion after alt0/disconnect: drop */
	}
	g_ecm_rx_armed = false;
	if (rem > ECM_FRAME_MAX) {
		say("usb: ecm: rx slot size %#x out of range, frame dropped\n", rem);
		ecm_rx_arm();
		return;
	}
	actual = ECM_FRAME_MAX - rem;
	lck_mtx_lock(&ecm_lock);
	if (ECM_RX_SLOTS - (g_ecm_rx_head - g_ecm_rx_tail) <= 1) {
		g_ecm_rx_dropped++;
		say("usb: ecm: rx frame queue full, %u-byte frame dropped (%u total)\n",
			actual, g_ecm_rx_dropped);
	} else {
		slot = g_ecm_rx_head % ECM_RX_SLOTS;
		memcpy(g_ecm_rx_frames[slot], g_ecm_rx_buf, actual);
		g_ecm_rx_lens[slot] = (uint16_t)actual;
		g_ecm_rx_head++;
		say("usb: ecm: rx frame %u bytes queued\n", actual);
	}
	lck_mtx_unlock(&ecm_lock);
	ecm_rx_arm();
}

/* backend: board/net.c's BSD ifnet (sys/board/net.h). transmit runs on
 * the stack thread holding an mbuf chain: copy it out (mbuf_copydata --
 * the packet stays the caller's; net_output frees it after we return),
 * stage as pending. Busy or no link: drop false, counted (net.h: 'never
 * blocks'). poll() is called by the interface thread (net.h): drain the
 * RX queue into hakios_net_input_unit, frame copied out under lock and
 * input after unlock (input can re-enter transmit for an ARP reply).
 * En2 needs HAKIOS_NET_UNITS 3 in net.h; until then hakios_net_attach
 * refuses (bounds-checked): USB frames flow, none reach the stack. */
static bool
ecm_transmit(mbuf_t packet, size_t length)
{
	bool staged = false;

	if (length <= ECM_FRAME_MAX && g_ecm_on && g_ecm_alt == 1) {
		lck_mtx_lock(&ecm_lock);
		if (!g_ecm_tx_pending && !g_ecm_tx_busy &&
			mbuf_copydata(packet, 0, (int)length, g_ecm_tx_buf) == 0) {
			g_ecm_tx_len = (uint32_t)length;
			g_ecm_tx_pending = true;
			staged = true;
		}
		lck_mtx_unlock(&ecm_lock);
	}
	if (!staged) {
		lck_mtx_lock(&ecm_lock);
		g_ecm_tx_dropped++;
		lck_mtx_unlock(&ecm_lock);
		say("usb: ecm: tx frame %zu dropped (link %d alt %u, %u total)\n",
			length, g_ecm_on, g_ecm_alt, g_ecm_tx_dropped);
	}
	return staged;
}

static unsigned
ecm_poll(void)
{
	unsigned moved = 0;

	if (!g_ecm_on || g_ecm_alt != 1) {
		return 0;        /* D1: link down (alt0/disconnect): hold queue, input nothing */
	}

	for (;;) {
		uint32_t slot;
		uint16_t len;

		lck_mtx_lock(&ecm_lock);
		if (g_ecm_rx_head == g_ecm_rx_tail) {
			lck_mtx_unlock(&ecm_lock);
			return moved;
		}
		slot = g_ecm_rx_tail % ECM_RX_SLOTS;
		len = g_ecm_rx_lens[slot];
		memcpy(g_ecm_in_frame, &g_ecm_rx_frames[slot][0], len);
		g_ecm_rx_tail++;
		lck_mtx_unlock(&ecm_lock);
		hakios_net_input_unit(ECM_NET_UNIT, g_ecm_in_frame, len);
		moved++;
	}
}

static const struct hakios_net_link ecm_link = {
	.name = "dwc3-ecm", .unit = ECM_NET_UNIT,
	.address = { 0x02, 0x50, 0xf3, 0xf4, 0xf5, 0xf6 },
	.wireless = false, .up = false,
	.transmit = ecm_transmit, .poll = ecm_poll,
};

/* once, at gadget start (the acm/uac devfs slot): en2 appears; the link
 * state follows data alt1 (SET_INTERFACE). Refused until net.h grows. */
static void
ecm_net_attach(void)
{
	if (!hakios_net_attach(&ecm_link)) {
		say("usb: ecm: en%u attach refused (HAKIOS_NET_UNITS<3: en2 needs 3)\n", ECM_NET_UNIT);
	}
}

/* the bulk pair on (dwc3_acm_enable's shape minus notify): dep3/dep4
 * bulk, MPS by link speed (1024 SS / 512 HS). No TRB armed here: the
 * data interface sits at alt0 until SET_INTERFACE alt1 (ecm_set_alt). */
static void
dwc3_ecm_enable(void)
{
	uint32_t mps = dwc3_speed() >= 4 ? 1024 : 512;

	if (!dep_cmd(3, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3) | (1u << 17),
		(1u << 9) | (1u << 10) | (3u << 25), 0) ||
		!dep_cmd(3, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
		!dep_cmd(4, DWC3_DEPCMD_SETEPCONFIG, (2u << 1) | (mps << 3),
		(1u << 9) | (1u << 10) | (4u << 25), 0) ||
		!dep_cmd(4, DWC3_DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		say("usb: ecm: the endpoints did not configure\n");
		return;
	}
	wr(g_dwc3 + DWC3_DALEPENA, rd(g_dwc3 + DWC3_DALEPENA) | (1u << 3) | (1u << 4));
	g_ecm_on = true;
	g_ecm_alt = 0;
	g_ecm_rx_armed = false;
	g_ecm_tx_busy = false;
	g_ecm_tx_pending = false;
	say("usb: ecm: EP1IN/EP2OUT bulk enabled (MPS %u, MAC %s); frames via en2 net link\n",
		mps, ECM_DEV_MAC_STR);
}

/* endpoint address (wIndex low byte) -> dep index, per mode allocation:
 * MSC dep3 = 0x81 EP1IN, dep4 = 0x02 EP2OUT; ACM adds dep7 = 0x83 EP3IN
 * notify; HID has only dep3 (0x81 interrupt-IN); composite adds ACM
 * data dep9 = 0x84 / dep10 = 0x05 and HID dep13 = 0x86.
 * notify. -1: no such endpoint (endpoint 0 included: ENDPOINT_HALT on the
 * control pipe is a request error, gadget.c clears its stall on SETUP). */
static int
ep_addr_to_dep(uint32_t addr)
{
	switch (addr & 0xff) {
	case 0x81:
		return 3;
	case 0x02:
		return g_usb_mode == 4 ? -1 : 4;   /* HID has no OUT endpoint */
	case 0x83:
		return (g_usb_mode == 3 || g_usb_mode == 5 || g_usb_mode == 7) ? 7 : -1;
	case 0x84:                            /* composite ACM data IN */
		return (g_usb_mode == 5 || g_usb_mode == 7) ? (int)g_dep_acm_in : -1;
	case 0x05:                            /* composite ACM data OUT */
		return (g_usb_mode == 5 || g_usb_mode == 7) ? (int)g_dep_acm_out : -1;
	case 0x01:                            /* UAC1 iso OUT (EP1OUT = dep 2) */
		return g_mode_audio ? (int)UAC_DEP : -1;
	case 0x86:                            /* composite HID interrupt IN */
		return (g_usb_mode == 5 || g_usb_mode == 7) ? (int)g_dep_hid_in : -1;
	default:
		return -1;
	}
}

/* SET_FEATURE(ENDPOINT_HALT): DEPCMD_SETSTALL, params zeroed, flag set --
 * __dwc3_gadget_ep_set_halt's shape (gadget.c:2270-2276). */
static bool
ep_halt_set(int dep)
{
	if (!dep_cmd(dep, DWC3_DEPCMD_SETSTALL, 0, 0, 0)) {
		say("usb: gadget: SETSTALL on dep %d did not take\n", dep);
		return false;
	}
	g_ep_halted[dep] = true;
	return true;
}

/* CLEAR_FEATURE(ENDPOINT_HALT): CLEARSTALL + flag clear, then the mode
 * FSM's re-arm (CLEARPENDIN for IN eps, gadget.c:459-481, is not issued:
 * our TRB accounting is the FSM's own, and a dropped TRB would desync it.
 * ponytail: revisit if a host leaves IN transfers wedged after clear.) */
static bool
ep_halt_clear(int dep)
{
	if (!dep_cmd(dep, DWC3_DEPCMD_CLEARSTALL, 0, 0, 0)) {
		say("usb: gadget: CLEARSTALL on dep %d did not take\n", dep);
		return false;
	}
	g_ep_halted[dep] = false;
	if ((g_usb_mode == 4 || g_usb_mode == 5 || g_usb_mode == 7) && dep == (int)g_dep_hid_in) {
		hid_tx_pump();   /* a pending report can go now */
	}
	if (g_mode_audio && dep == (int)UAC_DEP && g_uac_alt == 1) {
		g_uac_chain_busy = false;
		uac_start_chain();
	}
	if (g_mode_ecm && dep == 4 && g_ecm_alt == 1) {
		g_ecm_rx_armed = false;
		ecm_rx_arm();
	}
	if ((g_usb_mode == 3 || g_usb_mode == 5 || g_usb_mode == 7) && dep == (int)g_dep_acm_out &&
		!msc_start(g_dep_acm_out, g_slot_acm_rx, g_acm_rx_phys, 512)) {
			say("usb: acm: the RX TRB did not rearm after clear-halt\n");
	}
	if ((g_usb_mode == 2 || g_usb_mode == 5 || g_usb_mode == 7) && dep == 3 && g_msc_ignore) {
		/* the bad-CBW wedge lifts: the CBW TRB already queued on EP2OUT
		 * (msc_arm_cbw) counts as a real CBW again -- fsg's clear-halt
		 * re-queues receive_cbw the same way */
		g_msc_ignore = false;
		if (g_msc_state == MSC_IGNORE) {
			g_msc_state = MSC_IDLE;
		}
	}
	return true;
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

	if ((req_type & 0x60) == 0x20 && g_mode_audio) {          /* class request: UAC1 (usb=6, usb=7 AC iface 4) */
		uint32_t recip = req_type & 0x1f;
		uint32_t cs = wvalue >> 8;

		if (recip == 2) {                       /* endpoint: sample-rate at EP1OUT (f_uac1 audio_*_endpoint_req) */
			uint32_t epaddr = windex & 0xff;

			if (cs != 1 || (epaddr != 0x01 && !(g_usb_mode == 8 && epaddr == 0x81))) {
				goto stall;
			}
			if (req == 0x81) {                      /* GET_CUR: stored rate, 3-byte LE */
				if (!in || wlength < 3) {
					goto stall;
				}
				uint32_t rate = epaddr == 0x81 ? g_uac_in_rate : g_uac_rate;

				g_ep0_buf[0] = (uint8_t)rate;
				g_ep0_buf[1] = (uint8_t)(rate >> 8);
				g_ep0_buf[2] = (uint8_t)(rate >> 16);
				if (!queue_in(3, EP0_DATA_IN)) {
					say("usb: uac: the rate did not start\n");
				}
				return;
			}
			if (req == 0x01 && !in && wlength == 3) {   /* SET_CUR: 3-byte OUT stage */
				g_uac_rate_in_sel = (epaddr == 0x81);
				g_ep0_phase = EP0_OUT_UAC_RATE;
				prepare_trb(0, g_buf_phys, 3, DWC3_TRB_DATA);
				if (!dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
					(uint32_t)g_trbs_phys, 0)) {
					goto stall;
				}
				return;
			}
			goto stall;
		}
		if (recip == 1) {                       /* interface: FU controls at AC iface 0, entity 3 (f_uac1 ac_rq_in/out_rq_cur) */
			uint32_t entity = (windex >> 8) & 0xff;

			if ((windex & 0xff) != g_uac_ac_iface ||
				(entity != 3 && !(g_usb_mode == 8 && entity == 5))) {
				goto stall;
			}
			if (req == 0x81) {                      /* GET_CUR */
				if (!in) {
					goto stall;
				}
				if (cs == 1 && wlength >= 1) {          /* mute */
					g_ep0_buf[0] = entity == 5 ? g_uac_in_mute : g_uac_mute;
					if (!queue_in(1, EP0_DATA_IN)) {
						say("usb: uac: the mute did not start\n");
					}
					return;
				}
				if (cs == 2 && wlength >= 2) {          /* volume, signed LE16 (u_uac1.h: -100..0 dB in 1/256) */
					int16_t vol = entity == 5 ? g_uac_in_volume : g_uac_volume;

					g_ep0_buf[0] = (uint8_t)vol;
					g_ep0_buf[1] = (uint8_t)(vol >> 8);
					if (!queue_in(2, EP0_DATA_IN)) {
						say("usb: uac: the volume did not start\n");
					}
					return;
				}
				goto stall;
			}
			if (req == 0x82 || req == 0x83 || req == 0x84) {   /* GET_MIN/MAX/RES volume (u_uac1.h defaults) */
				int16_t v;

				if (!in || cs != 2 || wlength < 2) {
					goto stall;
				}
				v = req == 0x82 ? (int16_t)-25600 : req == 0x83 ? 0 : 256;
				g_ep0_buf[0] = (uint8_t)v;
				g_ep0_buf[1] = (uint8_t)(v >> 8);
				if (!queue_in(2, EP0_DATA_IN)) {
					say("usb: uac: the range did not start\n");
					}
				return;
			}
			if (req == 0x01 && !in && ((cs == 1 && wlength == 1) || (cs == 2 && wlength == 2))) {
				g_uac_fu_in = (entity == 5);
				g_uac_fu_sel = (uint8_t)cs;
				g_ep0_phase = EP0_OUT_UAC_FU;
				prepare_trb(0, g_buf_phys, wlength, DWC3_TRB_DATA);
				if (!dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
					(uint32_t)g_trbs_phys, 0)) {
					goto stall;
				}
				return;
			}
			goto stall;
		}
		goto stall;
	}
	if ((req_type & 0x60) == 0x20 && g_mode_ecm) {          /* class request: CDC-ECM (usb=9) */
		/* SET_ETHERNET_PACKET_FILTER (cdc.h:242): interface recipient,
		 * wValue = filter bitmap, no data stage (spec 6.2.30) */
		if ((req_type & 0x1f) != 1 || (windex & 0xff) != 0 || in || req != 0x43 || wlength != 0) {
			goto stall;
		}
		g_ecm_filter = (uint16_t)wvalue;
		say("usb: ecm: packet filter %#x stored (pass-through: frames queued regardless)\n", g_ecm_filter);
		if (!queue_status_in()) {
			say("usb: gadget: the status stage did not start\n");
		}
		return;
	}
	if ((req_type & 0x60) == 0x20 && (g_usb_mode == 4 || g_usb_mode == 5 || g_usb_mode == 7)) {   /* class request: HID (usb=4, composite iface 3) */
		if ((req_type & 0x1f) != 1 || (windex & 0xff) != ((g_usb_mode == 5 || g_usb_mode == 7) ? 3u : 0u)) {
			goto stall;
		}
		switch (req) {
		case 0x01:                          /* GET_REPORT (f_hid hidg_setup) */
			if (!in || wlength == 0) {
				goto stall;
			}
			n = wlength < HID_REPORT_LEN ? wlength : HID_REPORT_LEN;
			if ((wvalue >> 8) == 1) {     /* input report: the last one sent */
				memcpy(g_ep0_buf, g_hid_last_report, n);
			} else {                        /* output/feature: nothing kept to give back */
				memset(g_ep0_buf, 0, n);
			}
			if (!queue_in(n, EP0_DATA_IN)) {
				say("usb: gadget: the report did not start\n");
			}
			return;
		case 0x02:                          /* GET_IDLE */
			if (!in || wlength == 0) {
				goto stall;
			}
			g_ep0_buf[0] = g_hid_idle;
			if (!queue_in(1, EP0_DATA_IN)) {
				say("usb: gadget: the idle did not start\n");
			}
			return;
		case 0x03:                          /* GET_PROTOCOL */
			if (!in || wlength == 0) {
				goto stall;
			}
			g_ep0_buf[0] = g_hid_protocol;
			if (!queue_in(1, EP0_DATA_IN)) {
				say("usb: gadget: the protocol did not start\n");
			}
			return;
		case 0x09:                          /* SET_REPORT (LEDs): OUT data stage, kept byte */
			if (in || wlength == 0 || wlength > HID_REPORT_LEN) {
				goto stall;
			}
			g_ep0_phase = EP0_OUT_HID_REPORT;
			prepare_trb(0, g_buf_phys, wlength, DWC3_TRB_DATA);
			if (!dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
			    (uint32_t)g_trbs_phys, 0)) {
				goto stall;
			}
			return;
		case 0x0a:                          /* SET_IDLE: idle rate in wValue high byte */
			if (in) {
				goto stall;
			}
			g_hid_idle = (uint8_t)(wvalue >> 8);
			say("usb: hid: idle rate %u\n", g_hid_idle);
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
			return;
		case 0x0b:                          /* SET_PROTOCOL: 0 boot, 1 report (boot subclass) */
			if (in || wvalue > 1) {
				goto stall;
			}
			g_hid_protocol = (uint8_t)wvalue;
			say("usb: hid: protocol %s\n", g_hid_protocol ? "report" : "boot");
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
			return;
		default:
			goto stall;
		}
	}
	if ((req_type & 0x60) == 0x20) {          /* class request to an interface: CDC-ACM (usb=3) */
		if ((g_usb_mode != 3 && g_usb_mode != 5 && g_usb_mode != 7) || (req_type & 0x1f) != 1 ||
		((g_usb_mode == 5 || g_usb_mode == 7) ? (windex & 0xff) != 1 : (windex & 0xff) > 1)) {
			goto stall;
		}
		switch (req) {
		case 0x22:                          /* SET_CONTROL_LINE_STATE: DTR/RTS in wValue */
			if (in) {
				goto stall;
			}
			g_acm_line_state = wvalue & 3;
			say("usb: acm: control line state %#x (DTR %s)\n", g_acm_line_state,
			    (g_acm_line_state & 1) ? "asserted" : "dropped");
			acm_send_notify();
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
			return;
		case 0x23:                          /* SEND_BREAK: duration ms in wValue; no UART line to hold break on: accept + token */
			if (in) {
				goto stall;
			}
			say("usb: acm: break %u ms requested\n", wvalue);
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
			return;
		case 0x21:                          /* GET_LINE_CODING */
			if (!in) {
				goto stall;
			}
			memcpy(g_ep0_buf, g_acm_coding, 7);
			if (!queue_in(7, EP0_DATA_IN)) {
				say("usb: gadget: the line coding did not start\n");
			}
			return;
		case 0x20:                          /* SET_LINE_CODING: 7-byte OUT data stage, then status */
			if (in || wlength != 7) {
				goto stall;
			}
			g_ep0_phase = EP0_OUT_DATA;
			prepare_trb(0, g_buf_phys, 7, DWC3_TRB_DATA);
			if (!dep_cmd(0, DWC3_DEPCMD_STARTTRANSFER, (uint32_t)(g_trbs_phys >> 32),
			    (uint32_t)g_trbs_phys, 0)) {
				goto stall;
			}
			return;
		default:
			goto stall;
		}
	}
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
		case 2:                           /* configuration: form follows link speed and mode */
			if (dwc3_speed() >= 4) {
				desc = g_usb_mode == 9 ? dwc3_ecm_config_desc : g_usb_mode == 8 ? dwc3_uacdup_config_desc : g_usb_mode == 7 ? dwc3_compau_config_desc : g_usb_mode == 6 ? dwc3_uac_config_desc : g_usb_mode == 5 ? dwc3_comp_config_desc : g_usb_mode == 4 ? dwc3_hid_config_desc : g_usb_mode == 3 ? dwc3_acm_config_desc : dwc3_config_desc;
				desc_len = g_usb_mode == 9 ? sizeof(dwc3_ecm_config_desc) : g_usb_mode == 8 ? sizeof(dwc3_uacdup_config_desc) : g_usb_mode == 7 ? sizeof(dwc3_compau_config_desc) : g_usb_mode == 6 ? sizeof(dwc3_uac_config_desc) : g_usb_mode == 5 ? sizeof(dwc3_comp_config_desc) : g_usb_mode == 4 ? sizeof(dwc3_hid_config_desc) : g_usb_mode == 3 ? sizeof(dwc3_acm_config_desc) : sizeof(dwc3_config_desc);
			} else {
				desc = g_usb_mode == 9 ? dwc3_ecm_config_hs_desc : g_usb_mode == 8 ? dwc3_uacdup_config_hs_desc : g_usb_mode == 7 ? dwc3_compau_config_hs_desc : g_usb_mode == 6 ? dwc3_uac_config_hs_desc : g_usb_mode == 5 ? dwc3_comp_config_hs_desc : g_usb_mode == 4 ? dwc3_hid_config_hs_desc : g_usb_mode == 3 ? dwc3_acm_config_hs_desc : dwc3_config_hs_desc;
				desc_len = g_usb_mode == 9 ? sizeof(dwc3_ecm_config_hs_desc) : g_usb_mode == 8 ? sizeof(dwc3_uacdup_config_hs_desc) : g_usb_mode == 7 ? sizeof(dwc3_compau_config_hs_desc) : g_usb_mode == 6 ? sizeof(dwc3_uac_config_hs_desc) : g_usb_mode == 5 ? sizeof(dwc3_comp_config_hs_desc) : g_usb_mode == 4 ? sizeof(dwc3_hid_config_hs_desc) : g_usb_mode == 3 ? sizeof(dwc3_acm_config_hs_desc) : sizeof(dwc3_config_hs_desc);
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
			} else if ((wvalue & 0xff) == 4) {
				desc_len = dwc3_desc_string("CDC Serial");   /* f_acm IAD string */
			} else if ((wvalue & 0xff) == 5 && (g_usb_mode == 4 || g_usb_mode == 5 || g_usb_mode == 7)) {
				desc_len = dwc3_desc_string("HID");   /* f_hid iInterface */
			} else if ((wvalue & 0xff) == 6 && g_mode_ecm) {
				desc_len = dwc3_desc_string("ECM");   /* f_ecm ctrl iInterface */
			} else if ((wvalue & 0xff) == 7 && g_mode_ecm) {
				desc_len = dwc3_desc_string(dwc3_str_ecm_mac);   /* f_ecm iMACAddress */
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
			desc = g_usb_mode == 9 ? dwc3_ecm_other_desc : g_usb_mode == 8 ? dwc3_uacdup_other_desc : g_usb_mode == 7 ? dwc3_compau_other_desc : g_usb_mode == 6 ? dwc3_uac_other_desc : g_usb_mode == 5 ? dwc3_comp_other_desc : g_usb_mode == 4 ? dwc3_hid_other_desc : g_usb_mode == 3 ? dwc3_acm_other_desc : dwc3_other_desc;
			desc_len = g_usb_mode == 9 ? sizeof(dwc3_ecm_other_desc) : g_usb_mode == 8 ? sizeof(dwc3_uacdup_other_desc) : g_usb_mode == 7 ? sizeof(dwc3_compau_other_desc) : g_usb_mode == 6 ? sizeof(dwc3_uac_other_desc) : g_usb_mode == 5 ? sizeof(dwc3_comp_other_desc) : g_usb_mode == 4 ? sizeof(dwc3_hid_other_desc) : g_usb_mode == 3 ? sizeof(dwc3_acm_other_desc) : sizeof(dwc3_other_desc);
			break;
		case 0x21:                         /* HID descriptor (f_hid hidg_setup) */
			if (g_usb_mode != 4 && g_usb_mode != 5 && g_usb_mode != 7) {
				goto stall;
			}
			desc = dwc3_hid_desc;
			desc_len = sizeof(dwc3_hid_desc);
			break;
		case 0x22:                         /* report descriptor */
			if (g_usb_mode != 4 && g_usb_mode != 5 && g_usb_mode != 7) {
				goto stall;
			}
			desc = dwc3_hid_report_desc;
			desc_len = sizeof(dwc3_hid_report_desc);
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
	case 0:                               /* GET_STATUS (ep0.c:392-399) */
		if (!in) {
			goto stall;
		}
		g_ep0_buf[1] = 0;
		switch (req_type & 0x1f) {
		case 0:                           /* device: bus-powered, remote wakeup stored */
			g_ep0_buf[0] = g_remote_wakeup ? 2 : 0;
			break;
		case 1:                           /* interface: nothing to report */
			g_ep0_buf[0] = 0;
			break;
		case 2: {                         /* endpoint: bit 0 = ENDPOINT_HALT */
			int dep = ep_addr_to_dep(windex);
			if (dep < 0) {
				goto stall;
			}
			g_ep0_buf[0] = g_ep_halted[dep] ? 1 : 0;
			break;
		}
		default:
			goto stall;
		}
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
		g_ep0_buf[0] = (g_mode_ecm && (windex & 0xff) == 1) ? (uint8_t)g_ecm_alt :
			(g_mode_audio && (windex & 0xff) == g_uac_as_iface) ? (uint8_t)g_uac_alt :
			((g_usb_mode == 8 && (windex & 0xff) == g_uac_in_as_iface) ? (uint8_t)g_uac_in_alt : 0);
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
			if (g_usb_mode == 9) {
				dwc3_ecm_enable();
			} else if (g_usb_mode == 7) {
				dwc3_comp_enable();
				dwc3_uac_enable();
			} else if (g_usb_mode == 8) {
				dwc3_uac_enable();
				dwc3_uac_in_enable();
			} else if (g_usb_mode == 6) {
				dwc3_uac_enable();
			} else if (g_usb_mode == 5) {
				dwc3_comp_enable();
			} else if (g_usb_mode == 4) {
				dwc3_hid_enable();
			} else if (g_usb_mode == 3) {
				dwc3_acm_enable();
			} else {
				dwc3_bulk_enable();
			}
		} else {
			dwc3_bulk_disable();
		}
		break;
	case 11:                              /* SET_INTERFACE */
		if (g_mode_ecm) {                  /* ctrl alt0; data alt0 stops, alt1 arms RX (f_ecm ecm_set_alt) */
			uint32_t iface = windex & 0xff, alt = wvalue & 0xff;

			if (in || (iface == 0 && alt == 0)) {
				if (in) {
					goto stall;
				}
				say("usb: gadget: SET_INTERFACE ECM ctrl alt 0\n");
			} else if (!in && iface == 1 && alt <= 1) {
				g_ecm_alt = alt;
				if (alt == 1) {
					say("usb: ecm: data alt 1: link on\n");
					hakios_net_link_state_unit(ECM_NET_UNIT, true);
					ecm_rx_arm();
				} else {
					hakios_net_link_state_unit(ECM_NET_UNIT, false);
					ecm_rx_stop();
					say("usb: ecm: data alt 0: link off\n");
				}
			} else {
				goto stall;
			}
		} else if (g_mode_audio) {                  /* AC alt0; AS alt0 stops, alt1 starts the iso chain (f_audio_set_alt) */
			uint32_t iface = windex & 0xff, alt = wvalue & 0xff;

			if (in || (iface == g_uac_ac_iface && alt == 0)) {
				if (in) {
					goto stall;
				}
				say("usb: gadget: SET_INTERFACE AC alt 0\n");
			} else if (!in && iface == g_uac_as_iface && alt <= 1) {
				g_uac_alt = alt;
				if (alt == 1) {
					say("usb: uac: AS alt 1: iso stream on\n");
					uac_start_chain();
				} else {
					uac_stop_chain();
					say("usb: uac: AS alt 0: iso stream off\n");
				}
			} else if (!in && g_usb_mode == 8 && iface == g_uac_in_as_iface && alt <= 1) {
				g_uac_in_alt = alt;
				if (alt == 1) {
					say("usb: uac: AS IN alt 1: capture stream on (mic=4)\n");
					hakios_mic_capture_want(true);
					uac_in_start_chain();
				} else {
					hakios_mic_capture_want(false);
					uac_in_stop_chain();
					say("usb: uac: AS IN alt 0: capture stream off\n");
				}
			} else if (!in && g_usb_mode == 7 && iface < 4 && alt == 0) {
				say("usb: gadget: SET_INTERFACE interface %u alt 0 accepted (no-op)\n", iface);
			} else {
				goto stall;
			}
		} else if (in || (wvalue & 0xff) != 0 ||
			(windex & 0xff) >= (g_usb_mode == 5 ? 4u : g_usb_mode == 3 ? 2u : 1u)) {
			goto stall;
		} else {
			say("usb: gadget: SET_INTERFACE interface %u alt 0 accepted (no-op)\n", windex & 0xff);
		}
		break;
	case 1:                               /* CLEAR_FEATURE */
	case 3:                               /* SET_FEATURE (ep0.c:548-580, :500-505) */
		if (in) {
			goto stall;
		}
		if ((req_type & 0x1f) == 2) {         /* endpoint recipient: ENDPOINT_HALT(0) only */
			int dep;
			if (wvalue != 0 || (dep = ep_addr_to_dep(windex)) < 0) {
				goto stall;
			}
			if (req == 3 ? !ep_halt_set(dep) : !ep_halt_clear(dep)) {
				goto stall;
			}
			say("usb: gadget: %s ENDPOINT_HALT on ep %#x (dep %d)\n",
			    req == 3 ? "SET" : "CLEAR", windex & 0xff, dep);
		} else if ((req_type & 0x1f) == 0 && wvalue == 1) {
			/* DEVICE_REMOTE_WAKEUP: accept + store; dwc3_remote_wakeup
			 * signals RECOVERY when suspended with pending ACM/HID TX
			 * (GET_STATUS device bit 1 reports the flag) */
			g_remote_wakeup = (req == 3);
			say("usb: gadget: remote wakeup %s (stored)\n",
			    req == 3 ? "set" : "cleared");
		} else {
			/* TEST_MODE stalls: mainline accepts the SS test selectors and
			 * enters HW test modes (ep0.c:463-485) -- no HW path here, so
			 * stall honestly rather than fake it. U1/U2/LTM, function and
			 * interface features: same stall (ep0.c:582-606 defaults). */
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

	if (g_usb_mode == 8 && ep == (int)g_uac_in_dep) {
		if (type == 3) {                      /* iso XferNotReady: HW wants the chain */
			say("usb: uac: capture endpoint not ready (status %#x)\n", (ev >> 12) & 0xf);
			uac_in_start_chain();
		} else if (type == 2) {
			say("usb: uac: capture transfer in progress\n");
		}
		if (type != 1) {
			return;
		}
	}
	if (g_mode_audio && ep == UAC_DEP) {
		if (type == 3) {                      /* iso XferNotReady: HW wants the chain (gadget.c endpoint_transfer_not_ready) */
			say("usb: uac: iso endpoint not ready (status %#x)\n", (ev >> 12) & 0xf);
			uac_start_chain();
		} else if (type == 2) {
			say("usb: uac: iso transfer in progress\n");
		}
		if (type != 1) {
			return;
		}
	}
	if (type == 3) {                      /* XferNotReady (no TRB queued yet: data phase is later) */
		say("usb: gadget: bulk endpoint %u not ready (status %#x)\n", ep, (ev >> 12) & 0xf);
		return;
	}
	if (type != 1) {                      /* not XferComplete */
		return;
	}
	if ((g_usb_mode == 5 || g_usb_mode == 7) && ep >= 3) {         /* composite: deps are disjoint per function */
		if (ep == 3) {
			msc_ep_in_event();
		} else if (ep == 4) {
			msc_ep_out_event();
		} else if (ep == g_dep_acm_in) {
			acm_ep_in_event();
		} else if (ep == g_dep_acm_out) {
			acm_ep_out_event();
		} else if (ep == g_dep_acm_notify) {
			g_acm_notify_busy = false;
			if (g_acm_notify_pending) {
				g_acm_notify_pending = false;
				acm_send_notify();
			}
		} else if (ep == g_dep_hid_in) {
			hid_ep_in_event();
		}
		return;
	}
	if (g_mode_audio && ep == UAC_DEP) {
		uac_ep_event();
		return;
	}
	if (g_usb_mode == 8 && ep == (int)g_uac_in_dep) {
		uac_in_ep_event();
		return;
	}
	if (ep == 3) {                        /* EP1IN: MSC data/CSW, ACM TX, HID report, or ECM TX (by mode) */
		if (g_usb_mode == 4) {
			hid_ep_in_event();
		} else if (g_usb_mode == 3) {
			acm_ep_in_event();
		} else if (g_mode_ecm) {
			ecm_ep_in_event();
		} else {
			msc_ep_in_event();
		}
		return;
	}
	if (ep == 4) {                        /* EP2OUT: MSC CBW/discard, or ACM RX (by mode) */
		if (g_usb_mode == 4) {
			return;   /* HID has no OUT endpoint: nothing arms one */
		} else if (g_usb_mode == 3) {
			acm_ep_out_event();
		} else if (g_mode_ecm) {
			ecm_ep_out_event();
		} else {
			msc_ep_out_event();
		}
		return;
	}
	if (ep == 7) {                        /* EP3IN: ACM SerialState notification sent */
		g_acm_notify_busy = false;
		if (g_acm_notify_pending) {
			g_acm_notify_pending = false;
			acm_send_notify();
		}
		return;
	}
	if (ep == 0) {
		if (g_ep0_phase == EP0_SETUP) {
			if (((g_trbs[0].size >> 28) & 0xf) == DWC3_TRBSTS_SETUP_PENDING) {
				ep0_handle_setup();
			}
		} else if (g_ep0_phase == EP0_OUT_DATA) {   /* SET_LINE_CODING landed */
			memcpy(g_acm_coding, g_ep0_buf, 7);
			say("usb: acm: line coding %u baud, %u stop bits, parity %u, %u data bits\n",
			    g_acm_coding[0] | (g_acm_coding[1] << 8) | (g_acm_coding[2] << 16) |
			    (g_acm_coding[3] << 24), g_acm_coding[4], g_acm_coding[5], g_acm_coding[6]);
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
		} else if (g_ep0_phase == EP0_OUT_HID_REPORT) {   /* SET_REPORT (LEDs) landed */
			g_hid_leds = g_ep0_buf[0];
			say("usb: hid: report out byte %#x (LEDs, kept, unused)\n", g_hid_leds);
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
		} else if (g_ep0_phase == EP0_OUT_UAC_RATE) {   /* SET_CUR sample rate landed */
			uint32_t rate = g_ep0_buf[0] | ((uint32_t)g_ep0_buf[1] << 8) | ((uint32_t)g_ep0_buf[2] << 16);

			if (g_uac_rate_in_sel) {
				if (rate != 48000) {
					say("usb: uac: capture rate %u refused, locked at 48000 (mic path)\n", rate);
				} else {
					g_uac_in_rate = rate;
					say("usb: uac: capture rate %u stored\n", rate);
				}
			} else if (rate == 0) {
				say("usb: uac: sample rate 0 refused, keeping %u\n", g_uac_rate);
			} else {
				g_uac_rate = rate;
				say("usb: uac: sample rate %u stored\n", rate);
			}
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
			}
		} else if (g_ep0_phase == EP0_OUT_UAC_FU) {   /* SET_CUR mute/volume landed */
			if (g_uac_fu_in) {
				if (g_uac_fu_sel == 1) {
					g_uac_in_mute = g_ep0_buf[0];
					say("usb: uac: capture mute %u stored (applied to nothing: mic PCM passes through)\n", g_uac_in_mute);
				} else {
					g_uac_in_volume = (int16_t)(g_ep0_buf[0] | (g_ep0_buf[1] << 8));
					say("usb: uac: capture volume %d stored (applied to nothing: mic PCM passes through)\n", g_uac_in_volume);
				}
			} else if (g_uac_fu_sel == 1) {
				g_uac_mute = g_ep0_buf[0];
				say("usb: uac: mute %u stored (applied to nothing: PCM passes through)\n", g_uac_mute);
			} else {
				g_uac_volume = (int16_t)(g_ep0_buf[0] | (g_ep0_buf[1] << 8));
				say("usb: uac: volume %d stored (applied to nothing: PCM passes through)\n", g_uac_volume);
			}
			if (!queue_status_in()) {
				say("usb: gadget: the status stage did not start\n");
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

/* link entered suspend (U1/U2/U3 via ULStChng, or the SUSPEND event at
 * U3, gadget.c:4543-4556, :4581-4592): flag + token only. NO RUN_STOP
 * toggle -- dwc3_gadget_run_stop (gadget.c:2677) belongs to soft
 * connect/disconnect (the PM path), and halting the core would kill the
 * very link signaling that delivers the resume. TRBs programmed before
 * U3 stay programmed in HW, which is why mainline's suspend/resume are
 * bare driver callbacks (dwc3_suspend_gadget/dwc3_resume_gadget,
 * gadget.c:4062-4078) and queue nothing. */
static void
gadget_suspended(const char *why, uint32_t link)
{
	if (g_suspended) {
		return;
	}
	g_suspended = true;
	say("usb: gadget: suspended (%s, link %#x)\n", why, link);
	if (g_mode_audio && g_uac_alt == 1) {
		uac_stop_chain();
	}
	if (g_usb_mode == 8 && g_uac_in_alt == 1) {
		uac_in_stop_chain();
	}
}

/* link resumed (U0/RESUME/WAKEUP event, gadget.c:4543-4551, :4444-4460):
 * clear the flags; re-arm only the one state holding no TRB (MSC_OFF) --
 * IDLE already has its CBW TRB queued and it survives the suspend. */
static void
gadget_resumed(const char *why)
{
	if (!g_suspended && !g_wakeup_pending) {
		return;                     /* a U0 with nothing suspended: normal churn */
	}
	g_suspended = false;
	g_wakeup_pending = false;
	say("usb: gadget: resumed (%s)\n", why);
	if ((g_usb_mode == 2 || g_usb_mode == 5 || g_usb_mode == 7) && g_msc_state == MSC_OFF) {
		msc_arm_cbw();
	}
	if (g_mode_audio && g_uac_alt == 1) {
		uac_start_chain();
	}
	if (g_mode_ecm && g_ecm_alt == 1 && !g_ecm_rx_armed) {
		ecm_rx_arm();
	}
	if (g_usb_mode == 8 && g_uac_in_alt == 1) {
		uac_in_start_chain();
	}
}

/* one device event (core.h: dwc3_event_devt) */
static void
gadget_dev_event(uint32_t ev)
{
	switch ((ev >> 8) & 0xf) {
	case 0:                               /* disconnect */
		say("usb: gadget: disconnected\n");
		g_suspended = false;
		g_wakeup_pending = false;
		g_configured = false;
		g_have_addr = false;
		dwc3_bulk_disable();
		msc_on_reset();
		break;
	case 1:                               /* bus reset */
		say("usb: gadget: bus reset\n");
		g_suspended = false;
		g_wakeup_pending = false;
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
	case 3: {                             /* LINK_STATUS_CHANGE (ULStChng) */
		uint32_t next = ((ev >> 16) & 0x1ff) & 0xf;   /* event_info link state */

		switch (next) {
		case 1:                       /* U1 */
		case 2:                       /* U2 */
		case 3:                       /* U3 */
			gadget_suspended("linksts", next);
			break;
		case 0:                       /* U0 */
			gadget_resumed("link U0");
			break;
		case 0xf:                     /* RESUME */
			gadget_resumed("link RESUME");
			break;
		default:
			break;
		}
		break;
	}
	case 4:                               /* WAKEUP */
		gadget_resumed("wakeup event");
		break;
	case 6: {                             /* SUSPEND (core >= 2.30a; gadget.c:4616-4620) */
		uint32_t next = ((ev >> 16) & 0x1ff) & 0xf;

		if (next == 3) {              /* U3 only, as dwc3_gadget_suspend_interrupt */
			gadget_suspended("suspend event", next);
		}
		break;
	}
	default:
		break;
	}
}

/* the events the controller has queued, taken and written back (gadget.c: check_event_buf) */
static void
gadget_poll(void)
{
	/* TX pumps first (D6): staged frames must not wait for an event
	 * batch to move -- a reply staged while the link is idle (ECM ARP
	 * answer, ACM device push) has no completion coming. Every pump
	 * self-guards on mode/busy/suspended, so this runs each tick. */
	if (g_usb_mode == 3 || g_usb_mode == 5 || g_usb_mode == 7) {
		acm_console_drain();
		acm_tx_pump();
	}
	if (g_usb_mode == 4 || g_usb_mode == 5 || g_usb_mode == 7) {
		hid_tx_pump();
	}
	if (g_mode_ecm) {
		ecm_tx_pump();
	}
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
			if (!g_suspended) {
				gadget_ep_event(ev);
			}   /* suspended: consumed from the buffer, not decoded --
			     * bulk TRBs idle in U3 anyway, and the RESUME/U0/WAKEUP
			     * device events still arrive below */
		} else {
			gadget_dev_event(ev);
		}
	}
	wr(g_dwc3 + DWC3_GEVNTCOUNT, count);
}

/* the events are looked for, not delivered: no interrupt reaches this kernel yet */
static void
gadget_thread(__unused void *arg, __unused wait_result_t result)
{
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
	g_acm_rx = (uint8_t *)(uncached + ACM_RX_OFF);
	g_acm_rx_phys = phys + ACM_RX_OFF;
	/* single-mode aliases (the pre-composite sharing, values unchanged);
	 * composite repoints ACM/HID at its own page below */
	g_acm_tx_buf = g_msc_data; g_acm_tx_phys = g_msc_data_phys;
	g_hid_buf = g_msc_data; g_hid_phys = g_msc_data_phys;
	g_acm_notify_buf = g_msc_cbw; g_acm_notify_phys = g_msc_cbw_phys;
	g_acm_scratch = g_msc_data;
	if (g_usb_mode == 5 || g_usb_mode == 7) {
		vm_offset_t comp, comp_uncached;
		uint64_t comp_phys;

		if (kmem_alloc_contig(kernel_map, &comp, GAD_PAGE, 0, 0, 0,
			KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			say("usb: comp: no page for the composite buffers\n");
			return;
		}
		comp_phys = kvtophys(comp);
		comp_uncached = comp_phys ? ml_io_map_unmappable(comp_phys, GAD_PAGE, VM_WIMG_WCOMB) : 0;
		if (comp_uncached == 0) {
			say("usb: comp: the composite page could not be mapped\n");
			return;
		}
		memset((void *)comp_uncached, 0, GAD_PAGE);
		/* disjoint deps: MSC keeps 3/4 (+notify 7); ACM IN/OUT 9/10, HID 13;
		 * TRB slots 6/7/8/9 (MSC keeps 2/3/4, EP0 0/1) */
		g_dep_acm_in = 9; g_dep_acm_out = 10; g_dep_hid_in = 13;
		g_slot_acm_rx = 6; g_slot_acm_tx = 7; g_slot_acm_notify = 8; g_slot_hid = 9;
		g_uac_slot_base = 10; g_uac_ac_iface = 4; g_uac_as_iface = 5;   /* usb=7: after the comp pool */
		g_acm_tx_buf = (uint8_t *)(comp_uncached + 0x200); g_acm_tx_phys = comp_phys + 0x200;
		g_acm_rx = (uint8_t *)(comp_uncached + 0x400); g_acm_rx_phys = comp_phys + 0x400;
		g_hid_buf = (uint8_t *)(comp_uncached + 0x600); g_hid_phys = comp_phys + 0x600;
		g_acm_notify_buf = (uint8_t *)(comp_uncached + 0x700); g_acm_notify_phys = comp_phys + 0x700;
		g_acm_scratch = (uint8_t *)(comp_uncached + 0x800);
		say("usb: comp: second buffer page for ACM/HID (MSC keeps the first)\n");
	}
	if (g_mode_audio) {
		vm_offset_t uac, uac_uncached;
		uint64_t uac_phys;

		if (kmem_alloc_contig(kernel_map, &uac, GAD_PAGE, 0, 0, 0,
			KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			say("usb: uac: no page for the iso buffers\n");
			return;
		}
		uac_phys = kvtophys(uac);
		uac_uncached = uac_phys ? ml_io_map_unmappable(uac_phys, GAD_PAGE, VM_WIMG_WCOMB) : 0;
		if (uac_uncached == 0) {
			say("usb: uac: the iso page could not be mapped\n");
			return;
		}
		memset((void *)uac_uncached, 0, GAD_PAGE);
		for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
			g_uac_bufs[i] = (uint8_t *)(uac_uncached + i * 256);
			g_uac_bufs_phys[i] = uac_phys + i * 256;
		}
		say("usb: uac: iso buffers on a second page (4 x %u bytes)\n", UAC_EP_MPS);
		if (g_usb_mode == 8) {
			for (uint32_t i = 0; i < UAC_ISO_TRBS; i++) {
				g_uac_in_bufs[i] = (uint8_t *)(uac_uncached + 0x400 + i * 256);
				g_uac_in_bufs_phys[i] = uac_phys + 0x400 + i * 256;
			}
			g_uac_in_trbs = (struct dwc3_trb *)(uac_uncached + 0x800);
			g_uac_in_trbs_phys = uac_phys + 0x800;
			say("usb: uac: capture buffers/TRBs on the same page (bufs 0x400, TRBs 0x800)\n");
		}
	}
	if (g_mode_ecm) {
		vm_offset_t ecm, ecm_uncached;
		uint64_t ecm_phys;

		if (kmem_alloc_contig(kernel_map, &ecm, GAD_PAGE, 0, 0, 0,
			KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			say("usb: ecm: no page for the frame buffers\n");
			return;
		}
		ecm_phys = kvtophys(ecm);
		ecm_uncached = ecm_phys ? ml_io_map_unmappable(ecm_phys, GAD_PAGE, VM_WIMG_WCOMB) : 0;
		if (ecm_uncached == 0) {
			say("usb: ecm: the frame page could not be mapped\n");
			return;
		}
		memset((void *)ecm_uncached, 0, GAD_PAGE);
		g_ecm_rx_buf = (uint8_t *)ecm_uncached;
		g_ecm_rx_phys = ecm_phys;
		g_ecm_tx_buf = (uint8_t *)(ecm_uncached + 0x600);
		g_ecm_tx_phys = ecm_phys + 0x600;
		say("usb: ecm: frame bounce on its own page (rx@0, tx@0x600, 1514B frames)\n");
	}
	if (g_usb_mode == 3 || g_usb_mode == 5 || g_usb_mode == 7) {
		acm_devfs_init();
	}
	if (g_mode_audio) {
		uac_devfs_init();
	}
	if (g_mode_ecm) {
		ecm_net_attach();
	}
	if (g_usb_mode == 4 || g_usb_mode == 5 || g_usb_mode == 7) {
		hid_devfs_init();
	}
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
 *   QUSB2 efuse tuning + its power_on PLL-override/autoresume bits, the stock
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
#define QMP_COM_TYPEC_VAL   (1u << 0)   /* SW_PORTSELECT_VAL (phy-qcom-qmp-combo.c:69) */
#define QMP_COM_TYPEC_MUX   (1u << 1)   /* SW_PORTSELECT_MUX (:70) */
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
	{   /* lane select from the typec probe sample (qmp_combo_com_init in
	    * phy-qcom-qmp-combo.c:3803-3807): MUX always, VAL when reversed */
		int orient = hakios_typec_orientation();

		wr(phy + QMP_COM_TYPEC_CTRL, QMP_COM_TYPEC_MUX | (orient == 1 ? QMP_COM_TYPEC_VAL : 0u));
		if (orient == 1) {
			say("dwc3: phy flipped (typec orient 1)\n");
		} else if (orient == 0) {
			say("dwc3: phy normal lane (typec orient 0)\n");
		} else {
			say("dwc3: phy typec orient unknown, normal lane kept\n");
		}
	}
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

	if (!PE_parse_boot_argn("usb", &asked, sizeof(asked)) || asked <= 0) {	/* off: absent, 0, or negative typo */
		return;
	}
	g_usb_mode = asked >= 9 ? 9 : asked >= 8 ? 8 : asked >= 7 ? 7 : asked == 6 ? 6 : asked == 5 ? 5 : asked == 4 ? 4 : asked == 3 ? 3 : 2;
	g_mode_audio = (g_usb_mode == 6 || g_usb_mode == 7 || g_usb_mode == 8);
	g_mode_ecm = (g_usb_mode == 9);
	if ((g_usb_mode == 3 || g_usb_mode == 5 || g_usb_mode == 7) &&
	    PE_parse_boot_argn("acm_console", &g_acm_console, sizeof(g_acm_console)) && g_acm_console) {
		say("usb: acm: kernel console mirrors to /dev/dwc3-acm here (acm_console=1)\n");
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
