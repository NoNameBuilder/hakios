/*
 * The LCD bias block (LCDB) of the PM6150L: SPMI slave 5, peripheral 0xec (id 0x5ec,
 * qcom,lcdb@ec00, "qcom,qpnp-lcdb-regulator"), its positive (LDO) and negative (NCP) rails
 * behind the one module enable, and the boost (BST) that feeds them both. The panel-facing
 * half is board/lcdb.h; nothing calls this yet.
 *
 * Registers (qpnp-lcdb-regulator.c): INT_RT_STATUS 0x10 bit 0 (the outputs are up),
 * BST voltage 0x41 mask 0x3f, MODULE_RDY 0x45 bit 7, ENABLE_CTL1 0x46 bit 7,
 * LDO voltage 0x71 mask 0x1f, NCP voltage 0x81 mask 0x1f. Touch-to-wake, the short-circuit
 * interrupt and restart, and the boost current limit are not done.
 *
 * One voltage cell a rail: below 4950 mV the code is (v - 4000) / 100 rounded up, from
 * 4950 on it is (v - 4950) / 50 rounded up plus 10 -- 4000 is 0, 4600 is 6, 4950 is 10,
 * 6000 is 31. The boost follows the higher stored rail plus 150 mV of headroom, clamped to
 * its 4700 to 6275, at (v - 4700) / 25 rounded up, and is always set before a rail it has
 * to stay above while the rail changes.
 *
 * Enabling, first reference only: 20 ms after a switch-off the block may be switched on
 * again (its off-to-on delay) and that wait is made here; both stored rails are put at
 * min(theirs, 4500) -- a ramp preset, so the outputs come up part way -- MODULE_RDY is set
 * if clear, ENABLE_CTL1 takes 0x80, INT_RT_STATUS bit 0 is polled for the outputs to be up
 * (10 tries, 10 ms apart; a timeout switches the block off again and says so), and the
 * stored voltages are then written in full. Later references only count; the last release
 * writes ENABLE_CTL1 0 and stamps the time. No stored voltage on a rail: it is left alone.
 *
 * The arbiter is board/spmi.h's, as board/sec_ts.c uses it for its DVDD GPIO: the channel is
 * found through hakios_spmi_channel_map() (SPMI_ID_OF, spmi.h:194) preferring the one this
 * system may write through (sec_ts.c:217-228), every transfer is under hakios_spmi_lock()
 * (sec_ts.c:143), a dropped transfer is asked for again twice (sec_ts.c:165-173) and every
 * write is read back (sec_ts.c:180-189).
 */
#include <libkern/libkern.h>
#include <sys/board/input.h>		/* hakios_spmi_lock(): one transfer at a time for all PMIC drivers */

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "lcdb.h"
#include "mmio.h"
#include "time.h"
#include "spmi.h"

#define LCDB_ID			0x5ec	/* slave 5 << 8 | peripheral 0xec */
#define LCDB_INT_RT_STS		0x10	/* [0] the outputs are up */
#define LCDB_BST_VOLTAGE	0x41	/* mask 0x3f */
#define LCDB_MODULE_RDY		0x45	/* [7] */
#define LCDB_ENABLE_CTL1	0x46	/* [7] enabled */
#define LCDB_LDO_VOLTAGE	0x71	/* mask 0x1f */
#define LCDB_NCP_VOLTAGE	0x81	/* mask 0x1f */

#define LCDB_MV_MIN		4000
#define LCDB_MV_MAX		6000
#define LCDB_BST_MV_MIN		4700
#define LCDB_BST_MV_MAX		6275
#define LCDB_BST_HEADROOM_MV	150
#define LCDB_RAMP_MV		4500	/* the preset the outputs come up at */
#define LCDB_OFF_ON_US		20000	/* off-to-on delay, from the vendor driver */
#define LCDB_READY_TRIES	10
#define LCDB_READY_GAP_MS	10

