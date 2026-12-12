/*
 * The driver of a Samsung SEC Y771 touch controller on I2C (drivers/board/sec_ts.c), run as it is
 * against a model of the SoC's pins with the chip on two of them (i2c_device_model.h), its DVDD on a
 * PMIC GPIO (stubbed through board/spmi.h) and its AVDD switch on a pin. The model is the chip's
 * event stack as the vendor kernel's driver reads it, not the chip: it holds the driver to what the
 * driver was written for.
 *
 * What is tested: nothing without the boot argument; a look (touchscreen=-1) reads the identity and
 * powers and writes nothing; the bring-up's order (DVDD's five registers, then AVDD, then the chip);
 * one finger down, moved and lifted with its exact positions; several fingers; an empty stack; an
 * event that is not one and an overflow, both cleared; the two bus pins the other way round; a chip
 * that stops answering; the run's end (hakios_sec_ts_quiesce()); and that the event stack is read
 * only when the interrupt line is low, with a late assertion delivered within a tick and a stuck-high
 * line still delivered by the 80 ms fallback. The optional interrupt routes (the aggregator behind a
 * supplied SEC_TS_IRQ_TILE, the dirconn behind supplied SEC_TS_PDC_* bases, with the GIC, SCM and PDC
 * faked below) add: NONE is pure polling; a level event wakes, drains, then unmasks; edges raised
 * while masked coalesce to one delivery; quiesce with a latch pending posts nothing; double init is
 * rejected; and boot-arg touch_irq= (absent/0 none, 1 aggregator, 2 dirconn, anything else none, each
 * said) is what the thread asks for -- a picked route without its supplies fails closed to polling.
 * The firmware versions are tokened at identify, and a chip in boot mode or flash
 * system mode is refused there. Palm, wet and glove contacts post with their kind;
 * a type the vendor does not name clamps to normal on the way up, and hover,
 * five fingers down/move/up, per-contact kind, and the queue-full and
 * boot-complete status events lifting every finger (the vendor's precedent).
 * The rest of a report tokened raw, and a stack that ends early.
 * The touch-function bitmask tokened at identify, glove bit said.
 * Wakeup reports tokened and never posted as contacts.
 * The wet-mode and charger-mode bytes tokened at identify.
 * flipcover, stylus, proximity and jig still post nothing.
 * (SEC_TS_TEST_NO_IRQ_SUPPLIES=1 builds the same file against the polling-only driver.)
 *
 *   touch_sec_ts_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <unistd.h>

#include "fakekernel.h"

/* the chip is on these pins of the model: the normal test phone's, and the reversed one answers here too */
#define I2C_DEVICE_SDA          42
#define I2C_DEVICE_SCL          43
#define I2C_DEVICE_ADDRESS      0x48
#include "i2c_device_model.h"

extern char log_text[];

static uint64_t real_ns(void) { return mach_absolute_time(); }

/* ---- what the driver posts ------------------------------------------------------------------------- */

static struct post { uint32_t type, finger, x, y, kind; uint64_t t; } posted[512];
static volatile unsigned posts;
static pthread_mutex_t post_lock = PTHREAD_MUTEX_INITIALIZER;

void
hakios_touch_post_kind(uint32_t type, uint32_t finger, uint32_t x, uint32_t y, uint32_t kind)
{
	pthread_mutex_lock(&post_lock);
	if (posts < 512) {
		posted[posts] = (struct post){ type, finger, x, y, kind, real_ns() };
	}
	posts++;
	pthread_mutex_unlock(&post_lock);
}

void
hakios_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	hakios_touch_post_kind(type, finger, x, y, 0);	/* (HAKIOS_TOUCH_KIND_NORMAL) */
}

/* ---- the SPMI arbiter, in place of board/spmi.h ---------------------------------------------------- */

#define HAKIOS_SPMI_H
#define SPMI_ID_OF(map)                 (((map) >> 8) & 0xfff)
#define SPMI_SAYS_DROPPED               "the transfer was dropped"
#define SPMI_SAYS_NO_ANSWER             "nobody at that address"

struct hakios_spmi {
	uint32_t        system, channels;
};

static uint16_t dvdd_id = 0x00c4;
static bool spmi_mapped = true, spmi_ours = true;
static bool pmic_present = true, pmic_readback = true;
static uint8_t pmic[256];
static uint8_t pmic_written[16];
static unsigned pmic_writes;
static bool pmic_dropped;

static void hakios_spmi_lock(void) { }
static void hakios_spmi_unlock(void) { }

static bool
hakios_spmi_map(struct hakios_spmi *arb)
{
	if (!spmi_mapped) {
		return false;
	}
	arb->system = 0;
	arb->channels = 3;
	return true;
}

static uint32_t
hakios_spmi_channel_map(const struct hakios_spmi *arb __unused, uint32_t n)
{
	return n == 1 ? (uint32_t)dvdd_id << 8 : (uint32_t)(0x0010 + n) << 8;
}

static uint32_t
hakios_spmi_channel_owner(const struct hakios_spmi *arb __unused, uint32_t n)
{
	return spmi_ours && n == 1 ? 0 : 1;
}

static vm_offset_t
hakios_spmi_observer(const struct hakios_spmi *arb __unused, uint32_t n __unused)
{
	return 1;
}

static vm_offset_t
hakios_spmi_map_write(const struct hakios_spmi *arb __unused, uint32_t n __unused)
{
	return 1;
}

static const char *
hakios_spmi_write(vm_offset_t channel __unused, uint8_t reg, uint8_t value)
{
	if (pmic_dropped) {
		return SPMI_SAYS_DROPPED;
	}
	if (!pmic_present) {
		return SPMI_SAYS_NO_ANSWER;
	}
	if (pmic_writes < 16) {
		pmic_written[pmic_writes++] = reg;
	}
	pmic[reg] = value;
	return NULL;
}

static const char *
hakios_spmi_read(vm_offset_t channel __unused, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	if (!pmic_present) {
		return SPMI_SAYS_NO_ANSWER;
	}
	if (count != 1) {
		return "the test reads one register";
	}
	bytes[0] = pmic_readback ? pmic[reg] : 0;
	return NULL;
}

/* ---- the chip ---------------------------------------------------------------------------------------- */

#define REG_ID          0x52
#define REG_BOOT        0x55
#define REG_EVENT       0x60
#define REG_FW_CORE     0xa3
#define REG_FW_PARA     0xa4
#define REG_FW_IMG      0xa5
#define REG_TS_STATUS   0xaf

static uint8_t staged[64][16];
static volatile unsigned staged_events;         /* how many 16-byte events the chip has for the next read */
static volatile unsigned staged_bytes;          /* how many of their bytes have been read */
static bool hung;                               /* it stops acknowledging */
static volatile unsigned event_bytes;           /* bytes of the event stack read (16 to a read) */

static void
note_write(uint8_t reg __unused, uint8_t value __unused)
{
}

static uint8_t
chip_read(uint8_t reg)
{
	unsigned at, events;

	if (reg != REG_EVENT) {
		return device.reg[reg];
	}
	event_bytes++;
	events = staged_events;
	at = staged_bytes;
	if (at / 16 >= events) {
		return 0;                               /* (the stack is empty) */
	}
	staged_bytes = at + 1;
	return staged[at / 16][at % 16];
}

#define ACTION_PRESS    1
#define ACTION_MOVE     2
#define ACTION_RELEASE  3

/* the next event the chip gives: a coordinate one, its finger numbered from 1, `left' more behind it */
static void
event(unsigned finger, unsigned action, unsigned x, unsigned y, unsigned left)
{
	uint8_t *e;

	if (staged_events >= 64) {
		return;
	}
	e = staged[staged_events++];
	memset(e, 0, 16);
	e[0] = (uint8_t)((finger & 0xf) << 2 | (action & 3) << 6);
	e[1] = (uint8_t)(x >> 4);
	e[2] = (uint8_t)(y >> 4);
	e[3] = (uint8_t)((x & 0xf) << 4 | (y & 0xf));
	e[7] = (uint8_t)(left & 0x1f);
}

/* the same, with the type of touch its bytes 6 and 7 carry (sec_ts_event_coordinate's ttype: 0 normal, 3 glove, 5 palm, 8 jig) */
static void
event_typed(unsigned finger, unsigned action, unsigned x, unsigned y, unsigned left, unsigned type)
{
	event(finger, action, x, y, left);
	if (staged_events == 0) {
		return;
	}
	staged[staged_events - 1][6] = (uint8_t)((((type >> 2) & 3) << 6) | (staged[staged_events - 1][6] & 0x3f));
	staged[staged_events - 1][7] = (uint8_t)(((type & 3) << 6) | (staged[staged_events - 1][7] & 0x3f));
}

/* a status event (eid 1): e[0] type in bits 5-2, e[1] status id, e[2] first data byte */
static void
event_status(unsigned stype, unsigned status_id, unsigned data1, unsigned left)
{
	uint8_t *e;

	if (staged_events >= 64) {
		return;
	}
	e = staged[staged_events++];
	memset(e, 0, 16);
	e[0] = (uint8_t)(1 | (stype & 0xf) << 2);
	e[1] = (uint8_t)status_id;
	e[2] = (uint8_t)data1;
	e[7] = (uint8_t)(left & 0x1f);
}

