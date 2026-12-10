/*
 * GPIO 9's direct connection through the PDC (drivers/board/pdc.h), against a model of the block:
 * pin 57's configuration word is a falling edge (2), the rest of the word as found; the enable
 * bank word's bit 25 alone is set and cleared; configuring, enabling and disabling come in that
 * order, disabling touching the enable bit only; a register that is not an enable bank or a
 * pin's configuration is refused. The constants the helpers are built from -- the block's address,
 * GPIO 9 / SPI 537 / INTID 569 / pin 57, and SCM's SPI word at 0x17c00130 bit 25 -- are checked
 * against Linux (pinctrl-sdmmagpie.c, pdc-sdmmagpie.c, pdc.c, pinctrl-msm.c, scm_qcpe.c).
 *
 *   pdc_test SCENARIO
 */
#include "fakekernel.h"

#include "pdc_model.h"

static uint32_t rd(vm_offset_t address) { return pdc_model_rd(address); }
static void wr(vm_offset_t address, uint32_t value) { pdc_model_wr(address, value); }

#define KERNEL 1
static vm_offset_t pdc_block;
#define HAKIOS_PDC pdc_block
#define PDC_BASE                0xb220000UL     /* sdmmagpie.dtsi: interrupt-controller@b220000 */
#define PDC_SPI_CFG_BASE        0x17c000f0UL    /* sdmmagpie-pinctrl.dtsi: the pinctrl node's second register */
#include "board/pdc.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void
block_at(uint32_t base)
{
	pdc_model_at(base);
	pdc_block = base;
}

/* GPIO 9: pin 57's word at 0x110 + 57*4, falling edge (2) in bits 2:0, everything else kept */
static void
a_dirconn_config(void)
{
	block_at(0xb220000);
	model.cfg[PDC_DIRCONN_PIN] = 0xdeadbeefu;
	pdc_dirconn_config();
	CHECK(model.cfg[PDC_DIRCONN_PIN] == 0xdeadbeeaU, "falling edge, the rest kept: %#x", model.cfg[PDC_DIRCONN_PIN]);
	CHECK(PDC_IRQ_CFG(PDC_DIRCONN_PIN) == 0xb2201f4UL, "pin 57's word: %#lx", (unsigned long)PDC_IRQ_CFG(PDC_DIRCONN_PIN));
	CHECK(model.writes == 1 && model.elsewhere == 0, "one write, in the block (%u, %u elsewhere)", model.writes, model.elsewhere);
	for (unsigned i = 0; i < PDC_MODEL_PINS; i++) {
		CHECK(i == PDC_DIRCONN_PIN || model.cfg[i] == 0, "only pin 57 (%u: %#x)", i, model.cfg[i]);
	}
	for (unsigned i = 0; i < PDC_MODEL_BANKS; i++) {
		CHECK(model.enable[i] == 0, "no enable bank touched (%u: %#x)", i, model.enable[i]);
	}

	/* the same helpers over a block mapped elsewhere */
	block_at(0x01000000);
	pdc_dirconn_config();
	CHECK(model.cfg[PDC_DIRCONN_PIN] == PDC_CFG_FALLING_EDGE && model.elsewhere == 0, "pin 57 of the block at 0x01000000");
	CHECK(PDC_IRQ_CFG(PDC_DIRCONN_PIN) == 0x010001f4UL, "its word there: %#lx", (unsigned long)PDC_IRQ_CFG(PDC_DIRCONN_PIN));
}

/* enabling and disabling: bank 1's bit 25 (pin 57) set or cleared, nothing else in any word */
static void
an_enable_and_disable(void)
{
	block_at(0xb220000);
	model.enable[1] = 0x80000000u;
	pdc_dirconn_enable();
	CHECK(model.enable[1] == 0x82000000u, "bit 25 set only: %#x", model.enable[1]);
	CHECK(PDC_IRQ_ENABLE(PDC_DIRCONN_PIN / 32) == 0xb220014UL, "bank 1's word: %#lx",
	    (unsigned long)PDC_IRQ_ENABLE(PDC_DIRCONN_PIN / 32));
	CHECK(PDC_IRQ_ENABLE_BIT(PDC_DIRCONN_PIN) == (1u << 25), "pin 57's bit: %#x", PDC_IRQ_ENABLE_BIT(PDC_DIRCONN_PIN));
	CHECK(model.writes == 1 && model.elsewhere == 0, "one write, in the block (%u, %u elsewhere)", model.writes, model.elsewhere);
	for (unsigned i = 0; i < PDC_MODEL_BANKS; i++) {
		CHECK(i == 1 || model.enable[i] == 0, "only bank 1 (%u: %#x)", i, model.enable[i]);
	}
	pdc_dirconn_disable();
	CHECK(model.enable[1] == 0x80000000u && model.writes == 2 && model.elsewhere == 0,
	    "disabling clears bit 25 only: %#x (%u writes, %u elsewhere)", model.enable[1], model.writes, model.elsewhere);
}

static unsigned seq_len;
static uint32_t seq_cfg[8], seq_enable[8];

/* the model keeps no write log: after_write notes pin 57 and bank 1 after each write */
static void
note_write(void)
{
	if (seq_len < 8) {
		seq_cfg[seq_len] = model.cfg[PDC_DIRCONN_PIN];
		seq_enable[seq_len] = model.enable[1];
		seq_len++;
	}
}

