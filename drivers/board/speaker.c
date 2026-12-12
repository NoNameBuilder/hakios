/*
 * The speakers: two Awinic AW88261 amplifiers. Their bus, addresses, interrupts and the pins of the
 * sound are the board's speaker { }; nothing here is touched unless a boot-arg asks for it.
 *
 * On the phone it was written for, each speaker has an amplifier of its own, an Awinic AW88261 (chip ID 0x2113, a "smart PA"),
 * set up over I2C -- the bus of the SoC's serial engine 3, GPIO 12 data and 13 clock, on which
 * Android's device tree and its running kernel have these two and nothing else -- and fed by
 * the SoC's first TDM interface ("MI2S 0": GPIO 97 bit clock, 100 frame sync, 99 data out),
 * which the audio DSP drives (board/sound.c). In Android's tree the amplifier at 0x35 is
 * "sound-channel 0" and takes slot 0 of the frame (the left channel), the one at 0x34 is
 * channel 1 and takes slot 1; neither has a reset pin.
 *
 * Two uses:
 *
 *   speaker_probe=1    reads registers and nothing else: the pins, the power names (below)
 *   speaker_probe=2    ... and asks the amplifiers who they are (I2C, below)
 *
 *   hakios_speaker_prepare() and the rest (sys/board/audio.h), for boot-arg sound=3 of
 *   board/sound.c: the amplifiers set up and run exactly as Android's own driver does it
 *   (the vendor's open kernel, techpack/audio/asoc/codecs/aw88263s_m20: aw882xx_device.c,
 *   aw882xx_init.c and aw882xx_pid_2113_reg.h; the phone runs its version 2.0.0), with the
 *   registers' values from Android's own configuration file -- /vendor/etc/aw882xx_acf.bin of
 *   the phone, which userland/build.sh puts into /fw of the system image from fw-audio/ and
 *   which is not in this repository. Its "Music" profile is what Android plays the speakers
 *   with (tinymix: aw_dev_0_prof, aw_dev_1_prof); 55 of its 57 registers read back from the
 *   idle chips under Android exactly as the file has them, and the other two as the driver
 *   leaves them (0x04 powered down and muted, 0x08 with the feedback off).
 *
 * What the driver does and this does the same way, per amplifier:
 *
 *   prepare  reads the chip ID and the four fuse registers; a soft reset (0x55aa into
 *            register 0); the profile's registers, every one but three as the file has them:
 *            0x04 keeps the power-down, amplifier power-down and mute bits as they are and
 *            sets the mute of the power stage ("ULS"), 0x08 has the feedback off, and 0x05 (the
 *            volume) is turned down to the lowest, -90 dB, right after; 0x50 gets the value the
 *            driver works out from the fuses (8192 * (1000 + icalk) / (1000 + vcalk)), which for
 *            this phone's two chips is the value Android left in them
 *   start    only while the TDM clock runs: power-down off, 2 ms, the PLL locked (status bits 0
 *            and 4); amplifier power-down off, 1 ms, the status as the driver wants it (bits 0, 4,
 *            8, 9); the feedback on; the two mutes off; the interrupts read away; the volume
 *            stays at the lowest
 *   volume   stepwise, 6 dB a step (the driver takes one every 100 us), to `below' eighths of a dB
 *            under Android's own level (the profile's 0x05, -2.1 dB, with Android's
 *            aw_dev_N_volume 0) and never above it
 *   stop     the power stage muted, the volume stepped down to the lowest, muted, the feedback
 *            off, 1 ms, amplifier power-down, power-down
 *
 * Every write is said in the log and read back; a value that does not read back as written, a
 * byte nobody acknowledges, or a fault in the status register (under-voltage, over-current of
 * the boost or the output, over-temperature, no clock, the watchdog, over-voltage) has both
 * amplifiers powered down at once (amplifier power-down and power-down, bits 1 and 0 of 0x04)
 * and nothing more done but that. An amplifier counts as powered down only once 0x04 reads back
 * with both bits set; until it does, the power-down is tried again whenever the amplifiers are
 * stopped (hakios_speaker_stop()) and on a panic's way out (hakios_speaker_quiesce()), and
 * board/sound.c sends the DSP silence in place of Darwin's sound. What is not done, compared
 * with Android: the DSP's Awinic algorithm, which protects the speakers with their calibration
 * (aw882xx_rx_switch); in its place the samples go through board/guard.c on their way here.
 * The driver's monitor is done (hakios_speaker_monitor(), below): once a second the chips'
 * temperature and the battery's voltage, and the reduction that the file's table asks for at
 * either.
 *
 * I2C is done by hand: a pin is either pulled low or let go (and the pull-ups raise it), at 100
 * kHz at most. For each register read or written the two pins are taken from the serial engine
 * (function qup03) as GPIOs and given back as they were found right after. A bus that is not at
 * rest is not touched -- but for a power-down: an amplifier cut off in the middle of a byte (by a
 * panic on another CPU, say) holds the data line low, and is clocked until it lets go
 * (i2c_gpio_unwedge()), then the power-down done. On a panic's way out the pins are given back as
 * the transaction it stopped found them.
 *
 * Register layouts: the files above, and Linux's sound/soc/codecs/aw88261.c; pins:
 * drivers/pinctrl/qcom/pinctrl-yupik.c of the same kernel and the phone's own device tree.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <sys/board/audio.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/uio.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static vm_offset_t tlmm, gcc, cmd_db;
static uint32_t probe_level;
static bool leaving;                    /* on a panic's way out: nothing sleeps, nothing is said but to the loader */

/* Every line to the loader's log as well: what is written to the amplifiers should be known even if the kernel dies. */
HAKIOS_DEFINE_SAY(!leaving)

#include "mmio.h"
#include "cache.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), leaving)   /* (spun on the way out) */

/* ---- pins ------------------------------------------------------------------------------------------ */

#define TLMM_PHYS               (hakios_board()->pins.tlmm)     /* the SoC file's pins { } */
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"                    /* a pin's two registers, and the four things done with them */

#include "i2c_gpio.h"                /* the two lines, a bit, a byte, the bus taken and given back */

/* which pins the bus is on, and each amplifier's address and interrupt pin, are the board's (speaker { }) */
static struct i2c_gpio i2c_bus;
#define PIN_SDA                 (i2c_bus.sda)
#define PIN_SCL                 (i2c_bus.scl)

static void
show_pin(unsigned pin, const char *what)
{
	uint32_t cfg = rd(GPIO_CFG(pin)), io = rd(GPIO_IO(pin));

	say("speaker: gpio%u (%s): function %u, pull %u, %u mA, %s, reads %u\n", pin, what, (cfg >> 2) & 15, cfg & 3,
	    (((cfg >> 6) & 7) + 1) * 2, (cfg & CFG_OUTPUT) ? (io & 2 ? "drives high" : "drives low") : "input", io & 1);
}

static void
show_pins(void)
{
	/* the sound's own pins, as the board has them (board/sound.c sets them up) */
	static const char *const sound[4] = { "the sound's bit clock", "the sound's frame sync", "the sound's data in", "the sound's data out" };

	show_pin(PIN_SDA, "I2C data");
	show_pin(PIN_SCL, "I2C clock");
	for (unsigned i = 0; i < 4; i++) {
		show_pin(hakios_board()->speaker.sound_pin[i], sound[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		char what[40];

		snprintf(what, sizeof(what), "the amplifier %#x's interrupt", hakios_board()->speaker.address[i]);
		show_pin(hakios_board()->speaker.interrupt[i], what);
	}
}

/* ---- I2C by hand ----------------------------------------------------------------------------------- */

static bool powering_down;              /* both are being powered down at once: a bus held low is clocked free first */
static bool hushed;                     /* a power-down tried again and again: what fails is not said every time */
static volatile bool in_transaction;    /* the pins are taken (on a panic's way out: by a CPU that was stopped there) */

/*
 * The bus taken for one transaction; false if it is not at rest. Only for a power-down, a bus whose data line
 * is held low -- an amplifier cut off in the middle of a byte, by a transfer that a panic stopped on another
 * CPU, or by one of ours -- is clocked until it lets go (i2c_gpio_unwedge()); otherwise nothing is driven.
 */
static bool
bus_take(void)
{
	unsigned clocks;

	if (i2c_gpio_take(&i2c_bus)) {
		in_transaction = true;
		return true;
	}
	if (powering_down && i2c_gpio_unwedge(&i2c_bus, &clocks)) {
		say("speaker: the I2C bus was held low: an amplifier let go of the data line after %u clocks\n", clocks);
		in_transaction = true;
		return true;
	}
	if (!hushed) {
		say("speaker: the I2C bus is not at rest (gpio%u reads %u, gpio%u reads %u): %s\n", PIN_SDA, i2c_gpio_level(PIN_SDA),
		    PIN_SCL, i2c_gpio_level(PIN_SCL), powering_down ? "nine clocks did not free it" : "not touched");
	}
	return false;
}

static void
bus_give_back(void)
{
	i2c_gpio_give_back(&i2c_bus);
	in_transaction = false;
}

/* A 16-bit register of an Awinic amplifier, most significant byte first. Returns false if nobody answers. */
static bool
register_read(uint8_t address, uint8_t reg, uint16_t *value)
{
	bool answered;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(address << 1)) && i2c_gpio_write(&i2c_bus, reg);
	if (answered) {
		i2c_gpio_start(&i2c_bus);
		answered = i2c_gpio_write(&i2c_bus, (uint8_t)(address << 1 | 1));
	}
	if (answered) {
		*value = (uint16_t)(i2c_gpio_read(&i2c_bus, true) << 8);
		*value |= i2c_gpio_read(&i2c_bus, false);
	}
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

static bool
register_write(uint8_t address, uint8_t reg, uint16_t value)
{
	bool answered;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(address << 1)) && i2c_gpio_write(&i2c_bus, reg) && i2c_gpio_write(&i2c_bus, (uint8_t)(value >> 8)) &&
	    i2c_gpio_write(&i2c_bus, (uint8_t)value);
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

static const char *
amplifier_name(uint16_t id)
{
	switch (id) {
	case 0x1852: return "AW88194/AW88195";
	case 0x2013: return "AW88264";
	case 0x2032: return "AW88266";
	case 0x2049: return "AW88395";
	case 0x2055: return "AW88256";
	case 0x2066: return "AW88166";
	case 0x2071: return "AW88350";
	case 0x2113: return "AW88261";
	case 0x2183: return "AW88399";
	case 0x2308: return "AW88230";
	}
	return "an amplifier this list does not know";
}

/* ---- the amplifiers, as Android's driver runs them -------------------------------------------------- */

#define AW_ID                   0x00            /* reads the chip ID; 0x55aa written resets the chip */
#define AW_ID_AW88261           0x2113
#define AW_SOFT_RESET           0x55aa
#define AW_SYSST                0x01
#define AW_SYSINT               0x02            /* read: cleared */
#define AW_SYSINTM              0x03
#define AW_SYSCTRL              0x04
#define AW_SYSCTRL2             0x05            /* [9:0] the volume, attenuation: [9:6] 6 dB steps, [5:0] eighths of a dB */
#define AW_I2SCTRL3             0x08
#define AW_VBAT                 0x21            /* [9:0] the battery's voltage as the amplifier sees it: x 6025 / 1023 mV */
#define AW_TEMP                 0x22            /* [9:0] the amplifier's temperature, degrees Celsius, two's complement */
#define AW_PVDD                 0x23            /* [9:0] its boosted supply */
#define AW_ISNDAT               0x24            /* the current and voltage sense, as last measured */
#define AW_VSNDAT               0x25
#define AW_DBGCTRL              0x14
#define AW_VSNTM1               0x50
#define AW_EFRH4                0x78
#define AW_EFRH3                0x79
#define AW_EFRL4                0x7c
#define AW_EFRL3                0x7d

#define SYSCTRL_PWDN            (1u << 0)
#define SYSCTRL_AMPPD           (1u << 1)
#define SYSCTRL_HMUTE           (1u << 8)
#define SYSCTRL_ULS_HMUTE       (1u << 14)
#define I2SCTRL3_TXEN           (1u << 6)
#define DBGCTRL_EF_OR           (1u << 3)       /* the fuses' two copies are or-ed; else and-ed */
#define SYSINTM_DEFAULT         0xffff

#define SYSST_PLLS              (1u << 0)
#define SYSST_OTHS              (1u << 1)
#define SYSST_OCDS              (1u << 3)
#define SYSST_CLKS              (1u << 4)
#define SYSST_NOCLKS            (1u << 5)
#define SYSST_WDS               (1u << 6)
#define SYSST_SWS               (1u << 8)
#define SYSST_BSTS              (1u << 9)
#define SYSST_BSTOCS            (1u << 11)
#define SYSST_UVLS              (1u << 14)
#define SYSST_OVP2S             (1u << 15)
#define SYSST_PLL_CHECK         (SYSST_CLKS | SYSST_PLLS)
#define SYSST_CHECK             (SYSST_BSTS | SYSST_SWS | SYSST_CLKS | SYSST_PLLS)
#define SYSST_FAULTS            (SYSST_OVP2S | SYSST_UVLS | SYSST_BSTOCS | SYSST_WDS | SYSST_NOCLKS | SYSST_OCDS | SYSST_OTHS)

#define VOLUME_LOWEST           (90 * 8)        /* the driver's "mute volume", in eighths of a dB */
#define VOLUME_STEP             (6 * 8)
#define STATUS_TRIES            10              /* the driver's AW_DEV_SYSST_CHECK_MAX, 2 ms apart */

/* Android's configuration file ("ACF", Awinic's format; Linux: sound/soc/codecs/aw88395/aw88395_lib.c) */
#define ACF_PROFILE_MUSIC       0
#define ACF_DATA_REGISTERS      4               /* a block with a header of its own and registers in it */
#define ACF_DATA_MONITOR        10              /* the driver's "monitor": what to do when the chip is cold or the battery low */
#define MONITOR_ROWS            8
#define ACF_BLOCK_HEADER        0x3c

struct amplifier {
	uint8_t address;
	unsigned device;                /* the file's device number for it (Android's sound-channel) */
	char where[20];                 /* for the log: "0x35, slot 0" */
	uint16_t profile[64][2];        /* register, value */
	unsigned count;
	uint16_t sysctrl;               /* what the profile has for 0x04, 0x08 and 0x05 */
	uint16_t i2sctrl3;
	uint16_t volume_at;             /* Android's level: from the profile's 0x05, in eighths of a dB of attenuation */
	uint16_t volume;                /* where it is now */
	uint16_t volume_high;           /* the profile's bits 15:10 of 0x05, which the volume leaves as they are */
	bool prepared, started;
	bool down_pending;              /* told to power down, and not yet read back so: tried again (stop, quiesce) */
	unsigned down_tries;
	/* the monitor's tables (from the file) and what was last seen */
	struct { int16_t min, max; uint16_t less; } temp_rows[MONITOR_ROWS], vbat_rows[MONITOR_ROWS];
	unsigned temp_count, vbat_count;
	uint64_t looks;                 /* (64 bits: the average divides by as many as there have been, up to three) */
	int temps[3], vbats[3];
	int temp_row, vbat_row;
};

static struct amplifier amplifiers[2] = {
	{ .device = 0, .temp_row = -1, .vbat_row = -1 },
	{ .device = 1, .temp_row = -1, .vbat_row = -1 },
};
static bool broken;                     /* something went wrong: both are powered down (or that is tried again), nothing more is done */

/* The board's speaker { } taken: the bus's pins, each amplifier's address. False if the board file has none. */
static bool
wired(void)
{
	const struct hakios_board *b = hakios_board();

	if (b->speaker.sda == b->speaker.scl) {
		return false;
	}
	i2c_bus.sda = b->speaker.sda;
	i2c_bus.scl = b->speaker.scl;
	for (unsigned i = 0; i < 2; i++) {
		amplifiers[i].address = b->speaker.address[i];
		snprintf(amplifiers[i].where, sizeof(amplifiers[i].where), "%#x, slot %u", amplifiers[i].address, i);
	}
	return true;
}

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/*
 * The driver's monitor for one amplifier (Android has it on: aw_dev_N_monitor), from the file: every second it
 * reads the chip's temperature and the battery's voltage, and a table says what to do for each range of them.
 * This file's: at 7 to 100 degrees nothing; at 2 to 5 degrees 3 dB less, at -2 to 0 4.5 dB, at -50 to -5 8 dB (and
 * a lower current limit for the boost, which is not done here); from 3.85 V nothing, at 3.65 to 3.75 V and up to
 * 3.55 V a lower "vmax" for the DSP's algorithm, which does not run here. In its temperature rows a vmax goes with
 * each reduction of the volume, so the battery rows' vmax is turned into a volume reduction in the same proportion
 * (the first temperature row's: 3 dB for its vmax): 1.6 and 3.1 dB. Between the ranges the last one holds.
 *   block: checksum (of the bytes after it), version, chip name[16], ui version, the time and count of looks,
 *   switches, then for the temperatures and for the voltages each: a value, the number of rows, a row's size and
 *   the rows' offset; a row: int16 lowest, int16 highest, uint16 boost current, uint16 reduction (eighths of a
 *   dB), int32 vmax
 */
static void
acf_monitor(uint16_t device, const uint8_t *block, uint32_t length)
{
	struct amplifier *a = NULL;
	uint32_t sum = 0, temp_count, temp_size, temp_at, vbat_count, vbat_size, vbat_at;
	int64_t per_eighth = 0;

	for (unsigned i = 0; i < 2; i++) {
		if (amplifiers[i].device == device) {
			a = &amplifiers[i];
		}
	}
	if (a == NULL || length < 0x48) {
		return;
	}
	for (uint32_t i = 4; i < length; i++) {
		sum += block[i];
	}
	temp_count = le32(block + 0x2c);
	temp_size = le32(block + 0x30);
	temp_at = le32(block + 0x34);
	vbat_count = le32(block + 0x3c);
	vbat_size = le32(block + 0x40);
	vbat_at = le32(block + 0x44);
	/* (in 64 bits: a size or a place of the file's own that would wrap a 32-bit sum is not a table inside the block) */
	if (sum != le32(block) || temp_size < 12 || vbat_size < 12 || temp_count > MONITOR_ROWS || vbat_count > MONITOR_ROWS ||
	    (uint64_t)temp_at + (uint64_t)temp_count * temp_size > length ||
	    (uint64_t)vbat_at + (uint64_t)vbat_count * vbat_size > length) {
		say("speaker: device %u's monitor table is not of the shape known: not used\n", device);
		return;
	}
	for (uint32_t i = 0; i < temp_count; i++) {
		const uint8_t *row = block + temp_at + i * temp_size;
		int32_t vmax = (int32_t)le32(row + 8);

		a->temp_rows[i].min = (int16_t)(row[0] | row[1] << 8);
		a->temp_rows[i].max = (int16_t)(row[2] | row[3] << 8);
		a->temp_rows[i].less = (uint16_t)(row[6] | row[7] << 8);
		if (per_eighth == 0 && a->temp_rows[i].less != 0 && vmax < 0) {
			per_eighth = -(int64_t)vmax / a->temp_rows[i].less;
		}
	}
	for (uint32_t i = 0; i < vbat_count; i++) {
		const uint8_t *row = block + vbat_at + i * vbat_size;
		int32_t vmax = (int32_t)le32(row + 8);

		a->vbat_rows[i].min = (int16_t)(row[0] | row[1] << 8);
		a->vbat_rows[i].max = (int16_t)(row[2] | row[3] << 8);
		a->vbat_rows[i].less = (uint16_t)(row[6] | row[7] << 8);
		if (vmax < 0 && per_eighth > 0) {
			uint64_t less = a->vbat_rows[i].less + (uint64_t)((-(int64_t)vmax + per_eighth / 2) / per_eighth);

			a->vbat_rows[i].less = less > 0xffff ? 0xffff : (uint16_t)less;
		}
	}
	a->temp_count = temp_count;
	a->vbat_count = vbat_count;
	for (uint32_t i = 0; i < temp_count; i++) {
		say("speaker: the amplifier %s's monitor: at %d to %d degrees, %u.%03u dB less\n", a->where, a->temp_rows[i].min,
		    a->temp_rows[i].max, a->temp_rows[i].less / 8, a->temp_rows[i].less % 8 * 125);
	}
	for (uint32_t i = 0; i < vbat_count; i++) {
		say("speaker: the amplifier %s's monitor: at %d to %d mV, %u.%03u dB less\n", a->where, a->vbat_rows[i].min,
		    a->vbat_rows[i].max, a->vbat_rows[i].less / 8, a->vbat_rows[i].less % 8 * 125);
	}
}

/* The "Music" profile of every amplifier, from the file; false if the file is not of the shape known. */
static bool
acf_profiles(const uint8_t *acf, uint64_t size)
{
	uint32_t entry_size, entries, at;

	if (size < 0x50 || size > 0x100000) {
		say("speaker: the configuration file is %llu bytes: not one of Awinic's\n", size);
		return false;
	}
	entry_size = le32(acf + 0x34);
	entries = le32(acf + 0x38);
	at = le32(acf + 0x3c);
	if (entries == 0 || entries > 64 || entry_size % entries != 0 || entry_size / entries < 0x30 ||
	    (uint64_t)at + entry_size > size) {
		say("speaker: the configuration file's table (%u entries, %u bytes at %#x) is not of a shape known\n", entries,
		    entry_size, at);
		return false;
	}
	for (uint32_t e = 0; e < entries; e++) {
		const uint8_t *entry = acf + at + e * (entry_size / entries);
		char name[17];
		uint16_t device = (uint16_t)(entry[20] | entry[21] << 8), profile = (uint16_t)(entry[26] | entry[27] << 8);
		uint32_t kind = le32(entry + 28), length = le32(entry + 32), offset = le32(entry + 36);
		uint32_t checksum, sum = 0, data_length, count;
		const uint8_t *block = acf + offset;
		struct amplifier *a = NULL;

		memcpy(name, entry + 4, 16);
		name[16] = 0;
		if (kind == ACF_DATA_MONITOR) {
			acf_monitor(device, (uint64_t)offset + length <= size ? acf + offset : acf,
			    (uint64_t)offset + length <= size ? length : 0);
			continue;
		}
		if (kind != ACF_DATA_REGISTERS || profile != ACF_PROFILE_MUSIC || strcmp(name, "aw88261") != 0) {
			continue;
		}
		for (unsigned i = 0; i < 2; i++) {
			if (amplifiers[i].device == device) {
				a = &amplifiers[i];
			}
		}
		if (a == NULL || (uint64_t)offset + length > size || length < ACF_BLOCK_HEADER + 4) {
			say("speaker: the configuration file's entry %u (device %u) does not fit\n", e, device);
			return false;
		}
		checksum = le32(block);
		data_length = le32(block + 0x10);
		count = le32(block + ACF_BLOCK_HEADER);
		if (ACF_BLOCK_HEADER + data_length > length || data_length != 4 + 4 * count || count > 64 ||
		    le32(block + 0x20) != 2 || le32(block + 0x24) != 2) {
			say("speaker: device %u's Music profile is not a list of 16-bit registers (%u bytes, %u registers)\n", device,
			    data_length, count);
			return false;
		}
		for (uint32_t i = 4; i < ACF_BLOCK_HEADER + data_length; i++) {
			sum += block[i];
		}
		if (sum != checksum) {
			say("speaker: device %u's Music profile does not add up (%#x, the file says %#x)\n", device, sum, checksum);
			return false;
		}
		a->count = count;
		for (uint32_t i = 0; i < count; i++) {
			const uint8_t *pair = block + ACF_BLOCK_HEADER + 4 + 4 * i;

			a->profile[i][0] = (uint16_t)(pair[0] | pair[1] << 8);
			a->profile[i][1] = (uint16_t)(pair[2] | pair[3] << 8);
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		bool have[3] = { false, false, false };

		for (unsigned r = 0; r < a->count; r++) {
			uint16_t reg = a->profile[r][0], value = a->profile[r][1];

			if (reg == AW_SYSCTRL) {
				a->sysctrl = value;
				have[0] = true;
			} else if (reg == AW_I2SCTRL3) {
				a->i2sctrl3 = value;
				have[1] = true;
			} else if (reg == AW_SYSCTRL2) {
				/* the driver's aw_pid_2113_reg_val_to_db() */
				a->volume_at = (uint16_t)(((value & 0x3ff) >> 6) * VOLUME_STEP + (value & 0x3f));
				a->volume_high = value & 0xfc00;
				have[2] = true;
			} else if (reg == AW_ID || reg >= 0x70) {
				say("speaker: device %u's Music profile writes register %#x, which is not one of the configuration's\n",
				    a->device, reg);
				return false;
			}
		}
		if (a->count == 0 || !have[0] || !have[1] || !have[2] || a->volume_at >= VOLUME_LOWEST) {
			say("speaker: no usable Music profile for device %u (the amplifier at %#x) in the configuration file\n",
			    a->device, a->address);
			return false;
		}
		say("speaker: the amplifier %s: Music profile of %u registers; Android's volume there is -%u.%03u dB (%#x)\n", a->where,
		    a->count, a->volume_at / 8, a->volume_at % 8 * 125, a->volume_at);
	}
	return true;
}

/*
 * One amplifier powered down at once: amplifier power-down, power-down and mute set in 0x04. It counts as
 * stopped only once 0x04 reads back with both power-down bits set; until then it is a power-down still to
 * be done, which hakios_speaker_stop() and hakios_speaker_quiesce() try again.
 */
static bool
power_down_one(struct amplifier *a)
{
	uint16_t value = 0, after = 0;
	bool down;

	a->down_pending = true;
	a->down_tries++;
	if (!register_read(a->address, AW_SYSCTRL, &value)) {
		value = a->sysctrl;
	}
	value |= SYSCTRL_PWDN | SYSCTRL_AMPPD | SYSCTRL_HMUTE;
	if (!register_write(a->address, AW_SYSCTRL, value) || !register_read(a->address, AW_SYSCTRL, &after)) {
		if (!hushed) {
			say("speaker: the amplifier %s: 0x04 <- 0x%04x NOT ACKNOWLEDGED: NOT KNOWN TO BE POWERED DOWN, to be tried again\n",
			    a->where, value);
		}
		return false;
	}
	down = (after & (SYSCTRL_PWDN | SYSCTRL_AMPPD)) == (SYSCTRL_PWDN | SYSCTRL_AMPPD);
	say("speaker: the amplifier %s: 0x04 <- 0x%04x, reads 0x%04x%s\n", a->where, value, after, down ? "" :
	    ": NOT POWERED DOWN, to be tried again");
	if (!down) {
		return false;
	}
	if (a->down_tries > 1) {
		say("speaker: THE AMPLIFIER %s IS POWERED DOWN, at try %u\n", a->where, a->down_tries);
	}
	a->down_pending = false;
	a->down_tries = 0;
	a->started = false;
	return true;
}

/* Both powered down at once, without the driver's ceremony: a fault, or a value that did not stick. */
static void
power_down_now(const char *why)
{
	broken = true;
	say("speaker: %s: BOTH AMPLIFIERS ARE POWERED DOWN AT ONCE (0x04: amplifier power-down and power-down set)\n", why);
	powering_down = true;
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];

		if (!a->prepared && !a->started && !a->down_pending) {
			continue;
		}
		(void)power_down_one(a);
	}
	powering_down = false;
}

/* The power-downs that did not read back, tried again: said the first few times, and when one takes. */
static void
power_down_again(void)
{
	powering_down = true;
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];

		if (!a->down_pending) {
			continue;
		}
		hushed = a->down_tries >= 3;
		(void)power_down_one(a);
	}
	hushed = false;
	powering_down = false;
}

