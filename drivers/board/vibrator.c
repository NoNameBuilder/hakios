/*
 * The vibration motor: the vibrator LDO of a PM6150 ("qcom,qpnp-vibrator-ldo"), driven at the voltage
 * the board's vibrator { } says. Modelled on board/torch.c (the PMIC arbiter, one transfer at a time,
 * every write read back, any surprise ends all writing for the run but switching the LDO off).
 *
 * Register map, from the vendor kernel on disk (drivers/leds/leds-qpnp-vibrator-ldo.c):
 *   STATUS1 0x08, bit 7 VREG_READY (:27-28, polled at :70-89)
 *   VSET_LB 0x40, VSET_HB 0x41: the voltage in millivolts, little endian ("roundup(uV, 8000) / 1000", :91-106)
 *   EN_CTL 0x46, bit 7 EN (:32-33, masked writes at :124-154)
 *   voltage 1504000..3544000 uV in 8000 uV steps (:36-38); play time 50..15000 ms (:44-46)
 *   overdrive: not a bit -- the first 30 ms at overdrive voltage (twice the set point, capped at the
 *   maximum), then the set point (:162-191); "qcom,disable-overdrive" skips it (:412-413).
 * Board values from Android's device tree (stock-dtb.dts:4316-4320): slave 1, registers 0x5300 (so the
 * peripheral is 1 << 8 | 0x53 = 0x153), qcom,vib-ldo-volt-uv 3300000, qcom,disable-overdrive present.
 *
 * TYPE (0x04) / SUBTYPE (0x05) expected values: UNKNOWN. The vendor driver never reads them, and no
 * on-disk source for this peripheral's values was found; the probe prints them, and writing is gated
 * only on the arbiter's channel being the profile's peripheral and ours to write through.
 *
 * Nothing here is done unless a boot-arg asks for it:
 *
 *   vibrator=1   a look, reading only: the arbiter's channel and who may write through it, the
 *                peripheral's type/subtype/revision, its status, enable, voltage and registers
 *   vibrator=2   ... and one burst at the board's voltage for vibrator_ms (default 500, clamped to
 *                the driver's 50..15000 ms), then off, every write read back. With overdrive not
 *                disabled in the profile: the first 30 ms at twice the voltage (capped), as the
 *                vendor driver does; profiles that say disable-overdrive never take that bump.
 *   vibrator=3   ... no burst at the start; the motor for Darwin until the run ends: /dev/hakios-vibrator
 *                takes a burst length in ms (a 32-bit number, clamped to the driver's 50..15000; 0 stops
 *                a burst playing and clears the ask), one burst at a time at the board's voltage. A read
 *                gives, once, three 32-bit numbers: the burst playing now in ms (0: idle), the last burst
 *                asked for in ms (0: none yet), and the board's voltage in uV the bursts use.
 *
 * ponytail: no strength/level ABI -- a level-to-voltage map needs ERM motor calibration first; the only
 * voltage there is to ask for is the board's, as vibrator=2 already plays it.
 *
 * At the run's end (and on a panic's way out) a burst still running is switched off.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/board/audio.h>
#include <sys/board/input.h>
#include <sys/systm.h>
#include <sys/uio.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static uint32_t level;
static bool broken, leaving;
/* (as in torch.c: set before the burst's writes, cleared after; the run's end waits for it) */
static bool writing, running;

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), leaving)   /* (spun on the way out) */

/* ---- the PMIC arbiter (versions 5 to 8: board/spmi.h) -------------------------------------------- */

#include "spmi.h"

struct peripheral {
	const char *    name;
	uint16_t        id;             /* slave << 8 | peripheral */
	uint16_t        channel;
	bool            found, writable;
	vm_offset_t     write;          /* its write channel, mapped */
};
/* (which peripheral of which PMIC: the board's vibrator { }, at the start) */
static struct peripheral vib = { .name = "the PM6150's vibrator LDO" };