/* the rest of the last staged report (sec_ts_event_coordinate bytes 4, 5, 6 low, 8, 9) */
static void
event_fields(unsigned z, unsigned major, unsigned minor, unsigned noise, unsigned max_strength)
{
	if (staged_events == 0) {
		return;
	}
	staged[staged_events - 1][4] = (uint8_t)major;
	staged[staged_events - 1][5] = (uint8_t)minor;
	staged[staged_events - 1][6] = (uint8_t)((staged[staged_events - 1][6] & 0xc0) | (z & 0x3f));
	staged[staged_events - 1][8] = (uint8_t)noise;
	staged[staged_events - 1][9] = (uint8_t)max_strength;
}

/* a wakeup/gesture report (eid 2): type in bits 5-2 of byte 0, gesture id byte 1,
 * data bytes 2-5; x/y pack as the vendor unpacks them (see the scenarios) */
static void
event_gesture(unsigned type, unsigned gesture, unsigned data1, unsigned data2, unsigned data3, unsigned data4, unsigned left)
{
	uint8_t *e;

	if (staged_events >= 64) {
		return;
	}
	e = staged[staged_events++];
	memset(e, 0, 16);
	e[0] = (uint8_t)(2 | (type & 0xf) << 2);
	e[1] = (uint8_t)gesture;
	e[2] = (uint8_t)data1;
	e[3] = (uint8_t)data2;
	e[4] = (uint8_t)data3;
	e[5] = (uint8_t)data4;
	e[7] = (uint8_t)(left & 0x1f);
}

static void
empty(void)
{
	staged_events = 0;
	staged_bytes = 0;               /* (a read of it gives zeros) */
}

static unsigned
scaled(unsigned raw, unsigned most)
{
	return raw * 65535 / most;
}

/* ---- the touch interrupt route, as the driver asks for it (the GIC, SCM words, the PDC) ----------------
 *
 * The GIC fakes keep the attach/mask/unmask pattern of the skeleton's harness: a raise while masked
 * latches (edges coalesce), and unmasking delivers one latched handler call. SCM is stubbed as
 * board/spmi.h was above: its header guard is pre-defined, so board/scm.h (a real SMC) is skipped and
 * the words are kept here. The PDC at IRQ_TEST_PDC_BASE keeps pin words and enable banks, reached from
 * hakios_test_rd/wr below by address. assert_wait_deadline (which fakekernel.h lacks, and sec_ts.c
 * declares for HAKIOS_MMIO_TEST) is assert_wait_timeout by the time left, divided among a driver's
 * waits as fakekernel.c divides them.
 */
#define IRQ_TEST_PDC_BASE       0xb220000UL     /* sdmmagpie.dtsi's PDC, as in pdc_test.c */
#define IRQ_TEST_TILE           42              /* the tile supplied to sec_ts.c below (never derived from the pin) */

#define _HAKIOS_SCM_H
static uint32_t scm_words[64];

static inline int
hakios_scm_io_read(uint64_t address, uint32_t *value)
{
	int at = (int)((address - 0x17c000f0UL) / 4);

	if (at < 0 || at >= 64) {
		return -1;
	}
	*value = scm_words[at];
	return 0;
}

static unsigned fake_seq, seq_scm569, seq_pdc_cfg57, seq_attach569, seq_pdc_enable57;
static bool pdc_cfg_broken, pdc_enable_broken;    /* (readback fault injection for dirconn) */

static inline int
hakios_scm_io_write(uint64_t address, uint32_t value)
{
	int at = (int)((address - 0x17c000f0UL) / 4);

	if (at < 0 || at >= 64) {
		return -1;
	}
	scm_words[at] = value;
	if (address == 0x17c00130UL) {
		seq_scm569 = ++fake_seq;        /* (INTID 569's spi_cfg word, bit 25) */
	}
	return 0;
}

static uint32_t irq_intid;
static void (*irq_handler)(void *, uint32_t);
static bool irq_edge, irq_masked, irq_attached;
static unsigned irq_attach_n, irq_mask_n, irq_unmask_n, irq_handler_n, irq_latched, irq_assert_n;

kern_return_t
gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context __unused)
{
	if (irq_attached) {
		return KERN_FAILURE;
	}
	irq_intid = intid;
	irq_handler = handler;
	irq_edge = edge;
	irq_attached = true;
	irq_masked = false;
	irq_attach_n++;
	if (intid == 569) {
		seq_attach569 = ++fake_seq;
	}
	return KERN_SUCCESS;
}

void
gic_v3_spi_mask(uint32_t intid)
{
	if (intid == irq_intid) {
		irq_masked = true;
		irq_mask_n++;
	}
}

void
gic_v3_spi_unmask(uint32_t intid)
{
	if (intid != irq_intid) {
		return;
	}
	irq_masked = false;
	irq_unmask_n++;
	if (irq_latched && irq_attached) {          /* (latched edges deliver once, as a level would) */
		irq_latched = 0;
		irq_handler_n++;
		irq_handler(NULL, irq_intid);
	}
}

/* the source says something, now */
static void
irq_raise(void)
{
	if (!irq_attached) {
		return;
	}
	if (irq_masked) {
		irq_latched++;
		return;
	}
	irq_handler_n++;
	irq_handler(NULL, irq_intid);
}

void
assert_wait_deadline(void *event, int state, uint64_t deadline)
{
	uint64_t now = mach_absolute_time(), left = deadline > now ? deadline - now : 0;

	irq_assert_n++;
	assert_wait_timeout(event, state, (uint32_t)(left / (fake_delay_divisor ? fake_delay_divisor : 1)), 1);
}

#define IRQ_PDC_PINS            126
static uint32_t pdc_cfg[IRQ_PDC_PINS], pdc_enable[4];
static unsigned pdc_writes, pdc_elsewhere;

static bool
irq_in_pdc(vm_offset_t address)
{
	return address >= IRQ_TEST_PDC_BASE && address < IRQ_TEST_PDC_BASE + 0x400;
}

static uint32_t
irq_pdc_rd(vm_offset_t address)
{
	uint32_t offset = (uint32_t)(address - IRQ_TEST_PDC_BASE);

	if (offset % 4 == 0 && offset >= 0x110 && offset < 0x110 + 4 * IRQ_PDC_PINS) {
		if (pdc_cfg_broken && (offset - 0x110) / 4 == 57) {
			return 2u;        /* (pin 57's type never reads back LOW) */
		}
		return pdc_cfg[(offset - 0x110) / 4];
	}
	if (offset % 4 == 0 && offset >= 0x10 && offset < 0x10 + 4 * 4) {
		if (pdc_enable_broken && (offset - 0x10) / 4 == 1) {
			return pdc_enable[1] & ~(1u << 25);
		}
		return pdc_enable[(offset - 0x10) / 4];
	}
	pdc_elsewhere++;
	return 0;
}

static void
irq_pdc_wr(vm_offset_t address, uint32_t value)
{
	uint32_t offset = (uint32_t)(address - IRQ_TEST_PDC_BASE);

	if (offset % 4 == 0 && offset >= 0x110 && offset < 0x110 + 4 * IRQ_PDC_PINS) {
		pdc_cfg[(offset - 0x110) / 4] = value;
		pdc_writes++;
		if ((offset - 0x110) / 4 == 57) {
			seq_pdc_cfg57 = ++fake_seq;
		}
		return;
	}
	if (offset % 4 == 0 && offset >= 0x10 && offset < 0x10 + 4 * 4) {
		pdc_enable[(offset - 0x10) / 4] = value;
		pdc_writes++;
		if ((offset - 0x10) / 4 == 1 && (value & (1u << 25)) != 0) {
			seq_pdc_enable57 = ++fake_seq;      /* (pin 57 enabled) */
		}
		return;
	}
	pdc_elsewhere++;
}

/* ---- the driver's own surfaces ----------------------------------------------------------------------- */

uint32_t
hakios_test_rd(vm_offset_t address)
{
	if (irq_in_pdc(address)) {
		return irq_pdc_rd(address);
	}
	i2c_device_looked_at(address);
	return tlmm_model_rd(address);
}

void
hakios_test_wr(vm_offset_t address, uint32_t value)
{
	if (irq_in_pdc(address)) {
		irq_pdc_wr(address, value);
		return;
	}
	tlmm_model_wr(address, value);
}

static unsigned mappings;
static vm_size_t tlmm_map_size;
vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size) { mappings++; if (phys == 0x03400000UL) tlmm_map_size = size; return phys; }
vm_offset_t ml_io_map_wcomb(vm_offset_t phys, vm_size_t size __unused) { mappings++; return phys; }

void hakios_sec_ts_init(void);
void hakios_sec_ts_quiesce(void) __attribute__((weak));

#pragma GCC diagnostic ignored "-Wformat"
#define KERNEL 1
#define HAKIOS_MMIO_TEST 1
/* the supplies a route needs, as a device readback would give them (sec_ts.c derives neither): the test's
 * tile is an arbitrary constant -- PIN_INT is 59 here and no pin->tile rule is claimed -- and the PDC
 * bases are IRQ_TEST_PDC_BASE and its SPI word's base. SEC_TS_TEST_NO_IRQ_SUPPLIES (a scratch syntax
 * check of the default, polling-only build) leaves all three undefined. */
#ifndef SEC_TS_TEST_NO_IRQ_SUPPLIES
#define SEC_TS_IRQ_TILE         IRQ_TEST_TILE
#define SEC_TS_PDC         IRQ_TEST_PDC_BASE
#define SEC_TS_PDC_SPI_CFG 0x17c000f0UL
#endif
#include "board/board.c"
#include "board/sec_ts.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define WAIT_FOR(cond, ms) do { for (int waited_ = 0; !(cond) && waited_ < (ms); waited_ += 2) usleep(2000); } while (0)