/* One register written, said and read back; false (and both powered down) if it did not stick. */
static bool
put(struct amplifier *a, uint8_t reg, uint16_t value)
{
	uint16_t after = 0;

	if (broken) {
		return false;
	}
	if (!register_write(a->address, reg, value)) {
		say("speaker: the amplifier %s: 0x%02x <- 0x%04x NOT ACKNOWLEDGED\n", a->where, reg, value);
		power_down_now("a write was not acknowledged");
		return false;
	}
	if (!register_read(a->address, reg, &after)) {
		say("speaker: the amplifier %s: 0x%02x <- 0x%04x, NOT READ BACK\n", a->where, reg, value);
		power_down_now("a register could not be read back");
		return false;
	}
	say("speaker: the amplifier %s: 0x%02x <- 0x%04x, reads 0x%04x%s\n", a->where, reg, value, after, after == value ? "" :
	    ": NOT AS WRITTEN");
	if (after != value) {
		power_down_now("a register did not read back as written");
		return false;
	}
	return true;
}

static bool
get(struct amplifier *a, uint8_t reg, uint16_t *value)
{
	if (!register_read(a->address, reg, value)) {
		say("speaker: the amplifier %s: 0x%02x NOT READ\n", a->where, reg);
		return false;
	}
	return true;
}

/* The bits of 0x04 named in `bits' set or cleared, the rest as they read. */
static bool
sysctrl(struct amplifier *a, uint16_t bits, bool set)
{
	uint16_t value;

	if (broken) {
		return false;
	}
	if (!get(a, AW_SYSCTRL, &value)) {
		/* (as a write that does not stick: an amplifier half stopped, or half started, is not left running) */
		power_down_now("0x04 could not be read");
		return false;
	}
	return put(a, AW_SYSCTRL, set ? (value | bits) : (value & ~bits));
}

/* The volume register at `volume' eighths of a dB of attenuation (the driver's aw_pid_2113_set_volume()). */
static bool
set_volume(struct amplifier *a, uint16_t volume)
{
	uint16_t value;

	if (volume > VOLUME_LOWEST) {
		volume = VOLUME_LOWEST;
	}
	if (volume < a->volume_at) {
		volume = a->volume_at;  /* never louder than Android */
	}
	/* (the other bits as the profile has them and as they were written: not read first, for a quick fade) */
	value = (uint16_t)(a->volume_high | (volume / VOLUME_STEP) << 6 | volume % VOLUME_STEP);
	if (broken || !put(a, AW_SYSCTRL2, value)) {
		return false;
	}
	a->volume = volume;
	return true;
}

/* What the status register says, and whether it says a fault. A status that could not be read is a fault, and reads as 0xffff. */
static bool
faulty(struct amplifier *a, uint16_t *status)
{
	if (!get(a, AW_SYSST, status)) {
		*status = 0xffff;       /* (said in the line that reports the fault: not what was in memory) */
		return true;
	}
	return (*status & SYSST_FAULTS) != 0;
}

bool
hakios_speaker_prepare(const uint8_t *acf, uint64_t size)
{
	if (!hakios_board_has(HAKIOS_HAS_SPEAKER_AW88261) || hakios_board()->pins.tlmm == 0) {
		say("speaker: not on this board: its board.dts lists no \"speaker-aw88261\", or its SoC file has no pins { }\n");
		return false;
	}
	if (!wired()) {
		say("speaker: the board file does not say which pins the amplifiers are on (speaker { })\n");
		return false;
	}
	if (tlmm == 0) {
		tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	}
	broken = false;
	say("speaker: the amplifiers are prepared as Android's driver prepares them; the I2C pins as found:\n");
	show_pins();
	if (!acf_profiles(acf, size)) {
		return false;
	}
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		uint16_t id = 0, h4 = 0, h3 = 0, l4 = 0, l3 = 0, icalk_bits, vcalk_bits;
		int icalk, vcalk;
		uint16_t vcalb, ef_or = 0;

		if (!get(a, AW_ID, &id)) {
			say("speaker: nobody at I2C address %#x: not powered, or not there\n", a->address);
			power_down_now("an amplifier does not answer");
			return false;
		}
		say("speaker: the amplifier %s: chip ID 0x%04x, %s\n", a->where, id, amplifier_name(id));
		if (id != AW_ID_AW88261) {
			return false;
		}
		if (!get(a, AW_EFRH4, &h4) || !get(a, AW_EFRH3, &h3) || !get(a, AW_EFRL4, &l4) || !get(a, AW_EFRL3, &l3)) {
			return false;
		}
		for (unsigned r = 0; r < a->count; r++) {
			if (a->profile[r][0] == AW_DBGCTRL) {
				ef_or = a->profile[r][1] & DBGCTRL_EF_OR;
			}
		}
		/* the driver's aw_dev_get_icalk(), aw_dev_get_vcalk() and aw_dev_set_vcalb() */
		icalk_bits = ef_or ? ((h4 & 0x3ff) | (l4 & 0x3ff)) : ((h4 & 0x3ff) & (l4 & 0x3ff));
		vcalk_bits = ef_or ? ((h3 & 0x3ff) | (l3 & 0x3ff)) : ((h3 & 0x3ff) & (l3 & 0x3ff));
		icalk = 1000 + ((icalk_bits & 0x200) ? (int)icalk_bits - 0x400 : (int)icalk_bits);
		vcalk = 1000 + ((vcalk_bits & 0x200) ? (int)vcalk_bits - 0x400 : (int)vcalk_bits);
		if (vcalk <= 0 || icalk <= 0) {
			say("speaker: the amplifier %s: fuses %#x %#x %#x %#x make no sense\n", a->where, h4, h3, l4, l3);
			return false;
		}
		vcalb = (uint16_t)(8192 * icalk / vcalk);
		say("speaker: the amplifier %s: fuses 0x%04x 0x%04x 0x%04x 0x%04x: icalk %d, vcalk %d, so 0x50 is to be 0x%04x\n", a->where,
		    h4, h3, l4, l3, icalk, vcalk, vcalb);

		say("speaker: the amplifier %s: soft reset (0x00 <- 0x55aa), as the driver does it first\n", a->where);
		a->prepared = true;
		if (!register_write(a->address, AW_ID, AW_SOFT_RESET)) {
			power_down_now("the soft reset was not acknowledged");
			return false;
		}
		wait_ms(2);
		for (unsigned r = 0; r < a->count; r++) {
			uint8_t reg = (uint8_t)a->profile[r][0];
			uint16_t value = a->profile[r][1], now;

			switch (reg) {
			case AW_SYSINTM:
				value = SYSINTM_DEFAULT;
				break;
			case AW_SYSCTRL:
				/* the three power and mute bits stay as they are; the power stage's mute on */
				if (!get(a, AW_SYSCTRL, &now)) {
					power_down_now("0x04 could not be read");
					return false;
				}
				value = (uint16_t)((value & ~(SYSCTRL_PWDN | SYSCTRL_AMPPD | SYSCTRL_HMUTE)) |
				    (now & (SYSCTRL_PWDN | SYSCTRL_AMPPD | SYSCTRL_HMUTE)) | SYSCTRL_ULS_HMUTE);
				break;
			case AW_I2SCTRL3:
				value &= (uint16_t)~I2SCTRL3_TXEN;
				break;
			case AW_VSNTM1:
				continue;
			}
			if (!put(a, reg, value)) {
				return false;
			}
		}
		if (!put(a, AW_VSNTM1, vcalb) || !set_volume(a, VOLUME_LOWEST)) {
			return false;
		}
	}
	say("speaker: BOTH AMPLIFIERS ARE CONFIGURED as Android's Music profile has them: powered down, muted, at the lowest volume\n");
	return true;
}