static struct hakios_spmi arb;

/* (the arbiter one transfer at a time with the other PMIC drivers) */
static void
lock(void)
{
	if (!leaving) {
		hakios_spmi_lock();
	}
}

static void
unlock(void)
{
	if (!leaving) {
		hakios_spmi_unlock();
	}
}

static const char *spmi_read_once(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count);

/* `count' (1 to 8) registers from `reg' on; NULL, or what went wrong. A dropped transfer is asked for again. */
static const char *
spmi_read(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 3; tries++) {
		if ((problem = spmi_read_once(p, reg, bytes, count)) == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

static const char *
spmi_read_once(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	const char *problem;

	if (!p->found) {
		return "no channel";
	}
	lock();
	problem = hakios_spmi_read(hakios_spmi_observer(&arb, p->channel), reg, bytes, count);
	unlock();
	return problem;
}

/* ---- the vibrator LDO ---------------------------------------------------------------------------- */

#define VIB_REVISION1           0x00
#define VIB_TYPE                0x04            /* expected value UNKNOWN (see the header) */
#define VIB_SUBTYPE             0x05            /* expected value UNKNOWN (see the header) */
#define VIB_STATUS1             0x08
#define  STATUS1_VREG_READY     0x80
#define VIB_VSET_LB             0x40            /* the set point in mV, low byte, then high at 0x41 */
#define VIB_VSET_HB             0x41
#define VIB_EN_CTL              0x46
#define  EN_CTL_EN              0x80

#define VIB_VMIN_UV             1504000u        /* the vendor driver's bounds and step */
#define VIB_VMAX_UV             3544000u
#define VIB_VOLT_STEP_UV        8000u
#define VIB_OVERDRIVE_MS        30u
#define VIB_MIN_PLAY_MS         50u
#define VIB_MAX_PLAY_MS         15000u

static const uint8_t writable_regs[] = {
	VIB_VSET_LB, VIB_VSET_HB, VIB_EN_CTL,
};

static void
give_up(const char *why)
{
	if (!broken) {
		broken = true;
		say("vibrator: %s: no more writing to the vibrator LDO for the rest of the run\n", why);
	}
}

/* One byte to the LDO, made (a dropped write has not been: asked for again); NULL, or what went wrong. */
static const char *
send(uint8_t reg, uint8_t value)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 3; tries++) {
		lock();
		problem = hakios_spmi_write(vib.write, reg, value);
		unlock();
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

/*
 * One register of the LDO (and of the three above only) written and read back: false, and
 * no more writing, if it cannot be or does not read back.
 */
static bool
put(uint8_t reg, uint8_t value)
{
	const char *problem;
	uint8_t back = 0xff;
	bool allowed = false;

	for (size_t i = 0; i < sizeof(writable_regs); i++) {
		allowed |= writable_regs[i] == reg;
	}
	if (broken || !allowed || !vib.writable || vib.write == 0 || vib.id == 0) {
		give_up(allowed ? "a write that may not be made" : "a register that is not to be written");
		return false;
	}
	/* (the channel is still the LDO's: its entry in the arbiter's table is looked at again) */
	if (SPMI_ID_OF(hakios_spmi_channel_map(&arb, vib.channel)) != vib.id) {
		give_up("the arbiter's channel is no longer the vibrator LDO's");
		return false;
	}
	if ((problem = send(reg, value)) != NULL || (problem = spmi_read(&vib, reg, &back, 1)) != NULL) {
		say("vibrator: 0x%02x <- 0x%02x: %s\n", reg, value, problem);
		give_up("a write that failed");
		return false;
	}
	if (back != value) {
		say("vibrator: 0x%02x <- 0x%02x, but it reads 0x%02x\n", reg, value, back);
		give_up("a register that did not read back as written");
		return false;
	}
	return true;
}

static bool
get(const struct peripheral *p, uint8_t reg, uint8_t *value)
{
	const char *problem = spmi_read(p, reg, value, 1);

	if (problem != NULL) {
		say("vibrator: reading 0x%02x of %s: %s\n", reg, p->name, problem);
		return false;
	}
	return true;
}

/* only the bits of `mask' changed, as the driver's masked writes do */
static bool
put_bits(uint8_t reg, uint8_t mask, uint8_t value)
{
	uint8_t now;

	if (!get(&vib, reg, &now)) {
		give_up("a read that failed");
		return false;
	}
	return (now & mask) == (value & mask) || put(reg, (uint8_t)((now & ~mask) | (value & mask)));
}

static void
find_channel(struct peripheral *p)
{
	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != p->id) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		say("vibrator: channel %u is %s (%#x); written by system %u%s\n", n, p->name, map, owner,
		    owner == arb.system ? ", which is us" : "");
		if (!p->found || owner == arb.system) {
			p->found = true;
			p->channel = (uint16_t)n;
			p->writable = owner == arb.system;
		}
	}
	if (!p->found) {
		say("vibrator: no channel of the arbiter is %s\n", p->name);
	}
}