/* ---- a phone ----------------------------------------------------------------------------------------- */

#define BUS_AS_FOUND    (1u << 2)               /* the pins as the firmware leaves the serial engine's */
#define INPUT_AS_FOUND  (1u)                    /* an input, pulled down */
#define AVDD_AS_FOUND   (1u)                    /* the analog supply's switch: an input, pulled down (off) */

static uint32_t cfg_found[PINS], io_found[PINS];
static unsigned avdd_pin, int_pin;

static void
phone(const char *name)
{
	const struct hakios_board *b;

	board = name;
	fake_delay_divisor = 100;
	b = hakios_board();
	CHECK(b != NULL, "the test phone %s is in the generated table", name);
	if (b == NULL) {
		return;
	}
	tlmm_model_at(b->pins.tlmm);
	tlmm = b->pins.tlmm;             /* (sec_ts.c's mapping, so a test may init a route before its thread maps it) */
	avdd_pin = (unsigned)b->touch_i2c.analog_enable;
	int_pin = (unsigned)b->touch_i2c.interrupt;
	model.cfg[I2C_DEVICE_SDA] = model.cfg[I2C_DEVICE_SCL] = BUS_AS_FOUND;
	model.cfg[b->touch_i2c.interrupt] = INPUT_AS_FOUND;
	model.cfg[avdd_pin] = AVDD_AS_FOUND;
	memcpy(cfg_found, model.cfg, sizeof(cfg_found));
	memcpy(io_found, model.io, sizeof(io_found));
	memset(device.reg, 0, sizeof(device.reg));
	device.reg[REG_ID] = 0x01;
	device.reg[REG_ID + 1] = 0x02;
	device.reg[REG_ID + 2] = 0x03;
	device.reg[REG_BOOT] = 0x20;
	device.read = chip_read;
	device.written = note_write;
	device.streams = true;
	device.stream_register = REG_EVENT;
	device.absent = false;
	device.was_sda = device.was_scl = true;
	model.after_write = changed;             /* (the chip sees the pins move, and answers on them) */
	hung = false;
	staged_events = 0;
	staged_bytes = 0;
	event_bytes = 0;
	model.input[int_pin] = false;       /* (the line low: a report waits, as the old scenarios stage them) */
	pmic_writes = 0;
	memset(pmic, 0, sizeof(pmic));
	pmic_present = true;
	pmic_dropped = false;
	memset(scm_words, 0, sizeof(scm_words));
	memset(pdc_cfg, 0, sizeof(pdc_cfg));
	memset(pdc_enable, 0, sizeof(pdc_enable));
	pdc_writes = pdc_elsewhere = 0;
	fake_seq = seq_scm569 = seq_pdc_cfg57 = seq_attach569 = seq_pdc_enable57 = 0;
	pdc_cfg_broken = pdc_enable_broken = false;
	irq_intid = 0;
	irq_handler = NULL;
	irq_edge = irq_masked = irq_attached = false;
	irq_attach_n = irq_mask_n = irq_unmask_n = irq_handler_n = irq_latched = irq_assert_n = 0;
	tlmm_map_size = 0;
	lines();
	empty();
}

static void
no_posts(const char *when)
{
	usleep(30000);
	CHECK(posts == 0, "%s: %u posts", when, posts);
}

static void
pin_as_found(const char *when, unsigned pin)
{
	CHECK(model.cfg[pin] == cfg_found[pin] && (model.io[pin] & 2) == (io_found[pin] & 2),
	    "%s: gpio%u is %#x/%#x, was found %#x/%#x", when, pin, model.cfg[pin], model.io[pin], cfg_found[pin], io_found[pin]);
}

static void
start(const char *arguments)
{
	boot_args = arguments;
	posts = 0;
	hakios_sec_ts_init();
}

/* the driver started, after the test has put what it wants on the chip's event stack */
static void
begin(void)
{
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 5000);
	CHECK(logged("touch screen ready"), "the chip brought up: %s", log_text);
}

static void
stage_one_finger(void)
{
	event(1, ACTION_PRESS, 540, 1170, 2);   /* (all three in one poll, its counts saying so) */
	event(1, ACTION_MOVE, 600, 1300, 1);
	event(1, ACTION_RELEASE, 700, 1500, 0);
}

/* what is outside on the interrupt pin: high says no report waits, low says one does */
static void
int_line(bool high)
{
	model.input[int_pin] = high;
}

/* the five registers, in the order board/sec_ts.c writes them */
static void
dvdd_raised(void)
{
	static const uint8_t order[5] = { 0x41, 0x42, 0x45, 0x40, 0x46 };

	CHECK(pmic_writes == 5, "the DVDD GPIO took %u writes", pmic_writes);
	for (unsigned i = 0; i < pmic_writes && i < 5; i++) {
		CHECK(pmic_written[i] == order[i], "write %u is register %#x", i, pmic_written[i]);
	}
	CHECK(pmic[0x40] == 0x11 && pmic[0x46] == 0x80, "the GPIO is an output, high, enabled (%#x, %#x)", pmic[0x40], pmic[0x46]);
}

static void
quiesce(void)
{
	void (*volatile put_away)(void) = hakios_sec_ts_quiesce;

	CHECK(put_away != NULL, "the driver has nothing for the run's end");
	if (put_away == NULL) {
		return;
	}
	put_away();
}

/* the post numbered n (from 0) is that one */
static void
post_is(unsigned n, uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	struct post p;
	unsigned count;

	pthread_mutex_lock(&post_lock);
	p = n < posts ? posted[n] : (struct post){ 0 };
	count = posts;
	pthread_mutex_unlock(&post_lock);
	CHECK(n < count, "post %u is there (%u posted)", n, count);
	CHECK(p.type == type && p.finger == finger && p.x == x && p.y == y,
	    "post %u is %u/%u at %u,%u, not %u/%u at %u,%u", n, p.type, p.finger, p.x, p.y, type, finger, x, y);
}

/* the kind post n carried */
static void
post_kind_is(unsigned n, uint32_t kind)
{
	struct post p;

	pthread_mutex_lock(&post_lock);
	p = n < posts ? posted[n] : (struct post){ 0 };
	pthread_mutex_unlock(&post_lock);
	CHECK(p.kind == kind, "post %u is kind %u, not %u", n, p.kind, kind);
}

/* ---- the scenarios ----------------------------------------------------------------------------------- */

static int
nothing_without_the_boot_argument(void)
{
	phone("phone-sec");
	start("");
	no_posts("no boot argument");
	CHECK(!logged("sec_ts: touch screen ready"), "nothing was started");
	CHECK(device.starts == 0 && model.writes == 0 && pmic_writes == 0, "nothing was read or written");
	return failures != 0;
}

static int
a_look_reads_and_powers_nothing(void)
{
	phone("phone-sec");
	start("touchscreen=-1");
	WAIT_FOR(logged("sec_ts: the chip at 0x48 answers"), 3000);
	CHECK(logged("sec_ts: the chip at 0x48 answers"), "the identity was read: %s", log_text);
	CHECK(device.starts != 0 && device.stops != 0, "the bus was used (%u starts, %u stops)", device.starts, device.stops);
	CHECK(pmic_writes == 0 && device.writes == 0, "nothing was written (%u PMIC writes, %u register writes)", pmic_writes, device.writes);
	CHECK(model.cfg[avdd_pin] == AVDD_AS_FOUND, "the analog supply's switch was not driven");
	quiesce();                              /* (nothing was powered, so nothing of the pins is written) */
	CHECK(pmic_writes == 0, "%u PMIC writes in a look", pmic_writes);
	pin_as_found("the analog supply's switch", avdd_pin);
	return failures != 0;
}

