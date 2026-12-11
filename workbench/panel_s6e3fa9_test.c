/*
 * The S6E3FA9 panel driver (drivers/board/panel_s6e3fa9.c), run as it is against recording
 * fakes for its externs: the RPMh regulators, the LCDB, the DSI send and clocks-off, the
 * SoC's pins (through board/tlmm.h's real registers, recorded by hakios_test_wr below) and
 * sleep (board/time.h stubbed here, as touch_sec_ts_test.c stubs board/spmi.h). The DCS
 * tables the driver declares extern are defined here with synthetic packets only -- no
 * panel DCS bytes: the real tables live outside the tree pending the license decision.
 *
 * What is tested: the on order and the off order verbatim; a refusal before any write
 * (each supply's millivolts 0, the model, a pin, no board) calls nothing, clocks included;
 * a failure at each on-step rolls back in reverse with the clocks off exactly once (and
 * never on a successful on); off idempotent; on-off-on identical; a failed off command
 * still powers down; and quiesce withdraws the supplies with `leaving' set and no send,
 * sleep or clocks-off.
 *
 *   panel_s6e3fa9_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <unistd.h>

#include "fakekernel.h"

#include "board/regulator.h"
#include "board/lcdb.h"
#include "board/backlight_core.h"
#include "board/panel_s6e3fa9.h"

/* ---- recording --------------------------------------------------------------------------------- */

static char entries[512][80];
static unsigned n_entries;

static void
log_entry(const char *s)
{
	if (n_entries < 512) {
		snprintf(entries[n_entries], sizeof(entries[n_entries]), "%s", s);
		n_entries++;
	}
}

static void
log_reset(void)
{
	n_entries = 0;
}

static void
joined(char *out, size_t cap)
{
	size_t used = 0;

	out[0] = '\0';
	for (unsigned i = 0; i < n_entries; i++) {
		int w = snprintf(out + used, cap - used, "%s%s", i ? "|" : "", entries[i]);

		if (w < 0 || (size_t)w >= cap - used) {
			break;
		}
		used += (size_t)w;
	}
}

/* ---- fault injection --------------------------------------------------------------------------- */

static const char *fail_reg_name;		/* regulator_on fails for this name */
static int fail_lcdb_voltage_rail = -1;	/* 0 LDO, 1 NCP */
static int fail_lcdb_on_rail = -1;
static unsigned char fail_dsi_cmd;		/* 0 = never; matches pkt[0] */
static bool fail_clocks_off;
static unsigned clocks_off_count;
static bool reg_leaving_seen;			/* `leaving' as the last regulator call saw it */

static void
fail_reset(void)
{
	fail_reg_name = NULL;
	fail_lcdb_voltage_rail = -1;
	fail_lcdb_on_rail = -1;
	fail_dsi_cmd = 0;
	fail_clocks_off = false;
	clocks_off_count = 0;
	reg_leaving_seen = false;
}

/* ---- the fakes (tree semantics mimicked) ------------------------------------------------------- */

bool
hakios_regulator_on(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving)
{
	char buf[80];

	reg_leaving_seen = leaving;
	snprintf(buf, sizeof(buf), "reg_on:%s:%u", name, millivolts);
	log_entry(buf);
	*asked = 0x1234;	/* set before the send, as board/regulator.c does */
	if (fail_reg_name != NULL && strcmp(name, fail_reg_name) == 0) {
		return false;
	}
	return true;
}

void
hakios_regulator_off(const char *name, uint32_t *asked, bool leaving)
{
	char buf[80];

	reg_leaving_seen = leaving;
	if (*asked == 0) {
		return;		/* asks nothing, as board/regulator.c does */
	}
	snprintf(buf, sizeof(buf), "reg_off:%s", name);
	log_entry(buf);
	*asked = 0;
}

