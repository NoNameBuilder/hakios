/*
 * The Samsung S6E3FA9 panel (board/panel_s6e3fa9.h): its supplies switched on in order --
 * vddio (RPMh, by its name in panel { }), lab then ibb (the PMIC's LCDB, board/lcdb.h: the
 * voltage, then on), vdda (RPMh), and the GPIO supplies vddi and vddr behind their pins --
 * the TE pin taken as an input only (no wait on it here: what it says and when is not known
 * without a phone, and polling it needs that evidence first), the reset pulse (low 10 ms,
 * high 10 ms), and the on commands replayed high-speed. Off is the off commands low-power,
 * 1 ms, the reset low, the supplies in reverse, and the DSI clocks off once.
 *
 * NOT RUN ON A PHONE. Called once from drivers/board/drivers.c (hakios_drivers_init,
 * after the backlight's start) on a board with the feature; a failure is said there and
 * the boot carries on. The DCS tables are defined in
 * board/panel_s6e3fa9_dcs.c from board/panel_s6e3fa9_init.inc (panel_s6e3fa9.h).
 *
 * Precondition, not done here: the DSI clocks are on. The firmware leaves them on, there is
 * no clocks-on call in the tree to make, and their ownership is the backlight driver's
 * (board/backlight_core.h); this driver turns them off when it is done with the controller
 * (off, and rollback), never on the way on.
 *
 * Rollback, when a step fails after the preconditions passed: what was switched on is
 * switched off in reverse, the reset low, the clocks off once, the panel off. A regulator
 * whose request failed with its address already set (*asked != 0, board/regulator.h) is
 * withdrawn first, as it may be in force. A refusal before anything is touched (no board,
 * no such panel, a supply or pin not said) touches nothing, clocks included.
 *
 * State is kept here, as board/lcdb.c keeps its references: one panel, on or off.
 */
#include <libkern/libkern.h>

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "panel_s6e3fa9.h"
#include "regulator.h"
#include "lcdb.h"
#include "backlight_core.h"

static vm_offset_t tlmm;
static const struct hakios_board *panel_board;	/* the board last asked to be turned on */
static bool panel_leaving;				/* the run is ending (quiesce) */
static enum { PANEL_OFF, PANEL_ON } panel_state = PANEL_OFF;
static uint32_t asked_vddio, asked_vdda;		/* RPMh addresses, board/regulator.h */
static uint32_t adopted_lab_mv, adopted_ibb_mv;	/* LCDB readback taken by panel_validate; 0 = none */