static void
show_registers(void)
{
	uint8_t r[8];
	char line[200];

	for (unsigned base = 0; base < 0x100; base += 0x20) {
		int n = snprintf(line, sizeof(line), "vibrator: 0x%02x:", base);

		for (unsigned i = 0; i < 0x20; i += 8) {
			if (spmi_read(&vib, (uint8_t)(base + i), r, 8) != NULL) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " (unreadable)");
				continue;
			}
			for (unsigned j = 0; j < 8; j++) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " %02x", r[j]);
			}
		}
		say("%s\n", line);
	}
}

/* The set point, `uv' clamped to the driver's bounds, in millivolts as VSET_LB/HB hold it. */
static bool
set_voltage(uint32_t uv)
{
	uint32_t mlevel;
	uint8_t lb = 0, hb = 0;

	if (uv < VIB_VMIN_UV) {
		uv = VIB_VMIN_UV;
	}
	if (uv > VIB_VMAX_UV) {
		uv = VIB_VMAX_UV;
	}
	mlevel = ((uv + VIB_VOLT_STEP_UV - 1) / VIB_VOLT_STEP_UV) * VIB_VOLT_STEP_UV / 1000;
	if (!get(&vib, VIB_VSET_LB, &lb) || !get(&vib, VIB_VSET_HB, &hb)) {
		give_up("a read that failed");
		return false;
	}
	if (lb != (uint8_t)mlevel && !put(VIB_VSET_LB, (uint8_t)mlevel)) {
		return false;
	}
	if (hb != (uint8_t)(mlevel >> 8) && !put(VIB_VSET_HB, (uint8_t)(mlevel >> 8))) {
		return false;
	}
	return true;
}

/* STATUS1's VREG_READY, as the vendor driver polls it (100 tries here, 1 ms apart). */
static bool
poll_ready(void)
{
	for (int i = 0; i < 100; i++) {
		uint8_t status = 0;

		if (!get(&vib, VIB_STATUS1, &status)) {
			return false;
		}
		if ((status & STATUS1_VREG_READY) != 0) {
			return true;
		}
		wait_ms(1);
	}
	say("vibrator: the LDO did not report ready (status polling timed out)\n");
	return false;
}

/* Off never waits on what else went wrong: tried whatever `broken' says, until EN reads back clear. */
static bool
vib_off(void)
{
	bool was_broken = broken, ok = false;
	uint8_t en = 0xff;

	for (int tries = 0; tries < 5 && !ok; tries++) {
		if (tries > 0) {
			wait_ms(5);
		}
		broken = false;
		(void)put_bits(VIB_EN_CTL, EN_CTL_EN, 0);
		en = 0xff;
		ok = get(&vib, VIB_EN_CTL, &en) && (en & EN_CTL_EN) == 0;
	}
	if (!ok) {
		say("vibrator: THE LDO IS NOT SEEN TO GO OFF after 5 tries: enable 0x%02x\n", en);
	} else {
		running = false;
	}
	broken = was_broken || !ok;
	return ok;
}

