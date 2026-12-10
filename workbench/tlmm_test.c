/*
 * The SoC's pins as the part drivers share them (drivers/board/tlmm.h), against a
 * model of the pin controller: what is written into a pin's configuration, that an output has its
 * level before it drives, that only the pin asked for is touched, and a tile's interrupt detector:
 * routed to the KPSS with raw status on, a low level the event, the status cleared before the
 * detector is enabled, and an acknowledgement that clears bit 0 of the status only.
 *
 *   tlmm_test SCENARIO
 */
#include "fakekernel.h"

#include "tlmm_model.h"

static uint32_t rd(vm_offset_t address) { return tlmm_model_rd(address); }
static void wr(vm_offset_t address, uint32_t value) { tlmm_model_wr(address, value); }

#define KERNEL 1
static vm_offset_t tlmm;
#define HAKIOS_TLMM tlmm
#include "board/tlmm.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void
pins_at(uint32_t base)
{
	tlmm_model_at(base);
	tlmm = base;
}

static unsigned
others_touched(unsigned pin)
{
	unsigned touched = 0;

	for (unsigned i = 0; i < PINS; i++) {
		touched += i != pin && (model.cfg[i] != 0 || model.io[i] != 0 || model.intr_cfg[i] != 0 ||
		    model.intr_status[i] != 0);
	}
	return touched;
}

/* a pin handed to one of the SoC's own functions: pull, function, drive strength, not an output */
static void
a_function(void)
{
	pins_at(0x0f100000);
	gpio_configure(52, 1, PULL_NONE, 6, false);
	CHECK(model.cfg[52] == (1u << 2 | 2u << 6), "function 1, 6 mA: %#x", model.cfg[52]);
	gpio_configure(81, 0, PULL_UP, 8, false);
	CHECK(model.cfg[81] == (3u | 3u << 6), "a GPIO pulled up, 8 mA: %#x", model.cfg[81]);
	gpio_configure(7, 3, PULL_DOWN, 2, false);
	CHECK(model.cfg[7] == (1u | 3u << 2), "function 3 pulled down, 2 mA: %#x", model.cfg[7]);
	gpio_configure(255, 0, PULL_KEEPER, 16, false);
	CHECK(model.cfg[255] == (2u | 7u << 6), "the last pin, a keeper, 16 mA: %#x", model.cfg[255]);
	CHECK(model.writes == 4 && model.elsewhere == 0, "four writes, each to its pin (%u, %u elsewhere)", model.writes, model.elsewhere);
}

/* an output: its level is set before it drives, and stays what was asked */
static void
an_output(void)
{
	pins_at(0x0f100000);
	gpio_output(105, false, PULL_UP, 8);
	CHECK(model.cfg[105] == (3u | 3u << 6 | 1u << 9) && (model.io[105] & 2) == 0, "low, an output: %#x, %#x", model.cfg[105], model.io[105]);
	CHECK(model.drove_wrong == 0, "the level was there before the pin drove");
	gpio_set(105, true);
	CHECK((model.io[105] & 2) != 0, "then high");
	gpio_output(107, true, PULL_NONE, 2);
	CHECK((model.io[107] & 2) != 0 && (model.cfg[107] & 1u << 9), "another, high from the start");
	CHECK(others_touched(105) == 1 && model.elsewhere == 0, "only those two pins");
}

/* an input: what is outside, whatever was last written to its level */
static void
an_input(void)
{
	pins_at(0x0f100000);
	gpio_configure(81, 0, PULL_UP, 8, false);
	model.input[81] = true;
	CHECK(gpio_get(81), "high outside");
	model.input[81] = false;
	CHECK(!gpio_get(81), "low outside");
	gpio_set(81, true);
	CHECK(!gpio_get(81), "the level written is not what is read");
	CHECK(others_touched(81) == 0 && model.elsewhere == 0, "only that pin");
}

/* routed to the KPSS: the target bits alone are replaced, raw status on, the rest as found */
static void
an_intr_route(void)
{
	const unsigned tile = 42;

	pins_at(0x0f100000);
	model.intr_cfg[tile] = 0xdeadbeefu;
	tlmm_intr_route(tile);
	CHECK(model.intr_cfg[tile] == 0xdeadbe7fu, "target 3<<5 and raw on, the rest kept: %#x", model.intr_cfg[tile]);
	CHECK(model.writes == 1 && model.elsewhere == 0, "one write, to its tile (%u, %u elsewhere)", model.writes, model.elsewhere);
	CHECK(others_touched(tile) == 0, "only that tile");
}

