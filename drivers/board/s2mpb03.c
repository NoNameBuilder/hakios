/*
 * The Samsung S2MPB03 companion PMIC: seven LDOs, three of which feed an A71
 * camera sensor (the rest feed the front sensor's other rails and the rear
 * sensor's focus actuator; see the DTBO wiring in tmp/camsensorid). Its I2C
 * is bit-banged on two of the SoC's pins (the board's cameras { } pmic_pins:
 * gpio46/47 on the A71, "i2c-gpio" in Android's tree), at the chip's slave
 * address 0x56 (the DT node's reg, 0xAC shifted out). The bus idiom is
 * board/i2c_gpio.h's, as in board/haptic.c and board/camera.c.
 *
 * Registers (Android's include/linux/regulator/s2mpb03.h, enum S2MPB03_reg;
 * mainline's drivers/regulator/s2mpb03.c agrees): PMIC_ID 0x00, STATUS 0x01,
 * CTRL 0x02, LDO1_CTRL..LDO7_CTRL 0x03..0x09, LDO_SLEW1 0x0a, LDO_SLEW2 0x0b.
 * An LDO's control register holds both its enable (bit 7) and its voltage
 * select (bits 5:0): LDO1/2/4 700 mV in 12.5 mV steps, LDO3 700 mV in 25 mV,
 * LDO5/6/7 1800 mV in 25 mV (mainline's descriptors). The A71's fixed rails
 * are all exact steps: 1050 = 700+28*12.5, 1200 = 700+40*12.5,
 * 1800 = 700+44*25, 2800/2900 = 1800+40/44*25. Enable time is 150 us
 * (mainline's enable_time); the DT node's additional_reg_init (the slew
 * writes below) sets LDO5/6 soft start to 10 mV/us, inside that.
 *
 * Nothing is written until the camera driver asks for a rail by kind
 * HAKIOS_SUPPLY_S2MPB03, and then only that LDO's control register (the slew
 * registers once, at the probe). Every write is read back; a chip that does
 * not answer, or a write that does not read back, ends all writing for the
 * run -- all but switching an LDO we switched off again. The probe is lazy,
 * on the first rail asked for, as board/regulator.c maps RPMh lazily.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <vm/memory_types.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <miscfs/devfs/devfs.h>
#include <sys/board/audio.h>
#include <sys/board/input.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static bool broken, leaving;

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"
#include "s2mpb03.h"

#define wait_ms(ms)             hakios_wait_ms((ms), leaving)   /* (spun on the way out) */

/* ---- pins ------------------------------------------------------------------------------------------ */

#define TLMM_PHYS               (hakios_board()->pins.tlmm)     /* the SoC file's pins { } */
static vm_offset_t tlmm;
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"                    /* a pin's two registers, and the four things done with them */

#include "i2c_gpio.h"                /* the two lines, a bit, a byte, the bus taken and given back */

#define S2MPB03_ADDRESS         0x56    /* the DT node's reg (its slave address 0xAC, shifted out) */
#define REG_PMIC_ID             0x00
#define REG_LDO1_CTRL           0x03    /* LDO n: REG_LDO1_CTRL + n - 1 */
#define REG_LDO_SLEW1           0x0a
#define REG_LDO_SLEW2           0x0b
#define LDO_ENABLE              0x80
#define LDO_VSEL_MASK           0x3f
#define LDO_ENABLE_TIME_US      150     /* mainline's enable_time */
#define S2MPB03_GOES            4       /* (board/camera.c's PM8008i: asked again, it answers) */

static struct i2c_gpio bus;             /* (its two pins: the board's pmic_pins, at the probe) */
static bool probed, present;
static bool ldo_switched[8];            /* (by the LDO's number: [0] is not used) */

static const struct {
	unsigned min_uv, step_uv;
} ldo_range[8] = {                      /* [0] not used; mainline's descriptors, per LDO */
	{ 0, 0 },
	{ 700000, 12500 },                  /* LDO1: the front sensor's VDIG at 1050 mV */
	{ 700000, 12500 },                  /* LDO2: the rear3 sensor's VDIG at 1050 mV */
	{ 700000, 25000 },                  /* LDO3: the front sensor's IOVDD at 1800 mV */
	{ 700000, 12500 },                  /* LDO4: the rear_sub2 sensor's VDIG at 1200 mV */
	{ 1800000, 25000 },                 /* LDO5: the rear sensor's AVDD at 2800 mV */
	{ 1800000, 25000 },                 /* LDO6: the front sensor's AVDD at 2900 mV */
	{ 1800000, 25000 },                 /* LDO7: the rear actuator's VAF at 2800 mV */
};