static bool
vib_on(void)
{
	if (!put_bits(VIB_EN_CTL, EN_CTL_EN, EN_CTL_EN)) {
		return false;
	}
	/* (taken for running from the write that may have landed: a poll that then fails leaves it on) */
	running = true;
	if (!poll_ready()) {
		give_up("the LDO did not report ready");
		(void)vib_off();
		return false;
	}
	return true;
}

/*
 * The /dev/hakios-vibrator state (vibrator=3, torch.c's "wanted/shown" pair): what was asked for last,
 * 0 when idle or stopped; a stop (or a new ask) while a burst plays sets stop_burst, which the burst's
 * wait below watches; ask_gen counts the asks, so no one-shot burst is played twice or lost between the
 * serve loop's looking at the ask and taking it; shown_ms is the burst playing now, last_ms the last one
 * asked for. The write side that sets these is below burst().
 */
static volatile uint32_t wanted_ms;
static volatile uint32_t asked, ask_gen;
static volatile bool stop_burst;
static uint32_t shown_ms, last_ms;

/*
 * `ms' waited in pieces, so a run's end (leaving) -- and, on the /dev/hakios-vibrator path, a stop asked
 * for while this burst plays (stop_burst, above) -- is seen within 100 ms. On the vibrator=2 path
 * stop_burst is never set, and this waits exactly as before.
 */
static void
wait_chunked(uint32_t ms)
{
	while (ms > 0 && !stop_burst && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		uint32_t chunk = ms > 100 ? 100 : ms;

		wait_ms(chunk);
		ms -= chunk;
	}
}

/* One burst: the set point (or the overdrive bump first, when the profile allows it), then off. */
static void
burst(uint32_t ms)
{
	const struct hakios_board *board = hakios_board();
	uint32_t vmax = board->vibrator.voltage_uv;
	uint32_t first = board->vibrator.disable_overdrive ? vmax :
	    (vmax * 2 > VIB_VMAX_UV ? VIB_VMAX_UV : vmax * 2);
	uint32_t played = 0;
	bool on = false;

	__atomic_store_n(&writing, true, __ATOMIC_SEQ_CST);
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		if (set_voltage(first)) {
			on = vib_on();
		}
		if (on) {
			if (!board->vibrator.disable_overdrive) {
				wait_ms(VIB_OVERDRIVE_MS);
				played = VIB_OVERDRIVE_MS;
				if (!stop_burst && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
					(void)set_voltage(vmax);
				}
			}
			if (ms > played) {
				wait_chunked(ms - played);
			}
		}
		if (running) {
			say("vibrator: burst %u ms %s\n", ms, vib_off() ? "off again" : "COULD NOT BE SWITCHED OFF");
		}
	}
	__atomic_store_n(&writing, false, __ATOMIC_SEQ_CST);
}

/* ---- vibrator=3: the motor for Darwin (torch.c's serve, for a one-shot burst) ---------------------- */

/*
 * From Darwin's thread: never waits, never touches the LDO -- it only asks. 0 asks for a stop (a burst
 * playing ends at its next chunk, and burst() puts the LDO off); any other ask is clamped to the
 * vendor driver's 50..15000 ms and, if a burst is playing, ends that one and is played next: one burst
 * at a time, the newest ask always the one taken.
 */