static int
ready_powers_and_reads_a_finger(void)
{
	static const struct { unsigned x, y; } path[] = { { 540, 1170 }, { 600, 1300 }, { 700, 1500 } };

	phone("phone-sec");
	stage_one_finger();
	begin();
	dvdd_raised();
	CHECK((model.cfg[avdd_pin] & (1u << 9)) && (model.io[avdd_pin] & 2), "the analog supply's switch (gpio%u) is high", avdd_pin);
	CHECK(logged("its boot status is 0x20"), "the chip's firmware runs: %s", log_text);

	event(1, ACTION_PRESS, path[0].x, path[0].y, 2);        /* (all three in one poll, its counts saying so) */
	event(1, ACTION_MOVE, path[1].x, path[1].y, 1);
	event(1, ACTION_RELEASE, path[2].x, path[2].y, 0);
	WAIT_FOR(posts >= 3, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(path[0].x, 4096), scaled(path[0].y, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(path[1].x, 4096), scaled(path[1].y, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(path[2].x, 4096), scaled(path[2].y, 4096));
	quiesce();
	pin_as_found("the analog supply's switch", avdd_pin);
	CHECK(pmic[0x46] == 0x00 && pmic[0x40] == 0x10, "the DVDD GPIO is off again (%#x, %#x)", pmic[0x40], pmic[0x46]);
	return failures != 0;
}

static int
several_fingers(void)
{
	phone("phone-sec");
	event(2, ACTION_PRESS, 100, 200, 2);
	event(7, ACTION_PRESS, 1000, 2000, 1);
	event(7, ACTION_RELEASE, 1000, 2000, 0);
	begin();
	WAIT_FOR(posts >= 3, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 1, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_DOWN, 6, scaled(1000, 4096), scaled(2000, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 6, scaled(1000, 4096), scaled(2000, 4096));
	return failures != 0;
}

static int
a_lift_is_a_lift_of_any_type(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 3);
	event(1, ACTION_MOVE, 110, 210, 2);
	event_typed(2, ACTION_PRESS, 300, 400, 1, 8);    /* (a jig: not a finger) */
	event_typed(1, ACTION_RELEASE, 130, 230, 0, 5);  /* (the finger that was down lifts, naming a palm) */
	begin();
	WAIT_FOR(posts >= 3, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(110, 4096), scaled(210, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(130, 4096), scaled(230, 4096));
	CHECK(posts == 3, "%u posts: the jig was not a finger", posts);
	return failures != 0;
}

static int
the_run_ends_during_bring_up(void)
{
	phone("phone-sec");
	device.absent = true;                   /* (the identity never comes: the bring-up is still trying) */
	start("touchscreen=1");
	WAIT_FOR(logged("DVDD GPIO") || logged("touch screen unavailable"), 3000);
	quiesce();                              /* (while the supplies are up and the chip is being asked) */
	WAIT_FOR(logged("touch screen unavailable"), 4000);
	CHECK(logged("touch screen unavailable"), "the thread ended: %s", log_text);
	CHECK(pmic[0x46] == 0x00 && pmic[0x40] == 0x10, "the DVDD GPIO is off again (%#x, %#x)", pmic[0x40], pmic[0x46]);
	pin_as_found("the analog supply's switch", avdd_pin);
	return failures != 0;
}

static int
an_empty_stack_posts_nothing(void)
{
	phone("phone-sec");
	begin();
	usleep(60000);
	CHECK(posts == 0, "%u posts from an empty stack", posts);
	CHECK(logged("touch screen ready"), "still ready");
	return failures != 0;
}

static int
an_invalid_event_clears_the_stack(void)
{
	phone("phone-sec");
	staged[0][0] = 0x03;                    /* (both low bits set: not a report) */
	staged_events = 1;
	begin();
	WAIT_FOR(logged("an event that is not one"), 3000);
	CHECK(logged("an event that is not one"), "said: %s", log_text);
	CHECK(logged("the stack is cleared"), "the stack was cleared: %s", log_text);
	CHECK(posts == 0, "%u posts", posts);
	return failures != 0;
}

static int
an_overflow_clears_the_stack(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 540, 1170, 31);  /* (32 waiting: one more than the stack holds) */
	begin();
	WAIT_FOR(logged("the stack overflowed"), 3000);
	CHECK(logged("events waiting: the stack overflowed; cleared"), "said: %s", log_text);
	CHECK(posts == 0, "%u posts", posts);
	return failures != 0;
}

static int
the_pins_the_other_way_round(void)
{
	phone("phone-sec-swapped");
	event(1, ACTION_PRESS, 123, 456, 0);
	begin();
	CHECK(logged("trying them the other way round"), "the swap was said: %s", log_text);
	WAIT_FOR(posts >= 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(123, 4096), scaled(456, 4096));
	quiesce();
	pin_as_found("one of the bus's lines", I2C_DEVICE_SDA);
	pin_as_found("the other of the bus's lines", I2C_DEVICE_SCL);
	return failures != 0;
}

static int
a_chip_that_stops_answering(void)
{
	phone("phone-sec");
	begin();
	device.absent = true;
	WAIT_FOR(logged("reads in a row failed: the polling ends"), 4000);
	CHECK(logged("reads in a row failed: the polling ends"), "the polling ended: %s", log_text);
	CHECK(!logged("sec_ts: touch screen unavailable"), "the chip was not declared absent by a short silence");
	quiesce();
	return failures != 0;
}

static int
the_bus_is_given_back_at_the_end(void)
{
	phone("phone-sec");
	begin();
	quiesce();
	CHECK(logged("sec_ts: at the run's end"), "the run's end said: %s", log_text);
	CHECK(device.driven_high == 0, "the bus's lines were never driven high (%u)", device.driven_high);
	CHECK(model.elsewhere == 0, "%u accesses outside the pins' registers", model.elsewhere);
	pin_as_found("the bus's data line", I2C_DEVICE_SDA);
	pin_as_found("the bus's clock line", I2C_DEVICE_SCL);
	return failures != 0;
}

static int
an_idle_high_line_reads_no_events(void)
{
	unsigned before;

	phone("phone-sec");
	fake_delay_divisor = 1;         /* (this scenario counts in the driver's own milliseconds) */
	int_line(true);
	begin();
	before = event_bytes;
	usleep(40000);                  /* (some 5 ticks, before the first fallback tick) */
	CHECK(posts == 0, "%u posts with the line high", posts);
	CHECK(event_bytes == before, "%u event bytes read while the line stayed high", event_bytes - before);
	usleep(200000);                 /* (240 ms in all: the fallback ticks alone read, not every tick) */
	CHECK(event_bytes > before && event_bytes - before <= 5 * 16,
	    "%u event bytes in 240 ms idle (the 80 ms fallback alone, not the 125/s poll)", event_bytes - before);
	CHECK(posts == 0, "%u posts from an empty stack", posts);
	return failures != 0;
}

static int
a_late_line_delivers_within_a_tick(void)
{
	uint64_t asserted;

	phone("phone-sec");
	fake_delay_divisor = 1;         /* (this scenario counts in the driver's own milliseconds) */
	int_line(true);
	begin();
	event(1, ACTION_PRESS, 540, 1170, 0);
	usleep(24000);                  /* (staged but not read: the line is high and no fallback is due yet) */
	CHECK(posts == 0, "%u posts while the line was still high", posts);
	asserted = real_ns();
	int_line(false);
	WAIT_FOR(posts >= 1, 500);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
	if (posts >= 1) {
		CHECK(posted[0].t >= asserted && posted[0].t - asserted <= 40000000ULL, "delivered %llu ms after the line went low (one 8 ms tick, plus the read)",
		    (unsigned long long)((posted[0].t - asserted) / 1000000));
	}
	return failures != 0;
}

static int
a_stuck_high_line_still_delivers_on_the_fallback(void)
{
	uint64_t staged_at;

	phone("phone-sec");
	fake_delay_divisor = 1;         /* (this scenario counts in the driver's own milliseconds) */
	int_line(true);
	begin();
	staged_at = real_ns();
	event(1, ACTION_PRESS, 540, 1170, 0);   /* (the line never goes low) */
	WAIT_FOR(posts >= 1, 500);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
	CHECK(model.input[int_pin], "the line stayed high");
	if (posts >= 1) {
		CHECK(posted[0].t >= staged_at && posted[0].t - staged_at <= 160000000ULL, "delivered %llu ms after staging (the 80 ms fallback, plus slack)",
		    (unsigned long long)((posted[0].t - staged_at) / 1000000));
	}
	return failures != 0;
}

/* ---- the interrupt routes ---------------------------------------------------------------------------- */

/* NONE (the default, and what the fifteen scenarios above run on): no attach, no wait on an event,
 * the drain/quiesce halves are no-ops -- the polling path is untouched */
static int
irq_none_is_pure_polling(void)
{
	phone("phone-sec");
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE, "the default route is NONE");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_NONE) == 0, "explicit NONE inits");
	CHECK(irq_attach_n == 0 && irq_unmask_n == 0 && irq_assert_n == 0, "nothing attached or waited on (%u, %u, %u)",
	    irq_attach_n, irq_unmask_n, irq_assert_n);
	CHECK(sec_ts_irq_wait(POLL_MS) == false, "the waiter declines: the caller polls");
	CHECK(sec_ts_irq_pending() == false, "nothing pending");
	sec_ts_irq_drained();
	sec_ts_irq_quiesce();
	CHECK(irq_attach_n == 0 && irq_unmask_n == 0 && irq_mask_n == 0, "drain/quiesce touched nothing");
	return failures != 0;
}

/* aggregator, through the driver's own thread: the tile routed to the KPSS and level-low, its SPI
 * word set through SCM, a level event masking/waking/acking, the stack read, pending cleared and
 * the INTID unmasked only after the drain */
static int
an_irq_level_event_drains_and_unmasks(void)
{
	phone("phone-sec");
	fake_delay_divisor = 1;         /* (this scenario counts in the driver's own milliseconds) */
	int_line(true);
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_AGGREGATOR) == 0, "the aggregator route inits");
	CHECK(irq_attach_n == 1 && irq_intid == SEC_TS_TOUCH_INTID_AGGREGATOR && !irq_edge && irq_masked,
	    "level attach of INTID %u, masked (%u attached, %u, edge %d, masked %d)", SEC_TS_TOUCH_INTID_AGGREGATOR,
	    irq_attach_n, irq_intid, irq_edge, irq_masked);
	CHECK((model.intr_cfg[IRQ_TEST_TILE] & TLMM_INTR_TARGET_MASK) == TLMM_INTR_TARGET_KPSS &&
	    (model.intr_cfg[IRQ_TEST_TILE] & TLMM_INTR_RAW_STATUS_EN) &&
	    (model.intr_cfg[IRQ_TEST_TILE] & TLMM_INTR_ENABLE) &&
	    !(model.intr_cfg[IRQ_TEST_TILE] & (TLMM_INTR_POLARITY | TLMM_INTR_DETECTION_MASK)),
	    "tile routed KPSS+raw, level-low, enabled: %#x", model.intr_cfg[IRQ_TEST_TILE]);
	CHECK(scm_words[6] & (1u << 16), "spi_cfg208 set through SCM: %#x", scm_words[6]); /* (INTID 240's word) */
	begin();
	event(1, ACTION_PRESS, 540, 1170, 0);
	model.intr_status[IRQ_TEST_TILE] = 1;
	int_line(false);
	irq_raise();
	WAIT_FOR(posts >= 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
	CHECK(irq_handler_n == 1, "%u handler deliveries", irq_handler_n);
	CHECK(model.intr_status[IRQ_TEST_TILE] == 0, "the latch was acked: %#x", model.intr_status[IRQ_TEST_TILE]);
	WAIT_FOR(!sec_ts_irq_pending(), 500);
	CHECK(!sec_ts_irq_pending(), "pending cleared by the drain");
	CHECK(!irq_masked, "unmasked after the drain (and still only unmasked while waiting)");
	quiesce();
	CHECK(!(model.intr_cfg[IRQ_TEST_TILE] & TLMM_INTR_ENABLE), "quiesce disabled the tile: %#x",
	    model.intr_cfg[IRQ_TEST_TILE]);
	return failures != 0;
}