bool
hakios_speaker_start(void)
{
	/*
	 * Both prepared, before either is started. A preparing that stopped at the second (another chip there, its fuses
	 * not read) leaves the first prepared and not broken: asked to start, the first would be powered up and unmuted,
	 * and the second's "not prepared" would then end it with false -- the first left running and unmuted, nothing
	 * powered down, by a start that says it did not start.
	 */
	if (broken || !amplifiers[0].prepared || !amplifiers[1].prepared) {
		return false;
	}
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		uint16_t status = 0, interrupts = 0;
		unsigned tries;

		if (broken || !a->prepared) {
			return false;
		}
		say("speaker: the amplifier %s: power-down off\n", a->where);
		a->started = true;
		if (!sysctrl(a, SYSCTRL_PWDN, false)) {
			return false;
		}
		wait_ms(2);
		for (tries = 0; tries < STATUS_TRIES; tries++) {
			if (!get(a, AW_SYSST, &status)) {
				power_down_now("the status could not be read");
				return false;
			}
			if ((status & SYSST_PLL_CHECK) == SYSST_PLL_CHECK) {
				break;
			}
			wait_ms(2);
		}
		say("speaker: the amplifier %s: status 0x%04x: its PLL %s\n", a->where, status, tries < STATUS_TRIES ?
		    "IS LOCKED to the bit clock" : "DOES NOT LOCK: no clock?");
		if (tries == STATUS_TRIES) {
			power_down_now("an amplifier's PLL does not lock");
			return false;
		}
		say("speaker: the amplifier %s: amplifier power-down off\n", a->where);
		if (!sysctrl(a, SYSCTRL_AMPPD, false)) {
			return false;
		}
		wait_ms(1);
		for (tries = 0; tries < STATUS_TRIES; tries++) {
			if (faulty(a, &status)) {
				break;
			}
			if ((status & SYSST_CHECK) == SYSST_CHECK) {
				break;
			}
			wait_ms(2);
		}
		say("speaker: the amplifier %s: status 0x%04x\n", a->where, status);
		if ((status & SYSST_FAULTS) != 0 || (status & SYSST_CHECK) != SYSST_CHECK) {
			power_down_now((status & SYSST_FAULTS) ? "an amplifier reports a fault" : "an amplifier's status is not as "
			    "the driver wants it");
			return false;
		}
		if (!put(a, AW_I2SCTRL3, a->i2sctrl3) ||        /* the feedback on, as the profile has it */
		    !sysctrl(a, SYSCTRL_ULS_HMUTE, false) || !sysctrl(a, SYSCTRL_HMUTE, false)) {
			return false;
		}
		if (!get(a, AW_SYSINT, &interrupts) || !get(a, AW_SYSINT, &interrupts) || !put(a, AW_SYSINTM, SYSINTM_DEFAULT)) {
			power_down_now("the interrupts could not be read");
			return false;
		}
		if (faulty(a, &status)) {
			say("speaker: the amplifier %s: status 0x%04x\n", a->where, status);
			power_down_now("an amplifier reports a fault");
			return false;
		}
		say("speaker: THE AMPLIFIER %s RUNS, unmuted at the lowest volume (status 0x%04x)\n", a->where, status);
	}
	return true;
}

bool
hakios_speaker_volume(uint32_t below, uint32_t step_ms)
{
	uint16_t status;

	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		uint32_t target = below > VOLUME_LOWEST ? VOLUME_LOWEST : a->volume_at + below;

		if (broken || !a->started) {
			return false;
		}
		if (target > VOLUME_LOWEST) {
			target = VOLUME_LOWEST;
		}
		say("speaker: the amplifier %s: the volume to -%u.%03u dB (Android's level less %u.%03u dB), 6 dB a step every %u ms\n",
		    a->where, target / 8, target % 8 * 125, (target - a->volume_at) / 8, (target - a->volume_at) % 8 * 125, step_ms);
	}
	/* both together, a step every step_ms, the status looked at after every step */
	for (;;) {
		bool moved = false;

		for (unsigned i = 0; i < 2; i++) {
			struct amplifier *a = &amplifiers[i];
			uint32_t target = below > VOLUME_LOWEST ? VOLUME_LOWEST : a->volume_at + below, next;

			if (target > VOLUME_LOWEST) {
				target = VOLUME_LOWEST;
			}
			if (a->volume == target) {
				continue;
			}
			next = a->volume > target ? (a->volume - target > VOLUME_STEP ? (uint32_t)a->volume - VOLUME_STEP : target) :
			    (target - a->volume > VOLUME_STEP ? (uint32_t)a->volume + VOLUME_STEP : target);
			if (!set_volume(a, (uint16_t)next)) {
				return false;
			}
			/* (a slow fade looks at the status after every step, a quick one once it is over) */
			if (step_ms >= 10 && faulty(a, &status)) {
				say("speaker: the amplifier %s: status 0x%04x\n", a->where, status);
				power_down_now("an amplifier reports a fault");
				return false;
			}
			moved = true;
		}
		if (!moved) {
			break;
		}
		if (step_ms) {
			wait_ms(step_ms);
		}
	}
	return hakios_speaker_healthy();
}

bool
hakios_speaker_healthy(void)
{
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		uint16_t status;

		if (broken) {
			return false;
		}
		if (!a->started) {
			continue;
		}
		if (faulty(a, &status)) {
			say("speaker: the amplifier %s: status 0x%04x\n", a->where, status);
			power_down_now("an amplifier reports a fault");
			return false;
		}
	}
	return true;
}

/* the row of a monitor table that a value falls in; between rows, the one before */
static int
monitor_row(const struct amplifier *a, bool temperature, int value, int before)
{
	unsigned count = temperature ? a->temp_count : a->vbat_count;

	for (unsigned i = 0; i < count; i++) {
		int min = temperature ? a->temp_rows[i].min : a->vbat_rows[i].min;
		int max = temperature ? a->temp_rows[i].max : a->vbat_rows[i].max;

		if (value >= min && value <= max) {
			return (int)i;
		}
	}
	return before;
}

/*
 * The driver's monitor, once: the temperature and the battery voltage of every amplifier that runs (the average of
 * the last three looks, as the file's count says), and the reduction their tables ask for, the larger of the two
 * amplifiers'. With `tell', what was read (also the boosted supply and the current and voltage sense, raw).
 */
uint32_t
hakios_speaker_monitor(bool tell)
{
	uint32_t wanted = 0;

	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];
		uint16_t vbat = 0, temp = 0, pvdd = 0, isn = 0, vsn = 0;
		int t = 0, v = 0;
		uint32_t less = 0;

		if (broken || !a->started) {
			continue;
		}
		if (!get(a, AW_VBAT, &vbat) || !get(a, AW_TEMP, &temp)) {
			/* (as a status that could not be read, faulty(): a byte nobody acknowledges) */
			power_down_now("an amplifier's temperature or the battery could not be read");
			return wanted;
		}
		a->temps[a->looks % 3] = (temp & 0x200) ? (int)(temp & 0x3ff) - 0x400 : (int)(temp & 0x3ff);
		a->vbats[a->looks % 3] = (int)(vbat & 0x3ff) * 6025 / 1023;
		a->looks++;
		for (unsigned k = 0; k < 3 && k < a->looks; k++) {
			t += a->temps[k];
			v += a->vbats[k];
		}
		t /= (int)(a->looks < 3 ? a->looks : 3);
		v /= (int)(a->looks < 3 ? a->looks : 3);
		a->temp_row = monitor_row(a, true, t, a->temp_row);
		a->vbat_row = monitor_row(a, false, v, a->vbat_row);
		less = (a->temp_row >= 0 ? a->temp_rows[a->temp_row].less : 0) + (a->vbat_row >= 0 ? a->vbat_rows[a->vbat_row].less : 0);
		if (less > wanted) {
			wanted = less;
		}
		if (tell) {
			if (!get(a, AW_PVDD, &pvdd) || !get(a, AW_ISNDAT, &isn) || !get(a, AW_VSNDAT, &vsn)) {
				power_down_now("an amplifier's supply or sense could not be read");
				return wanted;
			}
			say("speaker: the amplifier %s: %d degrees, the battery %d mV (0x%03x, 0x%03x; supply 0x%03x, sense 0x%04x 0x%04x): "
			    "%u.%03u dB less\n", a->where, t, v, temp, vbat, pvdd, isn, vsn, less / 8, less % 8 * 125);
		}
	}
	return wanted;
}

void
hakios_speaker_stop(void)
{
	if (broken) {
		power_down_again();     /* (already powered down, but for one that was not read back so) */
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		struct amplifier *a = &amplifiers[i];

		if (!a->started) {
			continue;
		}
		say("speaker: the amplifier %s is stopped as Android's driver stops it\n", a->where);
		if (!sysctrl(a, SYSCTRL_ULS_HMUTE, true)) {
			return;
		}
		while (a->volume < VOLUME_LOWEST) {
			if (!set_volume(a, (uint16_t)(a->volume + VOLUME_STEP > VOLUME_LOWEST ? VOLUME_LOWEST : a->volume +
			    VOLUME_STEP))) {
				return;
			}
			wait_ms(1);
		}
		if (!sysctrl(a, SYSCTRL_HMUTE, true) || !put(a, AW_I2SCTRL3, (uint16_t)(a->i2sctrl3 & ~I2SCTRL3_TXEN))) {
			return;
		}
		wait_ms(1);
		if (!sysctrl(a, SYSCTRL_AMPPD, true) || !sysctrl(a, SYSCTRL_PWDN, true)) {
			return;
		}
		a->started = false;
		say("speaker: THE AMPLIFIER %s IS POWERED DOWN\n", a->where);
	}
}

void
hakios_speaker_quiesce(void)
{
	bool any = false, interrupted;
	struct i2c_gpio as_found;

	for (unsigned i = 0; i < 2; i++) {
		any |= amplifiers[i].started || amplifiers[i].down_pending;
	}
	if (!any || tlmm == 0) {
		return;
	}
	leaving = true;
	hushed = false;                 /* (as a power-down tried again on a CPU the panic stopped may have left it) */
	/*
	 * A transaction that the panic stopped on another CPU has the pins as GPIOs, and perhaps an amplifier holding
	 * the data line in the middle of a byte (clocked free by the power-down's first take). What it found them as
	 * -- the serial engine's -- is what they are given back as at the end, not what this one finds.
	 */
	interrupted = in_transaction;
	as_found = i2c_bus;
	power_down_now("the kernel is on its way out");
	if (interrupted) {
		i2c_gpio_give_back(&as_found);
	}
}

/* ---- speaker_probe=N: a look ------------------------------------------------------------------------ */

static void
show_amplifiers(void)
{
	/* the chip ID, then registers that every chip of the family has at the same place and that reading does not change */
	static const struct {
		uint8_t reg;
		const char *name;
	} more[] = { { 0x01, "status" }, { 0x04, "system control" }, { 0x06, "I2S control" } };

	for (unsigned i = 0; i < 2; i++) {
		uint16_t id = 0, value = 0;

		if (!register_read(amplifiers[i].address, AW_ID, &id)) {
			say("speaker: nobody at I2C address %#x: not powered, or not there\n", amplifiers[i].address);
			continue;
		}
		say("speaker: the amplifier %s is there: chip ID 0x%04x, %s\n", amplifiers[i].where, id, amplifier_name(id));
		for (unsigned r = 0; r < sizeof(more) / sizeof(more[0]); r++) {
			if (register_read(amplifiers[i].address, more[r].reg, &value)) {
				say("speaker:   register 0x%02x (%s) = 0x%04x\n", more[r].reg, more[r].name, value);
			}
		}
	}
}

/* ---- power names of the audio subsystem ------------------------------------------------------------- */

#define CMD_DB_PHYS             (hakios_board()->rpmh.cmd_db)           /* the SoC file's rpmh { } */
#define CMD_DB_SIZE             (hakios_board()->rpmh.cmd_db_size)
#define GCC_PHYS                (hakios_board()->clocks.gcc)    /* the SoC file's clocks { } */
#define GCC_SIZE                0x60000UL

#include "cmd_db.h"

/* The RPMh address of a resource by its name in the command database the boot loader left; 0 = none. */
static uint32_t
rpmh_address(const char *name)
{
	const struct cmd_db_header *db = (const struct cmd_db_header *)cmd_db;

	return hakios_cmd_db_address(db, CMD_DB_SIZE, name);
}

static void
show_power(void)
{
	/* the subsystem's two supplies and, for the DSP, the processor's own two and the crystal */
	static const char *const supplies[] = { "lcx.lvl", "lmx.lvl", "cx.lvl", "mx.lvl", "xo.lvl" };

	for (unsigned i = 0; i < sizeof(supplies) / sizeof(supplies[0]); i++) {
		uint32_t address = rpmh_address(supplies[i]);

		if (address) {
			say("speaker: supply \"%s\" can be asked for at RPMh address %#x\n", supplies[i], address);
		} else {
			say("speaker: no supply \"%s\" in the command database\n", supplies[i]);
		}
	}
	/*
	 * (The audio subsystem's bus clock, GCC_CFG_NOC_LPASS_CBCR, is not read: on the phone that read
	 * stops the kernel with a synchronous external abort -- the register is not the main processors'
	 * to read while the audio subsystem belongs to its DSP.)
	 */
}

static void
probe_thread(__unused void *parameter, __unused wait_result_t result)
{
	if (tlmm == 0) {
		tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	}
	gcc = ml_io_map(GCC_PHYS, GCC_SIZE);
	cmd_db = ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);      /* memory, not registers: no alignment rules */
	say("speaker: a look at the phone's sound hardware (level %u; nothing is switched on)\n", probe_level);
	show_pins();
	show_power();
	if (probe_level >= 2) {
		show_amplifiers();
	}
	say("speaker: done\n");
	thread_terminate(current_thread());
}

