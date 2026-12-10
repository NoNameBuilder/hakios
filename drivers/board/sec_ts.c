/*
 * A Samsung SEC Y771 touch controller (the device tree's "sec,sec_ts"), on I2C, as a source of
 * touches for /dev/hakios-touch (sys/board/input.h). Where the chip is, its address, its interrupt,
 * its supplies and the largest coordinates it reports are the board's touch-i2c { } (board/board.h),
 * on a board that lists "touch-sec-ts".
 *
 * NOT RUN ON A PHONE: written from the vendor kernel's driver for this chip (drivers/input/touchscreen/
 * sec_ts/y771 in the A71's LineageOS 4.14 kernel) and run against a model of it only
 * (workbench/touch_sec_ts_test.c). Begin with touchscreen=-1.
 *
 *   I2C        done by hand (board/i2c_gpio.h) on the board's two pins, taken for each transaction and
 *              given back as they were found: this kernel drives no serial engine as I2C
 *   reports    the chip's event stack, read one event at a time (register 0x60, 16 bytes): a
 *              coordinate event carries a finger number, the action (press, move, release) and 12-bit
 *              x and y; the last byte's low five bits say how many more events are waiting
 *   power      DVDD switched by a PMIC GPIO through the SPMI arbiter (the board's touch-i2c { } dvdd:
 *              SPMI slave << 8 | the GPIO's peripheral) and, where the board names one, AVDD's switch
 *              on a pin of the SoC. There is no reset pin on this board: the chip's own power-on reset
 *              and its firmware in its own flash start it when DVDD comes up
 *   firmware   NOTHING IS UPLOADED. The vendor driver uploads a firmware image when the chip's version
 *              differs; this driver only reads, so a chip whose flash holds the A71's firmware is what
 *              it works on. A chip that comes up in boot mode (0x10) is said to and not used
 *
 * Timings: 10 ms after the supplies before the first read, then an identity read every 100 ms for a
 * second; the interrupt line is looked at 125 times a second, and the event stack is read when the
 * line is low -- and every 80 ms anyway, in case it never says.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static vm_offset_t tlmm;

/* the thread and the run's end (hakios_sec_ts_quiesce()), as board/ft5x06.c has them */
static bool leaving, busy, on_bus;
static bool started, powered;

HAKIOS_DEFINE_SAY(!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), __atomic_load_n(&leaving, __ATOMIC_SEQ_CST))

#define TLMM_PHYS               (hakios_board()->pins.tlmm)
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"

/* which pins, and where on the bus: the board's touch-i2c { } */
#define WIRED                   (&hakios_board()->touch_i2c)
#define PIN_SDA                 ((unsigned)WIRED->sda)
#define PIN_SCL                 ((unsigned)WIRED->scl)
#define PIN_INT                 ((unsigned)WIRED->interrupt)
#define PIN_RESET               ((unsigned)WIRED->reset)
#define PIN_AVDD                ((unsigned)WIRED->analog_enable)
#define HAS_AVDD                (WIRED->analog_enable >= 0)
#define ADDRESS                 (WIRED->address)

/* the chip's registers and what its events say (sec_ts.h in the vendor kernel) */
#define SEC_TS_CMD_SENSE_ON             0x10
#define SEC_TS_READ_ID                  0x52
#define SEC_TS_READ_BOOT_STATUS         0x55
#define SEC_TS_READ_ONE_EVENT           0x60
#define SEC_TS_CMD_CLEAR_EVENT_STACK    0x62
#define SEC_TS_STATUS_BOOT_MODE         0x10
#define SEC_TS_STATUS_APP_MODE          0x20
#define SEC_TS_EVENT_BUFF_SIZE          16
#define SEC_TS_MAX_EVENTS               31
#define SEC_TS_COORDINATE_EVENT         0
#define SEC_TS_ACTION_PRESS             1
#define SEC_TS_ACTION_MOVE              2
#define SEC_TS_ACTION_RELEASE           3

#define POLL_MS                 8       /* the interrupt line is looked at 125 times a second */
#define POLL_FALLBACK_MS        80      /* ... and the event stack is read anyway this often */
#define SUPPLY_SETTLE_MS        10
#define IDENTITY_TRIES          10
#define IDENTITY_GAP_MS         100
#define TROUBLE_READS           375     /* three seconds without a readable event: the polling ends */

/* ---- pins (TLMM) ------------------------------------------------------------------------------------- */