const char *
hakios_lcdb_voltage(enum hakios_lcdb_rail r, uint32_t millivolts)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "lcdb_voltage:%s:%u", r == HAKIOS_LCDB_LDO ? "LDO" : "NCP", millivolts);
	log_entry(buf);
	if ((int)r == fail_lcdb_voltage_rail) {
		return "an injected voltage failure";
	}
	return NULL;
}

const char *
hakios_lcdb_on(enum hakios_lcdb_rail r)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "lcdb_on:%s", r == HAKIOS_LCDB_LDO ? "LDO" : "NCP");
	log_entry(buf);
	if ((int)r == fail_lcdb_on_rail) {
		return "an injected on failure";	/* no reference taken (board/lcdb.c) */
	}
	return NULL;
}

const char *
hakios_lcdb_off(enum hakios_lcdb_rail r)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "lcdb_off:%s", r == HAKIOS_LCDB_LDO ? "LDO" : "NCP");
	log_entry(buf);
	return NULL;
}

/* no scenario adopts (lab/ibb are said, or exactly one is zeroed): the fake only
 * satisfies the link, logs nothing and adopts nothing (board/lcdb.h) */
const char *
hakios_lcdb_left_on(uint32_t mv[2] __unused)
{
	return "the LCDB was not left on";
}

bool
hakios_dsi_send(const uint8_t *pkt, unsigned len, bool high_speed)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "dsi_send:%s:%u:%02X", high_speed ? "HS" : "LP", len, pkt[0]);
	log_entry(buf);
	if (pkt[0] == fail_dsi_cmd) {
		return false;
	}
	return true;
}

bool
hakios_dsi_clocks_off(void)
{
	log_entry("clocks_off");
	clocks_off_count++;
	return !fail_clocks_off;
}

/* ---- sleep, in place of board/time.h ----------------------------------------------------------- */

#define HAKIOS_TIME_H
static inline void
sleep_ms(uint32_t ms)
{
	char buf[80];

	snprintf(buf, sizeof(buf), "sleep_ms:%u", ms);
	log_entry(buf);
}

/* ---- the pins, through board/tlmm.h's registers ------------------------------------------------- */

#define TEST_TLMM_BASE	0x0f100000UL

uint32_t
hakios_test_rd(vm_offset_t address __unused)
{
	return 0;	/* the driver reads no pin here (TE is configured, never read) */
}

void
hakios_test_wr(vm_offset_t address, uint32_t value)
{
	char buf[80];
	vm_offset_t off = address - TEST_TLMM_BASE;
	unsigned pin = (unsigned)(off / 0x1000), reg = (unsigned)(off % 0x1000);

	if (reg == 0) {
		snprintf(buf, sizeof(buf), "gpio_cfg:%u:%u:%u:%u:%u", pin, value & 3,
		    (value >> 2) & 15, (((value >> 6) & 7) + 1) * 2, (value >> 9) & 1);
	} else if (reg == 4) {
		snprintf(buf, sizeof(buf), "gpio_io:%u:%u", pin, (value >> 1) & 1);
	} else {
		snprintf(buf, sizeof(buf), "gpio_bad:%u:%u", pin, reg);
	}
	log_entry(buf);
}

vm_offset_t
ml_io_map(vm_offset_t phys, vm_size_t size __unused)
{
	return phys;
}

/* synthetic packets only: no panel DCS bytes (this file's head) */
static const uint8_t fake_on0[] = { 0xA1, 0x00 };
static const uint8_t fake_on1[] = { 0xA2, 0x01, 0x02 };
static const uint8_t fake_off0[] = { 0xB1, 0x00 };
static const uint8_t fake_off1[] = { 0xB2, 0x00 };
const struct hakios_panel_tx hakios_panel_tx_on_cmds[] = {
	{ fake_on0, 2, 0, true },
	{ fake_on1, 3, 5, true },
};
const struct hakios_panel_tx hakios_panel_tx_off_cmds[] = {
	{ fake_off0, 2, 20, false },
	{ fake_off1, 2, 120, false },
};
const unsigned hakios_panel_tx_on_count = 2;
const unsigned hakios_panel_tx_off_count = 2;