void
hakios_speaker_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("speaker_probe", &probe_level, sizeof(probe_level)) || probe_level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_SPEAKER_AW88261)) {
		/* every address below is one phone's: not on a board that does not say it is wired the same */
		say("speaker: disabled: this board's board.dts lists no \"speaker-aw88261\"\n");
		probe_level = 0;
		return;
	}
	if (hakios_board()->pins.tlmm == 0 || hakios_board()->clocks.gcc == 0 || hakios_board()->rpmh.cmd_db == 0) {
		say("speaker: disabled: the SoC file does not say where the pins, the clock controller and RPMh are (pins { }, clocks { }, rpmh { })\n");
		probe_level = 0;
		return;
	}
	if (!wired()) {
		say("speaker: disabled: the board file does not say which pins the amplifiers are on (speaker { })\n");
		probe_level = 0;
		return;
	}
	if (kernel_thread_start(probe_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/* ---- the WSA amplifiers, on the WSA macro's SoundWire master ------------------------------------------
 *
 * A board with WSA speaker amplifiers (feature "speaker-wsa88xx") has no Awinic pair and no I2C bus
 * above: its amplifiers sit on the SoundWire bus of the WSA macro (swr0 in the stock tree), fed by
 * the RX macro. Nothing here plays a note. This is the bring-up-and-enumerate probe the TX master in
 * board/mic.c already does for the capture side, copied in shape to the WSA master (below, the
 * register offsets and the FIFO protocol are that master's, as mic.c has them):
 *
 *   sound=1    a look: the WSA SoundWire and amplifier-shutdown pins as found, and the profile's
 *              macro/master addresses said (nothing is written to any pin or block)
 *   sound=2    ... and the master started and asked who is on its bus: the shutdown pins driven high
 *              (as the stock tree's active state has them), the SoundWire pins to the profile's
 *              functions, the master on as in mic.c, every enumerated device's ID said and matched
 *              against the wsa881x slave IDs below; then the master off and every pin as it was found
 *   sound=3    ... and sound=2, plus the RX SoundWire's LPI pins muxed and the RX macro's clocks
 *              asked for on top of sound=2's votes, and a PCM session opened on the DSP, run and
 *              closed again with no samples written
 *              (below; refused with a token naming the blocker while the DSP is not up)
 *
 * Sourced on disk (linux-mainline + linux-android trees): swr0's base is 0x62f10000 (mainline
 * sm7150.dtsi soundwire@62f10000; downstream sm6150-audio-overlay.dtsi swrm-io-base), its pins are
 * TLMM gpio49/50 at mux 3 each (pinctrl-sm7150.c PINGROUP index, sm7150's; the profile still says
 * them per SoC), and its slaves are wsa881x: downstream regs 0x20170211/12 and 0x21170213/14
 * (sm6150-audio-overlay.dtsi), mainline SDW_SLAVE_ENTRY(0x0217, 0x2010/0x2110) in wsa881x.c.
 * The master's HCTL register is an optional downstream prop (qcom,swrm-hctl-reg) absent from the
 * sm6150 tree, and the bit-1 gate is only for SoundWire >= 1.6 (downstream swr-mstr-ctrl.c);
 * swr0 is v1.5.1, so a profile without wsa-swr-hctl skips the gate and says so.
 *
 * sound=2 goes one step further when the amplifiers answer: the LPASS macro clocks are voted
 * through the DSP (the same APR votes board/mic.c makes for its TX clocks: blocks and clock ids
 * from the profile's lpass { } afe_* fields, 0 keeping mic.c's defaults), and each matched
 * wsa881x is programmed with mainline's own sequence (sound/soc/codecs/wsa881x.c: the rev_2_0
 * register patch, then wsa881x_init()'s read-modify-writes, then the PA power-up bits) and put
 * in standby again before the master goes off. If the DSP does not answer a vote the clocks are
 * not there to vote with: the token says so and no slave register is touched.
 *
 * sound=3 goes one step further still, and stops there: the RX macro's own clocks are asked for
 * on top of the votes sound=2 already holds (rx_core_clk/rx_npl_clk in the downstream sm6150
 * overlay; AFE ids 0x30e/0x30f, q6afe.h's LPASS_CLK_ID_RX_CORE_MCLK/NPL; the macro and dcodec
 * vote blocks 3 and 4 are the LPASS's, shared, so they are not voted twice), and a PCM session
 * is opened on the DSP (ASM, sound.c's session idiom: open for writing, format, run) and closed
 * again at once, no samples written. That session is asked for only when the DSP's core service
 * says its audio services are up (adsp.c step 11's question); if it does not answer, or says
 * otherwise, the token names the blocker (the DSP not started: adsp=1 not given, or the DSP not
 * yet runnable) and no session is claimed. sound=3 succeeding says the votes and the session
 * answer; it does not say anything played.
 *
 * ponytail: still no playback, and deliberately no sink-port/stream preparation, samples, ADM
 * routing or AFE WSA DMA port start: port bandwidth and channel programming ride a stream's
 * clock preparation (mainline's sdw_stream path, the DSP's RX ports; the WSA DMA RX port is
 * 0xB000 in q6afe.c, downstream msm-dai-cdc-dma-dev.45056), and samples ride shared memory
 * mapped for the DSP (sound.c's SMMU path), which is the playback path that does not exist yet.
 * Programming the slave's own registers without opening its ports can make no sound; it only
 * proves the bus, the votes and the amplifier's register file all answer. Add port preparation,
 * routing and buffers with that path. No device node either (sound=1/2 have none to copy).
 */

#define WSA_SWRM_COMP_CFG               0x0004
#define WSA_SWRM_COMP_SW_RESET          0x0008
#define WSA_SWRM_COMP_STATUS            0x0014
#define WSA_SWRM_INTERRUPT_EN           0x0204
#define WSA_SWRM_INTERRUPT_CLEAR        0x0208
#define WSA_SWRM_CPU1_INTERRUPT_EN      0x0210
#define WSA_SWRM_CMD_FIFO_WR_CMD        0x0300
#define WSA_SWRM_CMD_FIFO_RD_CMD        0x0304
#define WSA_SWRM_CMD_FIFO_STATUS        0x030c
#define WSA_SWRM_CMD_FIFO_CFG           0x0314
#define WSA_SWRM_CMD_FIFO_RD_FIFO       0x0318
#define WSA_SWRM_ENUMERATOR_CFG         0x0500
#define WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_1(m) (0x0530 + 0x8 * (m))
#define WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_2(m) (0x0534 + 0x8 * (m))
#define WSA_SWRM_MCP_FRAME_CTRL_BANK0   0x101c
#define WSA_SWRM_MCP_BUS_CTRL           0x1044
#define WSA_SWRM_MCP_CFG                0x1048
#define WSA_SWRM_MCP_SLV_STATUS         0x1090
#define WSA_SWRM_INTERRUPT_STATUS_MASK  0x1fdfd
#define WSA_BUS_HZ                      9600000         /* as mic.c's TX bus (FREQ_MCLK 1); unmeasured for swr0 */
#define WSA_ROWS                        50
#define WSA_COLUMNS                     2
#define WSA_FRAME_SYNC_HZ               4000
#define WSA_HCTL_OFF                    (hakios_board()->lpass.wsa_swr_hctl & 0xfffu)

struct wsa_block {
	const char *name;
	uint32_t phys, size;
	vm_offset_t base;
};

static struct wsa_block wsa_swr_block = { "the WSA SoundWire master", 0, 0x2000 };
static struct wsa_block wsa_hctl_block = { "the WSA SoundWire master's HCTL", 0, 0x1000 };
static bool wsa_broken, wsa_master_taken, wsa_pins_taken;
static uint32_t wsa_found_hctl, wsa_found_cfg[4], wsa_found_io[4];
static uint8_t wsa_read_id;
static uint32_t wsa_level;
static uint8_t wsa_amp_dev[11];
static unsigned wsa_amp_count;
static bool wsa_amps_cleared;           /* wsa_amps_clears() done for this enumeration: a second stop sends nothing */

static bool
wsa_put(struct wsa_block *b, const char *name, uint32_t offset, uint32_t value, uint32_t check)
{
	uint32_t back;

	if (wsa_broken) {
		return false;
	}
	if (b->base == 0) {
		b->base = ml_io_map(b->phys, b->size);
	}
	wr(b->base + offset, value);
	back = rd(b->base + offset);
	if ((back & check) != (value & check)) {
		say("speaker-wsa: %s %s (%#x) <- %#x, but it reads %#x: STOPPING HERE\n", b->name, name, b->phys + offset, value, back);
		wsa_broken = true;
		return false;
	}
	say("speaker-wsa: %s %s (%#x) <- %#x%s\n", b->name, name, b->phys + offset, value, check ? ", reads back" : "");
	return true;
}

static uint32_t
wsa_swr_rd(uint32_t offset)
{
	if (wsa_swr_block.base == 0) {
		wsa_swr_block.base = ml_io_map(wsa_swr_block.phys, wsa_swr_block.size);
	}
	return rd(wsa_swr_block.base + offset);
}

/* the master on, as mic.c's master_on() starts the TX one: HCTL gate, the reset written twice,
 * 50 rows x 2 columns, auto-enumeration, 31 pings, 3 FIFO retries, the link polled */
static bool
wsa_master_on(void)
{
	uint32_t ssp = WSA_BUS_HZ * 2 / (WSA_ROWS * WSA_COLUMNS * WSA_FRAME_SYNC_HZ), cfg;
	bool linked = false;

	wsa_master_taken = true;
	if (wsa_hctl_block.phys != 0) {
		if (wsa_hctl_block.base == 0) {
			wsa_hctl_block.base = ml_io_map(wsa_hctl_block.phys, wsa_hctl_block.size);
		}
		wsa_found_hctl = rd(wsa_hctl_block.base + WSA_HCTL_OFF);
		if (!wsa_put(&wsa_hctl_block, "HCTL: bit 1 cleared", WSA_HCTL_OFF, wsa_found_hctl & ~2u, 0x3)) {
			return false;
		}
	} else {
		say("speaker-wsa: no wsa-swr-hctl in lpass { }: the HCTL gate is skipped (swr0 is SoundWire v1.5.1; the gate is v1.6 and up)\n");
	}
	spin_us(505);
	if (!wsa_put(&wsa_swr_block, "COMP_SW_RESET", WSA_SWRM_COMP_SW_RESET, 1, 0) ||
	    !wsa_put(&wsa_swr_block, "COMP_SW_RESET", WSA_SWRM_COMP_SW_RESET, 1, 0) ||
	    !wsa_put(&wsa_swr_block, "MCP_BUS_CTRL", WSA_SWRM_MCP_BUS_CTRL, 1, 0)) {
		return false;
	}
	cfg = (wsa_swr_rd(WSA_SWRM_MCP_CFG) & ~0x3e0000u) | 0x1fu << 17;
	if (!wsa_put(&wsa_swr_block, "MCP_FRAME_CTRL_BANK0: 50 rows, 2 columns", WSA_SWRM_MCP_FRAME_CTRL_BANK0,
	    1u << 3 | (ssp - 1) << 16, 0xffffffff) ||
	    !wsa_put(&wsa_swr_block, "ENUMERATOR_CFG: auto", WSA_SWRM_ENUMERATOR_CFG, 1, 1) ||
	    !wsa_put(&wsa_swr_block, "MCP_CFG: 31 pings", WSA_SWRM_MCP_CFG, cfg, 0x3e0000) ||
	    !wsa_put(&wsa_swr_block, "CMD_FIFO_CFG: 3 retries", WSA_SWRM_CMD_FIFO_CFG, 3, 0xff) ||
	    !wsa_put(&wsa_swr_block, "MCP_BUS_CTRL", WSA_SWRM_MCP_BUS_CTRL, 2, 0) ||
	    !wsa_put(&wsa_swr_block, "COMP_CFG: interrupts as pulses", WSA_SWRM_COMP_CFG, 2, 0) ||
	    !wsa_put(&wsa_swr_block, "INTERRUPT_CLEAR", WSA_SWRM_INTERRUPT_CLEAR, 0xffffffff, 0) ||
	    !wsa_put(&wsa_swr_block, "INTERRUPT_EN", WSA_SWRM_INTERRUPT_EN, WSA_SWRM_INTERRUPT_STATUS_MASK, 0) ||
	    !wsa_put(&wsa_swr_block, "CPU1_INTERRUPT_EN", WSA_SWRM_CPU1_INTERRUPT_EN, WSA_SWRM_INTERRUPT_STATUS_MASK, 0) ||
	    !wsa_put(&wsa_swr_block, "COMP_CFG: on", WSA_SWRM_COMP_CFG, 3, 0)) {
		return false;
	}
	for (int i = 0; i < 100 && !linked; i++) {
		linked = wsa_swr_rd(WSA_SWRM_COMP_STATUS) & 1;
		if (!linked) {
			spin_us(510);
		}
	}
	say("speaker-wsa: the SoundWire link %s (COMP_STATUS %#x)\n", linked ? "IS UP" : "DID NOT COME UP",
	    wsa_swr_rd(WSA_SWRM_COMP_STATUS));
	if (!linked) {
		return false;
	}
	return wsa_put(&wsa_swr_block, "CMD_FIFO_CFG: | 0x80000000", WSA_SWRM_CMD_FIFO_CFG,
	    wsa_swr_rd(WSA_SWRM_CMD_FIFO_CFG) | 0x80000000u, 0);
}

static void
wsa_master_off(void)
{
	if (!wsa_master_taken) {
		return;
	}
	wsa_broken = false;
	(void)wsa_put(&wsa_swr_block, "COMP_CFG: off", WSA_SWRM_COMP_CFG, 0, 0);
	(void)wsa_put(&wsa_swr_block, "INTERRUPT_EN: none", WSA_SWRM_INTERRUPT_EN, 0, 0);
	(void)wsa_put(&wsa_swr_block, "CPU1_INTERRUPT_EN: none", WSA_SWRM_CPU1_INTERRUPT_EN, 0, 0);
	(void)wsa_put(&wsa_swr_block, "COMP_SW_RESET", WSA_SWRM_COMP_SW_RESET, 1, 0);
	if (wsa_hctl_block.phys != 0) {
		(void)wsa_put(&wsa_hctl_block, "HCTL, as it was found", WSA_HCTL_OFF, wsa_found_hctl, 0x3);
	}
	wsa_master_taken = false;
}

/* one register read over the command FIFO, as mic.c's swr_read: false if the answer does not come */
static bool
wsa_swr_read(uint8_t device, uint16_t reg, uint8_t *value)
{
	uint32_t answer = 0;

	wsa_read_id = wsa_read_id < 14 ? wsa_read_id + 1 : 0;
	wr(wsa_swr_block.base + WSA_SWRM_CMD_FIFO_RD_CMD,
	    reg | (uint32_t)wsa_read_id << 16 | (uint32_t)device << 20 | 1u << 24);
	spin_us(255);
	for (int tries = 0; tries < 4; tries++) {
		for (int i = 0; i < 20 && ((wsa_swr_rd(WSA_SWRM_CMD_FIFO_STATUS) >> 16) & 0x1f) == 0; i++) {
			spin_us(500);
		}
		answer = wsa_swr_rd(WSA_SWRM_CMD_FIFO_RD_FIFO);
		if (((answer >> 8) & 0xf) == wsa_read_id) {
			*value = (uint8_t)answer;
			return true;
		}
		spin_us(505);
	}
	say("speaker-wsa: SoundWire: device %u register %#x: no answer (fifo %#x, last %#x)\n", device, reg,
	    wsa_swr_rd(WSA_SWRM_CMD_FIFO_STATUS), answer);
	return false;
}


/* one register written over the command FIFO, as mic.c's swr_write packs it (the AW88261 path's
 * put() shape: the caller here decides about reading back) */
static void
wsa_swr_write(uint8_t device, uint16_t reg, uint8_t value)
{
	uint32_t command = reg | (uint32_t)device << 20 | (uint32_t)value << 24;

	for (int i = 0; i < 20 && ((wsa_swr_rd(WSA_SWRM_CMD_FIFO_STATUS) >> 8) & 0x1f) >= 16; i++) {
		spin_us(500);
	}
	wr(wsa_swr_block.base + WSA_SWRM_CMD_FIFO_WR_CMD, command);
	spin_us(155);
}

/* ---- the DSP: the macro-clock votes, as mic.c makes them for the TX side ---------------------------
 * The WSA macro's clocks in the stock tree (mainline sm7150.dtsi wsamacro) are the same AFE clocks
 * mic.c votes: the core and NPL clocks (profile afe_clk_tx_core/afe_clk_tx_npl, 0 keeping 0x30c/0x30d)
 * under the LPASS_HW_MACRO and LPASS_HW_DCODEC votes (blocks afe_vote_macro/afe_vote_dcodec, 0 keeping
 * 3 and 4). Copied in shape from mic.c because mic.c's copies are its own statics. A vote the DSP does
 * not answer may still have been taken, with a handle we never got: then it is held (mic.c's rule) and
 * the amplifiers are not programmed at all. */

#define WSA_APR_SVC_AFE                         4
#define WSA_APR_BASIC_RSP_RESULT                0x000110e8u
#define WSA_AFE_SVC_CMD_SET_PARAM               0x000100f3u
#define WSA_AFE_MODULE_CLOCK_SET                0x0001028fu
#define WSA_AFE_PARAM_ID_CLOCK_SET              0x00010290u
#define WSA_AFE_CMD_REMOTE_LPASS_CORE_HW_VOTE_REQUEST   0x000100f4u
#define WSA_AFE_CMD_RSP_REMOTE_LPASS_CORE_HW_VOTE_REQUEST 0x000100f5u
#define WSA_AFE_CMD_REMOTE_LPASS_CORE_HW_DEVOTE_REQUEST 0x000100f6u
#define WSA_LPASS_HW_MACRO_BLOCK        (hakios_board()->lpass.afe_vote_macro ? hakios_board()->lpass.afe_vote_macro : 3)
#define WSA_LPASS_HW_DCODEC_BLOCK       (hakios_board()->lpass.afe_vote_dcodec ? hakios_board()->lpass.afe_vote_dcodec : 4)
#define WSA_CLOCK_CORE                  (hakios_board()->lpass.afe_clk_tx_core ? hakios_board()->lpass.afe_clk_tx_core : 0x30c)
#define WSA_CLOCK_NPL                   (hakios_board()->lpass.afe_clk_tx_npl ? hakios_board()->lpass.afe_clk_tx_npl : 0x30d)
#define WSA_CLOCK_HZ                    (hakios_board()->lpass.afe_clk_hz ? hakios_board()->lpass.afe_clk_hz : 19200000)
#define WSA_CLOCK_COUPLE_NO             1

static bool wsa_unanswered, wsa_dsp_held;
static bool wsa_core_clock, wsa_npl_clock;

static bool
wsa_command(const char *what, uint8_t service, uint16_t port, uint32_t opcode, const void *payload, uint32_t length,
    uint32_t wanted, struct hakios_apr_answer *answer)
{
	struct hakios_apr_answer local;

	if (answer == NULL) {
		answer = &local;
	}
	wsa_unanswered = !hakios_adsp_apr(service, port, 0, opcode, payload, length, 1000, answer);
	if (wsa_unanswered) {
		say("speaker-wsa: %s (opcode %#x): NO ANSWER\n", what, opcode);
		return false;
	}
	if (answer->opcode == WSA_APR_BASIC_RSP_RESULT && answer->words[0] == opcode) {
		if (answer->words[1] == 0) {
			say("speaker-wsa: %s: done\n", what);
		} else {
			say("speaker-wsa: %s: REFUSED: %s\n", what, hakios_apr_status_name(answer->words[1]));
		}
		return answer->words[1] == 0 && wanted == 0;
	}
	if (wanted != 0 && answer->opcode == wanted) {
		return true;
	}
	say("speaker-wsa: %s: an answer not expected: opcode %#x, %u bytes: %#x %#x\n", what, answer->opcode, answer->length,
	    answer->words[0], answer->words[1]);
	return false;
}

struct wsa_afe_param {
	uint32_t module, param;
	uint16_t size, reserved;
} __attribute__((packed));

static bool
wsa_afe_clock(const char *what, uint32_t id, bool on)
{
	return hakios_adsp_afe_clock(what, id, WSA_CLOCK_HZ, on);
}


static bool
wsa_vote(uint32_t block, const char *client)
{
	char what[80];
	bool unanswered_vote = false, ok;

	snprintf(what, sizeof(what), "the LPASS's vote for block %u (\"%s\")", block, client);
	ok = hakios_adsp_lpass_vote(what, block, client, &unanswered_vote);
	wsa_unanswered = unanswered_vote;
	if (!ok && unanswered_vote) {
		say("speaker-wsa: %s: NO ANSWER; if the DSP did it, the vote cannot be given back without its handle: "
			"the clocks stay as they are and the amplifiers are not programmed\n", what);
		wsa_dsp_held = true;
	}
	return ok;
}

static void
wsa_devote(uint32_t block)
{
	char what[64];

	snprintf(what, sizeof(what), "the LPASS's vote for block %u, given back", block);
	hakios_adsp_lpass_devote(what, block);
}


static bool
wsa_clocks_on(void)
{
	if (!wsa_vote(WSA_LPASS_HW_MACRO_BLOCK, "LPASS_HW_MACRO") || !wsa_vote(WSA_LPASS_HW_DCODEC_BLOCK, "LPASS_HW_DCODEC")) {
		return false;
	}
	/* each clock taken before it is asked for, as mic.c does: one the DSP did not answer for may be on all the same */
	wsa_core_clock = true;
	if (!wsa_afe_clock("the WSA macro's core clock on", WSA_CLOCK_CORE, true)) {
		return false;
	}
	wsa_npl_clock = true;
	return wsa_afe_clock("the WSA macro's NPL clock on", WSA_CLOCK_NPL, true);
}

static void
wsa_clocks_off(void)
{
	/* (aud: unwind clocks: board/mic.c clocks_off() gives back unconditionally, and the
	 * counted devote/clock-off in board/adsp.c release a take that was not given
	 * without sending, so an unanswered vote -- dsp_held, no handle -- releases only
	 * its failed count; skipping all of it here leaked a first vote that WAS given
	 * when the second went unanswered) */
	if (wsa_dsp_held) {
		say("speaker-wsa: aud: unwind clocks (a vote went unanswered: failed takes release only, nothing is sent for them)\n");
	}
	if (wsa_npl_clock) {
		(void)wsa_afe_clock("the WSA macro's NPL clock, off", WSA_CLOCK_NPL, false);
		wsa_npl_clock = false;
	}
	if (wsa_core_clock) {
		(void)wsa_afe_clock("the WSA macro's core clock, off", WSA_CLOCK_CORE, false);
		wsa_core_clock = false;
	}
	wsa_devote(WSA_LPASS_HW_DCODEC_BLOCK);
	wsa_devote(WSA_LPASS_HW_MACRO_BLOCK);
}

/* ---- sound=3: the RX macro's clocks, and a PCM session opened and closed --------------------------------
 * The RX macro (0x62ee0000 in the stock tree, mainline sm7150.dtsi rxmacro; the profile's lpass
 * rx-macro) has its own core and NPL clocks beside the WSA macro's: downstream names them
 * rx_core_clk/rx_npl_clk (sm6150-audio-overlay.dtsi), and q6afe.h numbers them 0x30e/0x30f
 * (Q6AFE_LPASS_CLK_ID_RX_CORE_MCLK/NPL, beside WSA's 0x309/0x30a and TX's 0x30c/0x30d). Their vote
 * blocks are not its own: LPASS_HW_MACRO/DCODEC (blocks 3 and 4, q6afe.h) are the LPASS core's,
 * shared by every macro, and sound=2 already holds them, so this asks only for the two clocks, on
 * top. (Mainline's sm7150.dtsi lists the TX ids for rxmacro too, the same list it lists for
 * wsamacro; downstream's separate rx clocks are what is followed here, and the profile may say
 * its own (lpass afe-clk-rx-core/afe-clk-rx-npl, 0 keeping 0x30e/0x30f below). The fifth dtsi
 * clock, fsgen from the VA macro, mic.c does not vote either.)
 * Only called with sound=2's votes held (wsa_thread), so a refused clock here stops sound=3 short
 * without undoing sound=2. */

#define WSA_CLOCK_RX_CORE       (hakios_board()->lpass.afe_clk_rx_core ? hakios_board()->lpass.afe_clk_rx_core : 0x30e)
#define WSA_CLOCK_RX_NPL        (hakios_board()->lpass.afe_clk_rx_npl ? hakios_board()->lpass.afe_clk_rx_npl : 0x30f)

static bool wsa_rx_core_clock, wsa_rx_npl_clock;

static bool
wsa_rx_clocks_on(void)
{
	if (hakios_board()->lpass.rx_macro == 0) {
		say("speaker-wsa: no rx-macro in lpass { }: the RX macro's clocks are skipped (sound=3 stops short here)\n");
		return false;
	}
	say("speaker-wsa: the RX macro (%#x): under the macro/dcodec votes already held, asking for its core and NPL clocks (%#x/%#x)\n",
	    hakios_board()->lpass.rx_macro, WSA_CLOCK_RX_CORE, WSA_CLOCK_RX_NPL);
	/* each clock taken before it is asked for, as mic.c does */
	wsa_rx_core_clock = true;
	if (!wsa_afe_clock("the RX macro's core clock on", WSA_CLOCK_RX_CORE, true)) {
		return false;
	}
	wsa_rx_npl_clock = true;
	return wsa_afe_clock("the RX macro's NPL clock on", WSA_CLOCK_RX_NPL, true);
}

static void
wsa_rx_clocks_off(void)
{
	if (!wsa_dsp_held) {
		if (wsa_rx_npl_clock) {
			(void)wsa_afe_clock("the RX macro's NPL clock, off", WSA_CLOCK_RX_NPL, false);
			wsa_rx_npl_clock = false;
		}
		if (wsa_rx_core_clock) {
			(void)wsa_afe_clock("the RX macro's core clock, off", WSA_CLOCK_RX_CORE, false);
			wsa_rx_core_clock = false;
		}
	}
}

/* ---- sound=3: the RX SoundWire's LPI pins, beside its clocks ------------------------------------
 * The RX macro's SoundWire master sits on LPASS (LPI) pins, not TLMM: its clock and two data
 * lines are gpio21/22/23 (stock DTBO fragment@43 rx_swr clk/data active states, function 2,
 * drive 8, bus-hold; mainline sm7150.dtsi rx_swr_active), slew field 1 at bits 8/10/12 in the
 * second slew register (pinctrl-sm7150-lpass-lpi.c:100-102). Profiled in lpass { } (swr-rx-pins/
 * -slew/-function; lpi and lpi-slew2 shared with board/mic.c's TX pins). No pins profiled, or a
 * pin with no function: skipped, NOTHING WRITTEN, and sound=3 stops short (the RX clocks' rule).
 * Taken before the RX clocks are asked for and put back after they are given back, board/mic.c
 * pins_on()/pins_restore()'s shape on this file's blocks: [1:0] pull bus-hold (2), [5:2] the
 * profiled function, [8:6] drive 8 mA (field 3), direction in. */

#define WSA_RX_PINS		(hakios_board()->lpass.swr_rx_pin_count)
#define WSA_RX_PIN(i)		((unsigned)hakios_board()->lpass.swr_rx_pins[i])
#define WSA_RX_SLEW_BIT(i)	((unsigned)hakios_board()->lpass.swr_rx_slew[i])
#define WSA_RX_FUNC(i)		((unsigned)hakios_board()->lpass.swr_rx_function[i])

static struct wsa_block wsa_lpi_block = { "the LPASS pins", 0, 0x20000 };	/* 32 pins at 0x1000 */
static struct wsa_block wsa_lpi_slew_block = { "the LPASS pins' slew rates", 0, 0x1000 };	/* where: the SoC file's lpass { } */
static struct wsa_block wsa_lpi_slew2_block = { "the LPASS pins' second slew register", 0, 0x1000 };	/* profiled lpi-slew2, else lpi_slew + 4 */
static uint32_t wsa_rx_found_cfg[4], wsa_rx_found_dir[4], wsa_rx_found_slew, wsa_rx_found_slew2,
    wsa_rx_slew_mask, wsa_rx_slew_mask2;
static bool wsa_rx_pins_taken;

static bool
wsa_rx_pins_on(void)
{
	uint32_t slew = 0, slew2 = 0, slew2_phys;
	bool need_slew = false, need_slew2 = false;

	if (WSA_RX_PINS == 0 || hakios_board()->lpass.lpi == 0) {
		say("snd: rx pins skip: no RX SoundWire pins are profiled (lpass swr-rx-pins, lpi): "
		    "the RX master has no clock or data to send on; sound=3 stops short here\n");
		return false;
	}
	for (unsigned i = 0; i < WSA_RX_PINS; i++) {
		if (WSA_RX_FUNC(i) == 0) {
			say("snd: rx pins skip: RX pin %u has no function profiled (swr-rx-function): NOTHING WRITTEN\n",
			    WSA_RX_PIN(i));
			return false;
		}
		if (WSA_RX_PIN(i) < 16) {
			need_slew = true;
		} else {
			need_slew2 = true;
		}
	}
	slew2_phys = hakios_board()->lpass.lpi_slew2 ? hakios_board()->lpass.lpi_slew2 :
	    (hakios_board()->lpass.lpi_slew ? hakios_board()->lpass.lpi_slew + 4 : 0);
	if ((need_slew && hakios_board()->lpass.lpi_slew == 0) || (need_slew2 && slew2_phys == 0)) {
		say("snd: rx pins skip: the slew register a profiled RX pin lives in is not in lpass { } (lpi-slew/-slew2)\n");
		return false;
	}
	wsa_lpi_block.phys = hakios_board()->lpass.lpi;
	wsa_lpi_slew_block.phys = hakios_board()->lpass.lpi_slew;
	wsa_lpi_slew2_block.phys = slew2_phys;
	if (wsa_lpi_block.base == 0) {
		wsa_lpi_block.base = ml_io_map(wsa_lpi_block.phys, wsa_lpi_block.size);
	}
	if (need_slew && wsa_lpi_slew_block.base == 0) {
		wsa_lpi_slew_block.base = ml_io_map(wsa_lpi_slew_block.phys, wsa_lpi_slew_block.size);
	}
	if (need_slew2 && wsa_lpi_slew2_block.base == 0) {
		wsa_lpi_slew2_block.base = ml_io_map(wsa_lpi_slew2_block.phys, wsa_lpi_slew2_block.size);
	}
	for (unsigned i = 0; i < WSA_RX_PINS; i++) {
		wsa_rx_found_cfg[i] = rd(wsa_lpi_block.base + 0x1000 * WSA_RX_PIN(i));
		wsa_rx_found_dir[i] = rd(wsa_lpi_block.base + 0x1000 * WSA_RX_PIN(i) + 4);
	}
	wsa_rx_found_slew = need_slew ? rd(wsa_lpi_slew_block.base) : 0;
	wsa_rx_found_slew2 = need_slew2 ? rd(wsa_lpi_slew2_block.base) : 0;
	wsa_rx_pins_taken = true;
	wsa_rx_slew_mask = 0;
	wsa_rx_slew_mask2 = 0;
	slew = wsa_rx_found_slew;
	slew2 = wsa_rx_found_slew2;
	for (unsigned i = 0; i < WSA_RX_PINS; i++) {
		uint32_t bit = WSA_RX_SLEW_BIT(i);

		if (WSA_RX_PIN(i) < 16) {
			slew = (slew & ~(3u << bit)) | (1u << bit);
			wsa_rx_slew_mask |= 3u << bit;
		} else {
			slew2 = (slew2 & ~(3u << bit)) | (1u << bit);
			wsa_rx_slew_mask2 |= 3u << bit;
		}
	}
	if (wsa_rx_slew_mask && !wsa_put(&wsa_lpi_slew_block, "slew rates: 1 for the RX SoundWire's pins (first register)", 0, slew, wsa_rx_slew_mask)) {
		return false;
	}
	if (wsa_rx_slew_mask2 && !wsa_put(&wsa_lpi_slew2_block, "slew rates: 1 for the RX SoundWire's pins (second register)", 0, slew2, wsa_rx_slew_mask2)) {
		return false;
	}
	for (unsigned i = 0; i < WSA_RX_PINS; i++) {
		uint32_t cfg = (wsa_rx_found_cfg[i] & ~0x3ffu) | 2 | (WSA_RX_FUNC(i) << 2) | (3u << 6);

		if (!wsa_put(&wsa_lpi_block, i == 0 ? "the RX SoundWire clock's pin" : "an RX SoundWire data pin",
		    0x1000 * WSA_RX_PIN(i), cfg, 0x3ff) ||
		    !wsa_put(&wsa_lpi_block, "its direction: in", 0x1000 * WSA_RX_PIN(i) + 4, 0, 2)) {
			return false;
		}
	}
	say("snd: rx pins on: %u RX SoundWire pins muxed to their profiled functions, slew 1\n", WSA_RX_PINS);
	return true;
}

static void
wsa_rx_pins_restore(void)
{
	if (!wsa_rx_pins_taken) {
		return;
	}
	wsa_broken = false;	/* (putting back is done whatever went before, as wsa_master_off lifts it) */
	for (unsigned i = 0; i < WSA_RX_PINS; i++) {
		(void)wsa_put(&wsa_lpi_block, "an RX pin, as it was found", 0x1000 * WSA_RX_PIN(i), wsa_rx_found_cfg[i], 0x3ff);
		(void)wsa_put(&wsa_lpi_block, "its direction, as it was found", 0x1000 * WSA_RX_PIN(i) + 4, wsa_rx_found_dir[i], 2);
	}
	if (wsa_rx_slew_mask) {
		(void)wsa_put(&wsa_lpi_slew_block, "slew rates, as they were found", 0, wsa_rx_found_slew, wsa_rx_slew_mask);
	}
	if (wsa_rx_slew_mask2) {
		(void)wsa_put(&wsa_lpi_slew2_block, "slew rates (second register), as they were found", 0, wsa_rx_found_slew2, wsa_rx_slew_mask2);
	}
	wsa_rx_pins_taken = false;
}

/* The PCM session, as board/sound.c opens its stream (its ASM numbers, its payload shapes): a
 * write stream opened, formatted and run on a session of our own (2: sound.c's is 1, and a probe
 * session is nobody else's to close), then closed again at once. Nothing is written into it: no
 * shared memory is mapped for the DSP here, no ADM route is made and no AFE port is started (the
 * WSA DMA RX port, 0xB000, is the playback path's, see the ponytail above), so this can make no
 * sound and claims none. It is asked for only when the DSP says it is up: adsp.c step 11's
 * question to the core service (service 3, AVCS_CMD_ADSP_EVENT_GET_STATE, answered 1 when the
 * audio services are up; hakios_adsp_apr() itself already refuses, with no answer, while the
 * apr_audio_svc channel is closed). While the DSP is not started -- adsp=1 not given, or the DSP
 * not yet runnable -- that question goes unanswered or unanswered-for and the token below names
 * the blocker; no session is opened on a maybe. An open the DSP did not answer for may have
 * happened all the same (mic.c's held rule): the close is tried for it below all the same. */

#define WSA_APR_SVC_ADSP_CORE                   3
#define WSA_APR_SVC_ASM                         7
#define WSA_AVCS_CMD_ADSP_EVENT_GET_STATE       0x0001290cu
#define WSA_AVCS_CMDRSP_ADSP_EVENT_GET_STATE    0x0001290du
#define WSA_ASM_STREAM_CMD_OPEN_WRITE_V3        0x00010db3u
#define WSA_ASM_DATA_CMD_MEDIA_FMT_UPDATE_V2    0x00010d98u
#define WSA_ASM_SESSION_CMD_RUN_V2              0x00010daau
#define WSA_ASM_SESSION_CMD_PAUSE               0x00010bd3u   /* (mainline q6asm.c:27; downstream apr_audio-v2.h:7367) */
#define WSA_ASM_STREAM_CMD_CLOSE                0x00010bcdu
#define WSA_ASM_TOPOLOGY_NONE                   0x00010c68u
#define WSA_ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2  0x00010da5u
#define WSA_ASM_SESSION                         2
#define WSA_STREAM_PORT                         (WSA_ASM_SESSION << 8 | 1)
#define WSA_PCM_CHANNELS                        2
#define WSA_PCM_BITS                            16
#define WSA_PCM_RATE                            48000

static bool
wsa_pcm_session(void)
{
	struct hakios_apr_answer answer;
	struct {
		uint32_t flags;
		uint16_t sink, bits;
		uint32_t topology, format;
	} __attribute__((packed)) write = { 0, 0, WSA_PCM_BITS, WSA_ASM_TOPOLOGY_NONE,
		                            WSA_ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2 };
	struct {
		uint32_t size;
		uint16_t channels, bits;
		uint32_t rate;
		uint16_t is_signed, reserved;
		uint8_t map[8];
	} __attribute__((packed)) format = { 20, WSA_PCM_CHANNELS, WSA_PCM_BITS, WSA_PCM_RATE, 1, 0, { 1, 2 } };
	uint32_t run[3] = { 0, 0, 0 };
	bool opened = false, ok = false;

	if (!wsa_command("the DSP core service: are its audio services up", WSA_APR_SVC_ADSP_CORE, 0,
	    WSA_AVCS_CMD_ADSP_EVENT_GET_STATE, NULL, 0, WSA_AVCS_CMDRSP_ADSP_EVENT_GET_STATE, &answer) ||
	    answer.words[0] != 1) {
		say("speaker-wsa: REFUSED, no PCM session: the audio DSP is not started or not saying up (the apr_audio_svc "
		    "channel closed, or its core service's state is not 1); blocker: the DSP itself (adsp=1 and a DSP that "
		    "comes up, its soc lvl rows among what bring-up still needs)\n");
		return false;
	}
	say("speaker-wsa: the audio DSP says its services are up: opening a PCM session, running it and closing it again, no samples written\n");
	ok = wsa_command("a PCM stream opened for writing: 16-bit linear PCM, no processing", WSA_APR_SVC_ASM,
	    WSA_STREAM_PORT, WSA_ASM_STREAM_CMD_OPEN_WRITE_V3, &write, sizeof(write), 0, NULL);
	opened = ok || wsa_unanswered;
	if (ok) {
		ok = wsa_command("the stream's format: 2 channels of 16 bits at 48 kHz, left and right", WSA_APR_SVC_ASM,
		    WSA_STREAM_PORT, WSA_ASM_DATA_CMD_MEDIA_FMT_UPDATE_V2, &format, sizeof(format), 0, NULL);
	}
	if (ok) {
		ok = wsa_command("the session, run", WSA_APR_SVC_ASM, WSA_STREAM_PORT, WSA_ASM_SESSION_CMD_RUN_V2, run,
		    sizeof(run), 0, NULL);
	}
	if (opened) {
		(void)wsa_command("the stream, closed", WSA_APR_SVC_ASM, WSA_STREAM_PORT, WSA_ASM_STREAM_CMD_CLOSE, NULL, 0, 0,
		    NULL);
	}
	say("speaker-wsa: PCM session groundwork %s: no samples written, nothing played, no ADM route and no AFE port started\n",
	    ok ? "answered (opened, formatted, run, closed)" : "did not complete (see above)");
	return ok;
}

/* sound=4: the live PCM session behind /dev/hakios-speaker. The probe above (sound=3) opens,
 * runs and closes a session with no samples; here our own session (2, stream 1; board/mic.c's recording is 3, board/sound.c's is 1) is kept up:
 * periods are mapped for the DSP from the second half of the one slice the DSP can see
 * (hakios_audio_dsp_memory_speaker(), board/sound.c -- behind sound.c's periods and board/mic.c's
 * half, so sound=4 and a mic=4 recording can run at once, full duplex),
 * ASM write packets are board/sound.c's period_write() verbatim in shape (address, map handle,
 * bytes, period), and the DSP's write-done events are sound.c events()'s, taken through the
 * events-third slot (board/adsp.c; board/mic.c's reads are the second's) while
 * this session is up. sound=5 adds the two legs the
 * probe/sound=4 lack, in board/sound.c's playback order with board/mic.c's codec-DMA port:
 * an ADM playback device path to the WSA DMA RX port (0xB000: mainline q6afe.c's
 * AFE_PORT_ID_WSA_CODEC_DMA_RX_0), the ASM session matrix-routed to its COPP, then the AFE
 * port configured (CODEC_DMA_CONFIG: 48 kHz, 16 bits, 2 channels, mask 3) and started;
 * their closes are in wsa_pcm_session_close() below, in mic.c dsp_off()'s order. Session 2
 * is this stream's own (board/sound.c hardcodes 1, board/mic.c 3): no allocator idiom exists
 * in this tree, and none is needed while the three stay distinct.
 *
 * /dev/hakios-speaker (board/mic.c's node, board/torch.c's one-word read): write() takes whole
 * s16le stereo frames at 48 kHz (the format set below), copies them into 20 ms periods and sends
 * each full period as one ASM write, never blocking (board/audio.c's doctrine for its writer:
 * what the DSP has not given back yet is dropped and counted, and a write the DSP loses is
 * counted too; no sample is ever written into a period the DSP is still reading). There is one
 * writer (board/mic.c's ring has one reader, the same way). The last close sends the part-filled
 * period out padded with silence and stops the session: the thread parked below then closes the
 * stream, unmaps, stands the amplifiers down and puts every pin back (the sound=3 teardown).
 * ponytail: one live session per boot -- reopening the node after the last close gets ENXIO
 * until the run restarts; add a thread restart when a userland cycles the node. */

#define WSA_ASM_CMD_SHARED_MEM_MAP_REGIONS      0x00010d92u
#define WSA_ASM_CMDRSP_SHARED_MEM_MAP_REGIONS   0x00010d93u
#define WSA_ASM_CMD_SHARED_MEM_UNMAP_REGIONS    0x00010d94u
#define WSA_ASM_DATA_CMD_WRITE_V2               0x00010dabu
#define WSA_ASM_DATA_EVENT_WRITE_DONE_V2        0x00010d99u
#define WSA_ASM_SESSION_EVENT_RX_UNDERFLOW      0x00010c17u
#define WSA_ASM_SHMEM_4K_POOL                   3
#define WSA_PCM_WRITE_TOKEN                     0x80000000u     /* | the period: what a write's "done" carries back */
#define WSA_PCM_PERIODS                         8
#define WSA_PCM_PERIOD_FRAMES                   960             /* 20 ms */
#define WSA_PCM_PERIOD_BYTES                    (WSA_PCM_PERIOD_FRAMES * 4)
#define WSA_APR_SVC_ADM                         8
#define WSA_ADM_CMD_DEVICE_OPEN_V5              0x00010326u
#define WSA_ADM_CMDRSP_DEVICE_OPEN_V5           0x00010329u
#define WSA_ADM_CMD_DEVICE_CLOSE_V5             0x00010327u
#define WSA_ADM_CMD_MATRIX_MAP_ROUTINGS_V5      0x00010325u
#define WSA_ADM_PATH_PLAYBACK                   1
#define WSA_ADM_MATRIX_AUDIO_RX                 0
#define WSA_ADM_TOPOLOGY_NONE                   0x00010312u
#define WSA_AFE_PORT_CMD_DEVICE_START           0x000100e5u
#define WSA_AFE_PORT_CMD_DEVICE_STOP            0x000100e6u
#define WSA_AFE_PORT_CMD_SET_PARAM_V2           0x000100efu
#define WSA_AFE_MODULE_AUDIO_DEV_INTERFACE      0x0001020cu
#define WSA_AFE_PARAM_ID_CODEC_DMA_CONFIG       0x000102b8u
#define WSA_DMA_RX_PORT                         0xB000u   /* AFE_PORT_ID_WSA_CODEC_DMA_RX_0 (mainline q6afe.c:317) */

static LCK_GRP_DECLARE(wsa_pcm_lock_group, "hakios-speaker");
static LCK_MTX_DECLARE(wsa_pcm_lock, &wsa_pcm_lock_group);  /* the node, its periods and counters */

static uintptr_t wsa_pcm_memory;
static uint64_t wsa_pcm_address;          /* as the DSP is to know it */
static uint32_t wsa_pcm_handle;
static bool wsa_pcm_taken, wsa_pcm_mapped, wsa_pcm_stream_open;
static uint32_t wsa_pcm_copp;
static bool wsa_pcm_copp_open, wsa_pcm_port_on;
static bool wsa_pcm_live;                 /* a live session is up and the thread is parked on it */
static volatile bool wsa_pcm_stop;        /* the last close: the parked thread takes everything down */
static unsigned wsa_pcm_opens, wsa_pcm_period, wsa_pcm_fill;  /* fill: frames in the current period */
static volatile uint32_t wsa_pcm_inflight, wsa_pcm_returned; /* periods sent / given back, a bit each */
static uint64_t wsa_pcm_frames, wsa_pcm_dropped;              /* frames taken in / dropped (busy or lost) */
static volatile uint32_t wsa_pcm_done, wsa_pcm_errors, wsa_pcm_underflows;

/* The DSP's events: the "done" of every write, and underflows (board/sound.c events(), its words).
 * The write-done and underflow branches are gated on this stream's own port, so session 2's
 * counters are not session 1's when both play (the dest port carries the session, mainline
 * q6asm.c); a refused write's answer comes back on the token-routed command path instead, so
 * that branch stays token-gated only, as board/sound.c's. */
static bool
wsa_pcm_events(uint8_t service, uint16_t port, uint32_t opcode, uint32_t token, const uint32_t *payload, uint32_t length)
{
	if (service != WSA_APR_SVC_ASM) {
		return false;
	}
	if (opcode == WSA_ASM_DATA_EVENT_WRITE_DONE_V2 && port == WSA_STREAM_PORT && (token & WSA_PCM_WRITE_TOKEN)) {
		if (length >= 16 && payload[3] != 0) {
			OSIncrementAtomic((volatile SInt32 *)&wsa_pcm_errors);
		}
		OSIncrementAtomic((volatile SInt32 *)&wsa_pcm_done);
		OSBitOrAtomic(1u << (token & 31), &wsa_pcm_returned);
		return true;
	}
	if (opcode == WSA_APR_BASIC_RSP_RESULT && (token & WSA_PCM_WRITE_TOKEN)) {
		/* (a write the DSP refused outright: it answers it as a command) */
		OSIncrementAtomic((volatile SInt32 *)&wsa_pcm_errors);
		OSIncrementAtomic((volatile SInt32 *)&wsa_pcm_done);
		OSBitOrAtomic(1u << (token & 31), &wsa_pcm_returned);
		return true;
	}
	if (opcode == WSA_ASM_SESSION_EVENT_RX_UNDERFLOW && port == WSA_STREAM_PORT) {
		OSIncrementAtomic((volatile SInt32 *)&wsa_pcm_underflows);
		return true;
	}
	return false;
}

/* One period out, ASM_DATA_CMD_WRITE_V2, board/sound.c period_write()'s packet. With wsa_pcm_lock held;
 * the period is known free (its bit cleared by the caller when the DSP gave it back). */
static void
wsa_pcm_flush_locked(uint32_t frames)
{
	uint32_t period = wsa_pcm_period;
	int16_t *samples = (int16_t *)(wsa_pcm_memory + 4096 * period);
	uint32_t write[8] = { (uint32_t)(wsa_pcm_address + 4096 * period), (uint32_t)((wsa_pcm_address + 4096 * period) >> 32),
						  wsa_pcm_handle, WSA_PCM_PERIOD_BYTES, period, 0, 0, 0 };

	/* the DSP reads memory, not our caches */
	hakios_cache_clean((uintptr_t)samples, (uintptr_t)samples + WSA_PCM_PERIOD_BYTES);
	if (!hakios_adsp_apr(WSA_APR_SVC_ASM, WSA_STREAM_PORT, WSA_PCM_WRITE_TOKEN | period, WSA_ASM_DATA_CMD_WRITE_V2, write,
		sizeof(write), 0, NULL)) {
		wsa_pcm_errors++;
		wsa_pcm_dropped += frames;
		say("speaker-wsa: the write of period %u could not be sent (dropped frames so far: %llu)\n", period,
			(unsigned long long)wsa_pcm_dropped);
	} else {
		OSBitOrAtomic(1u << period, &wsa_pcm_inflight);
		OSBitAndAtomic(~(1u << period), &wsa_pcm_returned);
	}
	wsa_pcm_period = (period + 1) % WSA_PCM_PERIODS;
	wsa_pcm_fill = 0;
}

/* Is this period the DSP's to read still? With wsa_pcm_lock held; a given-back bit frees it. */
static bool
wsa_pcm_period_busy(unsigned period)
{
	if (wsa_pcm_returned & (1u << period)) {
		OSBitAndAtomic(~(1u << period), &wsa_pcm_returned);
		OSBitAndAtomic(~(1u << period), &wsa_pcm_inflight);
	}
	return (wsa_pcm_inflight & (1u << period)) != 0;
}

static int
wsa_pcm_dev_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t discard[64 * 2];
	int error = 0, moved = 0;

	lck_mtx_lock(&wsa_pcm_lock);
	if (!wsa_pcm_stream_open) {
		lck_mtx_unlock(&wsa_pcm_lock);
		return ENXIO;           /* (the live session is down: nothing takes the frames) */
	}
	while (uio_resid(uio) >= WSA_PCM_CHANNELS * (WSA_PCM_BITS / 8) && error == 0) {
		uint32_t frames = (uint32_t)uio_resid(uio) / (WSA_PCM_CHANNELS * (WSA_PCM_BITS / 8)), chunk;
		int16_t *samples;

		if (wsa_pcm_fill == 0 && wsa_pcm_period_busy(wsa_pcm_period)) {
			/* the DSP is still reading this period: drop whole periods' worth, never overwrite it */
			chunk = frames < WSA_PCM_PERIOD_FRAMES ? frames : WSA_PCM_PERIOD_FRAMES;
			error = uiomove((caddr_t)discard, (int)(chunk * 4 > sizeof(discard) ? sizeof(discard) : chunk * 4), uio);
			if (error == 0) {
				moved += (int)(chunk * 4 > sizeof(discard) ? sizeof(discard) : chunk * 4);
			}
			if (error == 0 && chunk * 4 > sizeof(discard)) {
				/* discard in the rest of this chunk too (the accounting is the chunk's, once) */
				uint32_t left = chunk * 4 - (uint32_t)sizeof(discard);
				while (left > 0 && error == 0) {
					uint32_t n = left < sizeof(discard) ? left : (uint32_t)sizeof(discard);
					error = uiomove((caddr_t)discard, (int)n, uio);
					if (error == 0) {
						moved += (int)n;
					}
					left -= n;
				}
			}
			if (error == 0) {
				wsa_pcm_dropped += chunk;
			}
			continue;
		}
		chunk = WSA_PCM_PERIOD_FRAMES - wsa_pcm_fill;
		if (chunk > frames) {
			chunk = frames;
		}
		samples = (int16_t *)(wsa_pcm_memory + 4096 * wsa_pcm_period) + wsa_pcm_fill * WSA_PCM_CHANNELS;
		error = uiomove((caddr_t)samples, (int)(chunk * 4), uio);
		if (error == 0) {
			moved += (int)(chunk * 4);
			wsa_pcm_frames += chunk;
			wsa_pcm_fill += chunk;
			if (wsa_pcm_fill == WSA_PCM_PERIOD_FRAMES) {
				wsa_pcm_flush_locked(WSA_PCM_PERIOD_FRAMES);
			}
		}
	}
	lck_mtx_unlock(&wsa_pcm_lock);
	return moved ? 0 : error;   /* (bytes taken first, the fault after: the short write stands, as acm_write's) */
}

/* what is playing, and how much has been taken in: two words once (board/torch.c's one-word read) */
static int
wsa_pcm_dev_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t state[2];
	int error;

	lck_mtx_lock(&wsa_pcm_lock);
	state[0] = (wsa_pcm_stream_open && wsa_pcm_opens > 0) ? 1 : 0;
	state[1] = (uint32_t)wsa_pcm_frames;
	lck_mtx_unlock(&wsa_pcm_lock);
	if (uio_offset(uio) != 0) {
		return 0;               /* (the state once a read: the end after it, so that a reader to the end ends) */
	}
	error = uiomove((caddr_t)state, (int)MIN(sizeof(state), (size_t)uio_resid(uio)), uio);
	return error;
}