/* dirconn LEVEL_LOW coherent as the thread drives it: spi_cfg bit25 SET first, PDC pin 57 cfg
 * whole-word 0 second, GIC level attach third, PDC enable only at unmask; three edges raised
 * while masked coalesce to one delivery and one wake, then drain re-enables and unmasks */
static int
irq_edges_coalesce_to_one_wake(void)
{
	phone("phone-sec");
	pdc_cfg[57] = 0xffffffffu;      /* (whole-word 0 must clear every bit, not an RMW) */
	scm_words[16] = 1u;             /* (another SPI's bit: the SET must preserve it) */
	pdc_enable[1] = 1u << 3;        /* (another pin's enable bit: likewise) */
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_DIRCONN) == 0, "the dirconn route inits");
	CHECK(irq_attach_n == 1 && irq_intid == SEC_TS_TOUCH_INTID_DIRCONN && !irq_edge && irq_masked,
	    "level attach of INTID %u, masked (%u attached, %u, edge %d, masked %d)", SEC_TS_TOUCH_INTID_DIRCONN,
	    irq_attach_n, irq_intid, irq_edge, irq_masked);
	CHECK(pdc_cfg[57] == 0, "pin 57 cfg whole-word LEVEL_LOW 0: %#x", pdc_cfg[57]);
	CHECK(scm_words[16] == (1u | (1u << 25)), "spi_cfg569 bit25 set through SCM, others kept: %#x",
	    scm_words[16]);             /* (INTID 569's word at 0x17c00130) */
	CHECK(!(pdc_enable[1] & (1u << 25)) && (pdc_enable[1] & (1u << 3)),
	    "pin 57 not enabled before unmask, other bit kept: %#x", pdc_enable[1]);
	CHECK(seq_scm569 != 0 && seq_scm569 < seq_pdc_cfg57 && seq_pdc_cfg57 < seq_attach569 && seq_pdc_enable57 == 0,
	    "order spi_cfg(%u) < PDC cfg(%u) < GIC attach(%u), enable at unmask only (%u)",
	    seq_scm569, seq_pdc_cfg57, seq_attach569, seq_pdc_enable57);
	CHECK(model.intr_cfg[IRQ_TEST_TILE] == 0, "no TLMM intr writes on the dirconn path: %#x",
	    model.intr_cfg[IRQ_TEST_TILE]);
	CHECK(logged("touch interrupt attached: INTID 569"), "dirconn success said: %s", log_text);
	CHECK(pdc_elsewhere == 0, "%u PDC accesses outside the block", pdc_elsewhere);
	irq_raise();
	irq_raise();
	irq_raise();
	CHECK(irq_handler_n == 0 && irq_latched == 3, "three edges latched while masked (%u delivered, %u latched)",
	    irq_handler_n, irq_latched);
	CHECK(sec_ts_irq_wait(POLL_FALLBACK_MS) == true, "the waiter wakes");
	CHECK(irq_handler_n == 1 && irq_handler_count == 1 && sec_ts_irq_pending(),
	    "one delivery, counter incremented, pending latched (%u, %u)", irq_handler_n, irq_handler_count);
	CHECK(irq_masked && !(pdc_enable[1] & (1u << 25)), "masked by the handler: GIC and PDC enable both off");
	CHECK(seq_pdc_enable57 > seq_attach569, "PDC enable (%u) only after GIC attach (%u)",
	    seq_pdc_enable57, seq_attach569);
	int_line(true);                 /* (the stack read: the line is quiet again) */
	sec_ts_irq_drained();
	CHECK(irq_handler_n == 1 && !sec_ts_irq_pending() && !irq_masked, "drained and unmasked, still one delivery");
	CHECK((pdc_enable[1] & (1u << 25)) && (pdc_enable[1] & (1u << 3)),
	    "drain re-enabled pin 57 at unmask, other bit kept: %#x", pdc_enable[1]);
	return failures != 0;
}

/* dirconn enable lifecycle end to end: no enable at init, enable at the first unmask (drain or
 * wait), cleared by the handler's mask and by quiesce, no TLMM intr writes anywhere on the path */
static int
irq_dirconn_coherent_sequence(void)
{
	phone("phone-sec");
	pdc_cfg[57] = 0x77777777u;
	pdc_enable[1] = 1u << 3;
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_DIRCONN) == 0, "the dirconn route inits");
	CHECK(pdc_cfg[57] == 0 && (scm_words[16] & (1u << 25)), "cfg whole-word 0, spi_cfg bit25 set");
	CHECK(!(pdc_enable[1] & (1u << 25)), "pin 57 disabled after init (enable belongs to unmask)");
	CHECK(logged("touch interrupt attached: INTID 569, PDC pin 57, cfg 0"), "success said with INTID 569: %s",
	    log_text);
	sec_ts_irq_drained();           /* (the thread's first unmask after a read) */
	CHECK((pdc_enable[1] & (1u << 25)) && (pdc_enable[1] & (1u << 3)) && !irq_masked,
	    "unmask enabled pin 57 (GIC unmasked too, other bit kept): enable %#x, masked %d",
	    pdc_enable[1], irq_masked);
	CHECK(seq_pdc_enable57 > seq_attach569, "enable (%u) after attach (%u)", seq_pdc_enable57, seq_attach569);
	irq_raise();                    /* (unmasked: delivered at once) */
	CHECK(irq_handler_n == 1 && irq_handler_count == 1 && sec_ts_irq_pending() && irq_masked &&
	    !(pdc_enable[1] & (1u << 25)), "handler masked GIC and cleared PDC enable, counter at 1");
	sec_ts_irq_drained();
	CHECK((pdc_enable[1] & (1u << 25)) && !sec_ts_irq_pending() && !irq_masked, "drain re-enabled and unmasked");
	sec_ts_irq_quiesce();
	CHECK(irq_masked && !(pdc_enable[1] & (1u << 25)) && !sec_ts_irq_pending(),
	    "quiesce masked and disabled pin 57");
	CHECK(model.intr_cfg[IRQ_TEST_TILE] == 0 && model.intr_status[IRQ_TEST_TILE] == 0,
	    "no TLMM intr writes on the dirconn path (cfg %#x, status %#x)",
	    model.intr_cfg[IRQ_TEST_TILE], model.intr_status[IRQ_TEST_TILE]);
	CHECK(pdc_elsewhere == 0, "%u PDC accesses outside the block", pdc_elsewhere);
	return failures != 0;
}

/* dirconn fail-closed on a cfg readback mismatch: spi_cfg already set (order), then no attach,
 * route NONE, polling said -- and the PDC was never enabled */
static int
irq_dirconn_cfg_readback_mismatch(void)
{
	phone("phone-sec");
	pdc_cfg_broken = true;
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_DIRCONN) != 0, "a cfg readback mismatch fails the init");
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_attach_n == 0,
	    "route NONE, nothing attached (route %d, %u)", (int)sec_ts_irq_route(), irq_attach_n);
	CHECK(logged("the dirconn interrupt's PDC type would not read back: polling"),
	    "mismatch said: %s", log_text);
	CHECK((scm_words[16] & (1u << 25)) && seq_scm569 != 0 && seq_scm569 < seq_pdc_cfg57,
	    "spi_cfg set before the failing cfg write: word %#x, seq %u < %u", scm_words[16], seq_scm569, seq_pdc_cfg57);
	CHECK(!(pdc_enable[1] & (1u << 25)), "pin 57 never enabled: %#x", pdc_enable[1]);
	return failures != 0;
}

/* dirconn fail-closed on an enable readback mismatch at unmask time: init was clean, the first
 * wait's enable does not read back, so the route drops to NONE masked and polling */
static int
irq_dirconn_enable_readback_mismatch(void)
{
	phone("phone-sec");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_DIRCONN) == 0, "the dirconn route inits");
	pdc_enable_broken = true;       /* (the enable write will not read back) */
	CHECK(sec_ts_irq_wait(POLL_MS) == false, "the waiter declines after the enable mismatch");
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_masked,
	    "route NONE, GIC masked (route %d, masked %d)", (int)sec_ts_irq_route(), irq_masked);
	CHECK(logged("the dirconn interrupt's PDC enable would not read back: polling"),
	    "mismatch said: %s", log_text);
	CHECK(!(pdc_enable[1] & (1u << 25)), "PDC enable left cleared: %#x", pdc_enable[1]);
	return failures != 0;
}