/* ---- the driver as it is ------------------------------------------------------------------------ */

#pragma GCC diagnostic ignored "-Wformat"
#define KERNEL 1
#define HAKIOS_MMIO_TEST 1
#include "board/panel_s6e3fa9.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void
check_seq(const char *expected)
{
	char actual[8192];

	joined(actual, sizeof(actual));
	CHECK(strcmp(actual, expected) == 0, "sequence\n  expected: %s\n  actual:   %s", expected, actual);
}

/* ---- a phone ----------------------------------------------------------------------------------- */

static struct hakios_board test_board;

static void
phone(void)
{
	memset(&test_board, 0, sizeof(test_board));
	test_board.pins.tlmm = TEST_TLMM_BASE;
	test_board.panel.model = "S6E3FA9_AMB667UM06";
	strcpy(test_board.panel.supply[0], "ldoa13");
	strcpy(test_board.panel.supply[1], "");
	strcpy(test_board.panel.supply[2], "");
	strcpy(test_board.panel.supply[3], "ldoa18");
	test_board.panel.supply_mv[0] = 1800;
	test_board.panel.supply_mv[1] = 5000;
	test_board.panel.supply_mv[2] = 5000;
	test_board.panel.supply_mv[3] = 3300;
	test_board.panel.vddi_gpio = 69;
	test_board.panel.vddr_gpio = 64;
	test_board.panel.reset = 11;
	test_board.panel.te = 10;
}

#define GPIO_VDDI_ON	"gpio_io:69:1|gpio_cfg:69:0:0:8:1"
#define GPIO_VDDR_ON	"gpio_io:64:1|gpio_cfg:64:0:0:8:1"
#define GPIO_TE_IN	"gpio_cfg:10:0:0:8:0"
#define RESET_PULSE	"gpio_io:11:0|gpio_cfg:11:0:0:8:1|sleep_ms:10|gpio_io:11:1|sleep_ms:10"
#define SUPPLIES_ON	"reg_on:ldoa13:1800|lcdb_voltage:LDO:5000|lcdb_on:LDO|" \
			"lcdb_voltage:NCP:5000|lcdb_on:NCP|reg_on:ldoa18:3300"
#define ON_SEQ	SUPPLIES_ON "|" GPIO_VDDI_ON "|" GPIO_VDDR_ON "|" GPIO_TE_IN "|" RESET_PULSE \
		"|dsi_send:HS:2:A1|dsi_send:HS:3:A2|sleep_ms:5"
#define SUPPLIES_OFF_REV	"gpio_io:64:0|gpio_io:69:0|reg_off:ldoa18|" \
			"lcdb_off:NCP|lcdb_off:LDO|reg_off:ldoa13"
#define OFF_SEQ	"dsi_send:LP:2:B1|sleep_ms:20|dsi_send:LP:2:B2|sleep_ms:120|sleep_ms:1|" \
		"gpio_io:11:0|" SUPPLIES_OFF_REV "|clocks_off"
#define ROLLBACK_TAIL	"gpio_io:11:0|clocks_off"

/* off after a rollback (or cold): idempotent, no calls at all */
static void
check_off_idempotent(void)
{
	log_reset();
	CHECK(hakios_panel_s6e3fa9_off(&test_board) == NULL, "off is idempotent");
	check_seq("");
}

/* ---- the scenarios ----------------------------------------------------------------------------- */

