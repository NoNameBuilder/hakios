/*
 * The NFC controller, probed: an NXP PN547-family part on SE2's I2C, as the stock device tree
 * describes it twice over -- "qcom,nq-nci" nq@28 (reg 0x28) and Samsung's "pn547" pn547@2B
 * (reg 0x2b), in every DTBO overlay, on the same pins: SDA/SCL gpio34/35 (qupv3_se2_i2c_active,
 * function qup02), irq gpio37, ven gpio12, firm gpio36, clkreq gpio31, esepwr gpio94 and, on the
 * pn547 node only, pvdd gpio65. No supply is named on either node: power is ven (and, for the
 * pn547 driver, a regulator "pn547,nfc_pvdd" that the node never supplies and the driver tolerates
 * missing, Android pn547.c:1310-1315).
 *
 * This tree has no GENI I2C driver, so the probe borrows the two bus pins by hand for the
 * transaction (board/i2c_gpio.h, as board/s2mpb03.c and board/haptic.c do) and gives them back
 * as found. nfc=1 stops at the acknowledgement poll; nfc=2 goes one sourced step further -- the
 * smallest NCI conversation, CORE_RESET then CORE_INIT or its reset notification, framed and
 * parsed exactly as Android's in-kernel nq-nci check does (drivers/nfc/nq-nci.c nfcc_hw_check and
 * get_nfcc_hw_info). No register map is taken from pn544, a different chip, and no NCI session is
 * opened: identification only. nfc=2 continues past it: RF_DISCOVER_MAP, one RF_DISCOVER
 * polling round read down to its LAST notification (or the sourced 5 s bound), RF_DEACTIVATE,
 * and /dev/hakios-nfc made over whatever answered (read the queued frames, write raw ones).
 *
 * Power, from Android's pn547.c power-on (its ioctl case 1: firm low, ven high, 5 ms). esepwr,
 * pvdd and clkreq are not asserted: their roles in the pn547 sequence are not in that driver
 * (esepwr is the eSE's, pn547.c:694 clears it where it appears), so the probe reads their levels
 * and leaves them.
 *
 *   nfc=1   power on, try both DT addresses (0x28, 0x2b) for an I2C acknowledgement, print the
 *           pins' levels, power off. Which address answers says which stock node is the chip.
 *           Neither answering is said plainly: the chip is absent, unpowered, or on neither
 *           address the overlays name.
 *   nfc=2   ven pulse, CORE_RESET to the answering address, irq37 polled (90 ms, Android's
 *           MAX_IRQ_WAIT_TIME), response read in two transactions, then CORE_INIT when the
 *           reset response carries the 3-byte NCI 1.0 payload, else the reset notification,
 *           and the chip/ROM/firmware tail printed (`nfc: NCI <ver> mfr <x> chip <x> ...'),
 *           then the discovery round above and the node. Any surprise: a token, the raw bytes.
 *   nfc=3   as =2, plus activation: when a target answers, RF_DISCOVER_SELECT for the first
 *           one and the RF_INTF_ACTIVATED notification's conn id kept (token `nfc: active
 *           conn <id> intf <n> tech <t>'); no ending deactivate is sent, userland DATA writes
 *           are stamped with that conn id, and the last close of /dev/hakios-nfc sends
 *           RF_DEACTIVATE sleep. =2 sends no SELECT and deactivates at the round's end.
 *   nfc=4   as =3, plus tokens: on ACTIVATED the per-tech parameters (A atqa/sak/uid, B atqb,
 *           F idm/system, V uid, ISO-DEP ats/attrib, NFC-DEP atr), bounds-checked, and each
 *           DATA write's payload length. =3 prints none of it. The frame buffer also grows
 *           to a full wire frame (258 B): DATA packets over the old 64 B were dropped and
 *           left the chip desynced mid-payload.
 *   nfc>=3  after a successful activation the probe thread stops idling in its park and
 *           polls the irq pin (profile field, gpio37 on this SoC) every 5 ms, draining
 *           whole frames into the ring as the NFCC raises it -- unsolicited DATA no
 *           longer waits for the next write. The drain thread is then the only reader:
 *           write() sends and returns, its answers are queued by the drain. The last
 *           close still sleeps the target, and the thread then powers off. A ring
 *           somebody has not drained pauses the drain (frame left unread in the chip).
 *           RF_FIELD_INFO notifications (61 07: one status octet, bit0 = a remote
 *           endpoint's operating field is on) arriving in the drain, the no-active
 *           write drain or the discovery wait are parsed where they arrive: the
 *           state is kept, said for the first 8, and the frame still queued whole.
 *           The spec frame carries no technology byte (status octet only), so the
 *           token's tech is the activated connection's tech/mode byte saved at
 *           activation (255 = none activated yet). Activation-complete also sends
 *           CORE_SET_POWER_SUB_STATE switched-on (full power, 20 09 01 00) once,
 *           fail-soft: a refused or unanswered command is a token, the activation
 *           stands (no rollback of discovery/activation, as nfc_deactivate's
 *           ending is a token, never a failure of the round).
 *           RF_DEACTIVATE notifications (61 06: type + reason) arriving in
 *           the drain are parsed beside FIELD_INFO: token, the active
 *           connection forgotten (mainline ntf handler ends the data
 *           exchange and leaves poll-active for every type), frame still
 *           queued whole -- the drain then ends and ven powers off.
 *           RF_DISCOVER (61 03) and RF_INTF_ACTIVATED (61 05) notifications
 *           reaching the drain are token-only parsed the same way (first 8
 *           each): the discovery loop and nfc_activated own those states,
 *           the drain only says and queues them whole.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <sys/board/input.h>
#include <miscfs/devfs/devfs.h>	/* devfs_make_node (board/torch.c) */
#include <sys/conf.h>			/* struct cdevsw, eno_* */
#include <sys/errno.h>
#include <sys/uio.h>			/* uiomove, uio_resid, uio_offset */

#include "kernel.h"
#include "board.h"
#include "log.h"

static int level;
static bool leaving;

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define TLMM_PHYS               (hakios_board()->pins.tlmm)
static vm_offset_t tlmm;
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"                    /* a pin's two registers, and the four things done with them */
#include "i2c_gpio.h"                /* the two lines, a bit, a byte, the bus taken and given back */

#define W (&hakios_board()->nfc)

static struct i2c_gpio bus;

/* True when a chip acknowledges its read address (one byte read, not acknowledged, as a probe) */
static bool
answers(unsigned address, bool *bus_taken)
{
	bool answered = false;

	*bus_taken = i2c_gpio_take(&bus);
	if (!*bus_taken) {
		say("nfc: the bus is not at rest: nothing driven\n");
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(address << 1 | 1))) {
		(void)i2c_gpio_read(&bus, false);
		answered = true;
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return answered;
}