static uint32_t avdd_found_cfg, avdd_found_io;

static void
show_pin(unsigned pin, const char *what)
{
	uint32_t cfg = rd(GPIO_CFG(pin)), io = rd(GPIO_IO(pin));

	say("sec_ts: gpio%u (%s): function %u, pull %u, %u mA, %s, reads %u\n", pin, what, (cfg >> 2) & 15, cfg & 3,
	    (((cfg >> 6) & 7) + 1) * 2, (cfg & CFG_OUTPUT) ? (io & 2 ? "drives high" : "drives low") : "input", io & 1);
}

static void
show_pins(void)
{
	say("sec_ts: step 1: the pins as they were found\n");
	show_pin(PIN_SDA, "I2C data");
	show_pin(PIN_SCL, "I2C clock");
	show_pin(PIN_INT, "interrupt");
	if (PIN_RESET != 0) {
		show_pin(PIN_RESET, "reset");
	}
	if (HAS_AVDD) {
		show_pin(PIN_AVDD, "analog supply's switch");
	}
}

/* ---- DVDD, through the SPMI arbiter (board/spmi.h), as board/camera.c's PMIC GPIO -------------------- */

#include "spmi.h"

static struct hakios_spmi arb;
static vm_offset_t dvdd_write;
static uint16_t dvdd_channel;
static bool dvdd_found, dvdd_writable;

#define DVDD_TYPE               0x04    /* 0x10: a GPIO */
#define DVDD_SUBTYPE            0x05
#define DVDD_MODE_CTL           0x40    /* [4] direction (1 output), [2:1] function, [0] level */
#define DVDD_DIG_VIN_CTL        0x41    /* [2:0] which supply: 0 = VIN0 ("power-source 0") */
#define DVDD_DIG_PULL_CTL       0x42    /* [2:0] 5 = no pull */
#define DVDD_DIG_OUT_CTL        0x45    /* [4:3] output type: 0 = CMOS, [1:0] strength */
#define DVDD_EN_CTL             0x46    /* [7] enabled */

/* False when the lock was not taken (the run is ending and the other cores are stopped): that one value
 * decides the unlock too, as board/ft5x06.c's rpmh_write has it */
static bool
lock(void)
{
	bool locking = !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST);

	if (locking) {
		hakios_spmi_lock();
	}
	return locking;
}

static void
unlock(bool locking)
{
	if (locking) {
		hakios_spmi_unlock();
	}
}

static const char *
dvdd_put(uint8_t reg, uint8_t value)
{
	const char *problem = "no channel";
	uint8_t back = 0xff;

	if (dvdd_write == 0) {
		return problem;
	}
	for (int tries = 0; tries < 3; tries++) {
		bool locking = lock();

		problem = hakios_spmi_write(dvdd_write, reg, value);
		unlock(locking);
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	if (problem != NULL) {
		return problem;
	}
	for (int tries = 0; tries < 3; tries++) {
		bool locking = lock();

		problem = hakios_spmi_read(hakios_spmi_observer(&arb, dvdd_channel), reg, &back, 1);
		unlock(locking);
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	if (problem != NULL) {
		return problem;
	}
	return back == value ? NULL : "does not read back";
}

/* ... and off again: the vendor drops AVDD first, waits, then the DVDD GPIO (sec_ts.c's power off) */
static void
dvdd_off(void)
{
	if (dvdd_write == 0) {
		return;
	}
	(void)dvdd_put(DVDD_EN_CTL, 0x00);
	(void)dvdd_put(DVDD_MODE_CTL, 0x10);     /* input, low */
}

/* The board's DVDD GPIO (touch-i2c { } dvdd) as Android's "tsp_int_dvdd_en" has it: high. */
static bool
dvdd_on(void)
{
	const char *problem;
	uint16_t id = WIRED->dvdd;

	if (id == 0) {
		return true;            /* (DVDD is not this driver's to switch) */
	}
	if (!hakios_spmi_map(&arb)) {
		say("sec_ts: the board names a DVDD GPIO and the SoC file does not say where the SPMI arbiter is (spmi { })\n");
		return false;
	}
	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != id) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		if (!dvdd_found || owner == arb.system) {
			dvdd_found = true;
			dvdd_channel = (uint16_t)n;
			dvdd_writable = owner == arb.system;
		}
	}
	if (!dvdd_found) {
		say("sec_ts: no channel of the arbiter is the DVDD GPIO (%#x)\n", id);
		return false;
	}
	if (!dvdd_writable) {
		say("sec_ts: the DVDD GPIO (%#x) is another system's to write\n", id);
		return false;
	}
	dvdd_write = hakios_spmi_map_write(&arb, dvdd_channel);
	problem = dvdd_put(DVDD_DIG_VIN_CTL, 0x00);
	if (problem == NULL) {
		problem = dvdd_put(DVDD_DIG_PULL_CTL, 0x05);
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_DIG_OUT_CTL, 0x00);
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_MODE_CTL, 0x11);        /* output, the normal function, high */
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_EN_CTL, 0x80);
	}
	if (problem != NULL) {
		say("sec_ts: the DVDD GPIO (%#x) could not be raised: %s\n", id, problem);
		dvdd_off();             /* (a mode written before the enable failed still drives the pin) */
		return false;
	}
	say("sec_ts: DVDD GPIO %#x raised (channel %u)\n", id, dvdd_channel);
	return true;
}