static int
wsa_pcm_dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	lck_mtx_lock(&wsa_pcm_lock);
	if (wsa_pcm_stop) {
		lck_mtx_unlock(&wsa_pcm_lock);
		return ENXIO;           /* (the one live session is down: no reopen until the run restarts) */
	}
	wsa_pcm_opens++;
	lck_mtx_unlock(&wsa_pcm_lock);
	return 0;
}

/* (on the last close: the part-filled period out, silence behind it, and the thread told to stop) */
static int
wsa_pcm_dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	lck_mtx_lock(&wsa_pcm_lock);
	if (wsa_pcm_stream_open && wsa_pcm_opens == 1 && wsa_pcm_fill > 0) {   /* (the last close only, as said above: an earlier close flushes nothing) */
		int16_t *samples = (int16_t *)(wsa_pcm_memory + 4096 * wsa_pcm_period) + wsa_pcm_fill * WSA_PCM_CHANNELS;

		memset(samples, 0, (WSA_PCM_PERIOD_FRAMES - wsa_pcm_fill) * 4);
		wsa_pcm_flush_locked(wsa_pcm_fill);
	}
	if (wsa_pcm_opens > 0) {
		wsa_pcm_opens--;
	}
	if (wsa_pcm_opens == 0) {
		wsa_pcm_stop = true;
	}
	lck_mtx_unlock(&wsa_pcm_lock);
	return 0;
}