/* A whole frame out (the address byte, then the bytes), every byte acknowledged */
static bool
write_frame(unsigned address, const uint8_t *bytes, unsigned count)
{
	bool ok = false;

	if (!i2c_gpio_take(&bus)) {
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(address << 1))) {
		ok = true;
		for (unsigned i = 0; i < count && ok; i++) {
			ok = i2c_gpio_write(&bus, bytes[i]);
		}
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return ok;
}

/* count bytes in, as one read transaction acknowledged on all but the last */
static bool
read_exact(unsigned address, uint8_t *bytes, unsigned count)
{
	bool ok = false;

	if (!i2c_gpio_take(&bus)) {
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(address << 1 | 1))) {
		ok = true;
		for (unsigned i = 0; i < count; i++) {
			bytes[i] = i2c_gpio_read(&bus, i + 1 < count);
		}
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return ok;
}

/* The chip raises irq when a frame waits (Android nq-nci.c's nfc_read waits for the gpio high,
 * :195-220); its kernel check bounds that wait at MAX_IRQ_WAIT_TIME, 90 ms (nq-nci.h:62) */
static bool
irq_ready_ms(unsigned ms)
{
	uint64_t deadline = now_us() + (uint64_t)ms * 1000;

	while (!gpio_get(W->irq)) {
		if (now_us() >= deadline) {
			return false;
		}
		sleep_ms(1);
	}
	return true;
}

static bool
irq_ready(void)
{
	return irq_ready_ms(90);
}

/* One NCI frame in, in two transactions as both Android's check and mainline's nxp-nci read do
 * (nq-nci.c:1037-1047; nxp-nci/i2c.c nxp_nci_i2c_nci_read): the 3-byte header, then payload.
 * No length prefix on this chip's I2C: the header's own plen byte says how much follows. */
static int
read_frame(unsigned address, uint8_t *frame, unsigned capacity)
{
	unsigned plen;

	if (!read_exact(address, frame, 3)) {
		return -1;
	}
	plen = frame[2];
	if (3 + plen > capacity) {
		say("nfc: frame too long: plen %u over the %u byte buffer\n", plen, capacity);
		return -1;
	}
	if (plen > 0 && !read_exact(address, frame + 3, plen)) {
		return -1;
	}
	return (int)(3 + plen);
}

static void
say_hex(const uint8_t *frame, int length)
{
	unsigned shown = length > 16 ? 16 : (unsigned)length;

	say("nfc: raw:");
	for (unsigned i = 0; i < shown; i++) {
		say(" %02x", frame[i]);
	}
	say("\n");
}

/* ---- /dev/hakios-nfc: frames in, raw frames out ----------------------------------------------
 * read() is board/torch.c's state word in front of board/dwc3.c's ACM ring drain: at offset 0 a
 * 24-byte counter header, then queued frames as a byte stream, 0 (EOF) when nothing is queued --
 * never a wait: the parked =2 thread is the poller, a reader to the end ends. write() is one raw
 * NCI frame through write_frame() above, validated the way mainline's send path frames it
 * (nci_send_cmd packs MT itself, net/nfc/nci/core.c:1390; a host sends CMD or DATA, never RSP/NTF):
 * plen must match the byte count, CMD only to GID 0x0..0x2 (CORE/RF_MGMT/NFCEE_MGMT). Whatever
 * answers joins the ring. Producers (the discovery thread, then a write caller) never run at
 * once -- the thread parks when the node is made -- so head/tail need no lock. */
#define NFC_RING_FRAMES                 8
#define NFC_FRAME_MAX                   258         /* header + a full plen byte: the largest frame the wire carries (DATA is sized by the ACTIVATED max-packet, often > 64) */
static uint8_t ring[NFC_RING_FRAMES][NFC_FRAME_MAX];
static uint16_t ring_len[NFC_RING_FRAMES];
static volatile unsigned ring_head, ring_tail;      /* frames in [tail, head) */
static unsigned ring_off, live_slave;               /* the reader's byte in the oldest frame; the answering address */
static unsigned active_conn, nfc_opens;             /* the activated connection's id (=3); open /dev handles */
static bool active_valid;
static bool field_on;                               /* RF_FIELD_INFO_NTF state (below): a remote field is on */
static unsigned active_tech;                        /* the ACTIVATED tech/mode byte; the field token's tech */
static bool active_tech_valid;
static unsigned cnt_field;                          /* FIELD_INFO notifications seen */
static unsigned cnt_disc_ntf, cnt_actv_ntf;           /* stray DISCOVER / ACTIVATED notifications in the drain */
static uint8_t nfcc_ifaces[4];                      /* INIT_RSP supported_rf_interfaces (v1); mainline list cap 4 */
static unsigned nfcc_num_ifaces;                    /* 0 = none captured (2.x path / truncated): map falls back */

static void nfc_deactivate(unsigned slave, uint8_t type);   /* below, after the look */
static bool nfc_field(const uint8_t *frame, int length);    /* below, before nfc_activated */
static uint32_t cnt_rx, cnt_dropped, cnt_writes, cnt_rejected, cnt_targets, cnt_status;

static void
ring_put(const uint8_t *frame, unsigned length)
{
	if (length > NFC_FRAME_MAX || ring_head - ring_tail >= NFC_RING_FRAMES) {
		cnt_dropped++;
		say("nfc: frame dropped (len %u, ring full or over %u bytes)\n", length, NFC_FRAME_MAX);
		return;
	}
	memcpy(ring[ring_head % NFC_RING_FRAMES], frame, length);
	ring_len[ring_head % NFC_RING_FRAMES] = (uint16_t)length;
	ring_head++;
	cnt_rx++;
}

struct nfc_counters {
	uint32_t rx, dropped, writes, rejected, targets, last_status, field_seen, field_state;
};

static int
nfc_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct nfc_counters counters = { cnt_rx, cnt_dropped, cnt_writes, cnt_rejected, cnt_targets, cnt_status, cnt_field, field_on ? 1 : 0 };
	int error = 0, moved = 0;

	if (uio_offset(uio) == 0) {
		long resid = (long)uio_resid(uio);
		int seg = resid < (long)sizeof(counters) ? (int)resid : (int)sizeof(counters);

		if (seg > 0) {
			error = uiomove((caddr_t)&counters, seg, uio);
			if (error) {
				return error;
			}
			moved = seg;
		}
	}
	while ((long)uio_resid(uio) > 0 && ring_tail != ring_head) {
		unsigned index = ring_tail % NFC_RING_FRAMES;
		long left = (long)uio_resid(uio);
		unsigned seg = ring_len[index] - ring_off;

		if ((long)seg > left) {
			seg = (unsigned)left;
		}
		error = uiomove((caddr_t)&ring[index][ring_off], (int)seg, uio);
		if (error) {
			break;
		}
		ring_off += seg;
		moved += (int)seg;
		if (ring_off == ring_len[index]) {
			ring_tail++;
			ring_off = 0;
		}
	}
	return moved ? 0 : error;
}

static uint8_t inject[258];         /* one frame: the 3-byte header and a full plen byte of payload */