static void
power_on(void)
{
	if (HAS_AVDD) {
		wait_ms(1);             /* the vendor's gap after DVDD comes up (sec_ts_power) */
		avdd_found_cfg = rd(GPIO_CFG(PIN_AVDD));
		avdd_found_io = rd(GPIO_IO(PIN_AVDD));
		/* (before the pin is driven: a run's end between here and the last line below sees it) */
		__atomic_store_n(&powered, true, __ATOMIC_SEQ_CST);
		gpio_output(PIN_AVDD, true, 0, 2);
		say("sec_ts: the analog supply's switch (gpio%u) is high\n", PIN_AVDD);
	}
	if (PIN_RESET != 0) {
		gpio_output(PIN_RESET, false, 0, 2);
		wait_ms(10);
		gpio_output(PIN_RESET, true, 0, 2);
	}
	wait_ms(SUPPLY_SETTLE_MS);
	__atomic_store_n(&powered, true, __ATOMIC_SEQ_CST);    /* (DVDD alone, on a board with no AVDD pin) */
}

static void
power_off(void)
{
	if (__atomic_load_n(&powered, __ATOMIC_SEQ_CST)) {
		if (HAS_AVDD) {
			gpio_set(PIN_AVDD, false);
			wr(GPIO_CFG(PIN_AVDD), avdd_found_cfg);
			wr(GPIO_IO(PIN_AVDD), avdd_found_io & 2);
		}
		wait_ms(4);             /* the vendor's gap between the rails */
	}
	/* (unconditional: DVDD may have been raised before the pin was read; it returns when it is not this driver's) */
	dvdd_off();
	__atomic_store_n(&powered, false, __ATOMIC_SEQ_CST);
}

/* ---- I2C by hand (as in board/ft5x06.c) -------------------------------------------------------------- */

#include "i2c_gpio.h"

static struct i2c_gpio i2c_bus;
static const char not_at_rest[] = "the I2C bus is not at rest", not_acknowledged[] = "nobody acknowledged";
static bool swapped;                    /* (the board's two pins the other way round: the chip answered so) */
static unsigned refusals_said;

/* the two pins as they were found, by the pin's own number: the order the board names them is not kept
 * when the driver tries them the other way round */
static unsigned bus_found_pin[2];
static uint32_t bus_found_cfg[2], bus_found_io[2];
static bool bus_found;

static void
bus_record(void)
{
	if (__atomic_load_n(&bus_found, __ATOMIC_SEQ_CST)) {
		return;
	}
	bus_found_pin[0] = i2c_bus.sda;
	bus_found_pin[1] = i2c_bus.scl;
	bus_found_cfg[0] = rd(GPIO_CFG(i2c_bus.sda));
	bus_found_cfg[1] = rd(GPIO_CFG(i2c_bus.scl));
	bus_found_io[0] = rd(GPIO_IO(i2c_bus.sda));
	bus_found_io[1] = rd(GPIO_IO(i2c_bus.scl));
	__atomic_store_n(&bus_found, true, __ATOMIC_SEQ_CST);
}

static void
bus_give_back(void)
{
	for (unsigned i = 0; i < 2; i++) {
		wr(GPIO_IO(bus_found_pin[i]), bus_found_io[i] & 2);
		wr(GPIO_CFG(bus_found_pin[i]), bus_found_cfg[i]);
	}
	__atomic_store_n(&on_bus, false, __ATOMIC_SEQ_CST);
}