static const struct cdevsw wsa_pcm_cdevsw = {
	.d_open = wsa_pcm_dev_open, .d_close = wsa_pcm_dev_close, .d_read = wsa_pcm_dev_read, .d_write = wsa_pcm_dev_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static bool
wsa_pcm_node_make(void)
{
	int major = cdevsw_add(-1, &wsa_pcm_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-speaker") == NULL) {
		say("speaker-wsa: /dev/hakios-speaker cannot be made\n");
		if (major >= 0) {
			/* (aud: unwind node: the major goes back, as board/sparse.c's give_back, rather than stay taken) */
			say("speaker-wsa: aud: unwind node (major %d given back)\n", major);
			(void)cdevsw_remove(major, &wsa_pcm_cdevsw);
		}
		return false;
	}
	say("speaker-wsa: /dev/hakios-speaker is up: writes of 16-bit stereo frames at 48 kHz play until the last close\n");
	return true;
}

/* A parameter of the WSA DMA RX port (board/sound.c afe_port_param(): the header is the port, then the size). */
static bool
wsa_pcm_afe_port_param(const char *what, uint32_t module, uint32_t param, const void *data, uint16_t size)
{
	uint8_t packet[16 + sizeof(struct wsa_afe_param) + 64];
	struct wsa_afe_param *p = (struct wsa_afe_param *)(packet + 16);

	if (size > 64) {
		return false;
	}
	bzero(packet, sizeof(packet));
	*(uint16_t *)packet = WSA_DMA_RX_PORT;
	*(uint16_t *)(packet + 2) = (uint16_t)(sizeof(*p) + size);
	p->module = module;
	p->param = param;
	p->size = size;
	memcpy(packet + 16 + sizeof(*p), data, size);
	return wsa_command(what, WSA_APR_SVC_AFE, 0, WSA_AFE_PORT_CMD_SET_PARAM_V2, packet,
		16 + (uint32_t)sizeof(*p) + size, 0, NULL);
}

/* The WSA DMA RX port (0xB000): 2 channels of 16 bits at 48 kHz, mask 3 (mainline
 * q6afe_cdc_dma_port_prepare()'s default (1 << channels) - 1), then started (board/mic.c
 * dsp_port_on(): on before it is asked for, so an unanswered start is stopped below). */
static bool
wsa_pcm_afe_on(void)
{
	struct {
		uint32_t version, rate;
		uint16_t bits, format, channels, mask;
	} __attribute__((packed)) config = { 1, WSA_PCM_RATE, WSA_PCM_BITS, 0, WSA_PCM_CHANNELS, 3 };
	uint16_t start[2] = { WSA_DMA_RX_PORT, 0 };

	if (!wsa_pcm_afe_port_param("the port 0xB000 (WSA DMA RX): 2 channels of 16 bits at 48 kHz",
		WSA_AFE_MODULE_AUDIO_DEV_INTERFACE, WSA_AFE_PARAM_ID_CODEC_DMA_CONFIG, &config, sizeof(config))) {
		return false;
	}
	wsa_pcm_port_on = true;
	return wsa_command("the port 0xB000, started", WSA_APR_SVC_AFE, 0, WSA_AFE_PORT_CMD_DEVICE_START, start,
		sizeof(start), 0, NULL);
}

/* The live session, taken down (board/mic.c path-off's order: stream, unmap, events, memory). */
static void
wsa_pcm_session_close(void)
{
	uint32_t handle = wsa_pcm_handle;

	if (wsa_pcm_stream_open) {
		/* (aud: pause before close sess 2: a stop pauses the session first -- downstream
		 * msm-pcm-q6-noirq.c TRIGGER_STOP sends CMD_PAUSE (sync) before anything else;
		 * header-only, session port, answer ignored as every close step: the close follows) */
		(void)wsa_command("aud: pause before close sess 2", WSA_APR_SVC_ASM, WSA_STREAM_PORT,
			WSA_ASM_SESSION_CMD_PAUSE, NULL, 0, 0, NULL);
		(void)wsa_command("the stream, closed", WSA_APR_SVC_ASM, WSA_STREAM_PORT, WSA_ASM_STREAM_CMD_CLOSE, NULL, 0, 0,
			NULL);
		wsa_pcm_stream_open = false;
	}
	if (wsa_pcm_copp_open) {
		(void)wsa_command("the device path, closed", WSA_APR_SVC_ADM, (uint16_t)wsa_pcm_copp,
			WSA_ADM_CMD_DEVICE_CLOSE_V5, NULL, 0, 0, NULL);
		wsa_pcm_copp_open = false;
	}
	if (wsa_pcm_port_on) {
		uint16_t stop[2] = { WSA_DMA_RX_PORT, 0 };

		(void)wsa_command("the port 0xB000, stopped", WSA_APR_SVC_AFE, 0, WSA_AFE_PORT_CMD_DEVICE_STOP, stop,
			sizeof(stop), 0, NULL);
		wsa_pcm_port_on = false;
	}
	if (wsa_pcm_mapped) {
		(void)wsa_command("our periods, unmapped", WSA_APR_SVC_ASM, 0, WSA_ASM_CMD_SHARED_MEM_UNMAP_REGIONS, &handle,
			sizeof(handle), 0, NULL);
		wsa_pcm_mapped = false;
	}
	hakios_adsp_apr_events_third(NULL);
	if (wsa_pcm_taken) {
		hakios_audio_dsp_memory_speaker_put();
		wsa_pcm_taken = false;
	}
	wsa_pcm_live = false;
	say("speaker-wsa: the live PCM session is closed (%llu frames taken in, %llu dropped, %u periods given back, %u "
		"with an error, %u underflows)\n", (unsigned long long)wsa_pcm_frames, (unsigned long long)wsa_pcm_dropped,
		wsa_pcm_done, wsa_pcm_errors, wsa_pcm_underflows);
}

/* sound=4's session: the probe's, kept up. False -- and nothing left open but what the DSP may have
 * opened unanswered-for, closed all the same -- when the DSP is not up (the probe's REFUSED, and no
 * node: node creation is the caller's next step only on true here). */
static bool
wsa_pcm_session_live(bool with_port)
{
	struct hakios_apr_answer answer;
	struct {
		uint16_t pool, regions;
		uint32_t property;
		uint32_t low, high, size;
	} __attribute__((packed)) map;
	struct {
		uint32_t flags;
		uint16_t sink, bits;
		uint32_t topology, format;
	} __attribute__((packed)) write = { 0, 0, WSA_PCM_BITS, WSA_ASM_TOPOLOGY_NONE,
										WSA_ASM_MEDIA_FMT_MULTI_CHANNEL_PCM_V2 };
	struct {
		uint32_t size;
		uint16_t channels, bits;
		uint32_t rate;
		uint16_t is_signed, reserved;
		uint8_t map[8];
	} __attribute__((packed)) format = { 20, WSA_PCM_CHANNELS, WSA_PCM_BITS, WSA_PCM_RATE, 1, 0, { 1, 2 } };
	struct {
		uint16_t flags, mode, endpoint1, endpoint2;
		uint32_t topology;
		uint16_t channels, bits;
		uint32_t rate;
		uint8_t map[8];
	} __attribute__((packed)) adm_open = { 0, WSA_ADM_PATH_PLAYBACK, WSA_DMA_RX_PORT, 0xffff, WSA_ADM_TOPOLOGY_NONE,
										   WSA_PCM_CHANNELS, WSA_PCM_BITS, WSA_PCM_RATE, { 1, 2 } };
	struct {
		uint32_t matrix, sessions;
		uint16_t session, copps;
		uint16_t copp[2];
	} __attribute__((packed)) route = { WSA_ADM_MATRIX_AUDIO_RX, 1, WSA_ASM_SESSION, 1, { 0, 0 } };
	uint32_t run[3] = { 0, 0, 0 };
	uint32_t bytes = 0;
	bool opened = false, ok = false;

	if (!wsa_command("the DSP core service: are its audio services up", WSA_APR_SVC_ADSP_CORE, 0,
		WSA_AVCS_CMD_ADSP_EVENT_GET_STATE, NULL, 0, WSA_AVCS_CMDRSP_ADSP_EVENT_GET_STATE, &answer) ||
		answer.words[0] != 1) {
		say("speaker-wsa: REFUSED, no live PCM session and no /dev/hakios-speaker: the audio DSP is not started or not "
			"saying up (the apr_audio_svc channel closed, or its core service's state is not 1); blocker: the DSP itself\n");
		return false;
	}
	if (!hakios_audio_dsp_memory_speaker(&wsa_pcm_memory, &wsa_pcm_address, &bytes)) {
		say("speaker-wsa: REFUSED, no live PCM session: no memory the DSP can see\n");
		return false;
	}
	if (bytes < WSA_PCM_PERIODS * 4096) {   /* (taken, too small: board/mic.c's rule: put back before returning) */
		hakios_audio_dsp_memory_speaker_put();
		say("speaker-wsa: REFUSED, no live PCM session: no memory the DSP can see\n");
		return false;
	}
	wsa_pcm_taken = true;
	map.pool = WSA_ASM_SHMEM_4K_POOL;
	map.regions = 1;
	map.property = 0;
	map.low = (uint32_t)wsa_pcm_address;
	map.high = (uint32_t)(wsa_pcm_address >> 32);
	map.size = WSA_PCM_PERIODS * 4096;
	hakios_adsp_apr_events_third(wsa_pcm_events);
	ok = wsa_command("our periods for the speaker, mapped for the DSP", WSA_APR_SVC_ASM, 0,
		WSA_ASM_CMD_SHARED_MEM_MAP_REGIONS, &map, sizeof(map), WSA_ASM_CMDRSP_SHARED_MEM_MAP_REGIONS, &answer);
	if (ok) {
		wsa_pcm_mapped = true;
		wsa_pcm_handle = answer.words[0];
		say("speaker-wsa: our %u pages at %#llx are the DSP's handle %#x\n", WSA_PCM_PERIODS, (unsigned long long)wsa_pcm_address,
			wsa_pcm_handle);
		if (ok && with_port) {
			ok = wsa_command("a device path to the WSA DMA RX port: playback, 2 channels of 16 bits at 48 kHz",
				WSA_APR_SVC_ADM, WSA_DMA_RX_PORT, WSA_ADM_CMD_DEVICE_OPEN_V5, &adm_open, sizeof(adm_open),
				WSA_ADM_CMDRSP_DEVICE_OPEN_V5, &answer);
			if (ok && answer.words[0] != 0) {
				say("speaker-wsa: the device path: REFUSED: %s\n", hakios_apr_status_name(answer.words[0]));
				ok = false;
			}
			if (ok) {
				wsa_pcm_copp_open = true;
				wsa_pcm_copp = answer.words[1] & 0xffff;
				route.copp[0] = (uint16_t)wsa_pcm_copp;
				say("speaker-wsa: the device path to port %#x is open: COPP %u\n", WSA_DMA_RX_PORT, wsa_pcm_copp);
			}
		}
		if (ok) {
			say("speaker-wsa: aud: sess open rate %u ch %u bits %u\n", WSA_PCM_RATE, WSA_PCM_CHANNELS, WSA_PCM_BITS);
			ok = wsa_command("a PCM stream opened for writing: 16-bit linear PCM, no processing", WSA_APR_SVC_ASM,
				WSA_STREAM_PORT, WSA_ASM_STREAM_CMD_OPEN_WRITE_V3, &write, sizeof(write), 0, NULL);
			opened = ok || wsa_unanswered;
		}
		if (opened) {
			/* (an open the DSP did not answer for may have happened all the same: the close below) */
			wsa_pcm_stream_open = true;
		}
		if (ok && with_port) {
			ok = wsa_command("session 2 routed to the device path", WSA_APR_SVC_ADM, 0,
				WSA_ADM_CMD_MATRIX_MAP_ROUTINGS_V5, &route, sizeof(route), 0, NULL);
		}
	}
	if (ok && with_port) {
		/* (the port configured and started before the format/run, as board/sound.c's afe_on()
		 * before its stream_on() (:1457/:1471) and mainline's q6afe_dai_prepare() before
		 * q6asm_dai_trigger(); this was after the run here) */
		ok = wsa_pcm_afe_on();
	}
	if (ok) {
		ok = wsa_command("the stream's format: 2 channels of 16 bits at 48 kHz, left and right", WSA_APR_SVC_ASM,
			WSA_STREAM_PORT, WSA_ASM_DATA_CMD_MEDIA_FMT_UPDATE_V2, &format, sizeof(format), 0, NULL);
	}
	if (ok) {
		ok = wsa_command("the session, run", WSA_APR_SVC_ASM, WSA_STREAM_PORT, WSA_ASM_SESSION_CMD_RUN_V2, run,
			sizeof(run), 0, NULL);
	}
	if (!ok) {
		wsa_pcm_session_close();
		return false;
	}
	wsa_pcm_live = true;
	if (with_port) {
		say("speaker-wsa: the live PCM session is up (opened, routed, formatted, run, WSA DMA RX port on): "
			"/dev/hakios-speaker next\n");
	} else {
		say("speaker-wsa: the live PCM session is up (opened, formatted, run): /dev/hakios-speaker next\n");
	}
	return true;
}

/* the wsa881x slaves by their enumerator IDs, as the downstream tree's reg values: the low word
 * (SLAVE_DEV_ID_1) carries part-high, the manufacturer and a per-slave last byte; the byte above
 * it (SLAVE_DEV_ID_2's low byte) is the part's low byte (0x10 for both parts). Mainline wsa881x.c
 * matches mfg 0x0217 with parts 0x2010 and 0x2110 (SDW_SLAVE_ENTRY); downstream lists four regs,
 * two per part (sm6150-audio-overlay.dtsi). */
static const struct {
	uint32_t id1;
	const char *name;
} wsa881x_ids[] = {
	{ 0x20170211, "wsa881x part 0x2010, first" },
	{ 0x20170212, "wsa881x part 0x2010, second" },
	{ 0x21170213, "wsa881x part 0x2110, first" },
	{ 0x21170214, "wsa881x part 0x2110, second" },
};

static const char *
wsa881x_name(uint64_t id)
{
	if (((id >> 32) & 0xff) != 0x10) {
		return NULL;
	}
	for (unsigned i = 0; i < sizeof(wsa881x_ids) / sizeof(wsa881x_ids[0]); i++) {
		if ((uint32_t)id == wsa881x_ids[i].id1) {
			return wsa881x_ids[i].name;
		}
	}
	return NULL;
}

/* who is on the bus: every enumerated device's ID said, wsa881x ones named. The return is the
 * wsa881x count; 0 after the wait is the token that says none of the amplifiers answered. */
static unsigned
wsa_enumerate(void)
{
	unsigned found = 0, waited;

	for (waited = 0; waited < 200; waited++) {
		for (uint8_t d = 1; d <= 11; d++) {
			uint64_t id = (uint64_t)wsa_swr_rd(WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_2(d)) << 32 |
			    wsa_swr_rd(WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_1(d));

			if ((id & 0xffffffffffffull) != 0) {
				found++;
				break;
			}
		}
		if (found != 0) {
			break;
		}
		sleep_ms(1);
	}
	found = 0;
	unsigned matched = 0;

	wsa_amp_count = 0;
	wsa_amps_cleared = false;

	for (uint8_t d = 1; d <= 11; d++) {
		uint64_t id = (uint64_t)wsa_swr_rd(WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_2(d)) << 32 |
		    wsa_swr_rd(WSA_SWRM_ENUMERATOR_SLAVE_DEV_ID_1(d));
		uint32_t status = (wsa_swr_rd(WSA_SWRM_MCP_SLV_STATUS) >> (2 * d)) & 3;

		if ((id & 0xffffffffffffull) != 0) {
			uint8_t scp_id = 0;
			const char *amp = wsa881x_name(id);

			say("speaker-wsa:   device %u: ID %#llx (part %02x%02x, mfg %02x%02x, last %02x), status %u%s%s\n", d,
			    id & 0xffffffffffffull, (unsigned)((id >> 24) & 0xff), (unsigned)((id >> 32) & 0xff),
			    (unsigned)((id >> 16) & 0xff), (unsigned)((id >> 8) & 0xff), (unsigned)(id & 0xff), status,
			    amp == NULL ? "" : ": ", amp == NULL ? "not a wsa881x" : amp);
			if (amp != NULL) {
				/* mainline wsa881x_pconfig: the four sink ports it declares (not read back here) */
				say("speaker-wsa:   device %u: wsa881x sink ports 1-4: DAC ch 0x1, COMP 0xf, BOOST 0x3, VI-sense 0x3\n", d);
				wsa_amp_dev[wsa_amp_count++] = d;
				matched++;
			}
			if (wsa_swr_read(d, 0x0050, &scp_id)) {   /* the SoundWire SCP DEVICE_ID_0, as mic.c reads it */
				say("speaker-wsa:   device %u: SCP DEVICE_ID_0 (0x50) = %#x\n", d, scp_id);
			}
			found++;
		}
	}
	say("speaker-wsa: %u SoundWire device(s) enumerated on swr0 after %u ms, %u of them wsa881x amplifiers (slave status %#x)\n",
	    found, waited, matched, wsa_swr_rd(WSA_SWRM_MCP_SLV_STATUS));
	return matched;
}


/* ---- programming a wsa881x, as mainline's wsa881x.c does it -----------------------------------------
 * Register addresses are that file's (digital page 0x3000, analog page 0x3100). The sequence, in its
 * own order: the rev_2_0 patch (23 writes), wsa881x_init()'s read-modify-writes (24, plus one more if
 * OTP_REG_0 reads nonzero), then the PA power-up: OCP on, the pre-PMU pair, the gain select, the
 * DAPM supplies' clock/bandgap bits, the DAC on, the boost on, the mute off. The VI-sense front end
 * is mainline's POST_PMU only when its port was prepared by a stream; no stream here, so it is not
 * touched. Every write is said and read back (the AW88261 put() rule), the OTP/volatile ones excepted
 * (mainline lists them volatile: they need not read as written); a write that does not stick stops
 * everything and the amplifier is put in standby first. */

#define WSA881X_CDC_RST_CTL          0x3005
#define WSA881X_CDC_ANA_CLK_CTL      0x3007
#define WSA881X_CDC_DIG_CLK_CTL      0x3008
#define WSA881X_CLOCK_CONFIG         0x3009
#define WSA881X_SWR_RESET_EN         0x300b
#define WSA881X_RESET_CTL            0x300c
#define WSA881X_TADC_VALUE_CTL       0x300f
#define WSA881X_INTR_MASK            0x3021
#define WSA881X_IOPAD_CTL            0x3045
#define WSA881X_OTP_REG_0            0x3080
#define WSA881X_OTP_REG_28           0x309c
#define WSA881X_TEMP_OP              0x3103
#define WSA881X_TEMP_ADC_CTRL        0x3109
#define WSA881X_ADC_SEL_IBIAS        0x3114
#define WSA881X_SPKR_DRV_EN          0x311a   /* bit 7: mute off; bit 3: set by wsa881x_init */
#define WSA881X_SPKR_DRV_GAIN        0x311b
#define WSA881X_SPKR_DAC_CTL         0x311c   /* bit 7: the DAC on */
#define WSA881X_SPKR_OCP_CTL         0x311f
#define WSA881X_SPKR_BBM_CTL         0x3121
#define WSA881X_SPKR_MISC_CTL1       0x3122
#define WSA881X_SPKR_MISC_CTL2       0x3123
#define WSA881X_SPKR_BIAS_INT        0x3124
#define WSA881X_SPKR_PA_INT          0x3125
#define WSA881X_SPKR_BIAS_PSRR       0x3127
#define WSA881X_BOOST_EN_CTL         0x312a   /* bit 7: the boost on */
#define WSA881X_BOOST_CURRENT_LIMIT  0x312b
#define WSA881X_BOOST_PS_CTL         0x312c
#define WSA881X_BOOST_PRESET_OUT1    0x312d
#define WSA881X_BOOST_PRESET_OUT2    0x312e
#define WSA881X_BOOST_SLOPE_COMP_ISENSE_FB 0x3131
#define WSA881X_BOOST_LOOP_STABILITY 0x3133
#define WSA881X_BOOST_START_CTL      0x3135
#define WSA881X_BOOST_MISC2_CTL      0x3137
#define WSA881X_SPKR_PROT_ATEST2     0x313f
#define WSA881X_BONGO_RESRV_REG1     0x3142
#define WSA881X_BONGO_RESRV_REG2     0x3143

static const struct {
	uint16_t reg;
	uint8_t value;
	bool verify;
} wsa881x_rev_2_0[] = {           /* mainline wsa881x_rev_2_0, verbatim */
	{ WSA881X_RESET_CTL, 0x00, true },
	{ WSA881X_TADC_VALUE_CTL, 0x01, true },
	{ WSA881X_INTR_MASK, 0x1b, true },
	{ WSA881X_IOPAD_CTL, 0x00, true },
	{ WSA881X_OTP_REG_28, 0x3f, false },
	{ WSA881X_OTP_REG_28 + 1, 0x3f, false },
	{ WSA881X_OTP_REG_28 + 2, 0x01, false },
	{ WSA881X_OTP_REG_28 + 3, 0x01, false },
	{ WSA881X_TEMP_ADC_CTRL, 0x03, true },
	{ WSA881X_ADC_SEL_IBIAS, 0x45, true },
	{ WSA881X_SPKR_DRV_GAIN, 0xc1, true },
	{ WSA881X_SPKR_DAC_CTL, 0x42, true },
	{ WSA881X_SPKR_BBM_CTL, 0x02, true },
	{ WSA881X_SPKR_MISC_CTL1, 0x40, true },
	{ WSA881X_SPKR_MISC_CTL2, 0x07, true },
	{ WSA881X_SPKR_BIAS_INT, 0x5f, true },
	{ WSA881X_SPKR_BIAS_PSRR, 0x44, true },
	{ WSA881X_BOOST_PS_CTL, 0xa0, true },
	{ WSA881X_BOOST_PRESET_OUT1, 0xb7, true },
	{ WSA881X_BOOST_LOOP_STABILITY, 0x8d, true },
	{ WSA881X_SPKR_PROT_ATEST2, 0x02, true },
	{ WSA881X_BONGO_RESRV_REG1, 0x5e, true },
	{ WSA881X_BONGO_RESRV_REG2, 0x07, true },
};

static const struct {
	uint16_t reg;
	uint8_t mask, value;
} wsa881x_init_rmw_a[] = {        /* wsa881x_init(), up to the OTP_REG_0 read */
	{ WSA881X_SWR_RESET_EN, 0x07, 0x07 },
	{ WSA881X_CDC_RST_CTL, 0x02, 0x02 },
	{ WSA881X_CDC_RST_CTL, 0x01, 0x01 },
	{ WSA881X_CLOCK_CONFIG, 0x10, 0x10 },
	{ WSA881X_SPKR_OCP_CTL, 0x02, 0x02 },
	{ WSA881X_SPKR_MISC_CTL1, 0xc0, 0x80 },
	{ WSA881X_SPKR_MISC_CTL1, 0x06, 0x06 },
	{ WSA881X_SPKR_BIAS_INT, 0xff, 0x00 },
	{ WSA881X_SPKR_PA_INT, 0xf0, 0x40 },
	{ WSA881X_SPKR_PA_INT, 0x0e, 0x0e },
	{ WSA881X_BOOST_LOOP_STABILITY, 0x03, 0x03 },
	{ WSA881X_BOOST_MISC2_CTL, 0xff, 0x14 },
	{ WSA881X_BOOST_START_CTL, 0x80, 0x80 },
	{ WSA881X_BOOST_START_CTL, 0x03, 0x00 },
	{ WSA881X_BOOST_SLOPE_COMP_ISENSE_FB, 0x0c, 0x04 },
	{ WSA881X_BOOST_SLOPE_COMP_ISENSE_FB, 0x03, 0x00 },
}, wsa881x_init_rmw_b[] = {       /* ... and after it */
	{ WSA881X_BOOST_PRESET_OUT2, 0xf0, 0x30 },
	{ WSA881X_SPKR_DRV_EN, 0x08, 0x08 },
	{ WSA881X_BOOST_CURRENT_LIMIT, 0x0f, 0x08 },
	{ WSA881X_SPKR_OCP_CTL, 0x30, 0x30 },
	{ WSA881X_SPKR_OCP_CTL, 0x0c, 0x00 },
	{ WSA881X_OTP_REG_28, 0x3f, 0x3a },
	{ WSA881X_BONGO_RESRV_REG1, 0xff, 0xb2 },
	{ WSA881X_BONGO_RESRV_REG2, 0xff, 0x05 },
};

static bool
wsa_slave_put(uint8_t device, uint16_t reg, uint8_t value, bool verify)
{
	uint8_t after = 0;

	if (wsa_broken) {
		return false;
	}
	wsa_swr_write(device, reg, value);
	if (!verify) {
		say("speaker-wsa:   device %u: %#x <- %#x (not read back)\n", device, reg, value);
		return true;
	}
	if (!wsa_swr_read(device, reg, &after)) {
		say("speaker-wsa:   device %u: %#x <- %#x, NOT READ BACK: STOPPING HERE\n", device, reg, value);
		wsa_broken = true;
		return false;
	}
	say("speaker-wsa:   device %u: %#x <- %#x, reads %#x%s\n", device, reg, value, after,
	    after == value ? "" : ": NOT AS WRITTEN");
	if (after != value) {
		wsa_broken = true;
		return false;
	}
	return true;
}

static bool
wsa_slave_rmw(uint8_t device, uint16_t reg, uint8_t mask, uint8_t value)
{
	uint8_t now = 0, after = 0, want = (uint8_t)(value & mask);

	if (wsa_broken) {
		return false;
	}
	if (!wsa_swr_read(device, reg, &now)) {
		say("speaker-wsa:   device %u: %#x could not be read for its update: STOPPING HERE\n", device, reg);
		wsa_broken = true;
		return false;
	}
	wsa_swr_write(device, reg, (uint8_t)((now & ~mask) | want));
	if (!wsa_swr_read(device, reg, &after)) {
		say("speaker-wsa:   device %u: %#x <- %#x (bits %#x), NOT READ BACK: STOPPING HERE\n", device, reg,
		    (now & ~mask) | want, mask);
		wsa_broken = true;
		return false;
	}
	say("speaker-wsa:   device %u: %#x: bits %#x <- %#x, reads %#x\n", device, reg, mask, want, after);
	if ((after & mask) != want) {
		wsa_broken = true;
		return false;
	}
	return true;
}

/* standby: the mute on and the OCP hold set, as mainline's POST_PMD leaves it. Tried even after a
 * failed write (the broken flag is lifted for these two, as wsa_master_off lifts it for its own). */
static void
wsa_slave_standby(uint8_t device)
{
	bool was = wsa_broken;

	wsa_broken = false;
	if (!wsa_slave_rmw(device, WSA881X_SPKR_DRV_EN, 0x80, 0x00) ||
	    !wsa_slave_rmw(device, WSA881X_SPKR_OCP_CTL, 0xc0, 0xc0)) {
		say("speaker-wsa:   device %u: could not be put in standby cleanly\n", device);
	}
	wsa_broken = was;
}

/*
 * What wsa_slave_program()'s power-up switched on, given back after standby (mute + OCP hold), in the
 * vendor tree's rdac_event POST_PMD order (asoc/codecs/wsa881x-analog.c rdac_event POST_PMD, and the
 * digital wsa881x.c same): boost_ctrl(DISABLE) clears WSA881X_BOOST_EN_CTL bit 7 and settles 1.5 ms;
 * clk_ctrl(DISABLE) writes CDC_ANA_CLK_CTL and CDC_DIG_CLK_CTL 0; bandgap_ctrl(DISABLE) clears
 * TEMP_OP bits 2 then 3. The DAC's bit is vendor-analog rdac_ctrl(false) at PRE_PMD (SPKR_DAC_CTL
 * 0x80=0, "ensure class-D amp is off"); in mainline's tree all of these are DAPM-framework clears
 * (SUPPLY/DAC_E widget definitions, no direct write) -- the direct writes quoted are the vendor
 * tree's. Hakios uses rmw masks where the vendor writes whole bytes, so other bits stay as found;
 * the vendor refcounts are 1 here (each amp programmed once, no second client of these clocks).
 * Broken is lifted per write, as in standby: tried even after a failed write. Fail-soft.
 */
static void
wsa_slave_clears(uint8_t device)
{
	bool was = wsa_broken, ok = true;

	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_BOOST_EN_CTL, 0x80, 0x00) && ok;
	sleep_ms(2);                    /* (the vendor's 1.5 ms boost settle; 2 ms at the power-up switch) */
	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_SPKR_DAC_CTL, 0x80, 0x00) && ok;
	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_CDC_ANA_CLK_CTL, 0x01, 0x00) && ok;
	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_CDC_DIG_CLK_CTL, 0x01, 0x00) && ok;
	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_TEMP_OP, 0x04, 0x00) && ok;
	wsa_broken = false;
	ok = wsa_slave_rmw(device, WSA881X_TEMP_OP, 0x08, 0x00) && ok;
	if (!ok) {
		say("speaker-wsa:   device %u: could not be cleared cleanly\n", device);
	}
	wsa_broken = was;
}