static int
nfc_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	static uint8_t frame[NFC_FRAME_MAX];
	unsigned length = (unsigned)(long)uio_resid(uio), mt, gid;
	int error, reads;

	if (length < 3 || length > sizeof(inject)) {
		cnt_rejected++;
		say("nfc: write refused: %u bytes is not one frame (%u..%u)\n", length, 3, (unsigned)sizeof(inject));
		return EINVAL;
	}
	if ((error = uiomove((caddr_t)inject, (int)length, uio)) != 0) {
		return error;
	}
	mt = inject[0] >> 5;
	gid = inject[0] & 0x0f;
	if (inject[2] != length - 3 || (mt != 0 && mt != 1) || (mt == 1 && gid > 2)) {
		cnt_rejected++;
		say("nfc: write refused: mt %u gid %u plen %u for %u bytes (a host sends CMD to CORE/RF/NFCEE, or DATA)\n",
			mt, gid, inject[2], length);
		return EINVAL;
	}
	if (mt == 0 && !active_valid) {
		cnt_rejected++;
		say("nfc: DATA write refused: no active connection (=3 activation has not completed, or the last close deactivated it)\n");
		return EINVAL;
	}
	if (mt == 0) {
		/* The conn id is ours to stamp, not the writer's to guess: bits 7..4 (MT, PBF) stay as
		 * written, the low nibble becomes the activated connection (nci_send_data packs its
		 * header the same way, net/nfc/nci/data.c:171). */
		inject[0] = (uint8_t)((inject[0] & 0xf0) | (active_conn & 0x0f));
		if (level >= 4) {
			say("nfc: DATA len %u conn %u\n", length - 3, active_conn);
		}
	}
	if (live_slave == 0 || !write_frame(live_slave, inject, length)) {
		cnt_rejected++;
		say("nfc: write not acknowledged at %#x: %02x %02x %02x ...\n", live_slave, inject[0], inject[1], inject[2]);
		return EIO;
	}
	cnt_writes++;
	/* While a connection is active the probe thread's drain loop is the only frame reader
	 * (two readers' two-transaction reads would interleave header/payload), so a write here
	 * only sends: its RSP/NTF/DATA answers are drained async into the same ring. With no
	 * active connection (=2 shape) the write still drains synchronously as before. */
	if (!active_valid && irq_ready_ms(mt == 1 ? 5000 : 3000)) {     /* CMD: NCI_RF_DISC_TIMEOUT (nci_core.h:51); DATA exchange: NCI_DATA_TIMEOUT, net/nfc/nci/core.c:466 */
		for (reads = 0; reads < 4; reads++) {
			int got = read_frame(live_slave, frame, sizeof(frame));

			if (got <= 0) {
				break;
			}
			nfc_field(frame, got);
			ring_put(frame, (unsigned)got);
			if (!irq_ready_ms(90)) {
				break;
			}
		}
	}
	return 0;
}

static int
nfc_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	nfc_opens++;
	return 0;
}

/* The last close ends the activation a =3 run opened: RF_DEACTIVATE sleep, conn id forgotten.
 * A node nobody opened stays activated (the parked thread holds ven high either way). */
static int
nfc_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	if (nfc_opens > 0) {
		nfc_opens--;
	}
	if (nfc_opens == 0 && active_valid) {
		say("nfc: last close of /dev/hakios-nfc: RF_DEACTIVATE sleep\n");
		active_valid = false;   /* before DEACTIVATE: the drain loop sees this and stops, so it cannot steal the response */
		nfc_deactivate(live_slave, 1);
	}
	return 0;
}

