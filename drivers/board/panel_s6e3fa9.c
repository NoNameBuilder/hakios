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

/* The stock gamma-mode2 brightness packet, sent once at panel-on (mainline
 * panel-samsung-s6e3fa9.c s6e3fa9_panel_bl_update_status, UM06 arm; stock order is
 * brightness -> FFC -> display-on, and its .enable sends this packet first):
 * LEVEL1-unlock (F0 5A5A), ACL on (55: 02 at raw<=255, else 01), relock, unlock,
 * 53 control-display (28 / e8), B5 gamma (14 8D, then 10 or the ELVSS step for
 * the candela value), 51 brightness carrying the candela-mapped cd -- NOT the raw
 * level -- relock, then VINT F4 CC (UM06 only) under the same wrap. The cd table
 * and elvss steps are that driver's, verbatim (GPL-2, as panel_s6e3fa9_init.inc);
 * raw is the board backlight profile's min..max (stock 1..425) mapped from the
 * slider by bl_level_to_raw, clamped to the table. Best effort: a send the
 * controller refuses (no DCS backlight profile in use) is said and panel-on
 * carries on -- the brightness thread's own 0x51 remains the fallback. */
static const uint16_t panel_cd_by_level[426] = {
	3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36,
	39, 42, 45, 48, 52, 55, 59, 62, 66, 70, 73, 77,
	80, 84, 88, 91, 95, 98, 102, 106, 109, 113, 116, 120,
	124, 127, 131, 134, 138, 142, 145, 149, 152, 156, 160, 163,
	167, 170, 174, 178, 181, 185, 188, 192, 196, 199, 203, 206,
	210, 214, 217, 221, 224, 228, 232, 235, 239, 242, 246, 250,
	253, 257, 260, 264, 268, 271, 275, 278, 282, 286, 289, 293,
	297, 300, 304, 307, 311, 315, 318, 322, 325, 329, 333, 336,
	340, 343, 347, 351, 354, 358, 361, 365, 369, 372, 376, 379,
	383, 387, 390, 394, 397, 401, 405, 408, 412, 415, 419, 423,
	426, 430, 433, 437, 441, 444, 448, 451, 455, 459, 464, 468,
	473, 477, 482, 486, 491, 495, 500, 504, 509, 513, 518, 522,
	527, 531, 535, 540, 544, 549, 553, 558, 562, 567, 571, 576,
	580, 585, 589, 594, 598, 603, 607, 612, 616, 620, 625, 629,
	634, 638, 643, 647, 652, 656, 661, 665, 670, 674, 679, 683,
	688, 692, 696, 701, 705, 710, 714, 719, 723, 728, 732, 737,
	741, 746, 750, 755, 759, 764, 768, 773, 777, 781, 786, 790,
	795, 799, 804, 808, 813, 817, 822, 826, 831, 835, 840, 844,
	849, 853, 858, 862, 866, 871, 875, 880, 884, 889, 893, 898,
	902, 907, 911, 916, 920, 925, 929, 934, 938, 942, 947, 951,
	956, 960, 965, 969, 974, 978, 983, 987, 992, 996, 1001, 1005,
	1010, 1014, 1019, 1023, 3, 5, 7, 9, 12, 14, 17, 19,
	21, 24, 26, 29, 31, 33, 36, 38, 40, 43, 45, 48,
	50, 52, 55, 57, 59, 62, 64, 67, 69, 71, 74, 76,
	78, 81, 83, 86, 88, 90, 93, 95, 97, 100, 102, 105,
	107, 109, 112, 114, 116, 119, 121, 124, 126, 128, 131, 133,
	135, 138, 140, 143, 145, 147, 150, 152, 154, 157, 159, 162,
	164, 166, 169, 171, 173, 176, 178, 181, 183, 185, 188, 190,
	192, 195, 197, 200, 202, 204, 207, 209, 211, 214, 216, 219,
	221, 223, 226, 228, 231, 233, 235, 238, 240, 242, 245, 247,
	250, 252, 254, 257, 259, 261, 264, 266, 269, 271, 273, 276,
	278, 280, 283, 285, 288, 290, 292, 295, 297, 299, 302, 304,
	307, 309, 311, 314, 316, 318, 321, 323, 326, 328, 330, 333,
	335, 337, 340, 342, 345, 347, 349, 352, 354, 356, 359, 361,
	364, 366, 368, 371, 373, 375, 378, 380, 383, 385, 387, 390,
	392, 394, 397, 399, 402, 404,
};