static bool
bus_take(void)
{
	bus_record();
	__atomic_store_n(&on_bus, true, __ATOMIC_SEQ_CST);
	if (i2c_gpio_take(&i2c_bus)) {
		return true;
	}
	bus_give_back();
	if (refusals_said++ < 4) {
		say("sec_ts: the I2C bus is not at rest (gpio%u reads %u, gpio%u reads %u): not touched\n", PIN_SDA,
		    i2c_gpio_level(PIN_SDA), PIN_SCL, i2c_gpio_level(PIN_SCL));
	}
	return false;
}

static bool
read_from(uint8_t reg)
{
	i2c_gpio_start(&i2c_bus);
	if (!i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1)) || !i2c_gpio_write(&i2c_bus, reg)) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	return i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1 | 1));
}

static bool last_read_took_the_bus;      /* (a NAK from the chip, not a bus that was not at rest) */

static bool
regs_read(uint8_t reg, uint8_t *values, unsigned count)
{
	bool answered;

	last_read_took_the_bus = bus_take();
	if (!last_read_took_the_bus) {
		return false;
	}
	answered = read_from(reg);
	for (unsigned i = 0; answered && i < count; i++) {
		values[i] = i2c_gpio_read(&i2c_bus, i + 1 < count);
	}
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

/* one byte, a command with no data: the register's own number ends the write */
static bool
command(uint8_t reg)
{
	bool answered;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1)) && i2c_gpio_write(&i2c_bus, reg);
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

/* ---- touches ------------------------------------------------------------------------------------------- */

static struct { bool down; uint32_t x, y; } contact[10];
static uint32_t panel_x, panel_y;       /* the largest coordinates: the board's */
static uint32_t contacts;               /* how many fingers the chip reports */
static struct { uint32_t looks, reports, events, positions, failures, reads_failed; } seen;

static void
release_all(void)
{
	for (uint32_t id = 0; id < contacts; id++) {
		if (contact[id].down) {
			hakios_touch_post(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y);
			contact[id].down = false;
		}
	}
}

static void
coordinate(const uint8_t *event)
{
	uint32_t action = event[0] >> 6;
	uint32_t id = ((event[0] >> 2) & 0xf);
	uint32_t type = ((event[6] >> 6) & 3) << 2 | ((event[7] >> 6) & 3);
	uint32_t x = ((uint32_t)event[1] << 4) | (event[3] >> 4);
	uint32_t y = ((uint32_t)event[2] << 4) | (event[3] & 0xf);

	if (id == 0 || id > contacts) {
		return;                 /* (the chip numbers fingers from 1) */
	}
	id--;
	x = x * 65535 / panel_x;
	y = y * 65535 / panel_y;
	if (action == SEC_TS_ACTION_RELEASE) {
		/* (whatever type it names on the way up: a finger that was down is up) */
		seen.positions++;
		if (contact[id].down) {
			hakios_touch_post(HAKIOS_TOUCH_UP, id, x, y);
			contact[id].down = false;
		}
		return;
	}
	type = type & 0xf;
	if (type != 0 && type != 3) {
		return;                 /* (a normal finger or a gloved one: not hover, a flip cover, a stylus, a palm, a wet screen or a jig) */
	}
	seen.positions++;
	if (action != SEC_TS_ACTION_PRESS && action != SEC_TS_ACTION_MOVE) {
		return;
	}
	hakios_touch_post(contact[id].down ? HAKIOS_TOUCH_MOVE : HAKIOS_TOUCH_DOWN, id, x, y);
	contact[id].down = true;
	contact[id].x = x;
	contact[id].y = y;
}

/*
 * The event stack: one event read (16 bytes), and while the first one's last byte says more are
 * waiting, the next ones. An event whose two low bits are both set is not a report and clears the
 * stack. False only if the chip did not answer.
 */