static const uint8_t lcdb_voltage_reg[2] = { LCDB_LDO_VOLTAGE, LCDB_NCP_VOLTAGE };

static struct hakios_spmi arb;
static vm_offset_t lcdb_write;		/* the write channel, once found */
static uint16_t lcdb_channel;
static uint32_t lcdb_mv[2];
static bool lcdb_mapped, lcdb_found, lcdb_writable, lcdb_enabled, lcdb_off_known;
static unsigned lcdb_refs;
static uint64_t lcdb_off_us;

/* the code a millivoltage is written as, either rail (4000 to 6000, checked by the caller) */
static uint32_t
lcdb_rail_sel(uint32_t mv)
{
	if (mv < 4950) {
		return (mv - LCDB_MV_MIN + 99) / 100;
	}
	return (mv - 4950 + 49) / 50 + 10;
}

/* the boost above the higher of the two millivoltages given (0 = that rail was never asked) */
static uint32_t
lcdb_bst_sel(const uint32_t mv[2])
{
	uint32_t highest = mv[0] > mv[1] ? mv[0] : mv[1], bst = highest + LCDB_BST_HEADROOM_MV;

	if (bst < LCDB_BST_MV_MIN) {
		bst = LCDB_BST_MV_MIN;
	}
	if (bst > LCDB_BST_MV_MAX) {
		bst = LCDB_BST_MV_MAX;
	}
	return (bst - LCDB_BST_MV_MIN + 24) / 25;
}

