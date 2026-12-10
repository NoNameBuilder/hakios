/*
 * The LCD bias block's driver (drivers/board/lcdb.c), run as it is against a model of the SoC's
 * PMIC arbiter (spmi_model.h) with the LCDB (id 0x5ec) as a peripheral behind it: the voltages
 * and their codes, the boost set first and following the higher rail, the enabling sequence
 * (the 4500 mV preset, 0x80 to ENABLE_CTL1, the outputs polled up, the stored voltages in
 * full), the references on the one module enable, the 20 ms off-to-on wait, a dropped and a
 * refused transfer said back, and no channel at all.
 *
 *   lcdb_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <unistd.h>

#include "fakekernel.h"
#include "spmi_model.h"

static struct spmi_peripheral chip = { .id = 0x5ec }, other = { .id = 0x2ee };

/* every write the driver makes, in order: the tests below read the sequence, not just the end */
static uint8_t written_reg[128], written_val[128];
static unsigned written_n;
static bool outputs_up = true;	/* (whether ENABLE_CTL1 coming on brings INT_RT_STATUS bit 0) */
static bool flip_owner;		/* (the denied scenario: become another system's between read and write) */

static void
chip_written(struct spmi_peripheral *p, uint8_t reg, uint8_t value)
{
	p->reg[reg] = value;
	if (written_n < 128) {
		written_reg[written_n] = reg;
		written_val[written_n] = value;
	}
	written_n++;
	if (reg == 0x46 && value == 0x80 && outputs_up) {
		p->reg[0x10] |= 1;
	}
}

static void
chip_looked(struct spmi_peripheral *p __unused, uint8_t reg)
{
	if (flip_owner && reg == 0x41) {
		flip_owner = false;
		spmi.owner[9] = spmi.ee + 1;
	}
}

uint32_t hakios_test_rd(vm_offset_t address) { return spmi_model_rd(address); }
void hakios_test_wr(vm_offset_t address, uint32_t value) { spmi_model_wr(address, value); }

vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size __unused) { return phys; }

void hakios_spmi_lock(void) { }
void hakios_spmi_unlock(void) { }

#pragma GCC diagnostic ignored "-Wformat"
#define KERNEL 1
#define HAKIOS_MMIO_TEST 1
#include "board/board.c"
#include "board/lcdb.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define SAME(a, b) ((a) != NULL && strcmp((a), (b)) == 0)

/* the arbiter where the board's SoC file has it, the LCDB on channels 5 (another system's) and
 * 9 (ours, the one the driver must prefer), somebody else on 10 */
static void
phone(void)
{
	const struct hakios_board *b;

	board = "phone-video";
	b = hakios_board();
	CHECK(b != NULL, "the test phone is in the generated table");
	if (b == NULL) {
		return;
	}
	spmi.core = b->spmi.core;
	spmi.cnfg = b->spmi.cnfg;
	spmi.channels = b->spmi.channels;
	spmi.ee = b->spmi.ee;
	spmi.observer = b->spmi.observer + 0x10000 * spmi.ee;
	chip.written = chip_written;
	chip.looked_at = chip_looked;
	spmi_channel(5, &chip, spmi.ee + 1);
	spmi_channel(9, &chip, spmi.ee);
	spmi_channel(10, &other, spmi.ee);
}

static int
write_at(uint8_t reg, unsigned from)
{
	for (unsigned i = from; i < written_n && i < 128; i++) {
		if (written_reg[i] == reg) {
			return (int)i;
		}
	}
	return -1;
}

static uint64_t
now_ns(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

/* ---- the scenarios ---------------------------------------------------------------------------------- */

static void
encoding(void)
{
	static const struct { uint32_t mv, sel; } cases[] = { { 4000, 0 }, { 4600, 6 }, { 4950, 10 }, { 6000, 31 } };

	phone();
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, cases[i].mv) == NULL, "asked %u mV", cases[i].mv);
		CHECK((spmi_get(&chip, 0x71) & 0x1f) == cases[i].sel, "%u mV is code %u, the register has %#x",
		    cases[i].mv, cases[i].sel, spmi_get(&chip, 0x71));
	}
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_NCP, 6000) == NULL && (spmi_get(&chip, 0x81) & 0x1f) == 31,
	    "the other rail, the other register");
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 3999) != NULL, "3999 mV refused");
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 6001) != NULL, "6001 mV refused");
	CHECK((spmi_get(&chip, 0x71) & 0x1f) == 31, "... and the registers are as they were");
	CHECK(hakios_lcdb_voltage((enum hakios_lcdb_rail)2, 5000) != NULL, "no such rail");
	CHECK(spmi.elsewhere == 0, "%u accesses where nothing of the arbiter is", spmi.elsewhere);
}