static bool
read_events(void)
{
	uint8_t event[SEC_TS_EVENT_BUFF_SIZE];
	uint32_t left, count = 0;

	seen.looks++;
	if (!regs_read(SEC_TS_READ_ONE_EVENT, event, sizeof(event))) {
		seen.failures++;
		seen.reads_failed++;
		return false;
	}
	seen.reports++;
	if (event[0] == 0) {
		return true;            /* (the stack was empty) */
	}
	if ((event[0] & 0x3) == 0x3) {
		say("sec_ts: an event that is not one (%02x %02x %02x %02x); the stack is cleared\n", event[0], event[1], event[2],
		    event[3]);
		(void)command(SEC_TS_CMD_CLEAR_EVENT_STACK);
		release_all();
		return true;
	}
	left = event[7] & 0x1f;
	if (left > SEC_TS_MAX_EVENTS - 1) {
		say("sec_ts: %u events waiting: the stack overflowed; cleared\n", left);
		(void)command(SEC_TS_CMD_CLEAR_EVENT_STACK);
		release_all();
		return true;
	}
	for (;;) {
		if ((event[0] & 0x3) == SEC_TS_COORDINATE_EVENT) {
			coordinate(event);
		}
		seen.events++;
		if (count++ >= left) {
			break;
		}
		if (!regs_read(SEC_TS_READ_ONE_EVENT, event, sizeof(event))) {
			seen.failures++;
			seen.reads_failed++;
			return false;
		}
	}
	return true;
}

/* The chip asked what it is: its identity, then whether its own firmware is running. */
static bool
identify(unsigned tries)
{
	uint8_t id[3] = { 0 }, boot = 0;
	bool answered = false;

	for (unsigned attempt = 0; attempt < tries && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		if (attempt != 0) {
			wait_ms(IDENTITY_GAP_MS);
		}
		if (!regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
			continue;
		}
		if ((id[0] == 0x00 && id[1] == 0x00) || (id[0] == 0xff && id[1] == 0xff)) {
			continue;
		}
		answered = true;
		break;
	}
	if (!answered) {
		say("sec_ts: nobody answers at 0x%02x%s: a chip that is not there, not powered or in its boot mode\n",
		    ADDRESS, swapped ? " (the two bus pins the other way round)" : "");
		return false;
	}
	say("sec_ts: the chip at 0x%02x answers %02x %02x %02x\n", ADDRESS, id[0], id[1], id[2]);
	if (!regs_read(SEC_TS_READ_BOOT_STATUS, &boot, 1)) {
		say("sec_ts: its boot status could not be read\n");
		return false;
	}
	if (boot == SEC_TS_STATUS_BOOT_MODE) {
		say("sec_ts: the chip is in boot mode (0x%02x), not running its firmware 0x%02x: nothing is uploaded here\n", boot,
		    SEC_TS_STATUS_APP_MODE);
		return false;
	}
	say("sec_ts: its boot status is 0x%02x%s\n", boot, boot == SEC_TS_STATUS_APP_MODE ? " (its firmware runs)" : "");
	return true;
}

/* The board's two pins as the chip answered them; swapped once if nothing answered. */
static bool
identify_any_order(unsigned tries)
{
	uint8_t id[3];

	if (regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
		return identify(tries);
	}
	if (!last_read_took_the_bus) {
		return identify(tries);         /* (the bus, not the chip: the pins are not shown to be the other way round) */
	}
	if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		return false;
	}
	i2c_bus.sda = PIN_SCL;
	i2c_bus.scl = PIN_SDA;
	swapped = true;
	say("sec_ts: nothing answered on the board's pins; trying them the other way round\n");
	if (regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
		return identify(tries);
	}
	i2c_bus.sda = PIN_SDA;                  /* (not that either: back to what the board says) */
	i2c_bus.scl = PIN_SCL;
	swapped = false;
	return identify(tries);
}