HAKIOS_DEFINE_SAY(!__atomic_load_n(&panel_leaving, __ATOMIC_SEQ_CST) && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define HAKIOS_TLMM	tlmm
#include "tlmm.h"

/* the panel's wiring as the board describes it (board->panel): every helper takes the board */
#define PANEL		(&board->panel)

#define LCDB_MV_MIN	4000	/* board/lcdb.h: 4000 to 6000 on either rail */
#define LCDB_MV_MAX	6000

/* the supplies in panel { } order, and the two GPIO supplies behind them */
#define SUPPLY_VDDIO	0
#define SUPPLY_LAB	1
#define SUPPLY_IBB	2
#define SUPPLY_VDDA	3
#define SUPPLY_VDDI	4
#define SUPPLY_VDDR	5
#define SUPPLY_COUNT	6

static bool
panel_is_leaving(void)
{
	return __atomic_load_n(&panel_leaving, __ATOMIC_SEQ_CST);
}

/* "not said" is 0 millivolts or an empty name (board/board.h), and is refused as it stands:
 * a supply that is not said is not guessed at, and lab/ibb are checked against the LCDB's
 * range here as well as there. Refuses before any write. One exception, lab/ibb both not
 * said: at this first entry into the driver (there is no probe separate from the on) what
 * the firmware left the LCDB at is read back (board/lcdb.h) and adopted for this on only,
 * and only when the block was left enabled with its outputs up at codes inside 4000..6000;
 * any other outcome -- not left on, a read failing, codes aside -- refuses exactly as a
 * voltage not said does, the adopted values staying 0 and nothing written. lab/ibb only:
 * the LCDB block owns no other rail, so vddio and vdda are never read back here. */
static const char *
panel_validate(const struct hakios_board *board)
{
	adopted_lab_mv = adopted_ibb_mv = 0;
	if (board->pins.tlmm == 0) {
		return "the SoC file does not say where the pins are";
	}
	if (PANEL->model == NULL || strcmp(PANEL->model, "S6E3FA9_AMB667UM06") != 0) {
		return "not the panel this driver drives";
	}
	if (PANEL->supply[SUPPLY_VDDIO][0] == '\0') {
		return "vddio's supply is not named";
	}
	if (PANEL->supply_mv[SUPPLY_VDDIO] == 0) {
		return "vddio's millivolts are not said";
	}
	if (PANEL->supply_mv[SUPPLY_LAB] == 0 && PANEL->supply_mv[SUPPLY_IBB] == 0) {
		uint32_t mv[2];
		const char *problem = hakios_lcdb_left_on(mv);

		if (problem != NULL) {
			return problem;	/* fail-closed: adopted_* stay 0, nothing written */
		}
		adopted_lab_mv = mv[0];
		adopted_ibb_mv = mv[1];
		say("panel: lcdb left-on adopted lab %u ibb %u\n", adopted_lab_mv, adopted_ibb_mv);
	} else {
		if (PANEL->supply_mv[SUPPLY_LAB] < LCDB_MV_MIN || PANEL->supply_mv[SUPPLY_LAB] > LCDB_MV_MAX) {
			return "lab's millivolts are not said or outside 4000 to 6000";
		}
		if (PANEL->supply_mv[SUPPLY_IBB] < LCDB_MV_MIN || PANEL->supply_mv[SUPPLY_IBB] > LCDB_MV_MAX) {
			return "ibb's millivolts are not said or outside 4000 to 6000";
		}
	}
	if (PANEL->supply[SUPPLY_VDDA][0] == '\0') {
		return "vdda's supply is not named";
	}
	if (PANEL->supply_mv[SUPPLY_VDDA] == 0) {
		return "vdda's millivolts are not said";
	}
	if (PANEL->vddi_gpio < 0 || PANEL->vddr_gpio < 0) {
		return "a GPIO supply pin is not said";
	}
	if (PANEL->reset < 0 || PANEL->te < 0) {
		return "the reset or TE pin is not said";
	}
	return NULL;
}

/* one supply off, as it was turned on (best effort: what a caller does next decides) */
static void
supply_off(const struct hakios_board *board, unsigned index)
{
	switch (index) {
	case SUPPLY_VDDIO:
		hakios_regulator_off(PANEL->supply[SUPPLY_VDDIO], &asked_vddio, panel_is_leaving());
		break;
	case SUPPLY_LAB:
		(void)hakios_lcdb_off(HAKIOS_LCDB_LDO);
		break;
	case SUPPLY_IBB:
		(void)hakios_lcdb_off(HAKIOS_LCDB_NCP);
		break;
	case SUPPLY_VDDA:
		hakios_regulator_off(PANEL->supply[SUPPLY_VDDA], &asked_vdda, panel_is_leaving());
		break;
	case SUPPLY_VDDI:
		gpio_set((unsigned)PANEL->vddi_gpio, false);
		break;
	case SUPPLY_VDDR:
		gpio_set((unsigned)PANEL->vddr_gpio, false);
		break;
	}
}

/* the first `completed' supplies off in reverse, the reset low, the clocks off once */
static void
panel_rollback(const struct hakios_board *board, unsigned completed)
{
	while (completed > 0) {
		completed--;
		supply_off(board, completed);
	}
	gpio_set((unsigned)PANEL->reset, false);
	(void)hakios_dsi_clocks_off();	/* best effort: the original error wins */
	panel_state = PANEL_OFF;
}

/* a table replayed in order, each command's delay after it; false at the first it refuses */
static bool
panel_replay(const struct hakios_panel_tx *tx, unsigned count)
{
	for (unsigned i = 0; i < count; i++) {
		if (!hakios_dsi_send(tx[i].data, tx[i].len, tx[i].high_speed)) {
			return false;
		}
		if (tx[i].delay_ms != 0) {
			sleep_ms(tx[i].delay_ms);
		}
	}
	return true;
}

/* ponytail: AMS expected DA/DB/DC uncaptured, sentinel stays print-only below: no table
 * switch on D6 failure or raw mismatch until an AMS unit is captured. Rev char: 'A' only on
 * the stock AMB bytes (c1 44 00, rev source unmapped host-side; DC=00 is not 'A'), else '?'. */
#define PANEL_ID_AMS_DA	0xff	/* sentinel */
#define PANEL_ID_AMS_DB	0xff
#define PANEL_ID_AMS_DC	0xff

static int
panel_id_probe(uint8_t id[3], uint8_t d6[5], bool *d6_ok)
{
	*d6_ok = false;
	if (hakios_dsi_read(0xda, &id[0], 1) != 0 || hakios_dsi_read(0xdb, &id[1], 1) != 0 ||
	    hakios_dsi_read(0xdc, &id[2], 1) != 0) {
		return -1;
	}
	if (hakios_dsi_read(0xd6, d6, 5) == 0) {
		*d6_ok = true;	/* best effort: AMS may not answer D6, DA/DB/DC still counts */
	}
	return 0;
}

const char *
hakios_panel_s6e3fa9_on(const struct hakios_board *board)
{
	const char *problem;
	unsigned completed = 0;

	if (board == NULL) {
		return "no board is described";
	}
	if (panel_state != PANEL_OFF) {
		return "the panel is already on";	/* (nothing touched) */
	}
	problem = panel_validate(board);
	if (problem != NULL) {
		return problem;				/* refuse before any write */
	}
	panel_board = board;
	if (tlmm == 0) {
		tlmm = ml_io_map(board->pins.tlmm, TLMM_SIZE);
		if (tlmm == 0) {
			return "the pins could not be mapped";
		}
	}
	/* precondition: DSI clocks present (the firmware left them on); not turned on here */

	if (!hakios_regulator_on(PANEL->supply[SUPPLY_VDDIO], PANEL->supply_mv[SUPPLY_VDDIO],
	        &asked_vddio, panel_is_leaving())) {
		if (asked_vddio != 0) {		/* set before the send: may be in force */
			hakios_regulator_off(PANEL->supply[SUPPLY_VDDIO], &asked_vddio, panel_is_leaving());
		}
		panel_rollback(board, completed);
		return "vddio could not be switched on";
	}
	completed = 1;

	problem = hakios_lcdb_voltage(HAKIOS_LCDB_LDO, PANEL->supply_mv[SUPPLY_LAB] != 0 ?
	    PANEL->supply_mv[SUPPLY_LAB] : adopted_lab_mv);
	if (problem != NULL) {
		panel_rollback(board, completed);
		return problem;
	}
	problem = hakios_lcdb_on(HAKIOS_LCDB_LDO);
	if (problem != NULL) {
		panel_rollback(board, completed);
		return problem;
	}
	completed = 2;

	problem = hakios_lcdb_voltage(HAKIOS_LCDB_NCP, PANEL->supply_mv[SUPPLY_IBB] != 0 ?
	    PANEL->supply_mv[SUPPLY_IBB] : adopted_ibb_mv);
	if (problem != NULL) {
		panel_rollback(board, completed);
		return problem;
	}
	problem = hakios_lcdb_on(HAKIOS_LCDB_NCP);
	if (problem != NULL) {
		panel_rollback(board, completed);
		return problem;
	}
	completed = 3;

	if (!hakios_regulator_on(PANEL->supply[SUPPLY_VDDA], PANEL->supply_mv[SUPPLY_VDDA],
	        &asked_vdda, panel_is_leaving())) {
		if (asked_vdda != 0) {
			hakios_regulator_off(PANEL->supply[SUPPLY_VDDA], &asked_vdda, panel_is_leaving());
		}
		panel_rollback(board, completed);
		return "vdda could not be switched on";
	}
	completed = 4;

	gpio_output((unsigned)PANEL->vddi_gpio, true, PULL_NONE, 8);
	completed = 5;
	gpio_output((unsigned)PANEL->vddr_gpio, true, PULL_NONE, 8);
	completed = 6;

	/* TE: input only, at 8 mA as the outputs; nothing waits on it (this file's head) */
	gpio_configure((unsigned)PANEL->te, 0, PULL_NONE, 8, false);

	gpio_output((unsigned)PANEL->reset, false, PULL_NONE, 8);
	sleep_ms(10);
	gpio_set((unsigned)PANEL->reset, true);
	sleep_ms(10);

	{
		uint8_t panel_id[3] = {0, 0, 0};
		uint8_t d6[5] = {0, 0, 0, 0, 0};
		bool d6_ok = false;

		if (panel_id_probe(panel_id, d6, &d6_ok) == 0) {
			char rev = (panel_id[0] == 0xc1 && panel_id[1] == 0x44 && panel_id[2] == 0x00) ? 'A' : '?';

			if (d6_ok) {
				say("panel: id %02x %02x %02x rev=%c d6 %02x %02x %02x %02x %02x\n", panel_id[0], panel_id[1],
				    panel_id[2], rev, d6[0], d6[1], d6[2], d6[3], d6[4]);
			} else {
				say("panel: id %02x %02x %02x rev=%c d6 unreadable\n", panel_id[0], panel_id[1], panel_id[2], rev);
			}
			/* AMB (c1 44 00) and AMS-sentinel/unknown arms: print-only. Default AMB
			 * table stays either way until AMS expected bytes are captured. */
		} else {
			say("panel: id unreadable\n");	/* fail-soft: proceed AMB, as today */
		}
	}
	if (!panel_replay(hakios_panel_tx_on_cmds, hakios_panel_tx_on_count)) {
		panel_rollback(board, completed);
		return "the panel's commands could not be sent";
	}
	say("panel: dcs %s %u/%u sent\n", "on", hakios_panel_tx_on_count, hakios_panel_tx_on_count);
	panel_state = PANEL_ON;
	say("panel: on\n");
	return NULL;
}

const char *
hakios_panel_s6e3fa9_off(const struct hakios_board *board)
{
	const char *problem = NULL;

	if (board == NULL) {
		return "no board is described";
	}
	if (panel_state == PANEL_OFF) {
		return NULL;	/* (idempotent: nothing touched) */
	}
	if (!panel_replay(hakios_panel_tx_off_cmds, hakios_panel_tx_off_count)) {
		problem = "the panel's commands could not be sent";	/* power down regardless */
	}
	sleep_ms(1);
	gpio_set((unsigned)PANEL->reset, false);
	for (unsigned i = SUPPLY_COUNT; i > 0; i--) {
		supply_off(board, i - 1);
	}
	if (!hakios_dsi_clocks_off() && problem == NULL) {
		problem = "the DSI clocks could not be turned off";
	}
	panel_state = PANEL_OFF;
	say("panel: off\n");
	return problem;
}

void
hakios_panel_s6e3fa9_quiesce(void)
{
	const struct hakios_board *board = panel_board;

	__atomic_store_n(&panel_leaving, true, __ATOMIC_SEQ_CST);
	if (panel_state == PANEL_OFF || board == NULL) {
		return;
	}
	/* no send, no sleep, no clocks-off here (this file's head): the reset low and the
	 * supplies withdrawn, the regulators without RPMh's lock. The LCDB withdrawal still
	 * takes the SPMI lock inside board/lcdb.c, which has no `leaving' of its own. */
	gpio_set((unsigned)PANEL->reset, false);
	for (unsigned i = SUPPLY_COUNT; i > 0; i--) {
		supply_off(board, i - 1);
	}
	panel_state = PANEL_OFF;
}