/* one register read, asked for again twice after a dropped transfer (sec_ts.c:177-185) */
static const char *
lcdb_get(uint8_t reg, uint8_t *value)
{
	const char *problem = "no channel";

	for (int tries = 0; lcdb_found && tries < 3; tries++) {
		hakios_spmi_lock();
		problem = hakios_spmi_read(hakios_spmi_observer(&arb, lcdb_channel), reg, value, 1);
		hakios_spmi_unlock();
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

/* one register written (only `mask' of it is the write's) and read back, dropped transfers
 * asked for again twice (sec_ts.c:165-189) */
static const char *
lcdb_put(uint8_t reg, uint8_t value, uint8_t mask)
{
	const char *problem = "no channel";
	uint8_t back = 0xff;

	for (int tries = 0; lcdb_write != 0 && tries < 3; tries++) {
		hakios_spmi_lock();
		problem = hakios_spmi_write(lcdb_write, reg, value);
		hakios_spmi_unlock();
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	if (problem != NULL) {
		return problem;
	}
	problem = lcdb_get(reg, &back);
	if (problem != NULL) {
		return problem;
	}
	return (back & mask) == (value & mask) ? NULL : "does not read back";
}

/* `field' into `reg''s `mask', the rest of the register as it reads */
static const char *
lcdb_put_field(uint8_t reg, uint8_t mask, uint8_t field)
{
	uint8_t current;
	const char *problem = lcdb_get(reg, &current);

	if (problem != NULL) {
		return problem;
	}
	return lcdb_put(reg, (uint8_t)((current & (uint8_t)~mask) | (field & mask)), mask);
}

/* the arbiter mapped and this block's channel found (kept after), as board/sec_ts.c:217-228
 * finds its DVDD GPIO's: a channel of another system's is kept until one of ours is seen */
static const char *
lcdb_ensure(void)
{
	if (lcdb_writable && lcdb_write != 0) {
		return NULL;
	}
	if (!lcdb_mapped) {
		if (!hakios_spmi_map(&arb)) {
			return "the board has no SPMI arbiter";
		}
		lcdb_mapped = true;
	}
	lcdb_found = false;
	lcdb_writable = false;
	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != LCDB_ID) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		if (!lcdb_found || owner == arb.system) {
			lcdb_found = true;
			lcdb_channel = (uint16_t)n;
			lcdb_writable = owner == arb.system;
		}
	}
	if (!lcdb_found) {
		return "no channel is the LCDB";
	}
	if (!lcdb_writable) {
		return "the LCDB channel is another system's to write";
	}
	lcdb_write = hakios_spmi_map_write(&arb, lcdb_channel);
	return lcdb_write != 0 ? NULL : "no channel is the LCDB";
}

/* a voltage code read back as millivolts, either rail: the inverse of lcdb_rail_sel
 * (4000 is 0, 4600 is 6, 4950 is 10, 6000 is 31) */
static uint32_t
lcdb_rail_mv(uint8_t code)
{
	code &= 0x1f;
	return code < 10 ? 4000 + 100 * code : 4950 + 50 * (code - 10);
}

/* what the block was left at, read back: NULL and mv[0..1] (LDO, NCP) only when the
 * module enable (0x46 bit 7) is set, the outputs are up (0x10 bit 0) and both codes
 * (0x71/0x81, mask 0x1f) decode inside 4000..6000 -- checked in that order, so a block
 * that is off refuses before its (stale, maybe 0) codes are ever decoded. On any other
 * outcome mv[] is untouched. Reads only: nothing written, no reference taken, nothing
 * stored (lcdb_mv and lcdb_enabled are unchanged), so a caller that goes on to switch
 * the block on still goes through lcdb_enable as it would today. */
const char *
hakios_lcdb_left_on(uint32_t mv[2])
{
	uint8_t en = 0, ok = 0, code[2] = { 0, 0 };
	uint32_t v[2];
	const char *problem = lcdb_ensure();

	if (problem == NULL) {
		problem = lcdb_get(LCDB_ENABLE_CTL1, &en);
	}
	if (problem == NULL && !(en & 0x80)) {
		return "the LCDB was not left on";
	}
	if (problem == NULL) {
		problem = lcdb_get(LCDB_INT_RT_STS, &ok);
	}
	if (problem == NULL && !(ok & 1)) {
		return "the LCDB outputs are not up";
	}
	if (problem == NULL) {
		problem = lcdb_get(LCDB_LDO_VOLTAGE, &code[0]);
	}
	if (problem == NULL) {
		problem = lcdb_get(LCDB_NCP_VOLTAGE, &code[1]);
	}
	if (problem != NULL) {
		return problem;
	}
	v[0] = lcdb_rail_mv(code[0]);
	v[1] = lcdb_rail_mv(code[1]);
	if (v[0] < LCDB_MV_MIN || v[0] > LCDB_MV_MAX || v[1] < LCDB_MV_MIN || v[1] > LCDB_MV_MAX) {
		return "the LCDB codes are outside 4000 to 6000";
	}
	mv[0] = v[0];
	mv[1] = v[1];
	return NULL;
}

/* the boost first, then each rail asked for in `mv' (the rest left alone) */
static const char *
lcdb_put_voltages(const uint32_t mv[2])
{
	const char *problem = lcdb_put_field(LCDB_BST_VOLTAGE, 0x3f, (uint8_t)lcdb_bst_sel(mv));

	for (unsigned r = 0; problem == NULL && r < 2; r++) {
		if (mv[r] != 0) {
			problem = lcdb_put_field(lcdb_voltage_reg[r], 0x1f, (uint8_t)lcdb_rail_sel(mv[r]));
		}
	}
	return problem;
}

/* the enabling sequence of the block's head: NULL, or what went wrong (the block is left
 * off, as far as the failing step left it writable) */
static const char *
lcdb_enable(void)
{
	uint32_t preset[2];
	uint8_t ready = 0, status = 0;
	const char *problem;

	if (lcdb_off_known) {
		uint64_t elapsed = now_us() - lcdb_off_us;

		if (elapsed < LCDB_OFF_ON_US) {
			sleep_ms((uint32_t)((LCDB_OFF_ON_US - elapsed + 999) / 1000));
		}
	}
	for (unsigned r = 0; r < 2; r++) {
		preset[r] = lcdb_mv[r] == 0 ? 0 : lcdb_mv[r] < LCDB_RAMP_MV ? lcdb_mv[r] : LCDB_RAMP_MV;
	}
	problem = lcdb_put_voltages(preset);
	if (problem == NULL) {
		problem = lcdb_get(LCDB_MODULE_RDY, &ready);
	}
	if (problem == NULL && !(ready & 0x80)) {
		problem = lcdb_put(LCDB_MODULE_RDY, (uint8_t)(ready | 0x80), 0xff);
	}
	if (problem == NULL) {
		problem = lcdb_put(LCDB_ENABLE_CTL1, 0x80, 0xff);
	}
	for (int tries = 0; problem == NULL && tries < LCDB_READY_TRIES; tries++) {
		problem = lcdb_get(LCDB_INT_RT_STS, &status);
		if (problem == NULL && (status & 1)) {
			break;
		}
		if (problem == NULL && tries + 1 < LCDB_READY_TRIES) {
			sleep_ms(LCDB_READY_GAP_MS);
		}
	}
	if (problem == NULL && !(status & 1)) {
		(void)lcdb_put(LCDB_ENABLE_CTL1, 0x00, 0xff);
		return "the LCDB outputs did not come up";
	}
	if (problem == NULL) {
		problem = lcdb_put_voltages(lcdb_mv);
	}
	return problem;
}

const char *
hakios_lcdb_voltage(enum hakios_lcdb_rail r, uint32_t millivolts)
{
	uint32_t asked[2];
	const char *problem;

	if ((unsigned)r > HAKIOS_LCDB_NCP) {
		return "no such LCDB rail";
	}
	if (millivolts < LCDB_MV_MIN || millivolts > LCDB_MV_MAX) {
		return "a voltage outside 4000 to 6000 mV";
	}
	problem = lcdb_ensure();
	if (problem != NULL) {
		return problem;
	}
	asked[0] = lcdb_mv[0];
	asked[1] = lcdb_mv[1];
	asked[r] = millivolts;
	problem = lcdb_put_voltages(asked);
	if (problem == NULL) {
		lcdb_mv[r] = millivolts;
		hakios_say("lcdb %s at %u mV\n", r == HAKIOS_LCDB_LDO ? "ldo" : "ncp", millivolts);
	}
	return problem;
}

const char *
hakios_lcdb_on(enum hakios_lcdb_rail r)
{
	const char *problem;

	if ((unsigned)r > HAKIOS_LCDB_NCP) {
		return "no such LCDB rail";
	}
	problem = lcdb_ensure();
	if (problem != NULL) {
		return problem;
	}
	if (lcdb_enabled) {
		lcdb_refs++;
		return NULL;
	}
	problem = lcdb_enable();
	if (problem != NULL) {
		return problem;
	}
	lcdb_enabled = true;
	lcdb_refs = 1;
	hakios_say("lcdb: on (ldo %u mV, ncp %u mV%s)\n", lcdb_mv[0], lcdb_mv[1],
	    lcdb_mv[0] == 0 || lcdb_mv[1] == 0 ? ", a rail never asked" : "");
	return NULL;
}

const char *
hakios_lcdb_off(enum hakios_lcdb_rail r)
{
	const char *problem;

	if ((unsigned)r > HAKIOS_LCDB_NCP) {
		return "no such LCDB rail";
	}
	if (lcdb_refs == 0) {
		return NULL;	/* (nothing taken: nothing to give back) */
	}
	if (--lcdb_refs != 0) {
		return NULL;	/* (another reference holds the module on) */
	}
	problem = lcdb_put(LCDB_ENABLE_CTL1, 0x00, 0xff);
	if (problem != NULL) {
		lcdb_refs = 1;	/* (still on: the caller may ask again) */
		return problem;
	}
	lcdb_enabled = false;
	lcdb_off_us = now_us();
	lcdb_off_known = true;
	hakios_say("lcdb: off\n");
	return NULL;
}