static void
bst_and_order(void)
{
	int bst;

	phone();
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4600) == NULL, "asked");
	CHECK((spmi_get(&chip, 0x41) & 0x3f) == 2, "4600 + 150 clamped to 4700: code %u", spmi_get(&chip, 0x41) & 0x3f);
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_NCP, 5500) == NULL, "asked");
	CHECK((spmi_get(&chip, 0x41) & 0x3f) == 38, "5500 + 150 = 5650: code %u, want 38", spmi_get(&chip, 0x41) & 0x3f);
	written_n = 0;
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 6000) == NULL, "asked");
	bst = write_at(0x41, 0);
	CHECK(bst == 0, "the boost is the first write of a voltage change (%d)", bst);
	CHECK(write_at(0x71, 0) > bst && write_at(0x81, 0) > bst, "both rails after it");
	CHECK((spmi_get(&chip, 0x41) & 0x3f) == 58, "6000 + 150 = 6150: code %u, want 58", spmi_get(&chip, 0x41) & 0x3f);
	CHECK(spmi.elsewhere == 0, "%u accesses where nothing of the arbiter is", spmi.elsewhere);
}

static void
enable_sequence(void)
{
	int enable, ldo;
	unsigned from;

	phone();
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 5500) == NULL, "asked");
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_NCP, 5400) == NULL, "asked");
	written_n = 0;
	CHECK(hakios_lcdb_on(HAKIOS_LCDB_LDO) == NULL, "on");
	CHECK(spmi_get(&chip, 0x46) == 0x80, "ENABLE_CTL1 has 0x80 (%#x)", spmi_get(&chip, 0x46));
	CHECK(spmi_get(&chip, 0x45) & 0x80, "MODULE_RDY set (%#x)", spmi_get(&chip, 0x45));
	enable = write_at(0x46, 0);
	CHECK(enable > 0 && written_val[enable] == 0x80, "the enable write is there (%d)", enable);
	ldo = write_at(0x71, 0);
	CHECK(ldo >= 0 && ldo < enable && (written_val[ldo] & 0x1f) == 5,
	    "the ldo came up at its 4500 preset (code %u) before the enable", ldo >= 0 ? written_val[ldo] & 0x1f : 99);
	from = (unsigned)enable + 1;
	ldo = write_at(0x71, from);
	CHECK(ldo > enable && (written_val[ldo] & 0x1f) == 21,
	    "then in full: 5500 mV is code 21, written %u", ldo >= 0 ? written_val[ldo] & 0x1f : 99);
	CHECK((spmi_get(&chip, 0x71) & 0x1f) == 21 && (spmi_get(&chip, 0x81) & 0x1f) == 19,
	    "both rails at their asked voltages (%u, %u)", spmi_get(&chip, 0x71) & 0x1f, spmi_get(&chip, 0x81) & 0x1f);
	CHECK(spmi_get(&chip, 0x10) & 1, "the outputs were seen up");
	CHECK(spmi.elsewhere == 0, "%u accesses where nothing of the arbiter is", spmi.elsewhere);
}

static void
outputs_never_up(void)
{
	phone();
	outputs_up = false;
	fake_delay_divisor = 10;
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 5000) == NULL, "asked");
	{ const char *problem = hakios_lcdb_on(HAKIOS_LCDB_LDO);
	CHECK(SAME(problem, "the LCDB outputs did not come up"), "said: %s", problem ? problem : "no problem"); }
	CHECK(spmi_get(&chip, 0x46) == 0x00, "the block was switched off again (%#x)", spmi_get(&chip, 0x46));
	CHECK(hakios_lcdb_off(HAKIOS_LCDB_LDO) == NULL, "nothing was taken, nothing to give back");
}

static void
refcount(void)
{
	unsigned enables;

	phone();
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4600) == NULL, "asked");
	CHECK(hakios_lcdb_on(HAKIOS_LCDB_LDO) == NULL, "on");
	CHECK(hakios_lcdb_on(HAKIOS_LCDB_NCP) == NULL, "on again, the other rail");
	CHECK(hakios_lcdb_off(HAKIOS_LCDB_LDO) == NULL, "one back");
	CHECK(spmi_get(&chip, 0x46) == 0x80, "still on while a reference remains");
	enables = written_n;
	CHECK(hakios_lcdb_off(HAKIOS_LCDB_NCP) == NULL, "the last back");
	CHECK(spmi_get(&chip, 0x46) == 0x00, "off at the last reference");
	CHECK(write_at(0x46, enables) > 0 && written_val[write_at(0x46, enables)] == 0x00, "0 written to ENABLE_CTL1");
	CHECK(hakios_lcdb_off(HAKIOS_LCDB_LDO) == NULL && spmi_get(&chip, 0x46) == 0x00, "an extra release is a no-op");
	CHECK(spmi.elsewhere == 0, "%u accesses where nothing of the arbiter is", spmi.elsewhere);
}

