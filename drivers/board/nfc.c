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
 * as found. It is a look only -- nothing is configured, no NCI traffic is sent: the pn547
 * protocol is IRQ-driven and no register map is taken from pn544, a different chip.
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

static void
nfc_thread(__unused void *parameter, __unused wait_result_t result)
{
	bool taken;
	unsigned found = 0;

	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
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