/* quiesce with a latch pending: pending dropped, route masked and disabled, the waiter declines and
 * nothing posts -- driver-level here, as hakios_sec_ts_quiesce() calls sec_ts_irq_quiesce() after
 * setting leaving (a run's end with a route on is its spin's neighbor, not its replacement) */
static int
irq_quiesce_with_pending_posts_nothing(void)
{
	unsigned before;

	phone("phone-sec");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_AGGREGATOR) == 0, "the aggregator route inits");
	model.intr_status[IRQ_TEST_TILE] = 1;
	irq_raise();                    /* (latched: masked since init) */
	CHECK(sec_ts_irq_wait(POLL_FALLBACK_MS) == true && sec_ts_irq_pending(), "a latch is pending");
	before = posts;
	sec_ts_irq_quiesce();
	CHECK(irq_masked && !sec_ts_irq_pending() && !(model.intr_cfg[IRQ_TEST_TILE] & TLMM_INTR_ENABLE),
	    "masked, pending dropped, tile disabled");
	CHECK(sec_ts_irq_wait(POLL_MS) == false, "the waiter declines after quiesce");
	CHECK(posts == before, "%u posts across quiesce", posts - before);
	irq_raise();                    /* (a late delivery attempt: latched under the mask) */
	CHECK(sec_ts_irq_wait(POLL_MS) == false && posts == before && irq_handler_n == 1,
	    "nothing delivered or posted after quiesce (%u posts, %u deliveries)", posts, irq_handler_n);
	return failures != 0;
}

static int
irq_double_init_rejected(void)
{
	phone("phone-sec");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_AGGREGATOR) == 0, "the first init takes");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_AGGREGATOR) != 0, "the second aggregator init is rejected");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_DIRCONN) != 0, "a dirconn init after it is rejected");
	CHECK(sec_ts_irq_init(SEC_TS_IRQ_ROUTE_NONE) != 0, "a NONE init after it is rejected");
	CHECK(irq_attach_n == 1 && sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_AGGREGATOR,
	    "still the one attach on the aggregator route (%u, route %d)", irq_attach_n, (int)sec_ts_irq_route());
	return failures != 0;
}

/* the thread's own ask, driven by boot_args as a boot gives them: no touch_irq= is NONE/polling */
static int
touch_irq_absent_defaults_to_none(void)
{
	phone("phone-sec");
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready"), 5000);
	WAIT_FOR(irq_initialized, 2000);
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_attach_n == 0,
	    "absent touch_irq= is NONE, nothing attached (route %d, %u attached)", (int)sec_ts_irq_route(), irq_attach_n);
	quiesce();
	return failures != 0;
}

static int
touch_irq_1_selects_the_aggregator(void)
{
	phone("phone-sec");
	fake_delay_divisor = 1;
	event(1, ACTION_PRESS, 540, 1170, 0);
	start("touchscreen=1 touch_irq=1");
	WAIT_FOR(logged("touch screen ready"), 5000);
	WAIT_FOR(irq_initialized, 2000);
#ifdef SEC_TS_IRQ_TILE
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_AGGREGATOR && irq_attach_n == 1 &&
	    irq_intid == SEC_TS_TOUCH_INTID_AGGREGATOR,
	    "touch_irq=1 attached the aggregator (route %d, %u at %u)", (int)sec_ts_irq_route(), irq_attach_n, irq_intid);
#else
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_attach_n == 0 &&
	    logged("the aggregator interrupt route has no tile"),
	    "touch_irq=1 without a tile failed closed to polling: %s", log_text);
	WAIT_FOR(posts >= 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
#endif
	quiesce();
	return failures != 0;
}

static int
touch_irq_2_selects_dirconn(void)
{
	phone("phone-sec");
	fake_delay_divisor = 1;
	event(1, ACTION_PRESS, 540, 1170, 0);
	start("touchscreen=1 touch_irq=2");
	WAIT_FOR(logged("touch screen ready"), 5000);
	WAIT_FOR(irq_initialized, 2000);
#ifdef SEC_TS_HAVE_DIRCONN
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_DIRCONN && irq_attach_n == 1 &&
	    irq_intid == SEC_TS_TOUCH_INTID_DIRCONN,
	    "touch_irq=2 attached dirconn (route %d, %u at %u)", (int)sec_ts_irq_route(), irq_attach_n, irq_intid);
#else
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_attach_n == 0 &&
	    logged("the dirconn interrupt route has no PDC bases"),
	    "touch_irq=2 without PDC bases failed closed to polling: %s", log_text);
	WAIT_FOR(posts >= 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
#endif
	quiesce();
	return failures != 0;
}