static const struct cdevsw nfc_cdevsw = {
	.d_open = nfc_open, .d_close = nfc_close, .d_read = nfc_read, .d_write = nfc_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* Made only once a =2 run got through discovery; fail-soft: no node ends the run as the plain
 * look always did (nothing else depends on it) */
static bool
nfc_node(void)
{
	int major = cdevsw_add(-1, &nfc_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-nfc") == NULL) {
		say("nfc: /dev/hakios-nfc cannot be made\n");
		return false;
	}
	say("nfc: /dev/hakios-nfc: read = counter header, then queued frames (0 at the end); write = one raw NCI CMD/DATA frame\n");
	return true;
}

/* CORE_INIT_RSP v1 fixed header (mainline nci_core_init_rsp_1, nci.h:330-334):
 * status, nfcc_features le32, num_supported_rf_interfaces, then the interfaces
 * and the rsp_2 tail. The feature word bits are the spec NfccFeatures
 * (nci_packets.pdl:240-258, on disk in tmp/nfcfield2: bit0 discovery-frequency-
 * config, bit4 active-communication-mode, bit17 switched-off-state, bit18
 * switched-on-substates); mainline stores it whole (rsp.c:74) and branches on
 * none of it. Parse only; the token is the caller in nci_look. */
static bool
nfc_init_feat(const uint8_t *frame, int length, unsigned *feat, unsigned *num_if)
{
	if (length < 9 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x01 || frame[2] < 6 || length < 3 + (int)frame[2]) {
		return false;
	}
	*feat = frame[4] | (frame[5] << 8) | (frame[6] << 16) | ((unsigned)frame[7] << 24);
	*num_if = frame[8];
	return true;
}

/* CORE_RESET_RSP fields for the NCI 1.x layout (mainline nci_core_reset_rsp,
 * nci.h:324-328: status, nci_ver, config_status; the 2.x response is status only,
 * pdl CoreResetResponse, and mainline special-cases len 1 at rsp.c:36). PN547 takes
 * this path (plen 3 below). Missing tail bytes read 0. */
static bool
nfc_reset_fields(const uint8_t *frame, int length, unsigned *status, unsigned *ver, unsigned *cfgstat)
{
	if (length < 4 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x00) {
		return false;
	}
	*status = frame[3];
	*ver = frame[2] >= 2 && length >= 5 ? frame[4] : 0;
	*cfgstat = frame[2] >= 3 && length >= 6 ? frame[5] : 0;
	return true;
}

/* CORE_INIT_RSP v1 tail (mainline nci_core_init_rsp_2, nci.h:338-346, after status +
 * features + num_ifaces + interfaces): max_logical_connections, max_routing_table_size,
 * max_ctrl_pkt_payload_len, max_size_for_large_params, manufact_id, manufact_specific.
 * Only the ctrl packet size is exposed here (token at the caller): this generation has
 * no max-data-packet field (that is the v2 struct only, nci.h:355). */
static bool
nfc_init_tail(const uint8_t *frame, int length, unsigned *ctrl_max)
{
	unsigned num;

	if (length < 9 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x01) {
		return false;
	}
	num = frame[8];
	if (frame[2] < 6 + num + 4 || length < 3 + (int)frame[2] || length < 13 + (int)num) {
		return false;
	}
	*ctrl_max = frame[12 + num];
	return true;
}

/* Status byte of a CORE-group response (40 <oid> <status>...): the token-then-check
 * shape every other command site in this file already uses inline (DISCOVER_MAP,
 * DISCOVER, SELECT, DEACTIVATE, SET_POWER). CORE_INIT was the one site folding the
 * status into its guard, so a refusal read as a generic not-understood. */
static bool
nfc_rsp_status(const uint8_t *frame, int length, uint8_t oid, unsigned *status)
{
	if (length < 4 || (frame[0] & 0xe0) != 0x40 || frame[1] != oid) {
		return false;
	}
	*status = frame[3];
	return true;
}

/* nfc=2: CORE_RESET, then CORE_INIT or the reset notification, as Android's in-kernel check does
 * (nq-nci.c nfcc_hw_check :927-1060, get_nfcc_hw_info :816-925): ven 10 ms three ways round,
 * reset command 20 00 01 00 (keep-config), the irq-polled response, and the hw tail that check
 * reads back -- chip, ROM, firmware major/minor are the frame's last four bytes (nq-nci.h:63-66),
 * manufact_id the byte before them in an init response, payload offset 3 in a reset notification
 * (mainline nci.h nci_core_reset_ntf). No discovery of its own: nfc_discover() below runs
 * the one polling round on the address this answers at. */
static bool
nci_look(unsigned *slave_out)
{
	static const uint8_t reset_cmd[] = { 0x20, 0x00, 0x01, 0x00 };
	static const uint8_t init_cmd[] = { 0x20, 0x01, 0x00 };
	static uint8_t frame[64];
	bool taken;
	unsigned slave = W->address, other = (W->address == 0x28 ? 0x2b : 0x28);
	unsigned plen, total, manufact, nci_ver = 0, feat = 0, num_if = 0, rst_status = 0, cfgstat = 0, ctrl_max = 0, init_status = 0;
	int length;

	bus.sda = W->sda;
	bus.scl = W->scl;
	say("nfc: NCI look: ven pulse (10 ms, three ways, Android's check), then CORE_RESET\n");
	gpio_output(W->firm, false, PULL_NONE, 2);
	gpio_output(W->ven, true, PULL_NONE, 2);
	sleep_ms(10);
	gpio_set(W->ven, false);
	sleep_ms(10);
	gpio_set(W->ven, true);
	sleep_ms(10);
	if (!answers(slave, &taken)) {
		if (!answers(other, &taken)) {
			say("nfc: NCI look: no chip answers at %#x or %#x, nothing sent\n", slave, other);
			return false;
		}
		say("nfc: NCI look: profile address %#x silent; %#x answers (the other stock node)\n", slave, other);
		slave = other;
	}
	if (!write_frame(slave, reset_cmd, sizeof(reset_cmd))) {
		say("nfc: NCI look: CORE_RESET not acknowledged at %#x\n", slave);
		return false;
	}
	if (!irq_ready()) {
		say("nfc: NCI look: no irq within 90 ms of CORE_RESET\n");
		return false;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length < 6 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x00) {
		say("nfc: NCI look: reset response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
		return false;
	}
	plen = frame[2];
	nfc_reset_fields(frame, length, &rst_status, &nci_ver, &cfgstat);
	say("nfc: CORE_RESET rsp status %02x nci_ver %02x cfgstat %02x plen %u\n", rst_status, nci_ver, cfgstat, plen);
	if (rst_status != 0) {
		return false;
	}
	if (plen == 3) {	/* the NCI 1.0 payload: CORE_INIT next (nq-nci.h:61) */
		if (!write_frame(slave, init_cmd, sizeof(init_cmd)) || !irq_ready()) {
			say("nfc: NCI look: CORE_INIT not answered\n");
			return false;
		}
		length = read_frame(slave, frame, sizeof(frame));
		if (length < 6 || !nfc_rsp_status(frame, length, 0x01, &init_status)) {
			say("nfc: NCI look: init response not understood (len %d)\n", length);
			if (length > 0) {
				say_hex(frame, length);
			}
			return false;
		}
		cnt_status = init_status;
		say("nfc: CORE_INIT rsp status %02x\n", init_status);
		if (init_status != 0) {
			if (length > 0) {
				say_hex(frame, length);
			}
			return false;
		}
		total = 3 + frame[2];
		manufact = total >= 5 ? frame[total - 5] : 0;
		if (nfc_init_feat(frame, length, &feat, &num_if)) {
			unsigned room = length > 9 ? (unsigned)length - 9 : 0;

			nfcc_num_ifaces = num_if < room ? num_if : room;
			if (nfcc_num_ifaces > (unsigned)sizeof(nfcc_ifaces)) {
				nfcc_num_ifaces = (unsigned)sizeof(nfcc_ifaces);
			}
			for (unsigned i = 0; i < nfcc_num_ifaces; i++) {
				nfcc_ifaces[i] = frame[9 + i];
			}
			say("nfc: core ver %02x feat %08x ifaces %u\n", nci_ver, feat, num_if);
		} else {
			say("nfc: core ver %02x feat truncated (len %d): discovery continues\n", nci_ver, length);
		}
		if (nfc_init_tail(frame, length, &ctrl_max)) {
			say("nfc: core mtu ctrl %u\n", ctrl_max);
		} else {
			say("nfc: core mtu truncated (len %d): discovery continues\n", length);
		}
	} else {	/* NCI 2.x parts answer the reset with a notification instead */
		if (!irq_ready()) {
			say("nfc: NCI look: no reset notification within 90 ms\n");
			return false;
		}
		length = read_frame(slave, frame, sizeof(frame));
		if (length < 6 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x00) {
			say("nfc: NCI look: reset notification not understood (len %d)\n", length);
			if (length > 0) {
				say_hex(frame, length);
			}
			return false;
		}
		total = 3 + frame[2];
		manufact = length >= 7 ? frame[6] : 0;
	}
	*slave_out = slave;
	if (total >= 7 && total <= (unsigned)length) {
		say("nfc: NCI %02x mfr %02x chip %02x rom %02x fw %02x.%02x at %#x\n",
			nci_ver, manufact, frame[total - 4], frame[total - 3],
			frame[total - 2], frame[total - 1], slave);
	} else {
		say("nfc: NCI look: hw info tail missing (len %d): discovery continues\n", length);
	}
	say_hex(frame, length);
	return true;
}

/* RF_DEACTIVATE, as a helper because two endings send it: the discovery round's (discovery mode
 * while still polling empty, sleep mode after a reported target at =2) and the last close of
 * /dev/hakios-nfc's (sleep, =3). 21 06 01 <type> (nci.h deactivation types; mainline
 * nci_rf_deactivate_req, core.c:333). The response bound stays the 90 ms irq bound, not
 * mainline's NCI_RF_DEACTIVATE_TIMEOUT 30000 (nci_core.h:53): a token either way, non-fatal. */
static void
nfc_deactivate(unsigned slave, uint8_t type)
{
	static uint8_t frame[NFC_FRAME_MAX];
	uint8_t deactivate_cmd[] = { 0x21, 0x06, 0x01, type };
	int length;

	say("nfc: RF_DEACTIVATE: %s\n", type == 0 ? "idle mode" : type == 1 ? "sleep mode" : type == 2 ? "sleep-af mode" : "discovery mode");
	if (!write_frame(slave, deactivate_cmd, sizeof(deactivate_cmd)) || !irq_ready()) {
		say("nfc: RF_DEACTIVATE not answered (90 ms bound)\n");
		return;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length >= 4 && (frame[0] & 0xe0) == 0x40 && frame[1] == 0x06) {
		cnt_status = frame[3];
		say("nfc: RF_DEACTIVATE rsp status %02x\n", frame[3]);
		ring_put(frame, (unsigned)length);
	} else {
		say("nfc: RF_DEACTIVATE response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
	}
}

/* CORE_SET_POWER_SUB_STATE (20 09: CORE group OID 9): one octet, the power state --
 * 0x00 SWITCHED_ON_STATE is full power; 0x01..0x03 are the switched-on substates (the
 * screen-off states: Android's power-state words name substate 1 "screen off, unlocked").
 * Sent once on the activation-complete path in nfc_discover below, with 0x00 (this driver
 * runs screen-on, so full power is the sourced value). Fail-soft exactly as nfc_deactivate
 * is: a token, the understood response queued, and never a rollback -- discovery and
 * activation already landed before this is sent. The 90 ms bound is nfc_deactivate's
 * ponytail (mainline's NCI_CMD_TIMEOUT is 5000, nci_core.h:54), token either way. */
static void
nfc_set_power(unsigned slave)
{
	static uint8_t frame[NFC_FRAME_MAX];
	static const uint8_t power_cmd[] = { 0x20, 0x09, 0x01, 0x00 };   /* SWITCHED_ON_STATE: full power */
	int length;

	say("nfc: CORE_SET_POWER_SUB_STATE: switched-on (full power)\n");
	if (!write_frame(slave, power_cmd, sizeof(power_cmd)) || !irq_ready()) {
		say("nfc: CORE_SET_POWER_SUB_STATE not answered (90 ms bound): activation stands\n");
		return;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length >= 4 && (frame[0] & 0xe0) == 0x40 && frame[1] == 0x09) {
		cnt_status = frame[3];
		say("nfc: CORE_SET_POWER_SUB_STATE rsp status %02x\n", frame[3]);
		ring_put(frame, (unsigned)length);
	} else {
		say("nfc: CORE_SET_POWER_SUB_STATE response not understood (len %d): activation stands\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
	}
}

/* =4: the ACTIVATED notification's per-tech parameters, read at mainline's offsets
 * (net/nfc/nci/ntf.c's extractors, called by its activation handler for exactly these techs:
 * passive poll A/B/F/V and listen; active-poll modes fall to raw hex here -- mainline errors
 * on them). Every inner length is checked against the tech-params boundary before it is
 * printed: a field that overruns it is the `params short` token, never a read past the frame.
 * The activation-params tail (past tech params + the 4 exchange bytes) follows the interface:
 * ISO-DEP rats/attrib (A/B), NFC-DEP atr_res (A/F passive) -- len byte, then the bytes. */
static void
say_hexpart(const uint8_t *bytes, unsigned count)
{
	for (unsigned i = 0; i < count; i++) {
		say(" %02x", bytes[i]);
	}
}

static void
nfc_params(const uint8_t *frame, int length)
{
	const uint8_t *p = frame + 10;
	unsigned plen = frame[9], tech = frame[6], intf = frame[4];

	if (10 + plen > (unsigned)length) {
		say("nfc: params short (tech-params %u over frame len %d)\n", plen, length);
		return;
	}
	switch (tech) {
	case 0: {   /* NFC_A passive poll: sens_res le16, nfcid1_len, nfcid1, sel_res_len, sel_res */
		unsigned idlen, saklen;

		if (plen < 3 || 3 + p[2] + 1 > plen) {
			say("nfc: A params short (atqa/uid overruns %u bytes)\n", plen);
			break;
		}
		idlen = p[2];
		saklen = p[3 + idlen];
		if ((saklen != 0 && 3 + idlen + 2 > plen)) {
			say("nfc: A params short (sak overruns %u bytes)\n", plen);
			break;
		}
		say("nfc: A atqa %02x%02x sak", p[0], p[1]);
		if (saklen != 0) {
			say(" %02x", p[4 + idlen]);
		} else {
			say(" -");
		}
		say(" uid");
		if (idlen == 0) {
			say(" -");
		} else {
			say_hexpart(p + 3, idlen);
		}
		say("\n");
		break;
	}
	case 1:     /* NFC_B passive poll: sensb_res_len, sensb_res */
		if (plen < 1 || 1 + p[0] > plen) {
			say("nfc: B params short (atqb overruns %u bytes)\n", plen);
			break;
		}
		say("nfc: B atqb");
		if (p[0] == 0) {
			say(" -");
		} else {
			say_hexpart(p + 1, p[0]);
		}
		say("\n");
		break;
	case 2: {   /* NFC_F passive poll: bit_rate, sensf_res_len, sensf_res (IDm, system code, ...) */
		unsigned idm;

		if (plen < 2 || 2 + p[1] > plen) {
			say("nfc: F params short (sensf overruns %u bytes)\n", plen);
			break;
		}
		idm = p[1] < 8 ? p[1] : 8;
		say("nfc: F bitrate %u idm", p[0]);
		if (idm == 0) {
			say(" -");
		} else {
			say_hexpart(p + 2, idm);
		}
		if (p[1] >= 10) {
			say(" system");
			say_hexpart(p + 10, 2);
		}
		say("\n");
		break;
	}
	case 6:     /* NFC_V passive poll: reserved, dsfid, uid[8] */
		if (plen < 10) {
			say("nfc: V params short (uid overruns %u bytes)\n", plen);
			break;
		}
		say("nfc: V dsfid %02x uid", p[1]);
		say_hexpart(p + 2, 8);
		say("\n");
		break;
	default:    /* listen modes and anything else: the raw tech-params hex */
		say("nfc: tech %02x params", tech);
		if (plen == 0) {
			say(" -");
		} else {
			say_hexpart(p, plen);
		}
		say("\n");
		break;
	}
	if ((intf == 2 && (tech == 0 || tech == 1)) || (intf == 3 && (tech == 0 || tech == 2))) {
		unsigned at = 10 + plen + 3;    /* past tech params and the exchange-tech/tx/rx bytes: the len byte */
		unsigned alen, avail, shown;

		if (at >= (unsigned)length) {
			say("nfc: params short (no activation-params len)\n");
			return;
		}
		alen = frame[at];
		avail = (unsigned)length - (at + 1);
		shown = alen < avail ? alen : avail;
		if (intf == 2) {
			say("nfc: ISO-DEP %s len %u", tech == 0 ? "ats" : "attrib", alen);
		} else {
			say("nfc: NFC-DEP atr len %u", alen);
		}
		if (shown == 0) {
			say(" -");
		} else {
			say_hexpart(frame + at + 1, shown);
		}
		if (shown < alen) {
			say(" (params short)");
		}
		say("\n");
	}
}

/* An RF_FIELD_INFO notification (61 07): the payload is one octet only -- RF Field Status
 * (NCI Table 21/22: bit0 set = an operating field generated by a remote NFC endpoint, clear
 * = none; NXP's header says the same size, NCI_CORE_PARAM_SIZE_RF_FIELD_NTF 0x01). There is
 * no technology byte in the frame, so the token's tech is the activated connection's
 * tech/mode byte saved by nfc_activated below (255 = nothing activated yet). Said for the
 * first 8 (the count-and-stop idiom of haptic's TOLD_EVENTS): a field toggling in listen
 * mode must not fill the log. Returns true when the frame was one; callers still queue it
 * whole, exactly as every other frame. */
static bool
nfc_field(const uint8_t *frame, int length)
{
	if (length < 4 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x07 || frame[2] < 1 || length < 3 + (int)frame[2]) {
		return false;
	}
	field_on = (frame[3] & 1) != 0;
	cnt_field++;
	if (cnt_field <= 8) {
		say("nfc: field %s tech %u\n", field_on ? "on" : "off", active_tech_valid ? active_tech : 255);
	}
	return true;
}

/* An RF_DEACTIVATE notification (61 06): two octets, deactivation type + reason (spec
 * DeactivationType/DeactivationReason; mainline nci.h:159-162 types, :528-531 the
 * {type,reason} ntf). Mainline handler (ntf.c:915) completes any data exchange
 * with -EIO and moves out of poll-active for every type, so the connection is dead
 * here too: clear active_valid -- the drain loop ends, the caller powers ven off,
 * the same ending the last close takes. The frame is still queued whole. */
static bool
nfc_deact_ntf(const uint8_t *frame, int length)
{
	if (length < 5 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x06 || frame[2] < 2 || length < 3 + (int)frame[2]) {
		return false;
	}
	say("nfc: deactivate %u reason %u: active connection gone\n", frame[3], frame[4]);
	active_valid = false;
	return true;
}

/* Token-only parses for RF_DISCOVER (61 03) and RF_INTF_ACTIVATED (61 05) notifications
 * reaching the drain, where they were queued silent before. Shapes are the spec
 * packets (nci_packets.pdl:582-589, :659-673) = mainline structs (nci.h:459-473,
 * :496-512): discover = id, protocol, tech/mode, params len, params, ntf-type last,
 * bounds exactly the discovery loop; activated = disc id, intf, protocol, tech,
 * max packet, credits, params len, params, bounds exactly nfc_activated. Said for
 * the first 8 each (FIELD_INFO idiom). No state moves: discovery/activation state is
 * owned by the discovery loop and nfc_activated; callers still queue the frame whole. */
static bool
nfc_disc_ntf(const uint8_t *frame, int length)
{
	if (length < 8 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x03 || length != 3 + 4 + (int)frame[6] + 1) {
		return false;
	}
	cnt_disc_ntf++;
	if (cnt_disc_ntf <= 8) {
		say("nfc: discover ntf rfstate %u entries %u\n", frame[7 + frame[6]], frame[6]);
	}
	return true;
}

static bool
nfc_actv_ntf(const uint8_t *frame, int length)
{
	if (length < 10 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x05 || length < 14 + (int)frame[9]) {
		return false;
	}
	cnt_actv_ntf++;
	if (cnt_actv_ntf <= 8) {
		say("nfc: activated disc %u iface %u proto %02x\n", frame[3], frame[4], frame[5]);
	}
	return true;
}

/* An RF_INTF_ACTIVATED notification (61 05): the conn id is the header's low nibble (mainline
 * creates the RF conn at the static id 0 on the select response, rsp.c:240; the nibble is read
 * regardless), intf/protocol/tech/max-packet/credits the first payload bytes (nci.h
 * nci_rf_intf_activated_ntf; net/nfc/nci/ntf.c's handler). Queued whole like every frame. */
static bool
nfc_activated(const uint8_t *frame, int length)
{
	if (length < 10 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x05 || length < 14 + (int)frame[9]) {
		return false;
	}
	active_conn = frame[0] & 0x0f;
	active_valid = true;
	active_tech = frame[6];
	active_tech_valid = true;
	say("nfc: activated disc %u conn %u intf %u tech %02x (protocol %02x, max packet %u, credits %u)\n",
		frame[3], active_conn, frame[4], frame[6], frame[5], frame[7], frame[8]);
	if (level >= 4) {
		nfc_params(frame, length);
	}
	ring_put(frame, (unsigned)length);
	return true;
}

/* Activation is a host command, not automatic: discovery notifications leave the NFCC in
 * wait-for-host-select (ntf.c nci_rf_discover_ntf_packet), and only RF_DISCOVER_SELECT
 * (21 04 id/protocol/interface, interface by protocol per nci_rf_discover_select_req,
 * core.c:307 -- ours passes the protocol the target itself reported) moves it to send the
 * activation notification, awaited within NCI_RF_DISC_SELECT_TIMEOUT (nci_core.h:52). One
 * exception read first: an NFCC that activated a lone target on its own has that notification
 * already queued (ntf.c's "activated automatically" poll case), so a frame waiting in the
 * 90 ms bound is taken as the activation if it is one, and queued if it is not. */
static bool
nfc_activate(unsigned slave, unsigned id, unsigned protocol)
{
	static uint8_t frame[NFC_FRAME_MAX];
	unsigned interface = protocol == 4 ? 2 : protocol == 5 ? 3 : 1;   /* ISO_DEP / NFC_DEP / FRAME */
	uint8_t select_cmd[] = { 0x21, 0x04, 0x03, (uint8_t)id, (uint8_t)protocol, (uint8_t)interface };
	int length;

	if (irq_ready_ms(90)) {
		length = read_frame(slave, frame, sizeof(frame));
		if (length > 0 && nfc_activated(frame, length)) {
			say("nfc: the target activated itself, no SELECT sent\n");
			return true;
		}
		if (length > 0) {
			say("nfc: a frame was already waiting before SELECT; queued, SELECT follows\n");
			ring_put(frame, (unsigned)length);
		}
	}
	say("nfc: RF_DISCOVER_SELECT id %u protocol %02x interface %u\n", id, protocol, interface);
	if (!write_frame(slave, select_cmd, sizeof(select_cmd)) || !irq_ready_ms(5000)) {
		say("nfc: RF_DISCOVER_SELECT not answered within 5000 ms\n");
		return false;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length < 4 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x04) {
		say("nfc: RF_DISCOVER_SELECT response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
		return false;
	}
	cnt_status = frame[3];
	say("nfc: RF_DISCOVER_SELECT rsp status %02x\n", frame[3]);
	if (frame[3] != 0) {
		return false;
	}
	ring_put(frame, (unsigned)length);
	if (!irq_ready_ms(5000)) {
		say("nfc: no RF_INTF_ACTIVATED notification within 5000 ms (NCI_RF_DISC_SELECT_TIMEOUT)\n");
		return false;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length <= 0 || !nfc_activated(frame, length)) {
		say("nfc: activation notification not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
			ring_put(frame, (unsigned)length);
		}
		return false;
	}
	return true;
}

/* RF_DISCOVER_MAP frame built from the INIT_RSP interface list, in mainline shape
 * (nci_init_complete_req, net/nfc/nci/core.c:180: per supported interface, ISO_DEP ->
 * {proto ISO_DEP, poll|listen, intf ISO_DEP}, NFC_DEP likewise, FRAME skipped as the
 * default mapping, capped at NCI_MAX_NUM_MAPPING_CONFIGS 10, nci.h:22; entry struct
 * disc_map_config {rf_protocol, mode, rf_interface}, nci.h:269-273; spec
 * MappingConfiguration, nci_packets.pdl:495-504). Wire values are those defines:
 * proto ISO_DEP 0x04 / NFC_DEP 0x05 (nci.h:112-113), intf 0x02/0x03 (:119-120), mode
 * poll|listen 0x03 (:150-151) -- proto is intf+2 for both. Returns the entry count
 * (0 = nothing mappable: the caller sends the old hardcoded bytes instead). The full
 * frame incl. header is written to out (caller buffer >= 4 + 3*10). */
static unsigned
nfc_map_build(const uint8_t *ifaces, unsigned count, uint8_t *out)
{
	unsigned n = 0;

	for (unsigned i = 0; i < count; i++) {
		if (ifaces[i] != 0x02 && ifaces[i] != 0x03) {
			continue;
		}
		out[4 + 3 * n] = (uint8_t)(ifaces[i] + 2);
		out[5 + 3 * n] = 0x03;
		out[6 + 3 * n] = ifaces[i];
		n++;
		if (n == 10) {
			break;
		}
	}
	if (n > 0) {
		out[0] = 0x21;
		out[1] = 0x00;
		out[2] = (uint8_t)(1 + 3 * n);
		out[3] = (uint8_t)n;
	}
	return n;
}

/* One RF discovery round, on the address CORE_RESET/INIT answered at: RF_DISCOVER_MAP with
 * mainline's default table (net/nfc/nci/core.c nci_init_complete_req: ISO_DEP and NFC_DEP, each
 * poll|listen, to their interfaces), then RF_DISCOVER with A/B/F passive poll at frequency 1
 * (nci_rf_discover_req there), the notifications collected until LAST or the sourced 5 s bound
 * (NCI_RF_DISC_TIMEOUT, nci_core.h:51), and RF_DEACTIVATE to end it -- sleep mode when a target
 * was reported, discovery mode when the loop was still running empty (nci.h's deactivation
 * types; mainline's stop_poll uses idle mode for the same ending). Frame bytes are wire literals
 * of the packed structs (opcode_pack(1, oid) + MT<<5): 21 00 map, 21 03 discover, 21 04 select (=3 only),
 * 21 06 deactivate. `activate` (=3) swaps the ending deactivate for nfc_activate() above
 * when a target was reported; =2's endings are unchanged. */
static bool
nfc_discover(unsigned slave, bool activate)
{
	static const uint8_t map_default[] = { 0x21, 0x00, 0x07, 0x02, 0x04, 0x03, 0x02, 0x05, 0x03, 0x03 };
	static uint8_t map_cmd[4 + 3 * 10];
	unsigned map_count, map_len;
	static const uint8_t disc_cmd[] = { 0x21, 0x03, 0x07, 0x03, 0x00, 0x01, 0x01, 0x01, 0x02, 0x01 };
	static uint8_t frame[NFC_FRAME_MAX];
	uint64_t deadline;
	unsigned targets = 0;
	bool complete = false;
	unsigned first_id = 0, first_proto = 0;
	int length;

	live_slave = slave;
	map_count = nfc_map_build(nfcc_ifaces, nfcc_num_ifaces, map_cmd);
	if (map_count > 0) {
		map_len = 4 + 3 * map_count;
		say("nfc: discover map built %u\n", map_count);
	} else {
		memcpy(map_cmd, map_default, sizeof(map_default));
		map_len = sizeof(map_default);
		say("nfc: discover map default\n");
	}
	if (!write_frame(slave, map_cmd, map_len) || !irq_ready()) {
		say("nfc: RF_DISCOVER_MAP not answered at %#x\n", slave);
		return false;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length < 4 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x00) {
		say("nfc: RF_DISCOVER_MAP response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
		return false;
	}
	cnt_status = frame[3];
	say("nfc: RF_DISCOVER_MAP rsp status %02x\n", frame[3]);
	if (frame[3] != 0) {
		return false;
	}
	ring_put(frame, (unsigned)length);
	say("nfc: RF_DISCOVER: A/B/F passive poll, frequency 1 each\n");
	if (!write_frame(slave, disc_cmd, sizeof(disc_cmd)) || !irq_ready_ms(5000)) {
		say("nfc: RF_DISCOVER not answered within 5000 ms (NCI_RF_DISC_TIMEOUT)\n");
		return false;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length < 4 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x03) {
		say("nfc: RF_DISCOVER response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
		return false;
	}
	cnt_status = frame[3];
	say("nfc: RF_DISCOVER rsp status %02x\n", frame[3]);
	if (frame[3] != 0) {
		return false;
	}
	ring_put(frame, (unsigned)length);
	deadline = now_us() + 5000000;
	for (;;) {
		uint64_t now = now_us();
		unsigned remain;

		if (now >= deadline) {
			break;
		}
		remain = (unsigned)((deadline - now) / 1000);
		if (!irq_ready_ms(remain ? remain : 1)) {
			break;
		}
		length = read_frame(slave, frame, sizeof(frame));
		if (nfc_field(frame, length)) {
			ring_put(frame, (unsigned)length);
			continue;
		}
		/* payload: id, protocol, tech-and-mode, params len, params, ntf-type LAST at the end
		 * (nci.h nci_rf_discover_ntf; net/nfc/nci/ntf.c nci_rf_discover_ntf_packet) */
		if (length < 8 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x03 ||
			length != 3 + 4 + (int)frame[6] + 1) {
			say("nfc: RF_DISCOVER notification not understood (len %d)\n", length);
			if (length > 0) {
				say_hex(frame, length);
			}
			break;
		}
		targets++;
		cnt_targets = targets;
		if (targets == 1) {
			first_id = frame[3];
			first_proto = frame[4];
		}
		say("nfc: target %u: id %u protocol %02x tech/mode %02x params %u bytes ntf-type %u\n",
			targets, frame[3], frame[4], frame[5], frame[6], frame[7 + frame[6]]);
		if (frame[6] > 0) {
			say("nfc: params:");
			for (unsigned i = 0; i < frame[6]; i++) {
				say(" %02x", frame[7 + i]);
			}
			say("\n");
		}
		ring_put(frame, (unsigned)length);
		if (frame[7 + frame[6]] != 2) {    /* MORE (2) owes another target; LAST/LAST_NFCC end it */
			complete = true;
			break;
		}
	}
	if (targets == 0) {
		say("nfc: RF_DISCOVER: no target within 5000 ms (rsp status %02x): nothing in range\n", cnt_status);
	} else if (!complete) {
		say("nfc: RF_DISCOVER: %u target(s), more owed when the 5000 ms bound ran out\n", targets);
	} else {
		say("nfc: RF_DISCOVER: %u target(s)\n", targets);
	}
	if (activate && targets > 0) {
		/* =3 replaces the ending deactivate with activation: a reported target is SELECTed and
		 * held active for /dev/hakios-nfc's DATA writes; the last close sleeps it. A select
		 * the NFCC refuses (rsp status, or no activation notification) ends the round the
		 * discovery way -- deactivate discovery, chip off -- as =2 always did. */
		if (nfc_activate(slave, first_id, first_proto)) {
			nfc_set_power(slave);   /* activation-complete: full power, fail-soft (token, no rollback) */
			return true;
		}
		nfc_deactivate(slave, 3);
		return false;
	}
	nfc_deactivate(slave, (uint8_t)(targets ? 1 : 3));
	return true;
}

/* The async drain loop (nfc>=3, activated only): this thread is the sole frame reader once
 * active -- nfc_write sends without reading (see there) -- so header/payload transactions of
 * one read_frame can never interleave with another reader's. Wakeup is irq-level polling:
 * there is no gpio-wait helper in this tree; the same pin is already level-polled at 1 ms by
 * irq_ready_ms(), and 5 ms here matches the tree's poll cadences (dwc3's msleep-polled ACM,
 * speaker's 2 ms sleeps) with NFCC irq held high until its frame is taken. A profile with
 * no irq pin (0) falls back to a timed 5 ms read attempt, token-flagged once -- a read with
 * nothing waiting fails at the address phase, queueing nothing. A full ring pauses the
 * drain BEFORE the read, leaving the frame unread in the chip (irq stays high), token once
 * per full episode; drops still count in cnt_dropped/ring_put on the write path. Exits when
 * the last close clears active_valid (which also stops it stealing the DEACTIVATE response);
 * the caller then powers ven off as the =2 ending always did. */
static void
nfc_drain(unsigned slave)
{
	static uint8_t frame[NFC_FRAME_MAX];
	bool have_irq = W->irq != 0, full_said = false;

	say("nfc: async drain: %s polled every 5 ms, frames queued as the NFCC raises it\n",
		have_irq ? "irq pin" : "no irq pin in profile: timed poll");
	while (!leaving && active_valid) {
		unsigned batch = 0;

		if (ring_head - ring_tail >= NFC_RING_FRAMES) {
			if (!full_said) {
				say("nfc: ring full (%u frames): drain paused, dropped so far %u\n",
					NFC_RING_FRAMES, cnt_dropped);
				full_said = true;
			}
			sleep_ms(5);
			continue;
		}
		full_said = false;
		if (have_irq && !gpio_get(W->irq)) {
			sleep_ms(5);
			continue;
		}
		if (!have_irq) {
			sleep_ms(5);
		}
		while (active_valid && (!have_irq || gpio_get(W->irq))) {
			int got = read_frame(slave, frame, sizeof(frame));

			if (got <= 0) {
				if (have_irq) {
					say("nfc: drain read failed (len %d): nothing queued from it\n", got);
				}
				sleep_ms(5);
				break;
			}
			nfc_field(frame, got);
			nfc_deact_ntf(frame, got);
			nfc_disc_ntf(frame, got);
			nfc_actv_ntf(frame, got);
			ring_put(frame, (unsigned)got);
			batch++;
			if (ring_head - ring_tail >= NFC_RING_FRAMES) {
				break;
			}
		}
		if (batch > 0) {
			say("nfc: drained %u frame(s) async\n", batch);
		}
	}
	say("nfc: async drain ended (active connection gone)\n");
}

static void
nfc_thread(__unused void *parameter, __unused wait_result_t result)
{
	bool taken;
	unsigned found = 0;

	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (level >= 2) {
		unsigned slave = 0;
		bool up = nci_look(&slave);

		if (up && nfc_discover(slave, level >= 3) && nfc_node()) {
			/* Parked with ven high: the node is the consumer now (write injects a frame, read
			 * drains what answered), so the thread stays to keep the chip powered and say()
			 * live. ponytail: no off path while parked; leaving is never set in this file --
			 * add one when a level above 2 exists to ask for it. */
			say("nfc: done looking, discovery done: %u target(s), %u frame(s) queued, ven held high for /dev/hakios-nfc\n",
				cnt_targets, cnt_rx);
			if (active_valid) {
				say("nfc: conn %u held active: DATA writes stamp it, the last close of the node sleeps it\n", active_conn);
				nfc_drain(slave);
			} else {
				while (!leaving) {
					sleep_ms(100);
				}
			}
		}
		gpio_set(W->ven, false);
		gpio_set(W->firm, false);
		sleep_ms(5);
		say("nfc: done (NCI look, off)\n");
		thread_terminate(current_thread());
	}
	say("nfc: the look: ven high, firm low for 5 ms as Android's pn547 power-on, then the two DT addresses\n");
	gpio_output(W->firm, false, PULL_NONE, 2);
	gpio_output(W->ven, true, PULL_NONE, 2);
	sleep_ms(5);
	say("nfc: ven %u, irq %u, clkreq %u, esepwr %u, pvdd %u\n", gpio_get(W->ven), gpio_get(W->irq),
	    gpio_get(W->clkreq), gpio_get(W->esepwr), gpio_get(W->pvdd));
	bus.sda = W->sda;
	bus.scl = W->scl;
	if (answers(0x28, &taken)) {
		say("nfc: a chip answers at 0x28 (the qcom,nq-nci node's reg)\n");
		found = 0x28;
	}
	if (answers(0x2b, &taken)) {
		say("nfc: a chip answers at 0x2b (the pn547 node's reg)\n");
		found = 0x2b;
	}
	if (found == 0) {
		say("nfc: nothing answers at 0x28 or 0x2b: absent, unpowered, or on neither address\n");
	}
	gpio_set(W->ven, false);
	gpio_set(W->firm, false);
	sleep_ms(5);
	say("nfc: done (answer %#x, off)\n", found);
	thread_terminate(current_thread());
}

void
hakios_nfc_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("nfc", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (hakios_board()->pins.tlmm == 0) {
		say("nfc: disabled: the SoC file does not say where the pins are (pins { })\n");
		level = 0;
		return;
	}
	if (W->scl == W->sda || W->ven == W->firm) {
		say("nfc: disabled: the SoC file does not say which pins the chip is on (nfc { })\n");
		level = 0;
		return;
	}
	if (kernel_thread_start(nfc_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