/* every enumerated amplifier only (the wsa_amp_dev list, as standby): a slave that did not
 * enumerate is never written to; a second call for the same enumeration sends nothing */
static void
wsa_amps_clears(void)
{
	if (wsa_amp_count == 0 || wsa_amps_cleared) {
		return;
	}
	say("speaker-wsa: aud: wsa clears\n");
	for (unsigned i = 0; i < wsa_amp_count; i++) {
		wsa_slave_clears(wsa_amp_dev[i]);
	}
	wsa_amps_cleared = true;
}

static bool
wsa_slave_program(uint8_t device)
{
	uint8_t otp = 0;

	for (unsigned i = 0; i < sizeof(wsa881x_rev_2_0) / sizeof(wsa881x_rev_2_0[0]); i++) {
		if (!wsa_slave_put(device, wsa881x_rev_2_0[i].reg, wsa881x_rev_2_0[i].value, wsa881x_rev_2_0[i].verify)) {
			return false;
		}
	}
	for (unsigned i = 0; i < sizeof(wsa881x_init_rmw_a) / sizeof(wsa881x_init_rmw_a[0]); i++) {
		if (!wsa_slave_rmw(device, wsa881x_init_rmw_a[i].reg, wsa881x_init_rmw_a[i].mask, wsa881x_init_rmw_a[i].value)) {
			return false;
		}
	}
	if (!wsa_swr_read(device, WSA881X_OTP_REG_0, &otp)) {   /* mainline reads it to choose the boost preset */
		say("speaker-wsa:   device %u: OTP_REG_0 could not be read: STOPPING HERE\n", device);
		wsa_broken = true;
		return false;
	}
	if (otp != 0 && !wsa_slave_rmw(device, WSA881X_BOOST_PRESET_OUT1, 0xf0, 0x70)) {
		return false;
	}
	for (unsigned i = 0; i < sizeof(wsa881x_init_rmw_b) / sizeof(wsa881x_init_rmw_b[0]); i++) {
		if (!wsa_slave_rmw(device, wsa881x_init_rmw_b[i].reg, wsa881x_init_rmw_b[i].mask, wsa881x_init_rmw_b[i].value)) {
			return false;
		}
	}
	/* the PA power-up, in mainline's DAPM order: supplies first, then the PA block, DAC, boost, unmute */
	if (!wsa_slave_rmw(device, WSA881X_CDC_DIG_CLK_CTL, 0x01, 0x01) ||
	    !wsa_slave_rmw(device, WSA881X_CDC_ANA_CLK_CTL, 0x01, 0x01) ||
	    !wsa_slave_rmw(device, WSA881X_TEMP_OP, 0x08, 0x08) ||
	    !wsa_slave_rmw(device, WSA881X_SPKR_OCP_CTL, 0xc0, 0x80) ||
	    !wsa_slave_put(device, WSA881X_SPKR_DRV_GAIN, 0x41, true) ||
	    !wsa_slave_put(device, WSA881X_SPKR_MISC_CTL1, 0x87, true) ||
	    !wsa_slave_rmw(device, WSA881X_SPKR_DRV_GAIN, 0x08, 0x08) ||
	    !wsa_slave_rmw(device, WSA881X_SPKR_DAC_CTL, 0x80, 0x80) ||
	    !wsa_slave_rmw(device, WSA881X_BOOST_EN_CTL, 0x80, 0x80)) {
		return false;
	}
	sleep_ms(2);                    /* mainline sleeps 1.5 ms after the boost switch */
	if (!wsa_slave_rmw(device, WSA881X_SPKR_DRV_EN, 0x80, 0x80)) {
		return false;
	}
	say("speaker-wsa:   device %u: programmed and on (no stream: sink-port preparation is the playback path's)\n", device);
	return true;
}