static int
touch_irq_garbage_falls_back_to_polling(void)
{
	phone("phone-sec");
	fake_delay_divisor = 1;
	event(1, ACTION_PRESS, 540, 1170, 0);
	start("touchscreen=1 touch_irq=9");
	WAIT_FOR(logged("touch screen ready"), 5000);
	WAIT_FOR(irq_initialized, 2000);
	CHECK(sec_ts_irq_route() == SEC_TS_IRQ_ROUTE_NONE && irq_attach_n == 0 &&
	    logged("sec_ts: touch_irq=9 is not 0, 1 or 2: polling"),
	    "touch_irq=9 said and fell back to NONE: %s", log_text);
	WAIT_FOR(posts >= 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
	quiesce();
	return failures != 0;
}

/* aggregator constants, pure arithmetic: with no supplies pre-defined the driver's own tile default
 * (gpio9's NORTH tile) must land on its proven intr_cfg word, and the shared spi_cfg base on INTID
 * 240's word; with the test's supply pre-defined, that supply still wins over the default */
static int
irq_real_constants_arithmetic(void)
{
	phone("phone-sec");
#ifdef SEC_TS_TEST_NO_IRQ_SUPPLIES
	CHECK(SEC_TS_IRQ_TILE == 0x509UL, "the driver's default tile is gpio9's NORTH tile: %#lx",
	    (unsigned long)SEC_TS_IRQ_TILE);
	CHECK(0x03400000UL + 0x1000UL * SEC_TS_IRQ_TILE + 8 == 0x03909008UL,
	    "tile 0x509's intr_cfg word: %#lx", (unsigned long)(0x03400000UL + 0x1000UL * SEC_TS_IRQ_TILE + 8));
#else
	CHECK(SEC_TS_IRQ_TILE == IRQ_TEST_TILE, "the supplied tile still wins over the driver's default: %#lx",
	    (unsigned long)SEC_TS_IRQ_TILE);
#endif
	CHECK(SEC_TS_SPI_CFG == 0x17c000f0UL &&
	    SEC_TS_SPI_CFG + (((SEC_TS_TOUCH_INTID_AGGREGATOR - 32) / 32) * 4) == 0x17c00108UL,
	    "INTID %u's spi_cfg word at the shared base: %#lx", SEC_TS_TOUCH_INTID_AGGREGATOR,
	    (unsigned long)(SEC_TS_SPI_CFG + (((SEC_TS_TOUCH_INTID_AGGREGATOR - 32) / 32) * 4)));
#ifdef SEC_TS_TEST_NO_IRQ_SUPPLIES
	CHECK(SEC_TS_PDC == 0xb220000UL && SEC_TS_PDC_SPI_CFG == SEC_TS_SPI_CFG,
	    "the driver's default PDC and shared spi_cfg: %#lx, %#lx",
	    (unsigned long)SEC_TS_PDC, (unsigned long)SEC_TS_PDC_SPI_CFG);
	CHECK(SEC_TS_PDC + 0x110UL + 4UL * 57 == 0xb2201f4UL && SEC_TS_PDC + 0x10UL + 4UL == 0xb220014UL,
	    "PDC pin 57 cfg/enable words: %#lx, %#lx",
	    (unsigned long)(SEC_TS_PDC + 0x110UL + 4UL * 57), (unsigned long)(SEC_TS_PDC + 0x10UL + 4UL));
#else
	CHECK(SEC_TS_PDC == IRQ_TEST_PDC_BASE && SEC_TS_PDC_SPI_CFG == 0x17c000f0UL,
	    "the supplied PDC/spi_cfg still win over the driver's defaults: %#lx, %#lx",
	    (unsigned long)SEC_TS_PDC, (unsigned long)SEC_TS_PDC_SPI_CFG);
#endif
	CHECK(SEC_TS_PDC_SPI_CFG + (((SEC_TS_TOUCH_INTID_DIRCONN - 32) / 32) * 4) == 0x17c00130UL,
	    "INTID %u's spi_cfg word (bit 25) at the shared base: %#lx", SEC_TS_TOUCH_INTID_DIRCONN,
	    (unsigned long)(SEC_TS_PDC_SPI_CFG + (((SEC_TS_TOUCH_INTID_DIRCONN - 32) / 32) * 4)));
	return failures != 0;
}

/* the thread's TLMM mapping is wide enough for the NORTH tile page the aggregator route touches */
static int
irq_tlmm_map_widened(void)
{
	phone("phone-sec");
	fake_delay_divisor = 1;
	start("touchscreen=1 touch_irq=1");
	WAIT_FOR(logged("touch screen ready"), 5000);
	WAIT_FOR(irq_initialized, 2000);
	CHECK(tlmm_map_size >= 0x510000UL, "the TLMM mapping covers the NORTH tile page: %#lx",
	    (unsigned long)tlmm_map_size);
	quiesce();
	return failures != 0;
}

static int
fw_versions_tokened_and_ready(void)
{
	phone("phone-sec");
	device.reg[REG_FW_CORE] = 0x05;
	device.reg[REG_FW_CORE + 1] = 0x06;
	device.reg[REG_FW_CORE + 2] = 0x07;
	device.reg[REG_FW_CORE + 3] = 0x08;
	device.reg[REG_FW_PARA + 3] = 0x09;
	device.reg[REG_FW_IMG + 3] = 0x0a;	/* (the three version registers are adjacent: one sequential memory) */
	device.reg[REG_TS_STATUS + 1] = 2;        /* (TOUCH system mode) */
	stage_one_finger();
	begin();
	CHECK(logged("touch: fw img 0708090a core 05060708 para 06070809 boot 0x20"), "the fw token: %s", log_text);
	WAIT_FOR(posts >= 3, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(540, 4096), scaled(1170, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(600, 4096), scaled(1300, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(700, 4096), scaled(1500, 4096));
	quiesce();
	return failures != 0;
}

static int
boot_mode_refused_after_fw_token(void)
{
	phone("phone-sec");
	device.reg[REG_BOOT] = 0x10;
	device.reg[REG_FW_CORE] = 0x05;
	device.reg[REG_FW_CORE + 1] = 0x06;
	device.reg[REG_FW_CORE + 2] = 0x07;
	device.reg[REG_FW_CORE + 3] = 0x08;
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen unavailable"), 5000);
	CHECK(logged("touch: fw img 07080000 core 05060708 para 06070800 boot 0x10"), "the fw token: %s", log_text);
	CHECK(logged("in boot mode"), "the boot-mode refusal: %s", log_text);
	no_posts("boot mode");
	return failures != 0;
}

static int
flash_mode_refused_after_fw_token(void)
{
	phone("phone-sec");
	device.reg[REG_TS_STATUS + 1] = 4;        /* (FLASH system mode, app firmware running) */
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen unavailable"), 5000);
	CHECK(logged("touch: fw img 00000000 core 00000000 para 00000000 boot 0x20"), "the fw token: %s", log_text);
	CHECK(logged("in flash mode"), "the flash-mode refusal: %s", log_text);
	no_posts("flash mode");
	return failures != 0;
}

static int
palm_and_wet_post_with_their_kind(void)
{
	phone("phone-sec");
	event_typed(1, ACTION_PRESS, 100, 200, 5, 5);	/* (a palm: the vendor's type 5) */
	event_typed(1, ACTION_MOVE, 110, 210, 4, 5);
	event_typed(1, ACTION_RELEASE, 120, 220, 3, 5);
	event_typed(2, ACTION_PRESS, 300, 400, 2, 6);	/* (a wet finger: type 6) */
	event_typed(2, ACTION_MOVE, 310, 410, 1, 6);
	event_typed(2, ACTION_RELEASE, 320, 420, 0, 6);
	begin();
	WAIT_FOR(posts >= 6, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(110, 4096), scaled(210, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(120, 4096), scaled(220, 4096));
	post_is(3, HAKIOS_TOUCH_DOWN, 1, scaled(300, 4096), scaled(400, 4096));
	post_is(4, HAKIOS_TOUCH_MOVE, 1, scaled(310, 4096), scaled(410, 4096));
	post_is(5, HAKIOS_TOUCH_UP, 1, scaled(320, 4096), scaled(420, 4096));
	post_kind_is(0, HAKIOS_TOUCH_KIND_PALM);
	post_kind_is(1, HAKIOS_TOUCH_KIND_PALM);
	post_kind_is(2, HAKIOS_TOUCH_KIND_PALM);
	post_kind_is(3, HAKIOS_TOUCH_KIND_WET);
	post_kind_is(4, HAKIOS_TOUCH_KIND_WET);
	post_kind_is(5, HAKIOS_TOUCH_KIND_WET);
	CHECK(logged("touch: type 1 palm/wet"), "the palm kind tokened: %s", log_text);
	CHECK(logged("touch: type 2 palm/wet"), "the wet kind tokened: %s", log_text);
	quiesce();
	return failures != 0;
}

static int
glove_posts_as_glove_kind(void)
{
	phone("phone-sec");
	event_typed(1, ACTION_PRESS, 100, 200, 2, 3);	/* (a gloved finger: the vendor's type 3) */
	event_typed(1, ACTION_MOVE, 110, 210, 1, 3);
	event_typed(1, ACTION_RELEASE, 120, 220, 0, 3);
	begin();
	WAIT_FOR(posts >= 3, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(110, 4096), scaled(210, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(120, 4096), scaled(220, 4096));
	post_kind_is(0, HAKIOS_TOUCH_KIND_GLOVE);
	post_kind_is(1, HAKIOS_TOUCH_KIND_GLOVE);
	post_kind_is(2, HAKIOS_TOUCH_KIND_GLOVE);
	CHECK(logged("touch: type 3 palm/wet"), "the glove kind tokened: %s", log_text);
	quiesce();
	return failures != 0;
}

static int
garbage_type_clamps_to_normal_kind(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 2);		/* (a normal finger) */
	event_typed(2, ACTION_PRESS, 300, 400, 1, 8);	/* (a jig: not a finger, posts nothing) */
	event_typed(1, ACTION_RELEASE, 130, 230, 0, 9);	/* (a type the vendor does not name: the lift clamps to normal) */
	begin();
	WAIT_FOR(posts >= 2, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(130, 4096), scaled(230, 4096));
	post_kind_is(0, HAKIOS_TOUCH_KIND_NORMAL);
	post_kind_is(1, HAKIOS_TOUCH_KIND_NORMAL);
	CHECK(posts == 2, "%u posts: the jig was not a finger", posts);
	quiesce();
	return failures != 0;
}

static int
five_fingers_down_move_up(void)
{
	phone("phone-sec");
	for (unsigned i = 1; i <= 5; i++) {
		event(i, ACTION_PRESS, 100 * i, 200 * i, 5 - i);
	}
	for (unsigned i = 1; i <= 5; i++) {
		event(i, ACTION_MOVE, 100 * i + 10, 200 * i + 10, 5 - i);
	}
	for (unsigned i = 5; i >= 1; i--) {
		event(i, ACTION_RELEASE, 100 * i + 20, 200 * i + 20, i - 1);
	}
	begin();
	WAIT_FOR(posts >= 15, 3000);
	for (unsigned i = 0; i < 5; i++) {
		post_is(i, HAKIOS_TOUCH_DOWN, i, scaled(100 * (i + 1), 4096), scaled(200 * (i + 1), 4096));
		post_is(5 + i, HAKIOS_TOUCH_MOVE, i, scaled(100 * (i + 1) + 10, 4096), scaled(200 * (i + 1) + 10, 4096));
		post_is(14 - i, HAKIOS_TOUCH_UP, i, scaled(100 * (i + 1) + 20, 4096), scaled(200 * (i + 1) + 20, 4096));
	}
	CHECK(posts == 15, "%u posts: five fingers down, moving and up", posts);
	quiesce();
	return failures != 0;
}

static int
an_id_is_reused_only_after_its_up(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 4);
	event(2, ACTION_PRESS, 300, 400, 3);
	event(1, ACTION_RELEASE, 100, 200, 2);
	event(1, ACTION_PRESS, 500, 600, 1);
	event(1, ACTION_RELEASE, 500, 600, 0);
	begin();
	WAIT_FOR(posts >= 5, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_DOWN, 1, scaled(300, 4096), scaled(400, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(3, HAKIOS_TOUCH_DOWN, 0, scaled(500, 4096), scaled(600, 4096));
	post_is(4, HAKIOS_TOUCH_UP, 0, scaled(500, 4096), scaled(600, 4096));
	CHECK(posts == 5, "%u posts: an id posts nothing between its up and its next down", posts);
	quiesce();
	return failures != 0;
}

static int
palm_on_second_contact_keeps_first_kind(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 5);
	event_typed(2, ACTION_PRESS, 300, 400, 4, 5);
	event(1, ACTION_MOVE, 110, 210, 3);
	event_typed(2, ACTION_MOVE, 310, 410, 2, 5);
	event(1, ACTION_RELEASE, 110, 210, 1);
	event_typed(2, ACTION_RELEASE, 310, 410, 0, 5);
	begin();
	WAIT_FOR(posts >= 6, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_DOWN, 1, scaled(300, 4096), scaled(400, 4096));
	post_is(2, HAKIOS_TOUCH_MOVE, 0, scaled(110, 4096), scaled(210, 4096));
	post_is(3, HAKIOS_TOUCH_MOVE, 1, scaled(310, 4096), scaled(410, 4096));
	post_is(4, HAKIOS_TOUCH_UP, 0, scaled(110, 4096), scaled(210, 4096));
	post_is(5, HAKIOS_TOUCH_UP, 1, scaled(310, 4096), scaled(410, 4096));
	post_kind_is(0, HAKIOS_TOUCH_KIND_NORMAL);
	post_kind_is(1, HAKIOS_TOUCH_KIND_PALM);
	post_kind_is(2, HAKIOS_TOUCH_KIND_NORMAL);
	post_kind_is(3, HAKIOS_TOUCH_KIND_PALM);
	post_kind_is(4, HAKIOS_TOUCH_KIND_NORMAL);
	post_kind_is(5, HAKIOS_TOUCH_KIND_PALM);
	CHECK(posts == 6, "%u posts: kind stays with its own contact", posts);
	quiesce();
	return failures != 0;
}

static int
queue_full_status_releases_every_finger(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 2);
	event(2, ACTION_PRESS, 300, 400, 1);
	event_status(1, 1, 0, 0);
	begin();
	WAIT_FOR(posts >= 4, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_DOWN, 1, scaled(300, 4096), scaled(400, 4096));
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(3, HAKIOS_TOUCH_UP, 1, scaled(300, 4096), scaled(400, 4096));
	CHECK(posts == 4, "%u posts: the queue-full status lifted both fingers", posts);
	CHECK(logged("queue is full"), "the queue-full status tokened: %s", log_text);
	quiesce();
	return failures != 0;
}

static int
boot_complete_status_releases_and_other_status_is_inert(void)
{
	phone("phone-sec");
	event_status(2, 1, 0, 2);
	event(1, ACTION_PRESS, 100, 200, 1);
	event_status(2, 0, 0x20, 0);
	begin();
	WAIT_FOR(posts >= 2, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(100, 4096), scaled(200, 4096));
	CHECK(posts == 2, "%u posts: only the boot-complete status acted", posts);
	CHECK(logged("completed a boot"), "the boot-complete status tokened: %s", log_text);
	quiesce();
	return failures != 0;
}

static int
report_fields_tokened_raw(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 1);
	event_fields(42, 7, 3, 9, 200);
	event(1, ACTION_MOVE, 110, 210, 0);
	event_fields(43, 8, 4, 10, 201);
	begin();
	WAIT_FOR(posts >= 2, 3000);
	CHECK(logged("touch: report fields finger 0 pressure 42 major 7 minor 3 noise 9 max-strength 200"),
		"the raw report fields tokened: %s", log_text);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(110, 4096), scaled(210, 4096));
	CHECK(posts == 2, "%u posts: the fields rode along, nothing extra", posts);
	quiesce();
	return failures != 0;
}

static int
a_short_stack_posts_only_what_arrived(void)
{
	phone("phone-sec");
	event(1, ACTION_PRESS, 100, 200, 2);
	event(1, ACTION_RELEASE, 110, 210, 0);
	begin();
	WAIT_FOR(posts >= 2, 3000);
	usleep(50000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(110, 4096), scaled(210, 4096));
	CHECK(posts == 2, "%u posts: the missing tail posted nothing", posts);
	quiesce();
	return failures != 0;
}

static int
touch_functions_tokened_with_glove_bit(void)
{
	phone("phone-sec");
	device.reg[0x30] = 0xe9;
	device.reg[0x31] = 0x00;
	stage_one_finger();
	begin();
	CHECK(logged("touch: functions e900, glove bit 1, prox bit 1"), "the functions token: %s", log_text);
	WAIT_FOR(posts >= 3, 3000);
	CHECK(posts == 3, "%u posts: reading the bitmask stopped nothing", posts);
	quiesce();
	return failures != 0;
}

static int
wetmode_and_charger_tokened(void)
{
	phone("phone-sec");
	device.reg[0x3b] = 0x01;
	device.reg[0x32] = 0x04;
	stage_one_finger();
	begin();
	CHECK(logged("touch: wetmode 01"), "the wetmode token: %s", log_text);
	CHECK(logged("touch: charger 04"), "the charger token: %s", log_text);
	WAIT_FOR(posts >= 3, 3000);
	CHECK(posts == 3, "%u posts: reading both stopped nothing", posts);
	quiesce();
	return failures != 0;
}

static int
doubletap_wakeup_report_tokened_not_posted(void)
{
	phone("phone-sec");
	event_gesture(1, 1, 6, 12, 0x48, 0, 1);
	event(1, ACTION_PRESS, 100, 200, 0);
	begin();
	WAIT_FOR(posts >= 1, 3000);
	usleep(50000);
	CHECK(logged("touch: wakeup report type 1 gesture 1 x 100 y 200"), "the wakeup token: %s", log_text);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 4096), scaled(200, 4096));
	CHECK(posts == 1, "%u posts: the wakeup report posted no contact", posts);
	quiesce();
	return failures != 0;
}