static uint8_t
panel_elvss(unsigned cd)
{
	if (cd <= 3) {
		return 0x1e;
	}
	if (cd <= 26) {
		return 0x1d;
	}
	if (cd <= 55) {
		return 0x1c;
	}
	if (cd <= 83) {
		return 0x1b;
	}
	if (cd <= 114) {
		return 0x1a;
	}
	if (cd <= 143) {
		return 0x19;
	}
	if (cd <= 171) {
		return 0x18;
	}
	if (cd <= 200) {
		return 0x17;
	}
	if (cd <= 228) {
		return 0x16;
	}
	if (cd <= 259) {
		return 0x15;
	}
	if (cd <= 288) {
		return 0x14;
	}
	if (cd <= 316) {
		return 0x13;
	}
	if (cd <= 345) {
		return 0x12;
	}
	if (cd <= 375) {
		return 0x11;
	}
	return 0x10;
}

static bool
panel_brightness_apply(const struct hakios_board *board)
{
	static const uint8_t unlock_cmd[] = { 0xf0, 0x5a, 0x5a };
	static const uint8_t lock_cmd[] = { 0xf0, 0xa5, 0xa5 };
	static const uint8_t vint_cmd[] = { 0xf4, 0xcc };
	uint32_t raw_min = board->backlight.raw_min, raw_max = board->backlight.raw_max;
	uint32_t raw, cd;
	uint8_t acl[2] = { 0x55, 0 };
	uint8_t p53[2] = { 0x53, 0 };
	uint8_t pb5[4] = { 0xb5, 0x14, 0x8d, 0 };
	uint8_t p51[3] = { 0x51, 0, 0 };
	const uint8_t *seq[10];
	unsigned lens[10], i;

	if (raw_max <= raw_min || raw_max > 425) {
		raw_min = 1;
		raw_max = 425;          /* the stock panel's numbers (board.dts backlight { }) */
	}
	raw = bl_level_to_raw(hakios_backlight_level(), raw_min, raw_max);
	if (raw > 425) {
		raw = 425;
	}
	cd = panel_cd_by_level[raw];
	acl[1] = raw <= 255 ? 0x02 : 0x01;
	p53[1] = raw <= 255 ? 0x28 : 0xe8;
	pb5[3] = raw <= 255 ? 0x10 : panel_elvss(cd);
	p51[1] = (uint8_t)((cd >> 8) & 3);
	p51[2] = (uint8_t)(cd & 0xff);
	seq[0] = unlock_cmd; lens[0] = sizeof(unlock_cmd);
	seq[1] = acl; lens[1] = sizeof(acl);
	seq[2] = lock_cmd; lens[2] = sizeof(lock_cmd);
	seq[3] = unlock_cmd; lens[3] = sizeof(unlock_cmd);
	seq[4] = p53; lens[4] = sizeof(p53);
	seq[5] = pb5; lens[5] = sizeof(pb5);
	seq[6] = p51; lens[6] = sizeof(p51);
	seq[7] = lock_cmd; lens[7] = sizeof(lock_cmd);
	seq[8] = vint_cmd; lens[8] = sizeof(vint_cmd);
	seq[9] = lock_cmd; lens[9] = sizeof(lock_cmd);
	for (i = 0; i < 10; i++) {
		if (!hakios_dsi_send(seq[i], lens[i], true)) {
			say("panel: brightness packet byte %02x not sent (raw %u cd %u): carrying on\n",
				seq[i][0], raw, cd);
			return false;
		}
	}
	say("panel: brightness raw %u cd %u (53 %02x, b5 %02x)\n", raw, cd, p53[1], pb5[3]);
	return true;
}

/* Read-only DSI host probe at panel-on (this tail only; no DSI config writes --
 * the firmware-left clocks/timing are what is being read). Register offsets are
 * mainline's dsi.xml.h layout shifted down 4 bytes for DSI-6G (DSI_6G_REG_SHIFT,
 * dsi_cfg.h:38; the layout backlight.c already reads HW_VERSION/CTRL/STATUS at
 * 0x000/0x004/0x008): CTRL 0x004 (ENABLE 1, VID_MODE_EN 2, CMD_MODE_EN 4,
 * LANE0..3 0x10..0x80, CLK_EN 0x100), STATUS0 0x008, VID_CFG0 0x010, ACTIVE_H
 * 0x024 / ACTIVE_V 0x028 (START [15:0], END [31:16]; mainline's timing setup
 * writes end = start-of-active + hdisplay), TOTAL 0x02c (H_TOTAL [15:0],
 * V_TOTAL [31:16]), LANE_STATUS 0x0a8 (stopstate bits 0..4), CLK_CTRL 0x11c,
 * CLK_STATUS 0x120, VERSION 0x1f4. The controller base is the profile's
 * (board->backlight.dsi: soc display dsi0 = 0xae94000, 0x400 bytes live.dts);
 * the panel's native mode is 1080x2400 (mainline s6e3fa9 mode hdisplay/vdisplay). */