static void
happy(void)
{
	const char *err;

	phone();
	fail_reset();
	check_off_idempotent();			/* cold off: nothing touched */

	log_reset();
	err = hakios_panel_s6e3fa9_on(&test_board);
	CHECK(err == NULL, "on: %s", err ? err : "");
	check_seq(ON_SEQ);
	CHECK(clocks_off_count == 0, "the clocks are never turned off on the way on (%u)", clocks_off_count);

	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "a second on is refused");
	check_seq("");

	log_reset();
	err = hakios_panel_s6e3fa9_off(&test_board);
	CHECK(err == NULL, "off: %s", err ? err : "");
	check_seq(OFF_SEQ);
	CHECK(clocks_off_count == 1, "the clocks off exactly once on off (%u)", clocks_off_count);
	CHECK(!reg_leaving_seen, "an ordinary off is not leaving");

	check_off_idempotent();
}

static void
refusals(void)
{
	for (unsigned i = 0; i < 4; i++) {
		phone();
		test_board.panel.supply_mv[i] = 0;
		log_reset();
		CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "mv 0 on supply %u refused", i);
		check_seq("");			/* call-free, clocks included */
	}
	phone();
	test_board.panel.model = "OTHER";
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "another model refused");
	check_seq("");

	phone();
	test_board.panel.supply_mv[1] = 3900;	/* too low for the LCDB */
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "lab below 4000 refused");
	check_seq("");

	phone();
	test_board.panel.supply_mv[2] = 6100;	/* too high for the LCDB */
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "ibb above 6000 refused");
	check_seq("");

	phone();
	test_board.panel.reset = -1;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "no reset pin refused");
	check_seq("");

	phone();
	test_board.pins.tlmm = 0;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "no pins in the SoC file refused");
	check_seq("");

	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(NULL) != NULL, "no board refused");
	check_seq("");
	CHECK(clocks_off_count == 0, "a refusal never touches the clocks");
}

static void
fail_vddio(void)
{
	phone();
	fail_reset();
	fail_reg_name = "ldoa13";	/* *asked set before the send: withdrawn first */
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "vddio's failure said");
	check_seq("reg_on:ldoa13:1800|reg_off:ldoa13|" ROLLBACK_TAIL);
	CHECK(clocks_off_count == 1, "the clocks off once in rollback");
	check_off_idempotent();
}

static void
fail_lab_voltage(void)
{
	phone();
	fail_reset();
	fail_lcdb_voltage_rail = 0;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "lab's voltage failure said");
	check_seq("reg_on:ldoa13:1800|lcdb_voltage:LDO:5000|reg_off:ldoa13|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
fail_lab_on(void)
{
	phone();
	fail_reset();
	fail_lcdb_on_rail = 0;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "lab's on failure said");
	check_seq("reg_on:ldoa13:1800|lcdb_voltage:LDO:5000|lcdb_on:LDO|reg_off:ldoa13|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
fail_ibb_voltage(void)
{
	phone();
	fail_reset();
	fail_lcdb_voltage_rail = 1;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "ibb's voltage failure said");
	check_seq("reg_on:ldoa13:1800|lcdb_voltage:LDO:5000|lcdb_on:LDO|"
	    "lcdb_voltage:NCP:5000|lcdb_off:LDO|reg_off:ldoa13|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
fail_ibb_on(void)
{
	phone();
	fail_reset();
	fail_lcdb_on_rail = 1;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "ibb's on failure said");
	check_seq("reg_on:ldoa13:1800|lcdb_voltage:LDO:5000|lcdb_on:LDO|"
	    "lcdb_voltage:NCP:5000|lcdb_on:NCP|lcdb_off:LDO|reg_off:ldoa13|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
fail_vdda(void)
{
	phone();
	fail_reset();
	fail_reg_name = "ldoa18";	/* *asked set before the send: withdrawn first */
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "vdda's failure said");
	check_seq(SUPPLIES_ON "|reg_off:ldoa18|lcdb_off:NCP|lcdb_off:LDO|reg_off:ldoa13|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
fail_txon0(void)
{
	phone();
	fail_reset();
	fail_dsi_cmd = 0xA1;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "the first on command's failure said");
	check_seq(SUPPLIES_ON "|" GPIO_VDDI_ON "|" GPIO_VDDR_ON "|" GPIO_TE_IN "|" RESET_PULSE
	    "|dsi_send:HS:2:A1|" SUPPLIES_OFF_REV "|" ROLLBACK_TAIL);
	CHECK(clocks_off_count == 1, "the clocks off once in rollback");
	check_off_idempotent();
}

static void
fail_txon1(void)
{
	phone();
	fail_reset();
	fail_dsi_cmd = 0xA2;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) != NULL, "the second on command's failure said");
	check_seq(SUPPLIES_ON "|" GPIO_VDDI_ON "|" GPIO_VDDR_ON "|" GPIO_TE_IN "|" RESET_PULSE
	    "|dsi_send:HS:2:A1|dsi_send:HS:3:A2|" SUPPLIES_OFF_REV "|" ROLLBACK_TAIL);
	check_off_idempotent();
}

static void
cycle(void)
{
	char on1[8192], off1[8192], on2[8192], off2[8192];

	phone();
	fail_reset();
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) == NULL, "on");
	joined(on1, sizeof(on1));
	log_reset();
	CHECK(hakios_panel_s6e3fa9_off(&test_board) == NULL, "off");
	joined(off1, sizeof(off1));
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) == NULL, "on again");
	joined(on2, sizeof(on2));
	log_reset();
	CHECK(hakios_panel_s6e3fa9_off(&test_board) == NULL, "off again");
	joined(off2, sizeof(off2));
	CHECK(strcmp(on1, on2) == 0, "the second on is the first, call for call");
	CHECK(strcmp(off1, off2) == 0, "the second off is the first, call for call");
	CHECK(clocks_off_count == 2, "the clocks off once per off (%u)", clocks_off_count);
}

