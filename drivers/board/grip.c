/*
 * The grip sensor, probed: an ABOV A96T3X6 hand-presence (SAR) MCU on a bit-banged I2C bus
 * (gpio25 SDA / gpio26 SCL, grip_i2c_active; stock overlay i2c@17 is an i2c-gpio bus,
 * dtbo fragment@99), slave 0x21, powered by pm6150l_l11 alone (a96t3x6,dvdd_vreg_name;
 * no reset or enable gpio on the node). Its irq is pm6150l gpio5 -- a PMIC pin this probe
 * does not read: identification polls, it does not enroll for interrupts.
 *
 * This tree has no GENI I2C driver, so the probe borrows the two bus pins by hand for each
 * transaction (board/i2c_gpio.h, as board/nfc.c does) and gives them back as found. The
 * register protocol is Samsung's vendor driver (drivers/sensors/a96t3x6.c in the stock
 * tree): a read is the 1-byte register address written, then the bytes read back
 * (a96t3x6_i2c_read :155-195); a write is {reg, value} (:222-247).
 *
 *   grip=1   vote the supply (2950 mV: pm6150l_l11's qcom,init-voltage in the base DT),
 *            wait RESET_DELAY (150 ms, a96t3x6.h:76), ACK-poll 0x21, grip-always-active
 *            on (REG_GRIP_ALWAYS_ACTIVE 0x20 = CMD_ON 0x20, read back ready 0x21, three
 *            tries 20 ms apart, a96t3x6.c:1705-1722), read REG_FW_VER (0x01) and
 *            REG_MODEL_NO (0x14) -- printed, not matched: the vendor logs both and
 *            compares neither to a constant (:1213-1256) -- always-active off again,
 *            SAR on (REG_SAR_ENABLE 0x24 = CMD_ON :276), then threshold (0x32),
 *            diff/diff_d (0x2A, four bytes, big-endian pairs :406-416), totalcap
 *            (write 0x16 = 0x20, 20 us, read 0x18, :449-458) printed, SAR off
 *            (0x24 = CMD_OFF 0x10 :290), supply withdrawn. Any surprise: a token,
 *            the talk stops, the supply still comes off.
 *
 * ponytail: identification only. Grip events (input REL_MISC) wait for a consumer; the
 * firmware-update path (fw_path abov/a96t356_a71.bin, firmup_cmd 0x3b) is not probed.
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
#include "regulator.h"          /* hakios_regulator_vote/withdraw, as board/finger.c */

#define TLMM_PHYS               (hakios_board()->pins.tlmm)
static vm_offset_t tlmm;
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"
#include "i2c_gpio.h"

#define W                       (&hakios_board()->grip)

static struct i2c_gpio bus;
static uint32_t io_supply;      /* the regulator's RPMh address, once asked for */

/* vendor register map (a96t3x6.h) */
#define REG_FW_VER              0x01
#define REG_MODEL_NO            0x14
#define REG_GRIP_ALWAYS_ACTIVE  0x20
#define GRIP_ALWAYS_READY       0x21
#define REG_SAR_ENABLE          0x24
#define REG_SAR_TOTALCAP        0x16
#define REG_SAR_TOTALCAP_READ   0x18
#define REG_SAR_DIFFDATA        0x2a
#define REG_SAR_THRESHOLD       0x32
#define CMD_ON                  0x20
#define CMD_OFF                 0x10

/* {reg} out, bytes in: the vendor's a96t3x6_i2c_read, as two transactions of this idiom */
static bool
read_reg(uint8_t reg, uint8_t *bytes, unsigned count)
{
	bool ok = false;

	if (!i2c_gpio_take(&bus)) {
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(W->address << 1))) {
		ok = i2c_gpio_write(&bus, reg);
	}
	i2c_gpio_stop(&bus);
	if (ok) {
		i2c_gpio_start(&bus);
		if (i2c_gpio_write(&bus, (uint8_t)(W->address << 1 | 1))) {
			for (unsigned i = 0; i < count; i++) {
				bytes[i] = i2c_gpio_read(&bus, i + 1 < count);
			}
		} else {
			ok = false;
		}
		i2c_gpio_stop(&bus);
	}
	i2c_gpio_give_back(&bus);
	return ok;
}

/* {reg, value} out: the vendor's a96t3x6_i2c_write */
static bool
write_reg(uint8_t reg, uint8_t value)
{
	bool ok = false;

	if (!i2c_gpio_take(&bus)) {
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(W->address << 1))) {
		ok = i2c_gpio_write(&bus, reg) && i2c_gpio_write(&bus, value);
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return ok;
}

/* True when a chip acknowledges its read address (one byte read, not acknowledged, as a probe) */
static bool
answers(void)
{
	bool answered = false;

	if (!i2c_gpio_take(&bus)) {
		say("grip: the bus is not at rest: nothing driven\n");
		return false;
	}
	i2c_gpio_start(&bus);
	if (i2c_gpio_write(&bus, (uint8_t)(W->address << 1 | 1))) {
		(void)i2c_gpio_read(&bus, false);
		answered = true;
	}
	i2c_gpio_stop(&bus);
	i2c_gpio_give_back(&bus);
	return answered;
}

