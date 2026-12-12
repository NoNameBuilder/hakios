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
 * opened: identification only.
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
 *           and the chip/ROM/firmware tail printed (`nfc: NCI <ver> mfr <x> chip <x> ...').
 *           Any surprise: a token, the raw bytes, ven low.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <sys/board/input.h>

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
irq_ready(void)
{
	uint64_t deadline = now_us() + 90000;

	while (!gpio_get(W->irq)) {
		if (now_us() >= deadline) {
			return false;
		}
		sleep_ms(1);
	}
	return true;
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

/* nfc=2: CORE_RESET, then CORE_INIT or the reset notification, as Android's in-kernel check does
 * (nq-nci.c nfcc_hw_check :927-1060, get_nfcc_hw_info :816-925): ven 10 ms three ways round,
 * reset command 20 00 01 00 (keep-config), the irq-polled response, and the hw tail that check
 * reads back -- chip, ROM, firmware major/minor are the frame's last four bytes (nq-nci.h:63-66),
 * manufact_id the byte before them in an init response, payload offset 3 in a reset notification
 * (mainline nci.h nci_core_reset_ntf). No session, no discovery.
 * ponytail: identification only; an NCI session waits for a consumer to exist. */
static void
nci_look(void)
{
	static const uint8_t reset_cmd[] = { 0x20, 0x00, 0x01, 0x00 };
	static const uint8_t init_cmd[] = { 0x20, 0x01, 0x00 };
	static uint8_t frame[64];
	bool taken;
	unsigned slave = W->address, other = (W->address == 0x28 ? 0x2b : 0x28);
	unsigned plen, total, manufact, nci_ver = 0;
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
			return;
		}
		say("nfc: NCI look: profile address %#x silent; %#x answers (the other stock node)\n", slave, other);
		slave = other;
	}
	if (!write_frame(slave, reset_cmd, sizeof(reset_cmd))) {
		say("nfc: NCI look: CORE_RESET not acknowledged at %#x\n", slave);
		return;
	}
	if (!irq_ready()) {
		say("nfc: NCI look: no irq within 90 ms of CORE_RESET\n");
		return;
	}
	length = read_frame(slave, frame, sizeof(frame));
	if (length < 6 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x00) {
		say("nfc: NCI look: reset response not understood (len %d)\n", length);
		if (length > 0) {
			say_hex(frame, length);
		}
		return;
	}
	plen = frame[2];
	if (plen >= 2) {
		nci_ver = frame[4];
	}
	say("nfc: CORE_RESET rsp status %02x nci_ver %02x plen %u\n", frame[3], nci_ver, plen);
	if (frame[3] != 0) {
		return;
	}
	if (plen == 3) {	/* the NCI 1.0 payload: CORE_INIT next (nq-nci.h:61) */
		if (!write_frame(slave, init_cmd, sizeof(init_cmd)) || !irq_ready()) {
			say("nfc: NCI look: CORE_INIT not answered\n");
			return;
		}
		length = read_frame(slave, frame, sizeof(frame));
		if (length < 6 || (frame[0] & 0xe0) != 0x40 || frame[1] != 0x01 || frame[3] != 0) {
			say("nfc: NCI look: init response not understood (len %d)\n", length);
			if (length > 0) {
				say_hex(frame, length);
			}
			return;
		}
		total = 3 + frame[2];
		manufact = total >= 5 ? frame[total - 5] : 0;
	} else {	/* NCI 2.x parts answer the reset with a notification instead */
		if (!irq_ready()) {
			say("nfc: NCI look: no reset notification within 90 ms\n");
			return;
		}
		length = read_frame(slave, frame, sizeof(frame));
		if (length < 6 || (frame[0] & 0xe0) != 0x60 || frame[1] != 0x00) {
			say("nfc: NCI look: reset notification not understood (len %d)\n", length);
			if (length > 0) {
				say_hex(frame, length);
			}
			return;
		}
		total = 3 + frame[2];
		manufact = length >= 7 ? frame[6] : 0;
	}
	if (total < 7 || total > (unsigned)length) {
		say("nfc: NCI look: hw info tail missing (len %d)\n", length);
		say_hex(frame, length);
		return;
	}
	say("nfc: NCI %02x mfr %02x chip %02x rom %02x fw %02x.%02x at %#x\n",
	    nci_ver, manufact, frame[total - 4], frame[total - 3],
	    frame[total - 2], frame[total - 1], slave);
	say_hex(frame, length);
}

static void
nfc_thread(__unused void *parameter, __unused wait_result_t result)
{
	bool taken;
	unsigned found = 0;

	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (level >= 2) {
		nci_look();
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