static void
sec_ts_thread(__unused void *parameter, __unused wait_result_t result)
{
	int32_t looking_only = 0;
	bool ready;

	(void)PE_parse_boot_argn("touchscreen", &looking_only, sizeof(looking_only));
	looking_only = looking_only == -1;
	tlmm = ml_io_map(TLMM_PHYS, 0x100000);
	if (tlmm == 0) {
		say("sec_ts: the pins could not be mapped\n");
		thread_terminate(current_thread());
		return;
	}
	i2c_bus.sda = PIN_SDA;
	i2c_bus.scl = PIN_SCL;
	show_pins();
	if (looking_only) {
		(void)identify(1);      /* (reads only: nothing is powered or written) */
		thread_terminate(current_thread());
		return;
	}
	/* (busy covers the bring-up too: a run's end does not cut through the supplies coming up) */
	__atomic_store_n(&busy, true, __ATOMIC_SEQ_CST);
	if (!dvdd_on()) {
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		say("sec_ts: touch screen unavailable\n");
		thread_terminate(current_thread());
		return;
	}
	power_on();
	ready = identify_any_order(IDENTITY_TRIES);
	if (ready && !command(SEC_TS_CMD_SENSE_ON)) {
		say("sec_ts: the sense-on command was not acknowledged\n");
		ready = false;
	}
	if (!ready) {
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		say("sec_ts: touch screen unavailable\n");
		power_off();
		thread_terminate(current_thread());
		return;
	}
	__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
	say("sec_ts: touch screen ready, %u x %u, %u fingers; the event stack is read when its line is low, and every %u ms anyway\n",
	    panel_x, panel_y, contacts, POLL_FALLBACK_MS);
	for (unsigned tick = 1;; tick++) {
		__atomic_store_n(&busy, true, __ATOMIC_SEQ_CST);
		if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
			__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
			break;
		}
		/* (the line low says a report waits, so the stack is read now; every fallback tick it
		 * is read anyway, in case a pulse was missed between looks or the line never says) */
		if (!gpio_get(PIN_INT) || tick % (POLL_FALLBACK_MS / POLL_MS) == 0) {
			if (!read_events()) {
				if (seen.failures >= TROUBLE_READS) {
					say("sec_ts: %u reads in a row failed: the polling ends\n", seen.failures);
					__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
					break;
				}
			} else {
				seen.failures = 0;
			}
		}
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		if (tick % (60 * 1000 / POLL_MS) == 0) {
			say("sec_ts: so far %u reports, %u events, %u positions, %u reads failed; the interrupt line reads %s\n",
			    seen.reports, seen.events, seen.positions, seen.reads_failed, gpio_get(PIN_INT) ? "high" : "low");
		}
		wait_ms(POLL_MS);
	}
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		release_all();          /* (after the run's end no one is listening to the posts) */
	}
	power_off();
	thread_terminate(current_thread());
}

void
hakios_sec_ts_init(void)
{
	const struct hakios_board *b = hakios_board();
	int32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || !enabled) {
		return;
	}
	/* (called only on a board that lists "touch-sec-ts": bsd/dev/board/drivers.c) */
	if (b == NULL || b->pins.tlmm == 0) {
		say("sec_ts: disabled: the SoC file does not say where the pins are (pins { })\n");
		return;
	}
	if (WIRED->sda == WIRED->scl || WIRED->address == 0) {
		say("sec_ts: disabled: the board file does not say how the controller is wired (touch-i2c { })\n");
		return;
	}
	contacts = WIRED->contacts;
	panel_x = WIRED->max_x;
	panel_y = WIRED->max_y;
	if (contacts == 0 || contacts > 10 || panel_x == 0 || panel_y == 0 || panel_x > 0x1000 || panel_y > 0x1000) {
		say("sec_ts: disabled: touch-i2c { } contacts %u and coordinates %u x %u: 1 to 10 fingers, and coordinates of 1 to "
		    "0x1000, are what a report can say\n", contacts, panel_x, panel_y);
		return;
	}
	__atomic_store_n(&started, true, __ATOMIC_SEQ_CST);
	if (kernel_thread_start(sec_ts_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		__atomic_store_n(&started, false, __ATOMIC_SEQ_CST);
		say("sec_ts: cannot start the touch screen's thread\n");
	}
}

/*
 * At the run's end and on a panic's way out (osfmk/arm64/loader_return.c): no more polling, a transfer
 * cut off in its middle ended and the bus's pins given back, and the analog supply switched off again.
 * Spins, with interrupts off, a bounded time.
 */
void
hakios_sec_ts_quiesce(void)
{
	unsigned clocks = 0;

	if (!__atomic_load_n(&started, __ATOMIC_SEQ_CST)) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < 100 && __atomic_load_n(&busy, __ATOMIC_SEQ_CST); i++) {
		spin_us(1000);
	}
	if (tlmm == 0) {
		return;
	}
	if (__atomic_load_n(&on_bus, __ATOMIC_SEQ_CST)) {
		i2c_gpio_stop(&i2c_bus);
		bus_give_back();
		if (!i2c_gpio_level(PIN_SDA) || !i2c_gpio_level(PIN_SCL)) {
			bool came_back = i2c_gpio_unwedge(&i2c_bus, &clocks);

			bus_give_back();
			say("sec_ts: at the run's end: a transfer cut off: the bus %s after %u clocks\n",
			    came_back ? "came back" : "IS NOT AT REST", clocks);
		}
	}
	if (__atomic_load_n(&powered, __ATOMIC_SEQ_CST)) {
		say("sec_ts: at the run's end: %u reports, %u events, %u positions\n", seen.reports, seen.events, seen.positions);
	}
	power_off();
}