static bool
supply_on(void)
{
	const char *problem = hakios_regulator_vote(W->io_supply, W->io_mv, &io_supply,
	    __atomic_load_n(&leaving, __ATOMIC_SEQ_CST));

	if (problem != NULL) {
		say("grip: supply %s: %s\n", W->io_supply, problem);
		return false;
	}
	say("grip: supply on (%u mV)\n", W->io_mv);
	return true;
}

static void
supply_off(void)
{
	if (hakios_regulator_withdraw(W->io_supply, &io_supply,
	    __atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) != NULL) {
		say("grip: supply withdraw not answered\n");
		return;
	}
	say("grip: supply off\n");
}

/* grip_always_active (a96t3x6.c:1705-1722): write, then read back until ready/off echoes */
static bool
always_active(bool on)
{
	uint8_t want = on ? CMD_ON : CMD_OFF, got = 0;

	if (!write_reg(REG_GRIP_ALWAYS_ACTIVE, want)) {
		say("grip: always-active %u: write not acknowledged\n", on);
		return false;
	}
	for (int tries = 0; tries < 3; tries++) {
		sleep_ms(20);
		if (!read_reg(REG_GRIP_ALWAYS_ACTIVE, &got, 1)) {
			say("grip: always-active %u: read not acknowledged\n", on);
			return false;
		}
		if (on ? got == GRIP_ALWAYS_READY : got == CMD_OFF) {
			return true;
		}
	}
	say("grip: always-active %u: last read %#x, want %#x\n", on, got, on ? GRIP_ALWAYS_READY : CMD_OFF);
	return false;
}

static void
grip_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t fw = 0, model = 0, pair[4] = { 0, 0, 0, 0 }, thd[2] = { 0, 0 };
	bool sar_on = false;

	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	bus.sda = W->sda;
	bus.scl = W->scl;
	say("grip: the look: supply vote, %u ms (RESET_DELAY), then the vendor's identification\n",
	    150);
	if (!supply_on()) {
		goto done;
	}
	sleep_ms(150);              /* RESET_DELAY after power (a96t3x6.h:76, probe :2352) */
	if (!answers()) {
		say("grip: no chip answers at %#x: absent, unpowered, or the bus is not this chip's\n",
		    W->address);
		goto off;
	}
	if (!always_active(true)) {
		goto off;
	}
	if (!read_reg(REG_FW_VER, &fw, 1) || !read_reg(REG_MODEL_NO, &model, 1)) {
		say("grip: identification read not acknowledged\n");
		goto off;
	}
	say("grip: fw %#x, model %#x (logged by the vendor, matched to nothing)\n", fw, model);
	(void)always_active(false);
	if (!write_reg(REG_SAR_ENABLE, CMD_ON)) {
		say("grip: SAR enable not acknowledged\n");
		goto off;
	}
	sar_on = true;
	(void)read_reg(REG_SAR_THRESHOLD, thd, 2);   /* the vendor reads four into a two-byte
	                                            * buffer (a96t3x6.c:430); two is the value it uses */
	if (!read_reg(REG_SAR_DIFFDATA, pair, 4)) {
		say("grip: diff read not acknowledged\n");
		goto off;
	}
	say("grip: threshold %u, diff %u, diff_d %u\n", (thd[0] << 8) | thd[1],
	    (pair[0] << 8) | pair[1], (pair[2] << 8) | pair[3]);
	if (!write_reg(REG_SAR_TOTALCAP, CMD_ON)) {
		say("grip: totalcap trigger not acknowledged\n");
		goto off;
	}
	sleep_us(20);
	if (!read_reg(REG_SAR_TOTALCAP_READ, pair, 2)) {
		say("grip: totalcap read not acknowledged\n");
		goto off;
	}
	say("grip: totalcap %u (the vendor's sysfs shows this divided by 100)\n",
	    (pair[0] << 8) | pair[1]);
off:
	if (sar_on && !write_reg(REG_SAR_ENABLE, CMD_OFF)) {
		say("grip: SAR disable not acknowledged\n");
	}
	supply_off();
done:
	say("grip: done\n");
	thread_terminate(current_thread());
}

void
hakios_grip_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("grip", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (hakios_board()->pins.tlmm == 0 || hakios_board()->rpmh.rsc == 0) {
		say("grip: disabled: the SoC file does not say where the pins and RPMh are (pins { }, rpmh { })\n");
		level = 0;
		return;
	}
	if (W->scl == W->sda || W->address == 0 || W->io_supply == NULL || W->io_mv == 0) {
		say("grip: disabled: the SoC file does not say which pins the chip is on (grip { })\n");
		level = 0;
		return;
	}
	if (kernel_thread_start(grip_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