/* the four pins, in order: the SoundWire clock and data (the SoC file's), then the two shutdowns (the board's) */
static unsigned
wsa_pin(unsigned i)
{
	const struct hakios_board *b = hakios_board();

	return i < 2 ? b->lpass.swr_wsa_pins[i] : b->speaker_wsa.shutdown[i - 2];
}

static bool
wsa_pins_on(void)
{
	const struct hakios_board *b = hakios_board();

	for (unsigned i = 0; i < 4; i++) {
		wsa_found_cfg[i] = rd(GPIO_CFG(wsa_pin(i)));
		wsa_found_io[i] = rd(GPIO_IO(wsa_pin(i)));
	}
	wsa_pins_taken = true;
	for (unsigned i = 0; i < 2; i++) {
		/* the stock tree's active states: the shutdowns output high at 16 mA, no pull */
		gpio_output(wsa_pin(i + 2), true, PULL_NONE, 16);
	}
	sleep_ms(2);
	for (unsigned i = 0; i < 2; i++) {
		/* the SoundWire pins: the profile's functions, bus-hold, 2 mA (clock) and 4 mA (data) */
		gpio_configure(wsa_pin(i), b->lpass.swr_wsa_function[i], PULL_KEEPER, i == 0 ? 2 : 4, false);
	}
	return !wsa_broken;
}

static void
wsa_pins_restore(void)
{
	if (!wsa_pins_taken) {
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		wr(GPIO_CFG(wsa_pin(i)), wsa_found_cfg[i]);
		wr(GPIO_IO(wsa_pin(i)), wsa_found_io[i] & 2);
	}
	wsa_pins_taken = false;
}

static void
wsa_thread(__unused void *parameter, __unused wait_result_t result)
{
	const struct hakios_board *b = hakios_board();
	bool done = false;
	bool third_ok = true;   /* sound=3's extra steps (RX clocks, PCM session): cleared by either failing */

	if (tlmm == 0) {
		tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	}
	say("speaker-wsa: a look at the phone's WSA speaker amplifiers (level %u; nothing is switched on yet)\n", wsa_level);
	for (unsigned i = 0; i < 4; i++) {
		static const char *const what[4] = { "the WSA SoundWire clock", "the WSA SoundWire data",
		    "amplifier 1's shutdown", "amplifier 2's shutdown" };

		if (i < 2 && b->lpass.swr_wsa_pins[i] == 0 && b->lpass.swr_wsa_pins[1 - i] == 0) {
			continue;               /* (the SoC file names no WSA SoundWire pins) */
		}
		show_pin(wsa_pin(i), what[i]);
	}
	say("speaker-wsa: rx-macro %#x, wsa-macro %#x, wsa-swr %#x, wsa-swr-hctl %#x (0: not measured for this SoC)\n",
	    b->lpass.rx_macro, b->lpass.wsa_macro, b->lpass.wsa_swr, b->lpass.wsa_swr_hctl);
	if (wsa_level < 2) {
		say("speaker-wsa: look only (sound=1): no pin and no register written\n");
	} else if (b->lpass.wsa_swr == 0) {
		say("speaker-wsa: no wsa-swr in lpass { }: the master is not touched\n");
	} else if (b->lpass.swr_wsa_function[0] == 0 || b->lpass.swr_wsa_function[1] == 0) {
		say("speaker-wsa: the WSA SoundWire pins' functions are not measured (swr-wsa-function): the master is not touched\n");
	} else {
		wsa_swr_block.phys = b->lpass.wsa_swr;
		wsa_hctl_block.phys = b->lpass.wsa_swr_hctl & ~0xfffu;
		done = wsa_pins_on() && wsa_clocks_on();
		if (!done) {
			say("speaker-wsa: the macro clocks are not voted (the DSP unanswered or refused): the amplifiers are not programmed\n");
		} else {
			if (wsa_level >= 3 && !wsa_rx_pins_on()) {
				third_ok = false;   /* (RX pins skipped/refused: sound=2 below still runs; sound=3 stops short) */
			} else if (wsa_level >= 3 && !wsa_rx_clocks_on()) {
				third_ok = false;   /* (RX skipped or refused: sound=2 below still runs; sound=3 stops short) */
			}
			done = wsa_master_on() && wsa_enumerate() != 0;
		}
		if (done) {
			for (unsigned i = 0; i < wsa_amp_count; i++) {
				if (!wsa_slave_program(wsa_amp_dev[i])) {
					done = false;
					break;
				}
			}
		}
		if (done && wsa_level >= 3 && third_ok) {
			bool session_ok = (wsa_level == 3) ? wsa_pcm_session() : wsa_pcm_session_live(wsa_level >= 5);

			if (!session_ok) {
				third_ok = false;   /* (the session refused or incomplete: standby below still runs) */
			} else if (wsa_level >= 4 && !wsa_pcm_node_make()) {
				wsa_pcm_session_close();
				third_ok = false;
			}
		}
		if (wsa_pcm_live) {
			/* (sound>=4: everything stays up -- clocks, master, programmed amplifiers, the
			 * live session -- until the node's last close; the session close is the probe's
			 * close, done from here, then standby and the rest below as at sound=3.) */
			while (!wsa_pcm_stop && !leaving) {
				sleep_ms(20);
			}
			wsa_pcm_session_close();
		}
		if (wsa_amp_count != 0) {   /* (every enumerated amplifier: wsa_slave_program leaves the PA on, and standby is tried even after a failed write) */
			for (unsigned i = 0; i < wsa_amp_count; i++) {
				wsa_slave_standby(wsa_amp_dev[i]);
			}
		}
		wsa_amps_clears();          /* (after standby: boost, DAC, clocks and bandgap off, in the vendor rdac POST_PMD order) */
		wsa_master_off();
		wsa_rx_clocks_off();
		wsa_rx_pins_restore();
		wsa_clocks_off();
		wsa_pins_restore();
	}
	if (wsa_level >= 3 && !third_ok) {
		say("speaker-wsa: STOPPED SHORT at the playback groundwork (RX clocks/PCM session): see above; every pin restored as found\n");
	} else {
		say("speaker-wsa: %s\n", done || wsa_level < 2 ? "done" : "STOPPED SHORT: see above; every pin restored as found");
	}
	thread_terminate(current_thread());
}

void
hakios_speaker_wsa_init(void)
{
	const struct hakios_board *b = hakios_board();
	thread_t thread;

	if (!PE_parse_boot_argn("sound", &wsa_level, sizeof(wsa_level)) || wsa_level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_SPEAKER_WSA88XX)) {
		/* every address below is one phone's: not on a board that does not say it is wired the same */
		say("speaker-wsa: disabled: this board's board.dts lists no \"speaker-wsa88xx\"\n");
		wsa_level = 0;
		return;
	}
	if (b->pins.tlmm == 0 || b->lpass.wsa_macro == 0) {
		say("speaker-wsa: disabled: the SoC file does not say where the pins and the WSA macro are (pins { }, lpass { })\n");
		wsa_level = 0;
		return;
	}
	if ((b->speaker_wsa.shutdown[0] == 0 && b->speaker_wsa.shutdown[1] == 0) ||
	    b->speaker_wsa.shutdown[0] == b->speaker_wsa.shutdown[1]) {
		say("speaker-wsa: disabled: the board file does not say which pins shut the amplifiers down (speaker-wsa { })\n");
		wsa_level = 0;
		return;
	}
	wsa_level = wsa_level > 5 ? 5 : wsa_level;  /* (sound=3: RX clocks + PCM session groundwork; sound=4: the live session
	 * and /dev/hakios-speaker; sound=5: + ADM path and the AFE WSA DMA RX port, below) */
	if (kernel_thread_start(wsa_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		say("speaker-wsa: no thread\n");
		wsa_level = 0;
	}
}