static void
give_up(const char *why)
{
	if (!broken) {
		broken = true;
		say("s2mpb03: %s: nothing more is written in this run\n", why);
	}
}

/* ---- the bus --------------------------------------------------------------------------------------- */

static bool
xfer(const uint8_t *out, unsigned out_count, uint8_t *in, unsigned in_count)
{
	bool answered;

	if (!i2c_gpio_take(&bus)) {
		say("s2mpb03: the bus is not at rest (gpio%u reads %u, gpio%u reads %u): not touched\n", bus.sda,
		    i2c_gpio_level(bus.sda), bus.scl, i2c_gpio_level(bus.scl));
		return false;
	}
	i2c_gpio_start(&bus);
	answered = i2c_gpio_write(&bus, (uint8_t)(S2MPB03_ADDRESS << 1));
	for (unsigned i = 0; answered && i < out_count; i++) {
		answered = i2c_gpio_write(&bus, out[i]);
	}
	if (answered && in_count != 0) {
		i2c_gpio_start(&bus);
		answered = i2c_gpio_write(&bus, (uint8_t)(S2MPB03_ADDRESS << 1 | 1));
		for (unsigned i = 0; answered && i < in_count; i++) {
			in[i] = i2c_gpio_read(&bus, i + 1 < in_count);
		}
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return answered;
}

static bool
get(uint8_t reg, uint8_t *value)
{
	uint8_t where[1] = { reg };

	for (unsigned go = 0; go < S2MPB03_GOES; go++) {
		if (xfer(where, 1, value, 1)) {
			return true;
		}
		wait_ms(1);
	}
	return false;
}

/* A write read back under `mask' (the bits the register keeps), as board/camera.c's pm8008_put. */
static bool
put(uint8_t reg, uint8_t value, uint8_t mask, bool force)
{
	uint8_t out[2] = { reg, value }, back = 0xff;

	if (broken && !force) {
		give_up("a write after a fault");
		return false;
	}
	for (unsigned go = 0; go < S2MPB03_GOES; go++) {
		if (xfer(out, 2, NULL, 0) && get(reg, &back) && (back & mask) == (value & mask)) {
			return true;
		}
		wait_ms(1);
	}
	say("s2mpb03: 0x%02x <- 0x%02x: %s (reads 0x%02x)\n", reg, value, back == 0xff ? "no answer" :
	    "does not read back", back);
	give_up("a write that failed");
	return false;
}

static bool
update(uint8_t reg, uint8_t mask, uint8_t value)
{
	uint8_t old = 0;

	if (!get(reg, &old)) {
		say("s2mpb03: 0x%02x: no answer\n", reg);
		give_up("a chip that does not answer");
		return false;
	}
	return put(reg, (uint8_t)((old & (uint8_t)~mask) | (value & mask)), mask, false);
}

/*
 * The probe, on the first rail asked for: the bus from the board's pmic_pins,
 * the chip answering at 0x56, and the DT node's additional_reg_init (mainline's
 * words for it: LDO2's remote sense off, LDO5/6 soft start 10 mV/us, LDO2's
 * DRAM discharge on). No value is expected of PMIC_ID -- none is sourced on
 * disk -- so an answer at all is the chip being there, and its byte is said.
 */
static bool
probe(void)
{
	const struct hakios_board *board = hakios_board();
	uint8_t id = 0;

	if (probed) {
		return present && !broken;
	}
	probed = true;
	if (board == NULL || board->pins.tlmm == 0) {
		say("s2mpb03: disabled: the SoC file does not say where the pins are (pins { })\n");
		return false;
	}
	bus.sda = board->cameras.pmic_sda;
	bus.scl = board->cameras.pmic_scl;
	if (bus.sda == bus.scl) {
		say("s2mpb03: disabled: the board's pmic_pins are not two different pins (%u, %u)\n", bus.sda, bus.scl);
		return false;
	}
	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (!get(REG_PMIC_ID, &id)) {
		say("s2mpb03: no answer at %#x (PMIC_ID, the bus on gpio%u/%u)\n", S2MPB03_ADDRESS, bus.sda, bus.scl);
		give_up("a chip that does not answer");
		return false;
	}
	present = true;
	say("s2mpb03: at %#x on gpio%u/%u: PMIC_ID 0x%02x\n", S2MPB03_ADDRESS, bus.sda, bus.scl, id);
	if (!update(REG_LDO_SLEW1, 0x01, 0x00) || !update(REG_LDO_SLEW2, 0xf0, 0x00) || !update(REG_LDO_SLEW2, 0x02, 0x02)) {
		return false;
	}
	for (unsigned n = 1; n <= 7; n++) {         /* (said, so the next look knows the rails as found) */
		uint8_t ctrl = 0;

		if (get((uint8_t)(REG_LDO1_CTRL + n - 1), &ctrl)) {
			say("s2mpb03: LDO%u as found: control 0x%02x (%s)\n", n, ctrl, ctrl & LDO_ENABLE ? "on" : "off");
		}
	}
	return true;
}

/* ---- the LDOs -------------------------------------------------------------------------------------- */

/*
 * LDO n on at mv millivolts: the voltage select first (the enable bit clear,
 * the rest of the register as found), then the enable, then the enable time
 * waited out and the register read back. An LDO found on is left as it is,
 * and not switched off by us, as board/camera.c's ldo_on leaves the PM8008i's.
 */
bool
hakios_s2mpb03_ldo_on(unsigned n, unsigned mv)
{
	uint8_t reg, ctrl = 0, value;
	unsigned sel;

	if (n < 1 || n > 7) {
		say("s2mpb03: LDO%u: the chip has LDO1 to LDO7\n", n);
		return false;
	}
	if (mv * 1000u < ldo_range[n].min_uv || (mv * 1000u - ldo_range[n].min_uv) % ldo_range[n].step_uv != 0 ||
	    (mv * 1000u - ldo_range[n].min_uv) / ldo_range[n].step_uv > LDO_VSEL_MASK) {
		say("s2mpb03: LDO%u: %u mV is not a step it can give (%u mV in %u mV steps)\n", n, mv,
		    ldo_range[n].min_uv / 1000, ldo_range[n].step_uv / 1000);
		return false;
	}
	if (!probe() || broken) {
		return false;
	}
	sel = (mv * 1000u - ldo_range[n].min_uv) / ldo_range[n].step_uv;
	reg = (uint8_t)(REG_LDO1_CTRL + n - 1);
	if (!get(reg, &ctrl)) {
		say("s2mpb03: LDO%u: no answer\n", n);
		give_up("a chip that does not answer");
		return false;
	}
	if (ctrl & LDO_ENABLE) {
		unsigned found = (ldo_range[n].min_uv + (ctrl & LDO_VSEL_MASK) * ldo_range[n].step_uv) / 1000;

		say("s2mpb03: LDO%u was on already at %u mV (asked %u): left as it is\n", n, found, mv);
		return true;
	}
	value = (uint8_t)((ctrl & 0x40) | sel);
	if (!put(reg, value, LDO_VSEL_MASK, false) || !put(reg, (uint8_t)(value | LDO_ENABLE), LDO_ENABLE | LDO_VSEL_MASK, false)) {
		return false;
	}
	spin_us(LDO_ENABLE_TIME_US);
	if (!get(reg, &ctrl) || (ctrl & (LDO_ENABLE | LDO_VSEL_MASK)) != (value | LDO_ENABLE)) {
		say("s2mpb03: LDO%u: enable 0x%02x does not read back on at %u mV\n", n, ctrl, mv);
		give_up("an LDO that is not on");
		return false;
	}
	ldo_switched[n] = true;
	say("s2mpb03: LDO%u on at %u mV (control 0x%02x)\n", n, mv, ctrl);
	return true;
}

void
hakios_s2mpb03_ldo_off(unsigned n)
{
	uint8_t reg, ctrl = 0;

	if (n < 1 || n > 7 || !ldo_switched[n]) {
		return;                 /* (only an LDO this driver switched on is ours to switch off) */
	}
	reg = (uint8_t)(REG_LDO1_CTRL + n - 1);
	if (get(reg, &ctrl) && put(reg, (uint8_t)(ctrl & (uint8_t)~LDO_ENABLE), LDO_ENABLE, true)) {
		ldo_switched[n] = false;
		say("s2mpb03: LDO%u off\n", n);
	} else {
		say("s2mpb03: LDO%u COULD NOT BE SWITCHED OFF\n", n);
	}
}