static int
vibrator_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t value;
	int error;

	if (broken) {
		return ENXIO;           /* (given up on: as torch's write) */
	}
	if (uio_resid(uio) < (user_ssize_t)sizeof(value)) {
		return EINVAL;          /* (a burst length is 4 bytes: less is not taken) */
	}
	while (uio_resid(uio) >= (user_ssize_t)sizeof(value)) {
		if ((error = uiomove((caddr_t)&value, sizeof(value), uio)) != 0) {
			return error;
		}
		if (value != 0) {
			value = value < VIB_MIN_PLAY_MS ? VIB_MIN_PLAY_MS : value > VIB_MAX_PLAY_MS ? VIB_MAX_PLAY_MS : value;
		}
		wanted_ms = value;
		stop_burst = true;      /* (ends a burst playing now; the serve loop clears it before the next) */
		asked++;
		ask_gen++;
	}
	return 0;
}

/* what a read gives: playing now, last asked for, and the voltage bursts play at (all 32-bit) */
struct vibrator_state {
	uint32_t playing_ms, last_ms, voltage_uv;
};

static int
vibrator_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct vibrator_state state = { shown_ms, last_ms, hakios_board()->vibrator.voltage_uv };

	if (uio_offset(uio) != 0) {
		return 0;               /* (the state once a read: the end after it, as torch's read) */
	}
	return uiomove((caddr_t)&state, (int)MIN(sizeof(state), (size_t)uio_resid(uio)), uio);
}

static int
vibrator_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw vibrator_cdevsw = {
	.d_open = vibrator_open, .d_close = vibrator_open, .d_read = vibrator_read, .d_write = vibrator_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/*
 * The burst path above blocks (it waits the burst out), so the asking and the playing are different
 * threads, as torch's are: writes only set wanted_ms/stop_burst, and this loop -- the only thread that
 * writes the LDO here, burst() included -- takes one ask at a time. A burst a newer ask ends is put off
 * by burst() itself, in its chunked wait; the LDO is never left on by a stop.
 */
static void
serve(void)
{
	uint32_t bursts = 0, seen_gen = 0;
	int major = cdevsw_add(-1, &vibrator_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-vibrator") == NULL) {
		say("vibrator: /dev/hakios-vibrator cannot be made\n");
		return;
	}
	say("vibrator: THE MOTOR IS DARWIN'S (/dev/hakios-vibrator) from here on, until the run ends: one burst at a "
	    "time at %u uV, %u..%u ms (0 stops)\n", hakios_board()->vibrator.voltage_uv, VIB_MIN_PLAY_MS, VIB_MAX_PLAY_MS);
	while (!broken) {
		uint32_t gen, ms;

		if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
			break;                  /* (the run's end has the LDO now: hakios_vibrator_quiesce()) */
		}
		gen = ask_gen;
		if (gen == seen_gen) {
			wait_ms(20);            /* (torch's serve waits 20 ms between looks) */
			continue;
		}
		ms = wanted_ms;
		if (ask_gen != gen) {
			continue;               /* (an ask landed while this one was taken: take the newest) */
		}
		seen_gen = gen;
		stop_burst = false;
		if (ms == 0) {
			continue;               /* (a stop asked for while idle: nothing was playing) */
		}
		shown_ms = last_ms = ms;
		bursts++;
		burst(ms);
		shown_ms = 0;
	}
	if (running && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		(void)vib_off();
	}
	shown_ms = 0;
	say("vibrator: the motor is given up on (%u bursts played, %u asked)\n", bursts, asked);
}

/* ---- the start ------------------------------------------------------------------------------------- */