static void
txoff_fail(void)
{
	phone();
	fail_reset();
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) == NULL, "on");
	fail_dsi_cmd = 0xB1;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_off(&test_board) != NULL, "the failed off command said");
	check_seq("dsi_send:LP:2:B1|sleep_ms:1|gpio_io:11:0|" SUPPLIES_OFF_REV "|clocks_off");
	CHECK(clocks_off_count == 1, "the clocks still off exactly once");
	check_off_idempotent();
}

static void
clocks_off_fail(void)
{
	phone();
	fail_reset();
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) == NULL, "on");
	fail_clocks_off = true;
	log_reset();
	CHECK(hakios_panel_s6e3fa9_off(&test_board) != NULL, "the clocks' failure said");
	check_seq(OFF_SEQ);
	check_off_idempotent();
}

static void
quiesce(void)
{
	phone();
	fail_reset();
	log_reset();
	CHECK(hakios_panel_s6e3fa9_on(&test_board) == NULL, "on");
	log_reset();
	hakios_panel_s6e3fa9_quiesce();
	check_seq("gpio_io:11:0|" SUPPLIES_OFF_REV);	/* no send, no sleep, no clocks-off */
	CHECK(reg_leaving_seen, "the supplies were withdrawn leaving");
	CHECK(clocks_off_count == 0, "the clocks are not touched at the run's end");
	check_off_idempotent();
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "happy", happy }, { "refusals", refusals },
		{ "fail_vddio", fail_vddio }, { "fail_lab_voltage", fail_lab_voltage },
		{ "fail_lab_on", fail_lab_on }, { "fail_ibb_voltage", fail_ibb_voltage },
		{ "fail_ibb_on", fail_ibb_on }, { "fail_vdda", fail_vdda },
		{ "fail_txon0", fail_txon0 }, { "fail_txon1", fail_txon1 },
		{ "cycle", cycle }, { "txoff_fail", txoff_fail },
		{ "clocks_off_fail", clocks_off_fail }, { "quiesce", quiesce },
	};

	if (argc < 2) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			printf("%s\n", scenarios[i].name);
		}
		return 0;
	}
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(argv[1], scenarios[i].name) == 0) {
			scenarios[i].run();
			fprintf(stderr, "%-20s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