static void
off_on_delay(void)
{
	uint64_t start, taken;

	phone();
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 5000) == NULL, "asked");
	CHECK(hakios_lcdb_on(HAKIOS_LCDB_LDO) == NULL, "on");
	CHECK(hakios_lcdb_off(HAKIOS_LCDB_LDO) == NULL, "off");
	start = now_ns();
	CHECK(hakios_lcdb_on(HAKIOS_LCDB_LDO) == NULL, "on again at once");
	taken = now_ns() - start;
	CHECK(spmi_get(&chip, 0x46) == 0x80, "on again");
	CHECK(taken >= 15000000ULL, "the re-on waited out the 20 ms off-to-on delay: %llu ms",
	    (unsigned long long)(taken / 1000000));
}

static void
dropped(void)
{
	phone();
	spmi.drop_writes = 2;
	CHECK(hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4600) == NULL, "two dropped writes asked again and done");
	CHECK((spmi_get(&chip, 0x71) & 0x1f) == 6, "the voltage landed");
	spmi.drop_writes = 10;
	{ const char *problem = hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4700);
	CHECK(SAME(problem, SPMI_SAYS_DROPPED), "said when they do not stop"); }
	CHECK((spmi_get(&chip, 0x71) & 0x1f) == 6, "the register is as it was");
}

static void
denied(void)
{
	phone();
	flip_owner = true;
	{ const char *problem = hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4600);
	CHECK(SAME(problem, SPMI_SAYS_DENIED), "said: %s", problem ? problem : "no problem"); }
	CHECK(spmi.denied == 1, "the arbiter refused %u writes", spmi.denied);
	CHECK(spmi_get(&chip, 0x71) == 0, "nothing landed");
}

static void
no_channel(void)
{
	const struct hakios_board *b;

	board = "phone-video";
	b = hakios_board();
	CHECK(b != NULL, "the test phone is in the generated table");
	spmi.core = b->spmi.core;
	spmi.cnfg = b->spmi.cnfg;
	spmi.channels = b->spmi.channels;
	spmi.ee = b->spmi.ee;
	spmi.observer = b->spmi.observer + 0x10000 * spmi.ee;
	spmi_channel(10, &other, spmi.ee);
	{ const char *problem = hakios_lcdb_voltage(HAKIOS_LCDB_LDO, 4600);
	CHECK(SAME(problem, "no channel is the LCDB"), "said on a voltage: %s", problem ? problem : "no problem"); }
	{ const char *problem = hakios_lcdb_on(HAKIOS_LCDB_LDO);
	CHECK(SAME(problem, "no channel is the LCDB"), "said on an enable: %s", problem ? problem : "no problem"); }
	CHECK(spmi.writes == 0 && other.writes == 0, "nothing was written");
}

static void
channel_anothers(void)
{
	const struct hakios_board *b;

	board = "phone-video";
	b = hakios_board();
	CHECK(b != NULL, "the test phone is in the generated table");
	spmi.core = b->spmi.core;
	spmi.cnfg = b->spmi.cnfg;
	spmi.channels = b->spmi.channels;
	spmi.ee = b->spmi.ee;
	spmi.observer = b->spmi.observer + 0x10000 * spmi.ee;
	chip.written = chip_written;
	spmi_channel(5, &chip, spmi.ee + 1);
	{ const char *problem = hakios_lcdb_on(HAKIOS_LCDB_LDO);
	CHECK(SAME(problem, "the LCDB channel is another system's to write"), "said: %s", problem ? problem : "no problem"); }
	CHECK(spmi.writes == 0, "nothing was written");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "encoding", encoding }, { "bst_and_order", bst_and_order },
		{ "enable_sequence", enable_sequence }, { "outputs_never_up", outputs_never_up },
		{ "refcount", refcount }, { "off_on_delay", off_on_delay },
		{ "dropped", dropped }, { "denied", denied },
		{ "no_channel", no_channel }, { "channel_anothers", channel_anothers },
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