static void
vibrator_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t id[2] = { 0, 0 }, revision = 0, status = 0, en = 0, vset[2] = { 0, 0 };

	say("vibrator: level %u: %s\n", level, level == 1 ? "a look, reading only" : level == 2 ? "one burst" :
	    "the motor for Darwin");
	if (!hakios_spmi_map(&arb)) {
		say("vibrator: PMIC arbiter version %#x, not 5, 7 or 8: nothing done\n", arb.version);
		goto out;
	}
	find_channel(&vib);
	if (!vib.found || spmi_read(&vib, VIB_TYPE, id, 2) != NULL || spmi_read(&vib, VIB_REVISION1, &revision, 1) != NULL) {
		say("vibrator: the vibrator LDO cannot be read\n");
		goto out;
	}
	say("vibrator: the LDO says type %#x, subtype %#x, revision %#x (expected type/subtype UNKNOWN: the vendor driver never reads them)\n",
	    id[0], id[1], revision);
	if (get(&vib, VIB_STATUS1, &status) && get(&vib, VIB_EN_CTL, &en) &&
	    get(&vib, VIB_VSET_LB, &vset[0]) && get(&vib, VIB_VSET_HB, &vset[1])) {
		say("vibrator: status %#x%s, enable %#x%s, set point %u mV (the board's vibrator { } asks for %u uV)\n",
		    status, (status & STATUS1_VREG_READY) ? " (ready)" : "", en,
		    (en & EN_CTL_EN) ? " (ON)" : "", (uint32_t)vset[0] | (uint32_t)vset[1] << 8,
		    hakios_board()->vibrator.voltage_uv);
	}
	show_registers();
	if (level < 2) {
		goto out;
	}
	if (!vib.writable) {
		say("vibrator: the channel is not ours to write through: nothing written\n");
		goto out;
	}
	vib.write = hakios_spmi_map_write(&arb, vib.channel);
	if (level == 2) {
		uint32_t ms = 500;

		PE_parse_boot_argn("vibrator_ms", &ms, sizeof(ms));
		ms = ms < VIB_MIN_PLAY_MS ? VIB_MIN_PLAY_MS : ms > VIB_MAX_PLAY_MS ? VIB_MAX_PLAY_MS : ms;
		say("vibrator: one burst at %u uV for %u ms%s\n", hakios_board()->vibrator.voltage_uv, ms,
		    hakios_board()->vibrator.disable_overdrive ? " (overdrive disabled: no bump)" :
		    " (overdrive: 30 ms at twice, capped)");
		burst(ms);
	} else {
		serve();
	}
out:
	say("vibrator: done\n");
	thread_terminate(current_thread());
}

void
hakios_vibrator_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("vibrator", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_VIBRATOR_PM6150)) {
		/* every address below is one phone's: not on a board that does not say it is wired the same */
		say("vibrator: disabled: this board's board.dts lists no \"vibrator-pm6150\"\n");
		level = 0;
		return;
	}
	if (hakios_board()->spmi.core == 0 || hakios_board()->spmi.channels == 0) {
		say("vibrator: disabled: the SoC file's spmi { } does not say where the arbiter and its channels are\n");
		level = 0;
		return;
	}
	if (hakios_board()->vibrator.peripheral == 0 || hakios_board()->vibrator.voltage_uv == 0) {
		say("vibrator: disabled: the board file does not say which peripheral of the PMIC the vibrator LDO is (vibrator { })\n");
		level = 0;
		return;
	}
	vib.id = hakios_board()->vibrator.peripheral;
	level = level > 3 ? 3 : level;
	if (kernel_thread_start(vibrator_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/* At the run's end and on a panic's way out: the LDO off, if a burst left it on. */
void
hakios_vibrator_quiesce(void)
{
	uint8_t en = 0xff, status = 0xff;

	if (level < 2 || vib.write == 0) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < 100 && __atomic_load_n(&writing, __ATOMIC_SEQ_CST); i++) {
		wait_ms(1);             /* (the burst finishing what it writes: 100 ms at most) */
	}
	if (running) {
		broken = false;         /* (one last time, whatever went before) */
		say("vibrator: at the run's end: the LDO %s\n", vib_off() ? "switched off" : "COULD NOT BE SWITCHED OFF");
	}
	(void)spmi_read(&vib, VIB_EN_CTL, &en, 1);
	(void)spmi_read(&vib, VIB_STATUS1, &status, 1);
	say("vibrator: at the run's end the LDO reads: enable 0x%02x, status 0x%02x%s\n", en, status,
	    (en & EN_CTL_EN) == 0 ? " (off)" : " (NOT OFF)");
}