static void
panel_dsi_probe(const struct hakios_board *board)
{
	vm_offset_t dsi, phy, pll;
	uint32_t hwver, ctrl, vidcfg, ah, av, tot, lanes = 0, i;
	unsigned aw, ahgt;

	if (board->backlight.dsi == 0) {
		say("dsi: no controller base in the profile: probe skipped\n");
		return;
	}
	dsi = ml_io_map(board->backlight.dsi, 0x400);
	if (dsi == 0) {
		say("dsi: controller at %#x could not be mapped: probe skipped\n", board->backlight.dsi);
		return;
	}
	hwver = rd(dsi + 0x000);
	ctrl = rd(dsi + 0x004);
	vidcfg = rd(dsi + 0x010);
	for (i = 0; i < 4; i++) {
		if (ctrl & (0x10u << i)) {
			lanes++;
		}
	}
	ah = rd(dsi + 0x024);
	av = rd(dsi + 0x028);
	tot = rd(dsi + 0x02c);
	aw = (ah >> 16) - (ah & 0xffff);
	ahgt = (av >> 16) - (av & 0xffff);
	say("dsi: ver %08x (%u.%u) stat-ver %08x ctrl %08x lanes %u vidcfg %08x\n",
		hwver, hwver >> 28, (hwver >> 16) & 0xfff, rd(dsi + 0x1f4), ctrl, lanes, vidcfg);
	say("dsi: active %ux%u total %ux%u (panel 1080x2400: %s)\n", aw, ahgt, tot & 0xffff, tot >> 16,
		(aw == 1080 && ahgt == 2400) ? "matches" : "MISMATCH");
	say("dsi: status0 %08x lane-status %08x clk-ctrl %08x clk-status %08x\n",
		rd(dsi + 0x008), rd(dsi + 0x0a8), rd(dsi + 0x11c), rd(dsi + 0x120));
	/* PHY/PLL readbacks: the phy block sits at dsi + 0x400 and the pll block
	 * at dsi + 0xa00 (soc.dtsi display{} lists dsi0-phy0/dsi0-pll0 beside dsi0;
	 * live.dts sizes: phy 0x7c0 at 0xae94400, pll_base 0x1e0 at 0xae94a00).
	 * These blocks carry NO 6G shift (own xml, dsi_phy_10nm). Sourced bits:
	 * CMN_PHY_STATUS (phy + 0xec) bit0 = refgen ready (polled in
	 * dsi_phy_10nm.c:888); CMN_PLL_CNTRL (phy + 0x38) bit0 = pll on
	 * (dsi_phy_hw_v3_0_is_pll_on, :775); PLL COMMON_STATUS_ONE (pll + 0x1a0)
	 * bit0 = pll lock (polled at :341). CMN_LANE_STATUS0/1 (phy + 0xf4/0xf8)
	 * are named in the xml but no bit meanings are given there, so they are
	 * read raw. No TE reg is read: mainline dsi.xml.h / dsi_host.c carry no
	 * DSI_TE_CTRL (searched; panel TE is DCS tear-on + MDP tearcheck). */
	phy = ml_io_map(board->backlight.dsi + 0x400, 0x7c0);
	pll = ml_io_map(board->backlight.dsi + 0xa00, 0x1e0);
	if (phy == 0 || pll == 0) {
		say("dsi: phy/pll blocks could not be mapped: phy probe skipped\n");
		return;
	}
	say("dsi: phy lock %u refgen %u pll-on %u phy-status %08x lane0 %08x lane1 %08x pll-status %08x\n",
		rd(pll + 0x1a0) & 1u, rd(phy + 0xec) & 1u, rd(phy + 0x38) & 1u,
		rd(phy + 0xec), rd(phy + 0xf4), rd(phy + 0xf8), rd(pll + 0x1a0));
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
	(void)panel_brightness_apply(board);   /* stock order: brightness packet at on (fail-soft, said there) */
	{
		static const uint8_t display_on[] = { 0x29, 0x00 };

		if (!hakios_dsi_send(display_on, sizeof(display_on), true)) {
			panel_rollback(board, completed);
			return "the panel's display-on command could not be sent";
		}
		say("panel: display-on sent\n");
	}
	say("panel: dcs %s %u/%u sent\n", "on", hakios_panel_tx_on_count, hakios_panel_tx_on_count);
	panel_dsi_probe(board);   /* read-only host probe token (no DSI writes) */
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