/* a low level: polarity and detection cleared, enable and all else as found */
static void
an_intr_level_low(void)
{
	const unsigned tile = 42;

	pins_at(0x0f100000);
	model.intr_cfg[tile] = 0x800001ffu;
	tlmm_intr_level_low(tile);
	CHECK(model.intr_cfg[tile] == 0x800001f1u, "bits 3:2 and 1 cleared only: %#x", model.intr_cfg[tile]);
	CHECK(model.writes == 1 && model.elsewhere == 0, "one write (%u, %u elsewhere)", model.writes, model.elsewhere);
	CHECK(others_touched(tile) == 0, "only that tile");
}

static unsigned intr_tile, seq_len;
static uint32_t seq_cfg[8], seq_status[8];

/* the model keeps no write log (workbench/tlmm_model.h): after_write notes the tile after each write */
static void
note_intr_write(void)
{
	if (seq_len < 8) {
		seq_cfg[seq_len] = model.intr_cfg[intr_tile];
		seq_status[seq_len] = model.intr_status[intr_tile];
		seq_len++;
	}
}

/* enabling: the latched status is cleared (bit 0) before the enable bit is set; disabling clears enable only */
static void
an_intr_enable_order(void)
{
	intr_tile = 42;
	pins_at(0x0f100000);
	model.intr_cfg[intr_tile] = 0x10;
	model.intr_status[intr_tile] = 0x5;
	model.after_write = note_intr_write;
	tlmm_intr_enable(intr_tile, true);
	model.after_write = NULL;
	CHECK(seq_len == 2 && model.writes == 2, "status then configuration (%u noted, %u writes)", seq_len, model.writes);
	CHECK(seq_len > 0 && seq_status[0] == 0x4 && seq_cfg[0] == 0x10, "the status was cleared while still disabled: %#x, %#x",
	    seq_len > 0 ? seq_status[0] : 0, seq_len > 0 ? seq_cfg[0] : 0);
	CHECK(seq_len > 1 && seq_status[1] == 0x4 && seq_cfg[1] == 0x11, "then enabled, status kept cleared: %#x, %#x",
	    seq_len > 1 ? seq_status[1] : 0, seq_len > 1 ? seq_cfg[1] : 0);
	tlmm_intr_enable(intr_tile, false);
	CHECK(model.intr_cfg[intr_tile] == 0x10 && model.intr_status[intr_tile] == 0x4 && model.writes == 3 && model.elsewhere == 0,
	    "disabling clears enable only: %#x, %#x (%u writes, %u elsewhere)", model.intr_cfg[intr_tile],
	    model.intr_status[intr_tile], model.writes, model.elsewhere);
	CHECK(others_touched(intr_tile) == 0, "only that tile");
}

/* an acknowledgement clears bit 0 of the status only; a register that is not one of the four is still refused */
static void
an_intr_ack(void)
{
	const unsigned tile = 42;

	pins_at(0x0f100000);
	model.intr_cfg[tile] = 0x11;
	model.intr_status[tile] = 0xf1;
	CHECK(tlmm_intr_status(tile) == 0xf1, "the status as latched: %#x", tlmm_intr_status(tile));
	tlmm_intr_ack(tile);
	CHECK(model.intr_status[tile] == 0xf0 && model.intr_cfg[tile] == 0x11, "bit 0 cleared only: %#x, %#x",
	    model.intr_status[tile], model.intr_cfg[tile]);
	wr(tlmm + 0x1000UL * tile + 0x10, 0x1234);
	CHECK(model.elsewhere == 1 && model.writes == 1 && model.intr_status[tile] == 0xf0, "a fifth register refused (%u elsewhere, %u writes)",
	    model.elsewhere, model.writes);
	CHECK(others_touched(tile) == 0, "only that tile");
}

/* a chip whose pins are elsewhere */
static void
another_soc(void)
{
	pins_at(0x01000000);
	gpio_output(3, true, PULL_NONE, 2);
	CHECK((model.io[3] & 2) && (model.cfg[3] & 1u << 9) && model.elsewhere == 0, "pin 3 of the pins at 0x01000000");
	CHECK(GPIO_CFG(3) == 0x01003000 && GPIO_IO(3) == 0x01003004, "its two registers: %#lx, %#lx", (unsigned long)GPIO_CFG(3),
	    (unsigned long)GPIO_IO(3));
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "a_function", a_function }, { "an_output", an_output }, { "an_input", an_input }, { "another_soc", another_soc },
		{ "an_intr_route", an_intr_route }, { "an_intr_level_low", an_intr_level_low },
		{ "an_intr_enable_order", an_intr_enable_order }, { "an_intr_ack", an_intr_ack },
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