static int
unknown_gesture_type_tokened_not_posted(void)
{
	phone("phone-sec");
	event_gesture(9, 7, 0, 0, 0, 0, 0);
	begin();
	no_posts("an unknown gesture type");
	CHECK(logged("touch: wakeup report type 9 gesture 7"), "the unknown-type token: %s", log_text);
	quiesce();
	return failures != 0;
}

static int
a_truncated_wakeup_stack_posts_nothing(void)
{
	phone("phone-sec");
	event_gesture(1, 1, 6, 12, 0x48, 0, 2);
	begin();
	no_posts("a wakeup report whose stack ends early");
	CHECK(logged("touch: wakeup report type 1 gesture 1 x 100 y 200"), "the one arrived report tokened: %s", log_text);
	quiesce();
	return failures != 0;
}

static const struct { const char *name; int (*run)(void); } scenarios[] = {
	{ "nothing_without_the_boot_argument", nothing_without_the_boot_argument },
	{ "a_look_reads_and_powers_nothing", a_look_reads_and_powers_nothing },
	{ "ready_powers_and_reads_a_finger", ready_powers_and_reads_a_finger },
	{ "several_fingers", several_fingers },
	{ "a_lift_is_a_lift_of_any_type", a_lift_is_a_lift_of_any_type },
	{ "the_run_ends_during_bring_up", the_run_ends_during_bring_up },
	{ "an_empty_stack_posts_nothing", an_empty_stack_posts_nothing },
	{ "an_invalid_event_clears_the_stack", an_invalid_event_clears_the_stack },
	{ "an_overflow_clears_the_stack", an_overflow_clears_the_stack },
	{ "the_pins_the_other_way_round", the_pins_the_other_way_round },
	{ "a_chip_that_stops_answering", a_chip_that_stops_answering },
	{ "the_bus_is_given_back_at_the_end", the_bus_is_given_back_at_the_end },
	{ "an_idle_high_line_reads_no_events", an_idle_high_line_reads_no_events },
	{ "a_late_line_delivers_within_a_tick", a_late_line_delivers_within_a_tick },
	{ "a_stuck_high_line_still_delivers_on_the_fallback", a_stuck_high_line_still_delivers_on_the_fallback },
	{ "irq_none_is_pure_polling", irq_none_is_pure_polling },
	{ "an_irq_level_event_drains_and_unmasks", an_irq_level_event_drains_and_unmasks },
	{ "irq_edges_coalesce_to_one_wake", irq_edges_coalesce_to_one_wake },
	{ "irq_dirconn_coherent_sequence", irq_dirconn_coherent_sequence },
	{ "irq_dirconn_cfg_readback_mismatch", irq_dirconn_cfg_readback_mismatch },
	{ "irq_dirconn_enable_readback_mismatch", irq_dirconn_enable_readback_mismatch },
	{ "irq_quiesce_with_pending_posts_nothing", irq_quiesce_with_pending_posts_nothing },
	{ "irq_double_init_rejected", irq_double_init_rejected },
	{ "touch_irq_absent_defaults_to_none", touch_irq_absent_defaults_to_none },
	{ "touch_irq_1_selects_the_aggregator", touch_irq_1_selects_the_aggregator },
	{ "touch_irq_2_selects_dirconn", touch_irq_2_selects_dirconn },
	{ "touch_irq_garbage_falls_back_to_polling", touch_irq_garbage_falls_back_to_polling },
	{ "irq_real_constants_arithmetic", irq_real_constants_arithmetic },
	{ "irq_tlmm_map_widened", irq_tlmm_map_widened },
	{ "fw_versions_tokened_and_ready", fw_versions_tokened_and_ready },
	{ "boot_mode_refused_after_fw_token", boot_mode_refused_after_fw_token },
	{ "flash_mode_refused_after_fw_token", flash_mode_refused_after_fw_token },
	{ "palm_and_wet_post_with_their_kind", palm_and_wet_post_with_their_kind },
	{ "glove_posts_as_glove_kind", glove_posts_as_glove_kind },
	{ "garbage_type_clamps_to_normal_kind", garbage_type_clamps_to_normal_kind },
	{ "five_fingers_down_move_up", five_fingers_down_move_up },
	{ "an_id_is_reused_only_after_its_up", an_id_is_reused_only_after_its_up },
	{ "palm_on_second_contact_keeps_first_kind", palm_on_second_contact_keeps_first_kind },
	{ "queue_full_status_releases_every_finger", queue_full_status_releases_every_finger },
	{ "boot_complete_status_releases_and_other_status_is_inert", boot_complete_status_releases_and_other_status_is_inert },
	{ "report_fields_tokened_raw", report_fields_tokened_raw },
	{ "a_short_stack_posts_only_what_arrived", a_short_stack_posts_only_what_arrived },
	{ "touch_functions_tokened_with_glove_bit", touch_functions_tokened_with_glove_bit },
	{ "wetmode_and_charger_tokened", wetmode_and_charger_tokened },
	{ "doubletap_wakeup_report_tokened_not_posted", doubletap_wakeup_report_tokened_not_posted },
	{ "unknown_gesture_type_tokened_not_posted", unknown_gesture_type_tokened_not_posted },
	{ "a_truncated_wakeup_stack_posts_nothing", a_truncated_wakeup_stack_posts_nothing },
};

int
main(int argc, char **argv)
{
	const char *wanted = argc > 1 ? argv[1] : NULL;

	if (wanted == NULL) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			puts(scenarios[i].name);
		}
		return 0;
	}
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(scenarios[i].name, wanted) == 0) {
			return scenarios[i].run();
		}
	}
	fprintf(stderr, "no scenario %s\n", wanted);
	return 2;
}