/* configure, then enable, then disable: disabling is last and touches the enable bit only */
static void
config_enable_disable_order(void)
{
	block_at(0xb220000);
	seq_len = 0;
	model.cfg[PDC_DIRCONN_PIN] = 0xfffffff8u;
	model.enable[1] = 0x80000000u;
	model.after_write = note_write;
	pdc_dirconn_config();
	pdc_dirconn_enable();
	pdc_dirconn_disable();
	model.after_write = NULL;
	CHECK(seq_len == 3 && model.writes == 3, "three writes (%u noted, %u writes)", seq_len, model.writes);
	CHECK(seq_len > 0 && seq_cfg[0] == 0xfffffffAu && seq_enable[0] == 0x80000000u,
	    "configured, still disabled: %#x, %#x", seq_len > 0 ? seq_cfg[0] : 0, seq_len > 0 ? seq_enable[0] : 0);
	CHECK(seq_len > 1 && seq_cfg[1] == 0xfffffffAu && seq_enable[1] == 0x82000000u,
	    "then enabled, configuration kept: %#x, %#x", seq_len > 1 ? seq_cfg[1] : 0, seq_len > 1 ? seq_enable[1] : 0);
	CHECK(seq_len > 2 && seq_cfg[2] == 0xfffffffAu && seq_enable[2] == 0x80000000u,
	    "then disabled, configuration kept: %#x, %#x", seq_len > 2 ? seq_cfg[2] : 0, seq_len > 2 ? seq_enable[2] : 0);
	CHECK(model.elsewhere == 0, "nothing elsewhere (%u)", model.elsewhere);
}

/* a register that is not one of the block's is still refused */
static void
unknown_registers_refused(void)
{
	block_at(0xb220000);
	model.cfg[PDC_DIRCONN_PIN] = 0x1234;
	wr(pdc_block + 0x0, 0x5678);
	wr(pdc_block + 0x20, 0x5678);
	wr(pdc_block + 0x110 + 4 * PDC_MODEL_PINS, 0x5678);
	wr(pdc_block + 0x111, 0x5678);
	CHECK(rd(pdc_block + 0x100) == 0, "an unknown word reads as nothing");
	CHECK(model.elsewhere == 5 && model.writes == 0 && model.cfg[PDC_DIRCONN_PIN] == 0x1234,
	    "five refused, nothing written (%u elsewhere, %u writes)", model.elsewhere, model.writes);
}

/* the numbers the route is built from, Linux's own (see the head of this file) */
static void
the_constants_and_the_spi_word(void)
{
	CHECK(PDC_BASE == 0xb220000UL && PDC_SIZE == 0x400UL, "the block: %#lx, %#lx", (unsigned long)PDC_BASE,
	    (unsigned long)PDC_SIZE);
	CHECK(PDC_DIRCONN_GPIO == 9 && PDC_DIRCONN_SPI == 537 && PDC_DIRCONN_INTID == 569 && PDC_DIRCONN_PIN == 57,
	    "gpio 9, SPI 537, INTID 569, pin 57 (%u, %u, %u, %u)", PDC_DIRCONN_GPIO, PDC_DIRCONN_SPI, PDC_DIRCONN_INTID,
	    PDC_DIRCONN_PIN);
	CHECK(PDC_SPI_CFG_REG == 0x17c00130UL, "the SPI word, INTID-indexed: %#lx", (unsigned long)PDC_SPI_CFG_REG);
	CHECK(PDC_SPI_CFG_BIT == (1u << 25), "its bit: %#x", PDC_SPI_CFG_BIT);
	CHECK((SCM_FAST | SCM_64 | SCM_SIP | SCM_IO_WRITE) == 0xc2000502ull, "SCM IO write, as scm_qcpe.c makes it: %#llx",
	    (unsigned long long)(SCM_FAST | SCM_64 | SCM_SIP | SCM_IO_WRITE));
	CHECK((SCM_FAST | SCM_64 | SCM_SIP | SCM_IO_READ) == 0xc2000501ull, "SCM IO read: %#llx",
	    (unsigned long long)(SCM_FAST | SCM_64 | SCM_SIP | SCM_IO_READ));
	CHECK(SCM_TWO_VALUES == 2 && SCM_ONE_VALUE == 1, "SCM_ARGS(2) and SCM_ARGS(1) of scm_qcpe.c");

	block_at(0xb220000);
#if !(defined(__arm64__) || defined(__aarch64__))
	/* on the host the SMC is never issued (hakios_scm_once gives up): the word is left alone */
	int result = pdc_dirconn_spi_cfg_level();

	CHECK(result == SCM_GAVE_UP, "no TrustZone on the host: %d", result);
	CHECK(model.writes == 0 && model.elsewhere == 0, "the block untouched (%u, %u elsewhere)", model.writes, model.elsewhere);
#endif
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "a_dirconn_config", a_dirconn_config }, { "an_enable_and_disable", an_enable_and_disable },
		{ "config_enable_disable_order", config_enable_disable_order },
		{ "unknown_registers_refused", unknown_registers_refused },
		{ "the_constants_and_the_spi_word", the_constants_and_the_spi_word },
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
