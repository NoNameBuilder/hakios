/*
 * A Samsung SEC Y771 touch controller (the device tree's "sec,sec_ts"), on I2C, as a source of
 * touches for /dev/hakios-touch (sys/board/input.h). Where the chip is, its address, its interrupt,
 * its supplies and the largest coordinates it reports are the board's touch-i2c { } (board/board.h),
 * on a board that lists "touch-sec-ts".
 *
 * NOT RUN ON A PHONE: written from the vendor kernel's driver for this chip (drivers/input/touchscreen/
 * sec_ts/y771 in the A71's LineageOS 4.14 kernel) and run against a model of it only
 * (workbench/touch_sec_ts_test.c). Begin with touchscreen=-1.
 *
 *   I2C        done by hand (board/i2c_gpio.h) on the board's two pins, taken for each transaction and
 *              given back as they were found: this kernel drives no serial engine as I2C
 *   reports    the chip's event stack, read one event at a time (register 0x60, 16 bytes): a
 *              coordinate event carries a finger number, the action (press, move, release) and 12-bit
 *              x and y, and in bytes 6-7 the touch type (normal, glove, palm, wet: the vendor's ttype, posted as the sample's kind);
 *              the last byte's low five bits say how many more events are waiting
 *   panel info at identify (register 0x23, 13 bytes) read between the identity and the
 *              boot status, as the vendor driver's chip-info read does: per axis a nonzero
 *              register value replaces the board's largest coordinate with value - 1
 *              (sec,max_coords is likewise minus 1 there); a failed read keeps the board's
 *   power      DVDD switched by a PMIC GPIO through the SPMI arbiter (the board's touch-i2c { } dvdd:
 *              SPMI slave << 8 | the GPIO's peripheral) and, where the board names one, AVDD's switch
 *              on a pin of the SoC. There is no reset pin on this board: the chip's own power-on reset
 *              and its firmware in its own flash start it when DVDD comes up
 *   firmware   NOTHING IS UPLOADED. The vendor driver uploads a firmware image when the chip's version
 *              differs; this driver only reads, so a chip whose flash holds the A71's firmware is what
 *              it works on. At identify the firmware versions (img/core/para), the boot
 *              status and the touch status are tokened; a chip in boot mode (0x10) or in
 *              app mode but flash system mode is refused the same way, said and not used
 *
 * Timings: 10 ms after the supplies before the first read, then an identity read every 100 ms for a
 * second; the interrupt line is looked at 125 times a second, and the event stack is read when the
 * line is low -- and every 80 ms anyway, in case it never says.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static vm_offset_t tlmm;

/* the thread and the run's end (hakios_sec_ts_quiesce()), as board/ft5x06.c has them */
static bool leaving, busy, on_bus;
static bool started, powered;

HAKIOS_DEFINE_SAY(!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), __atomic_load_n(&leaving, __ATOMIC_SEQ_CST))

#define TLMM_PHYS               (hakios_board()->pins.tlmm)
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"

/* which pins, and where on the bus: the board's touch-i2c { } */
#define WIRED                   (&hakios_board()->touch_i2c)
#define PIN_SDA                 ((unsigned)WIRED->sda)
#define PIN_SCL                 ((unsigned)WIRED->scl)
#define PIN_INT                 ((unsigned)WIRED->interrupt)
#define PIN_RESET               ((unsigned)WIRED->reset)
#define PIN_AVDD                ((unsigned)WIRED->analog_enable)
#define HAS_AVDD                (WIRED->analog_enable >= 0)
#define ADDRESS                 (WIRED->address)

/* the chip's registers and what its events say (sec_ts.h in the vendor kernel) */
#define SEC_TS_CMD_SENSE_ON             0x10
#define SEC_TS_READ_ID                  0x52
#define SEC_TS_READ_PANEL_INFO          0x23
#define SEC_TS_READ_BOOT_STATUS         0x55
#define SEC_TS_READ_FW_VERSION          0xa3    /* core version, 4 bytes (sec_ts_fw.c save_version_of_ic) */
#define SEC_TS_READ_PARA_VERSION        0xa4    /* config version, 4 bytes */
#define SEC_TS_READ_IMG_VERSION         0xa5    /* image version, 4 bytes */
#define SEC_TS_READ_TS_STATUS           0xaf    /* 4 bytes; byte 1 is the system mode */
#define SEC_TS_READ_ONE_EVENT           0x60
#define SEC_TS_CMD_CLEAR_EVENT_STACK    0x62
#define SEC_TS_CMD_SET_TOUCHFUNCTION    0x30    /* two bytes: the touch-function bitmask (sec_ts.h) */
#define SEC_TS_BIT_SETFUNC_GLOVE          0x08    /* (1 << 3, sec_ts.h) */
#define SEC_TS_BIT_SETFUNC_PROXIMITY      0x80    /* (1 << 7, sec_ts.h) */
#define SEC_TS_CMD_SET_CHARGER_MODE       0x32    /* one byte: charger mode (sec_ts.h) */
#define SEC_TS_CMD_WET_MODE               0x3b    /* one byte: wet mode as the chip has it (sec_ts.h) */
#define SEC_TS_STATUS_BOOT_MODE         0x10
#define SEC_TS_STATUS_APP_MODE          0x20
#define SEC_TS_TOUCH_SYSTEM_MODE_FLASH  4       /* ts-status byte 1: TOUCH is 2 (sec_ts.h's enum) */
#define SEC_TS_EVENT_BUFF_SIZE          16
#define SEC_TS_MAX_EVENTS               31
#define SEC_TS_COORDINATE_EVENT         0
#define SEC_TS_STATUS_EVENT               1
#define SEC_TS_GESTURE_EVENT              2
#define SEC_TS_GESTURE_CODE_DOUBLE_TAP    1       /* (sec_ts.h SEC_TS_GESTURE_CODE_*) */
#define SEC_TS_GESTURE_CODE_SINGLE_TAP    4
#define SEC_TS_STYPE_ERR                  1       /* (sec_ts.h TYPE_STATUS_EVENT_ERR; INFO is 2) */
#define SEC_TS_STYPE_INFO                 2
#define SEC_TS_ACK_BOOT_COMPLETE          0x00    /* status_id (sec_ts.h SEC_TS_ACK_*) */
#define SEC_TS_ACK_WET_MODE               0x01    /* status_id (sec_ts.h SEC_TS_ACK_WET_MODE) */
#define SEC_TS_ERR_EVENT_QUEUE_FULL       0x01
#define SEC_TS_ACTION_PRESS             1
#define SEC_TS_ACTION_MOVE              2
#define SEC_TS_ACTION_RELEASE           3
#define SEC_TS_TOUCHTYPE_NORMAL           0       /* (sec_ts.h: the rest are what a coordinate event's bytes 6-7 carry) */
#define SEC_TS_TOUCHTYPE_GLOVE            3
#define SEC_TS_TOUCHTYPE_PALM             5
#define SEC_TS_TOUCHTYPE_WET              6

#define POLL_MS                 8       /* the interrupt line is looked at 125 times a second */
#define POLL_FALLBACK_MS        80      /* ... and the event stack is read anyway this often */
#define SUPPLY_SETTLE_MS        10
#define IDENTITY_TRIES          10
#define IDENTITY_GAP_MS         100
#define TROUBLE_READS           375     /* three seconds without a readable event: the polling ends */

/* ---- the touch interrupt, when a route is on (the default is none: the polling above) ------------------
 *
 * Follows board/bt_wcn6750.c: its handler masks then thread_wakeup()s (:772-775), its wait is
 * assert_wait_deadline() + unmask + clear_wait()/thread_block() (:807-813), and its level attach is
 * gic_v3_spi_attach(..., false, ...) then mask (:1519, :1523). A handler never posts a touch
 * (sys/board/input.h: posting is thread-only): it masks, latches pending, and wakes the thread.
 *
 * A route is supplied, never derived, and only a device readback may supply one:
 *   SEC_TS_IRQ_TILE <tile>   the aggregator route's tile, as a constant. DOC-SILENT: board/tlmm.h's
 *                            helpers take a tile and no pin->tile rule is known beyond gpio9's tile
 *                            (tlmm.h:62-65), so no math from PIN_INT is invented here (the touchirq
 *                            skeleton's TOUCHIRQ_TILE precedent).
 *   SEC_TS_PDC and SEC_TS_PDC_SPI_CFG   the dirconn route's bases, as board/pdc.h:33-38
 *                            requires of its includer. No board field names the PDC block (board.h's
 *                            pins { } is tlmm only), so there is no board value to take either from here.
 * The aggregator's tile and the dirconn's bases are now supplied in-file below (their #ifndef
 * defaults, proven stock constants), so both routes are complete in the default kernel build; a
 * route whose readback fails still fails closed to polling. SEC_TS_IRQ_DEFAULT_ROUTE is what sec_ts_thread() asks
 * for at bring-up when no touch_irq= boot argument is given (default NONE); a caller that has already
 * init()ed is left alone. The boot argument picks a route at runtime but supplies none: without its
 * tile/bases a picked route takes the same fail-closed path above and polling continues.
 */
enum sec_ts_irq_route {
	SEC_TS_IRQ_ROUTE_NONE = 0,
	SEC_TS_IRQ_ROUTE_AGGREGATOR,  /* TLMM aggregator INTID 240 */
	SEC_TS_IRQ_ROUTE_DIRCONN,     /* PDC pin 57 -> INTID 569 (pdc.h:45) */
};

#define SEC_TS_TOUCH_INTID_AGGREGATOR   240
#define SEC_TS_TOUCH_INTID_DIRCONN      569
#ifndef SEC_TS_IRQ_DEFAULT_ROUTE
#define SEC_TS_IRQ_DEFAULT_ROUTE        SEC_TS_IRQ_ROUTE_NONE
#endif
#ifndef SEC_TS_IRQ_TILE
#define SEC_TS_IRQ_TILE                 0x509UL         /* gpio9's NORTH tile: tlmm.h:66 gives 0x03400000 + 0x1000*0x509 + 8 = 0x03909008 */
#endif
/* SoC-fixed sdmmagpie blocks (named without a _BASE suffix, as board-data policy requires):
 * pinctrl spi_cfg window, PDC. */
#ifndef SEC_TS_SPI_CFG
#define SEC_TS_SPI_CFG             0x17c000f0UL
#endif
#ifndef SEC_TS_PDC
#define SEC_TS_PDC                 0xb220000UL
#endif
#ifndef SEC_TS_PDC_SPI_CFG
#define SEC_TS_PDC_SPI_CFG         SEC_TS_SPI_CFG
#endif

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context); /* bt_wcn6750.c:56 */
extern void gic_v3_spi_mask(uint32_t intid);        /* bt_wcn6750.c:58 */
extern void gic_v3_spi_unmask(uint32_t intid);      /* bt_wcn6750.c:59 */
#if defined(HAKIOS_MMIO_TEST)
extern void assert_wait_deadline(void *event, int state, uint64_t deadline); /* fakekernel.h lacks it; the kernel's kern/thread.h has it (via kern/sched_prim.h) */
#endif

#ifdef SEC_TS_IRQ_TILE
#include "scm.h"    /* hakios_scm_io_read/write for the aggregator's SPI word below (pdc.h includes it itself) */
#endif
#if defined(SEC_TS_PDC) && defined(SEC_TS_PDC_SPI_CFG)
#define SEC_TS_HAVE_DIRCONN     1
static vm_offset_t pdc;
#define HAKIOS_PDC              pdc
#define PDC_BASE                SEC_TS_PDC
#define PDC_SPI_CFG_BASE        SEC_TS_PDC_SPI_CFG
#include "pdc.h"
#endif

#ifdef SEC_TS_IRQ_TILE
/* GAP (aggregator): no tlmm.h SCM helper for INTID 240 exists, unlike pdc_dirconn_spi_cfg_level
 * (pdc.h:102). The generic word past 0x17c000f0, in pdc.h:95-110's form: word ((intid-32)/32),
 * bit (intid-32)%32 -- INTID 240: the word at 0x17c00108, bit 16. A readback must settle the
 * formula, as pdc.h:98-101 flags for the dirconn word. */
static int
sec_ts_spi_cfg_level(uint32_t intid)
{
	uint32_t val;
	uint64_t reg = SEC_TS_SPI_CFG + (((intid - 32) / 32) * 4);
	uint32_t bit = 1u << ((intid - 32) % 32);
	int result = hakios_scm_io_read(reg, &val);

	if (result != 0) {
		return result;
	}
	return hakios_scm_io_write(reg, val | bit);
}
#endif

static enum sec_ts_irq_route irq_route = SEC_TS_IRQ_ROUTE_NONE; /* default: polling */
static uint32_t irq_intid;
static bool irq_initialized;
static volatile bool irq_pending;
static uint32_t irq_handler_count;
static int irq_event;               /* bt_wcn6750.c's rx_event analog */

#ifdef SEC_TS_HAVE_DIRCONN
/* Dirconn LEVEL_LOW, coherent as stock (pinctrl-msm msm_dirconn_irq_set_type + qcom_pdc):
 * spi_cfg bit25 SET, PDC type whole-word 0, GIC level attach, PDC enable only at unmask (and
 * cleared at mask). pdc.h's pdc_dirconn_config() writes a falling-edge RMW, so the cfg word is
 * written whole here. Bounded readbacks (stock spins; a bounded check fails closed instead).
 * No TLMM intr_cfg/dir_conn writes on this path. */
static bool
sec_ts_dirconn_config_level_low(void)
{
	wr(PDC_IRQ_CFG(PDC_DIRCONN_PIN), 0u);       /* 0xb2201f4 whole-word: LEVEL_LOW, not RMW */
	for (unsigned tries = 0; tries < 10; tries++) {
		if (rd(PDC_IRQ_CFG(PDC_DIRCONN_PIN)) == 0) {
			return true;
		}
	}
	return false;
}

static bool
sec_ts_dirconn_enable_checked(void)
{
	pdc_dirconn_enable();
	for (unsigned tries = 0; tries < 10; tries++) {
		if ((rd(PDC_IRQ_ENABLE(PDC_DIRCONN_PIN / 32)) & PDC_IRQ_ENABLE_BIT(PDC_DIRCONN_PIN)) != 0) {
			return true;
		}
	}
	return false;
}

/* Thread context: PDC enable, then GIC unmask (stock unmask order). A readback mismatch fails
 * closed: PDC off, GIC masked, route NONE, polling. */
static bool
sec_ts_dirconn_unmask(void)
{
	if (!sec_ts_dirconn_enable_checked()) {
		say("sec_ts: the dirconn interrupt's PDC enable would not read back: polling\n");
		pdc_dirconn_disable();
		gic_v3_spi_mask(irq_intid);
		irq_route = SEC_TS_IRQ_ROUTE_NONE;
		return false;
	}
	gic_v3_spi_unmask(irq_intid);
	return true;
}
#endif /* SEC_TS_HAVE_DIRCONN */

/* Interrupt context, interrupts off: mask first, never post here (thread-only), latch pending, wake. */
static void
sec_ts_irq_handler(__unused void *context, uint32_t intid)
{
	__atomic_add_fetch(&irq_handler_count, 1, __ATOMIC_SEQ_CST);
	gic_v3_spi_mask(intid);         /* (level: quiet until the thread has drained the stack) */
#ifdef SEC_TS_HAVE_DIRCONN
	if (irq_route == SEC_TS_IRQ_ROUTE_DIRCONN) {
		pdc_dirconn_disable();  /* (mask lifecycle: PDC enable returns at the next unmask) */
	}
#endif
	if (irq_route == SEC_TS_IRQ_ROUTE_AGGREGATOR) {
#ifdef SEC_TS_IRQ_TILE
		uint32_t status = tlmm_intr_status(SEC_TS_IRQ_TILE);

		tlmm_intr_ack(SEC_TS_IRQ_TILE);
		if ((status & 1u) == 0) {
			thread_wakeup((event_t)&irq_event);
			return;         /* (not this tile's latch: wake so the waiter rechecks) */
		}
#endif
	}
	/* Dirconn: board/pdc.h has no pending/status/ack read, so the flag below is all there is. */
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		__atomic_store_n(&irq_pending, true, __ATOMIC_SEQ_CST);
	}
	thread_wakeup((event_t)&irq_event);
}

/* boot-arg touch_irq=N: 0 none (polling, the default when it is not given, as SEC_TS_IRQ_DEFAULT_ROUTE
 * says), 1 the aggregator route, 2 the dirconn route; any other value is said and is none. Numeric, as
 * this driver's and the other touch drivers' arguments are. Selecting a route supplies nothing: sec_ts_irq_init() still fails
 * closed to polling when its tile/PDC bases were not compiled in. */
static enum sec_ts_irq_route
sec_ts_irq_route_wanted(void)
{
	int32_t asked;

	if (!PE_parse_boot_argn("touch_irq", &asked, sizeof(asked))) {
		return SEC_TS_IRQ_DEFAULT_ROUTE;
	}
	switch (asked) {
	case SEC_TS_IRQ_ROUTE_NONE:
		return SEC_TS_IRQ_ROUTE_NONE;
	case SEC_TS_IRQ_ROUTE_AGGREGATOR:
		return SEC_TS_IRQ_ROUTE_AGGREGATOR;
	case SEC_TS_IRQ_ROUTE_DIRCONN:
		return SEC_TS_IRQ_ROUTE_DIRCONN;
	default:
		say("sec_ts: touch_irq=%d is not 0, 1 or 2: polling\n", asked);
		return SEC_TS_IRQ_ROUTE_NONE;
	}
}

int
sec_ts_irq_init(enum sec_ts_irq_route want)
{
	kern_return_t result;
	int ret = -1;

	if (irq_initialized) {
		return -1;          /* (double-init rejected, incl. after NONE) */
	}
	if (want == SEC_TS_IRQ_ROUTE_NONE) {
		irq_route = SEC_TS_IRQ_ROUTE_NONE;
		ret = 0;            /* (explicit polling: no attach, no route touched) */
		goto done;
	}
	if (want == SEC_TS_IRQ_ROUTE_AGGREGATOR) {
#ifdef SEC_TS_IRQ_TILE
		irq_intid = SEC_TS_TOUCH_INTID_AGGREGATOR;
		tlmm_intr_route(SEC_TS_IRQ_TILE);       /* (tlmm.h: route to the KPSS, raw latched) */
		tlmm_intr_level_low(SEC_TS_IRQ_TILE);   /* (tlmm.h: a low level is the event) */
		if (sec_ts_spi_cfg_level(irq_intid) != 0) {
			say("sec_ts: the aggregator interrupt's SPI word could not be set: polling\n");
			goto done;
		}
		tlmm_intr_enable(SEC_TS_IRQ_TILE, true); /* (tlmm.h: acks stale status first) */
		irq_route = want;
#else
		say("sec_ts: the aggregator interrupt route has no tile (SEC_TS_IRQ_TILE): polling\n");
		goto done;
#endif
	} else if (want == SEC_TS_IRQ_ROUTE_DIRCONN) {
#ifdef SEC_TS_HAVE_DIRCONN
		uint32_t spi_word = 0;

		irq_intid = SEC_TS_TOUCH_INTID_DIRCONN;
		pdc = ml_io_map(SEC_TS_PDC, PDC_SIZE);
		if (pdc == 0) {
			say("sec_ts: the PDC could not be mapped: polling\n");
			goto done;
		}
		/* Stock order: spi_cfg SET (0x17c00130 bit25, read back) first, PDC cfg whole-word 0
		 * second, GIC level attach below, PDC enable only at unmask time. Any failure here
		 * leaves the route NONE (polling) with the PDC untouched by enable. */
		if (pdc_dirconn_spi_cfg_level() != 0 ||
		    hakios_scm_io_read(PDC_SPI_CFG_REG, &spi_word) != 0 ||
		    (spi_word & PDC_SPI_CFG_BIT) == 0) {
			say("sec_ts: the dirconn interrupt's SPI word could not be set: polling\n");
			goto done;
		}
		if (!sec_ts_dirconn_config_level_low()) {
			say("sec_ts: the dirconn interrupt's PDC type would not read back: polling\n");
			goto done;
		}
		irq_route = want;
#else
		say("sec_ts: the dirconn interrupt route has no PDC bases (SEC_TS_PDC/SEC_TS_PDC_SPI_CFG): polling\n");
		goto done;
#endif
	} else {
		say("sec_ts: unknown touch interrupt route %d: polling\n", (int)want);
		goto done;
	}
	/* Level attach on both routes (bt_wcn6750.c:1519's false). Dirconn is coherent LEVEL_LOW:
	 * PDC cfg whole-word 0 forwards as GIC level-high, spi_cfg bit25 SET, PDC enable at unmask. */
	result = gic_v3_spi_attach(irq_intid, false, sec_ts_irq_handler, NULL);
	if (result != KERN_SUCCESS) {
		if (irq_route == SEC_TS_IRQ_ROUTE_AGGREGATOR) {
#ifdef SEC_TS_IRQ_TILE
			tlmm_intr_enable(SEC_TS_IRQ_TILE, false);
#endif
		} else {
#ifdef SEC_TS_HAVE_DIRCONN
			pdc_dirconn_disable();
#endif
		}
		irq_route = SEC_TS_IRQ_ROUTE_NONE;
		say("sec_ts: the touch interrupt (%u) could not be had: polling\n", irq_intid);
		goto done;
	}
	gic_v3_spi_mask(irq_intid);             /* (bt_wcn6750.c:1523: unmasked only while waiting) */
	__atomic_store_n(&irq_pending, false, __ATOMIC_SEQ_CST);
#ifdef SEC_TS_IRQ_TILE
	if (irq_route == SEC_TS_IRQ_ROUTE_AGGREGATOR) {
		say("sec_ts: touch interrupt attached: INTID %u, tile %#lx, intr_cfg %#x\n",
		    irq_intid, (unsigned long)SEC_TS_IRQ_TILE, rd(TLMM_INTR_CFG(SEC_TS_IRQ_TILE)));
	}
#endif
#ifdef SEC_TS_HAVE_DIRCONN
	if (irq_route == SEC_TS_IRQ_ROUTE_DIRCONN) {
		uint32_t spi_word = 0;

		(void)hakios_scm_io_read(PDC_SPI_CFG_REG, &spi_word);
		say("sec_ts: touch interrupt attached: INTID %u, PDC pin %u, cfg %#x, spi_cfg %#x\n",
		    irq_intid, PDC_DIRCONN_PIN, rd(PDC_IRQ_CFG(PDC_DIRCONN_PIN)), spi_word);
	}
#endif
	ret = 0;
done:
	/* Published last, on every path incl. fail-closed: irq_initialized observers (the thread's
	 * skip-if-preinitialized check, any waiter) must see the final irq_route/attach, never a
	 * mid-init state; fail-closed still counts as initialized, so nothing retries. */
	__atomic_store_n(&irq_initialized, true, __ATOMIC_SEQ_CST);
	return ret;
}

/*
 * Thread side, in place of wait_ms(POLL_MS) when a route is on: assert the wait, unmask only while
 * waiting, recheck the latch (pending/leaving), and take the wait back if it is already decided --
 * bt_wcn6750.c's rx_wait (:807-813). True when pending: the caller reads the event stack now, then
 * sec_ts_irq_drained(). NONE/leaving: false at once (the caller polls as before).
 */
bool
sec_ts_irq_wait(unsigned timeout_ms)
{
	uint64_t at;

	if (irq_route == SEC_TS_IRQ_ROUTE_NONE || __atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		return false;
	}
	if (__atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST)) {
		return true;        /* (the handler already masked: drain before any unmask) */
	}
	nanoseconds_to_absolutetime((uint64_t)timeout_ms * 1000000ULL, &at);
	assert_wait_deadline((event_t)&irq_event, THREAD_UNINT, mach_absolute_time() + at);
#ifdef SEC_TS_HAVE_DIRCONN
	if (irq_route == SEC_TS_IRQ_ROUTE_DIRCONN) {
		if (!sec_ts_dirconn_unmask()) {       /* (PDC enable read back, or fail-closed) */
			clear_wait(current_thread(), THREAD_AWAKENED);
			return false;         /* (route is NONE now: the caller polls the line) */
		}
	} else
#endif
	{
		gic_v3_spi_unmask(irq_intid);
	}
	if (__atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST) || __atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		clear_wait(current_thread(), THREAD_AWAKENED);
		return __atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST) &&
		    !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST);
	}
	(void)thread_block(THREAD_CONTINUE_NULL); /* (deadline expiry lands here too) */
	return __atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST) &&
	    !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST);
}

/* After the caller emptied the event stack: only now clear pending and unmask, so a still-low line
 * is quiet until drained (bt_wcn6750.c:774). NONE: nothing. */
void
sec_ts_irq_drained(void)
{
	if (irq_route == SEC_TS_IRQ_ROUTE_NONE) {
		return;
	}
	__atomic_store_n(&irq_pending, false, __ATOMIC_SEQ_CST);
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
#ifdef SEC_TS_HAVE_DIRCONN
		if (irq_route == SEC_TS_IRQ_ROUTE_DIRCONN) {
			(void)sec_ts_dirconn_unmask();  /* (enable read back, or fail-closed to NONE) */
		} else
#endif
		{
			gic_v3_spi_unmask(irq_intid);
		}
	}
}

/* The interrupt half of a run's end: leave, drop any pending latch, mask, disable the route, and
 * wake the waiter so it sees leaving at once (hakios_sec_ts_quiesce() below sets leaving and calls
 * this; the spin on busy there is unchanged). NONE: nothing -- no timing change on the polling path. */
void
sec_ts_irq_quiesce(void)
{
	if (irq_route == SEC_TS_IRQ_ROUTE_NONE) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	__atomic_store_n(&irq_pending, false, __ATOMIC_SEQ_CST);
	gic_v3_spi_mask(irq_intid);
	if (irq_route == SEC_TS_IRQ_ROUTE_AGGREGATOR) {
#ifdef SEC_TS_IRQ_TILE
		tlmm_intr_enable(SEC_TS_IRQ_TILE, false);
#endif
	} else {
#ifdef SEC_TS_HAVE_DIRCONN
		pdc_dirconn_disable();
#endif
	}
	thread_wakeup((event_t)&irq_event);
}

enum sec_ts_irq_route
sec_ts_irq_route(void)
{
	return irq_route;
}

bool
sec_ts_irq_pending(void)
{
	return __atomic_load_n(&irq_pending, __ATOMIC_SEQ_CST);
}

/* ---- pins (TLMM) ------------------------------------------------------------------------------------- */

static uint32_t avdd_found_cfg, avdd_found_io;

static void
show_pin(unsigned pin, const char *what)
{
	uint32_t cfg = rd(GPIO_CFG(pin)), io = rd(GPIO_IO(pin));

	say("sec_ts: gpio%u (%s): function %u, pull %u, %u mA, %s, reads %u\n", pin, what, (cfg >> 2) & 15, cfg & 3,
	    (((cfg >> 6) & 7) + 1) * 2, (cfg & CFG_OUTPUT) ? (io & 2 ? "drives high" : "drives low") : "input", io & 1);
}

static void
show_pins(void)
{
	say("sec_ts: step 1: the pins as they were found\n");
	show_pin(PIN_SDA, "I2C data");
	show_pin(PIN_SCL, "I2C clock");
	show_pin(PIN_INT, "interrupt");
	if (PIN_RESET != 0) {
		show_pin(PIN_RESET, "reset");
	}
	if (HAS_AVDD) {
		show_pin(PIN_AVDD, "analog supply's switch");
	}
}

/* ---- DVDD, through the SPMI arbiter (board/spmi.h), as board/camera.c's PMIC GPIO -------------------- */

#include "spmi.h"

static struct hakios_spmi arb;
static vm_offset_t dvdd_write;
static uint16_t dvdd_channel;
static bool dvdd_found, dvdd_writable;

#define DVDD_TYPE               0x04    /* 0x10: a GPIO */
#define DVDD_SUBTYPE            0x05
#define DVDD_MODE_CTL           0x40    /* [4] direction (1 output), [2:1] function, [0] level */
#define DVDD_DIG_VIN_CTL        0x41    /* [2:0] which supply: 0 = VIN0 ("power-source 0") */
#define DVDD_DIG_PULL_CTL       0x42    /* [2:0] 5 = no pull */
#define DVDD_DIG_OUT_CTL        0x45    /* [4:3] output type: 0 = CMOS, [1:0] strength */
#define DVDD_EN_CTL             0x46    /* [7] enabled */

/* False when the lock was not taken (the run is ending and the other cores are stopped): that one value
 * decides the unlock too, as board/ft5x06.c's rpmh_write has it */
static bool
lock(void)
{
	bool locking = !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST);

	if (locking) {
		hakios_spmi_lock();
	}
	return locking;
}

static void
unlock(bool locking)
{
	if (locking) {
		hakios_spmi_unlock();
	}
}

static const char *
dvdd_put(uint8_t reg, uint8_t value)
{
	const char *problem = "no channel";
	uint8_t back = 0xff;

	if (dvdd_write == 0) {
		return problem;
	}
	for (int tries = 0; tries < 3; tries++) {
		bool locking = lock();

		problem = hakios_spmi_write(dvdd_write, reg, value);
		unlock(locking);
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	if (problem != NULL) {
		return problem;
	}
	for (int tries = 0; tries < 3; tries++) {
		bool locking = lock();

		problem = hakios_spmi_read(hakios_spmi_observer(&arb, dvdd_channel), reg, &back, 1);
		unlock(locking);
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	if (problem != NULL) {
		return problem;
	}
	return back == value ? NULL : "does not read back";
}

/* ... and off again: the vendor drops AVDD first, waits, then the DVDD GPIO (sec_ts.c's power off) */
static void
dvdd_off(void)
{
	if (dvdd_write == 0) {
		return;
	}
	(void)dvdd_put(DVDD_EN_CTL, 0x00);
	(void)dvdd_put(DVDD_MODE_CTL, 0x10);     /* input, low */
}

/* The board's DVDD GPIO (touch-i2c { } dvdd) as Android's "tsp_int_dvdd_en" has it: high. */
static bool
dvdd_on(void)
{
	const char *problem;
	uint16_t id = WIRED->dvdd;

	if (id == 0) {
		return true;            /* (DVDD is not this driver's to switch) */
	}
	if (!hakios_spmi_map(&arb)) {
		say("sec_ts: the board names a DVDD GPIO and the SoC file does not say where the SPMI arbiter is (spmi { })\n");
		return false;
	}
	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != id) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		if (!dvdd_found || owner == arb.system) {
			dvdd_found = true;
			dvdd_channel = (uint16_t)n;
			dvdd_writable = owner == arb.system;
		}
	}
	if (!dvdd_found) {
		say("sec_ts: no channel of the arbiter is the DVDD GPIO (%#x)\n", id);
		return false;
	}
	if (!dvdd_writable) {
		say("sec_ts: the DVDD GPIO (%#x) is another system's to write\n", id);
		return false;
	}
	dvdd_write = hakios_spmi_map_write(&arb, dvdd_channel);
	problem = dvdd_put(DVDD_DIG_VIN_CTL, 0x00);
	if (problem == NULL) {
		problem = dvdd_put(DVDD_DIG_PULL_CTL, 0x05);
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_DIG_OUT_CTL, 0x00);
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_MODE_CTL, 0x11);        /* output, the normal function, high */
	}
	if (problem == NULL) {
		problem = dvdd_put(DVDD_EN_CTL, 0x80);
	}
	if (problem != NULL) {
		say("sec_ts: the DVDD GPIO (%#x) could not be raised: %s\n", id, problem);
		dvdd_off();             /* (a mode written before the enable failed still drives the pin) */
		return false;
	}
	say("sec_ts: DVDD GPIO %#x raised (channel %u)\n", id, dvdd_channel);
	return true;
}

static void
power_on(void)
{
	if (HAS_AVDD) {
		wait_ms(1);             /* the vendor's gap after DVDD comes up (sec_ts_power) */
		avdd_found_cfg = rd(GPIO_CFG(PIN_AVDD));
		avdd_found_io = rd(GPIO_IO(PIN_AVDD));
		/* (before the pin is driven: a run's end between here and the last line below sees it) */
		__atomic_store_n(&powered, true, __ATOMIC_SEQ_CST);
		gpio_output(PIN_AVDD, true, 0, 2);
		say("sec_ts: the analog supply's switch (gpio%u) is high\n", PIN_AVDD);
	}
	if (PIN_RESET != 0) {
		gpio_output(PIN_RESET, false, 0, 2);
		wait_ms(10);
		gpio_output(PIN_RESET, true, 0, 2);
	}
	wait_ms(SUPPLY_SETTLE_MS);
	__atomic_store_n(&powered, true, __ATOMIC_SEQ_CST);    /* (DVDD alone, on a board with no AVDD pin) */
}

static void
power_off(void)
{
	if (__atomic_load_n(&powered, __ATOMIC_SEQ_CST)) {
		if (HAS_AVDD) {
			gpio_set(PIN_AVDD, false);
			wr(GPIO_CFG(PIN_AVDD), avdd_found_cfg);
			wr(GPIO_IO(PIN_AVDD), avdd_found_io & 2);
		}
		wait_ms(4);             /* the vendor's gap between the rails */
	}
	/* (unconditional: DVDD may have been raised before the pin was read; it returns when it is not this driver's) */
	dvdd_off();
	__atomic_store_n(&powered, false, __ATOMIC_SEQ_CST);
}

/* ---- I2C by hand (as in board/ft5x06.c) -------------------------------------------------------------- */

#include "i2c_gpio.h"

static struct i2c_gpio i2c_bus;
static const char not_at_rest[] = "the I2C bus is not at rest", not_acknowledged[] = "nobody acknowledged";
static bool swapped;                    /* (the board's two pins the other way round: the chip answered so) */
static unsigned refusals_said;

/* the two pins as they were found, by the pin's own number: the order the board names them is not kept
 * when the driver tries them the other way round */
static unsigned bus_found_pin[2];
static uint32_t bus_found_cfg[2], bus_found_io[2];
static bool bus_found;

static void
bus_record(void)
{
	if (__atomic_load_n(&bus_found, __ATOMIC_SEQ_CST)) {
		return;
	}
	bus_found_pin[0] = i2c_bus.sda;
	bus_found_pin[1] = i2c_bus.scl;
	bus_found_cfg[0] = rd(GPIO_CFG(i2c_bus.sda));
	bus_found_cfg[1] = rd(GPIO_CFG(i2c_bus.scl));
	bus_found_io[0] = rd(GPIO_IO(i2c_bus.sda));
	bus_found_io[1] = rd(GPIO_IO(i2c_bus.scl));
	__atomic_store_n(&bus_found, true, __ATOMIC_SEQ_CST);
}

static void
bus_give_back(void)
{
	for (unsigned i = 0; i < 2; i++) {
		wr(GPIO_IO(bus_found_pin[i]), bus_found_io[i] & 2);
		wr(GPIO_CFG(bus_found_pin[i]), bus_found_cfg[i]);
	}
	__atomic_store_n(&on_bus, false, __ATOMIC_SEQ_CST);
}

static bool
bus_take(void)
{
	bus_record();
	__atomic_store_n(&on_bus, true, __ATOMIC_SEQ_CST);
	if (i2c_gpio_take(&i2c_bus)) {
		return true;
	}
	bus_give_back();
	if (refusals_said++ < 4) {
		say("sec_ts: the I2C bus is not at rest (gpio%u reads %u, gpio%u reads %u): not touched\n", PIN_SDA,
		    i2c_gpio_level(PIN_SDA), PIN_SCL, i2c_gpio_level(PIN_SCL));
	}
	return false;
}

static bool
read_from(uint8_t reg)
{
	i2c_gpio_start(&i2c_bus);
	if (!i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1)) || !i2c_gpio_write(&i2c_bus, reg)) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	return i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1 | 1));
}

static bool last_read_took_the_bus;      /* (a NAK from the chip, not a bus that was not at rest) */

static bool
regs_read(uint8_t reg, uint8_t *values, unsigned count)
{
	bool answered;

	last_read_took_the_bus = bus_take();
	if (!last_read_took_the_bus) {
		return false;
	}
	answered = read_from(reg);
	for (unsigned i = 0; answered && i < count; i++) {
		values[i] = i2c_gpio_read(&i2c_bus, i + 1 < count);
	}
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

/* one byte, a command with no data: the register's own number ends the write */
static bool
command(uint8_t reg)
{
	bool answered;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1)) && i2c_gpio_write(&i2c_bus, reg);
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

/* the touch-function bitmask (register 0x30, two bytes): the glove bit set into what the chip
 * has, the rest kept (the vendor's sec_ts_set_touch_function, sec_ts.c there) */
static bool
glove_enable(void)
{
	uint8_t functions[2];
	bool answered;

	if (!regs_read(SEC_TS_CMD_SET_TOUCHFUNCTION, functions, sizeof(functions))) {
		return false;
	}
	functions[0] |= SEC_TS_BIT_SETFUNC_GLOVE;
	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(ADDRESS << 1)) &&
		i2c_gpio_write(&i2c_bus, SEC_TS_CMD_SET_TOUCHFUNCTION) &&
		i2c_gpio_write(&i2c_bus, functions[0]) && i2c_gpio_write(&i2c_bus, functions[1]);
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return answered;
}

/* ---- touches ------------------------------------------------------------------------------------------- */

static struct { bool down; uint32_t x, y, kind; } contact[10];
static uint32_t panel_x, panel_y;       /* the largest coordinates: the board's, until panel info replaces them */
static uint32_t contacts;               /* how many fingers the chip reports */
static struct { uint32_t looks, reports, events, positions, failures, reads_failed, firsts, kinds, fields, wakes; } seen;

static void
release_all(void)
{
	for (uint32_t id = 0; id < contacts; id++) {
		if (contact[id].down) {
			hakios_touch_post_kind(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y, contact[id].kind);
			contact[id].down = false;
		}
	}
}

/* the vendor's touch type as the sample's kind: a type it does not name clamps to normal */
static uint32_t
touch_kind(uint32_t ttype)
{
	if (ttype == SEC_TS_TOUCHTYPE_PALM) {
		return HAKIOS_TOUCH_KIND_PALM;
	}
	if (ttype == SEC_TS_TOUCHTYPE_WET) {
		return HAKIOS_TOUCH_KIND_WET;
	}
	if (ttype == SEC_TS_TOUCHTYPE_GLOVE) {
		return HAKIOS_TOUCH_KIND_GLOVE;
	}
	return HAKIOS_TOUCH_KIND_NORMAL;
}

static void
coordinate(const uint8_t *event)
{
	uint32_t action = event[0] >> 6;
	uint32_t id = ((event[0] >> 2) & 0xf);
	uint32_t type = ((event[6] >> 6) & 3) << 2 | ((event[7] >> 6) & 3);
	uint32_t x = ((uint32_t)event[1] << 4) | (event[3] >> 4);
	uint32_t y = ((uint32_t)event[2] << 4) | (event[3] & 0xf);
	uint32_t raw_x, raw_y, kind;

	if (id == 0 || id > contacts) {
		return;                 /* (the chip numbers fingers from 1) */
	}
	id--;
	raw_x = x;
	raw_y = y;
	if (x > panel_x) {
		x = panel_x;   /* (past the edge: saturate -- 65535 ends the posted range) */
	}
	if (y > panel_y) {
		y = panel_y;
	}
	x = x * 65535 / panel_x;
	y = y * 65535 / panel_y;
	kind = touch_kind(type);
	if (action == SEC_TS_ACTION_RELEASE) {
		/* (whatever type it names on the way up: a finger that was down is up) */
		seen.positions++;
		if (contact[id].down) {
			hakios_touch_post_kind(HAKIOS_TOUCH_UP, id, x, y, kind);
			contact[id].down = false;
			contact[id].kind = kind;
		}
		return;
	}
	type = type & 0xf;
	if (type != SEC_TS_TOUCHTYPE_NORMAL && type != SEC_TS_TOUCHTYPE_GLOVE && type != SEC_TS_TOUCHTYPE_PALM && type != SEC_TS_TOUCHTYPE_WET) {
		return;                 /* (fingers only: not hover, a flip cover, a stylus, a proximity or a jig) */
	}
	seen.positions++;
	if (action != SEC_TS_ACTION_PRESS && action != SEC_TS_ACTION_MOVE) {
		return;
	}
	if (!contact[id].down && seen.firsts < 8) {
		seen.firsts++;
		say("sec_ts: first contact: finger %u raw bytes %02x %02x %02x %02x, raw %u,%u, scaled %u,%u, type %u\n",
			id, event[0], event[1], event[2], event[3], raw_x, raw_y, x, y, type);
	}
	if (kind != HAKIOS_TOUCH_KIND_NORMAL && seen.kinds < 8) {
		seen.kinds++;
		say("sec_ts: touch: type %u palm/wet/glove, first non-normal contact finger %u\n", kind, id);
	}
	/* (the rest of the 16-byte report, tokened only: pressure z, major/minor, noise and
	 * max-strength -- sec_ts_event_coordinate bytes 4, 5, 6 low, 8, 9; the vendor forwards
	 * z raw as ABS_MT_PRESSURE when its platform asks, sec_ts.c there) */
	if (seen.fields < 8) {
		seen.fields++;
		say("sec_ts: touch: report fields finger %u pressure %u major %u minor %u noise %u max-strength %u\n",
			id, event[6] & 0x3f, event[4], event[5], event[8], event[9]);
	}
	hakios_touch_post_kind(contact[id].down ? HAKIOS_TOUCH_MOVE : HAKIOS_TOUCH_DOWN, id, x, y, kind);
	contact[id].down = true;
	contact[id].x = x;
	contact[id].y = y;
	contact[id].kind = kind;
}

/* A status event (eid 1, sec_ts_event_status): the vendor releases every finger when the chip's
 * event queue is full, and when a watchdog-reset boot completes (then sense-on again, its
 * reinit's settings being ones this driver never changes after identify). */
static void
status(const uint8_t *event)
{
	uint32_t stype = (event[0] >> 2) & 0xf;

	if (stype == SEC_TS_STYPE_ERR && event[1] == SEC_TS_ERR_EVENT_QUEUE_FULL) {
		say("sec_ts: the chip's event queue is full: every finger is released\n");
		release_all();
	}
	if (stype == SEC_TS_STYPE_INFO && event[1] == SEC_TS_ACK_BOOT_COMPLETE && event[2] == 0x20) {
		say("sec_ts: the chip completed a boot: every finger is released, sense-on again\n");
		release_all();
		if (WIRED->glove) {
			(void)glove_enable();
		}
		(void)command(SEC_TS_CMD_SENSE_ON);
	}
	/* the chip reporting its wet state (ack wet-mode, sec_ts.c there): tokened only */
	if (stype == SEC_TS_STYPE_INFO && event[1] == SEC_TS_ACK_WET_MODE) {
		say("sec_ts: touch: wetmode ack %u\n", event[2]);
	}
}

/* A wakeup/gesture report (eid 2, sec_ts_gesture_status): tokened only -- the vendor turns
 * it into keys (KEY_WAKEUP for double-tap-to-wakeup, sec_ts.c there), never a contact, so
 * nothing is posted here as a touch. Coordinates are the vendor's raw packing (data1 and
 * data3's high nibble for x, data2 and data3's low nibble for y), unscaled. */
static void
wakeup_report(const uint8_t *event)
{
	uint32_t stype = (event[0] >> 2) & 0xf;
	uint32_t gesture = event[1];

	if (seen.wakes >= 8) {
		return;
	}
	seen.wakes++;
	if (stype == SEC_TS_GESTURE_CODE_DOUBLE_TAP || stype == SEC_TS_GESTURE_CODE_SINGLE_TAP) {
		uint32_t x = ((uint32_t)event[2] << 4) | (event[4] >> 4);
		uint32_t y = ((uint32_t)event[3] << 4) | (event[4] & 0xf);

		say("sec_ts: touch: wakeup report type %u gesture %u x %u y %u\n", stype, gesture, x, y);
	} else {
		say("sec_ts: touch: wakeup report type %u gesture %u\n", stype, gesture);
	}
}

/*
 * The event stack: one event read (16 bytes), and while the first one's last byte says more are
 * waiting, the next ones. An event whose two low bits are both set is not a report and clears the
 * stack. False only if the chip did not answer.
 */
static bool
read_events(void)
{
	uint8_t event[SEC_TS_EVENT_BUFF_SIZE];
	uint32_t left, count = 0;

	seen.looks++;
	if (!regs_read(SEC_TS_READ_ONE_EVENT, event, sizeof(event))) {
		seen.failures++;
		seen.reads_failed++;
		return false;
	}
	seen.reports++;
	if (event[0] == 0) {
		return true;            /* (the stack was empty) */
	}
	if ((event[0] & 0x3) == 0x3) {
		say("sec_ts: an event that is not one (%02x %02x %02x %02x); the stack is cleared\n", event[0], event[1], event[2],
		    event[3]);
		(void)command(SEC_TS_CMD_CLEAR_EVENT_STACK);
		release_all();
		return true;
	}
	left = event[7] & 0x1f;
	if (left > SEC_TS_MAX_EVENTS - 1) {
		say("sec_ts: %u events waiting: the stack overflowed; cleared\n", left);
		(void)command(SEC_TS_CMD_CLEAR_EVENT_STACK);
		release_all();
		return true;
	}
	for (;;) {
		if ((event[0] & 0x3) == SEC_TS_COORDINATE_EVENT) {
			coordinate(event);
		} else if ((event[0] & 0x3) == SEC_TS_STATUS_EVENT) {
			status(event);
		} else if ((event[0] & 0x3) == SEC_TS_GESTURE_EVENT) {
			wakeup_report(event);
		}
		seen.events++;
		if (count++ >= left) {
			break;
		}
		if (!regs_read(SEC_TS_READ_ONE_EVENT, event, sizeof(event))) {
			seen.failures++;
			seen.reads_failed++;
			return false;
		}
	}
	return true;
}

static void
hex4(const uint8_t *bytes, char out[9], bool ok)
{
	static const char digits[] = "0123456789abcdef";

	for (unsigned i = 0; i < 4; i++) {
		out[2 * i] = ok ? digits[bytes[i] >> 4] : '?';
		out[2 * i + 1] = ok ? digits[bytes[i] & 0xf] : '?';
	}
	out[8] = '\0';
}

/* The chip asked what it is: its identity, then whether its own firmware is running. */
static bool
identify(unsigned tries)
{
	uint8_t id[3] = { 0 }, boot = 0;
	bool answered = false;

	for (unsigned attempt = 0; attempt < tries && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		if (attempt != 0) {
			wait_ms(IDENTITY_GAP_MS);
		}
		if (!regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
			continue;
		}
		if ((id[0] == 0x00 && id[1] == 0x00) || (id[0] == 0xff && id[1] == 0xff)) {
			continue;
		}
		answered = true;
		break;
	}
	if (!answered) {
		say("sec_ts: nobody answers at 0x%02x%s: a chip that is not there, not powered or in its boot mode\n",
		    ADDRESS, swapped ? " (the two bus pins the other way round)" : "");
		return false;
	}
	say("sec_ts: the chip at 0x%02x answers %02x %02x %02x\n", ADDRESS, id[0], id[1], id[2]);
	/* Panel info (register 0x23, 13 bytes), between the identity and the boot status
	 * as the vendor driver's chip-info read has it (sec_ts.c there): per axis a nonzero
	 * register value overrides the board's largest coordinate with value - 1, the same
	 * minus 1 as sec,max_coords gets there. A failed read keeps the board's, said. */
	{
		uint8_t info[13] = { 0 };

		if (regs_read(SEC_TS_READ_PANEL_INFO, info, sizeof(info))) {
			uint32_t chip_x = ((uint32_t)info[0] << 8) | info[1];
			uint32_t chip_y = ((uint32_t)info[2] << 8) | info[3];
			uint32_t disp_x = ((uint32_t)info[4] << 8) | info[5];
			uint32_t disp_y = ((uint32_t)info[6] << 8) | info[7];

			if (chip_x > 1 && chip_x - 1 <= 0x1000) {
				panel_x = chip_x - 1;
			}
			if (chip_y > 1 && chip_y - 1 <= 0x1000) {
				panel_y = chip_y - 1;
			}
			say("sec_ts: panel info: chip maxima %u x %u, display %u x %u, tx/rx %u/%u: coordinates %u x %u (the board said %u x %u)\n",
				chip_x, chip_y, disp_x > 0 ? disp_x - 1 : 0, disp_y > 0 ? disp_y - 1 : 0,
				info[8], info[9], panel_x, panel_y, WIRED->max_x, WIRED->max_y);
		} else {
			say("sec_ts: panel info could not be read: keeping the board's coordinates %u x %u\n", panel_x, panel_y);
		}
	}
	if (!regs_read(SEC_TS_READ_BOOT_STATUS, &boot, 1)) {
		say("sec_ts: its boot status could not be read\n");
		return false;
	}
	/* Firmware versions and touch status, tokened only (the vendor reads the same
	 * registers in save_version_of_ic / read_information and downloads when boot is
	 * 0x10, or app mode with ts-status byte 1 FLASH -- sec_ts_fw.c, sec_ts.c there).
	 * ponytail: no upload -- it needs the fw blob in the kernel image; add when a
	 * blob path exists. Until then both states are refused below, said. A version
	 * read that fails prints ???????? and stops nothing. */
	{
		uint8_t img[4] = { 0 }, core[4] = { 0 }, para[4] = { 0 }, tsst[4] = { 0 };
		char img_s[9], core_s[9], para_s[9];
		bool img_ok = regs_read(SEC_TS_READ_IMG_VERSION, img, sizeof(img));
		bool core_ok = regs_read(SEC_TS_READ_FW_VERSION, core, sizeof(core));
		bool para_ok = regs_read(SEC_TS_READ_PARA_VERSION, para, sizeof(para));
		bool ts_ok = regs_read(SEC_TS_READ_TS_STATUS, tsst, sizeof(tsst));

		hex4(img, img_s, img_ok);
		hex4(core, core_s, core_ok);
		hex4(para, para_s, para_ok);
		say("sec_ts: touch: fw img %s core %s para %s boot 0x%02x ts-status %02x %02x %02x %02x\n",
			img_s, core_s, para_s, boot, tsst[0], tsst[1], tsst[2], tsst[3]);
		/* the touch-function bitmask as the chip has it (the vendor reads the same in
		 * read_information, sec_ts.c there): tokened only, glove bit said; a failed
		 * read is said and stops nothing */
		{
			uint8_t functions[2] = { 0, 0 };

			if (regs_read(SEC_TS_CMD_SET_TOUCHFUNCTION, functions, sizeof(functions))) {
				say("sec_ts: touch: functions %02x%02x, glove bit %u, prox bit %u\n", functions[0], functions[1],
					(functions[0] & SEC_TS_BIT_SETFUNC_GLOVE) != 0,
					(functions[0] & SEC_TS_BIT_SETFUNC_PROXIMITY) != 0);
			} else {
				say("sec_ts: touch: functions could not be read\n");
			}
		}
		/* the wet-mode and charger-mode bytes as the chip has them (the vendor reads the
		 * same in get_wet_mode / ic_status_show, sec_ts_fn.c there): tokened only; a failed
		 * read is said and stops nothing */
		{
			uint8_t wet = 0, charger = 0;

			if (regs_read(SEC_TS_CMD_WET_MODE, &wet, 1)) {
				say("sec_ts: touch: wetmode %02x\n", wet);
			} else {
				say("sec_ts: touch: wetmode could not be read\n");
			}
			if (regs_read(SEC_TS_CMD_SET_CHARGER_MODE, &charger, 1)) {
				say("sec_ts: touch: charger %02x\n", charger);
			} else {
				say("sec_ts: touch: charger could not be read\n");
			}
		}
		if (boot == SEC_TS_STATUS_BOOT_MODE) {
			say("sec_ts: the chip is in boot mode (0x%02x), not running its firmware 0x%02x: nothing is uploaded here\n", boot,
			    SEC_TS_STATUS_APP_MODE);
			return false;
		}
		if (ts_ok && boot == SEC_TS_STATUS_APP_MODE && tsst[1] == SEC_TS_TOUCH_SYSTEM_MODE_FLASH) {
			say("sec_ts: the chip's firmware is in flash mode (ts-status byte 1 = %u), not touch mode: nothing is uploaded here\n",
			    tsst[1]);
			return false;
		}
	}
	say("sec_ts: its boot status is 0x%02x%s\n", boot, boot == SEC_TS_STATUS_APP_MODE ? " (its firmware runs)" : "");
	return true;
}

/* The board's two pins as the chip answered them; swapped once if nothing answered. */
static bool
identify_any_order(unsigned tries)
{
	uint8_t id[3];

	if (regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
		return identify(tries);
	}
	if (!last_read_took_the_bus) {
		return identify(tries);         /* (the bus, not the chip: the pins are not shown to be the other way round) */
	}
	if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		return false;
	}
	i2c_bus.sda = PIN_SCL;
	i2c_bus.scl = PIN_SDA;
	swapped = true;
	say("sec_ts: nothing answered on the board's pins; trying them the other way round\n");
	if (regs_read(SEC_TS_READ_ID, id, sizeof(id))) {
		return identify(tries);
	}
	i2c_bus.sda = PIN_SDA;                  /* (not that either: back to what the board says) */
	i2c_bus.scl = PIN_SCL;
	swapped = false;
	return identify(tries);
}

static void
sec_ts_thread(__unused void *parameter, __unused wait_result_t result)
{
	int32_t looking_only = 0;
	bool ready;
	bool first_irq_said = false;	/* the interrupt line's first low, said once (dispown step5) */

	(void)PE_parse_boot_argn("touchscreen", &looking_only, sizeof(looking_only));
	looking_only = looking_only == -1;
	tlmm = ml_io_map(TLMM_PHYS, 0x510000UL); /* (wider than TLMM_SIZE: covers the NORTH tile page 0x03909000..0x03909fff) */
	if (tlmm == 0) {
		say("sec_ts: the pins could not be mapped\n");
		thread_terminate(current_thread());
		return;
	}
	i2c_bus.sda = PIN_SDA;
	i2c_bus.scl = PIN_SCL;
	show_pins();
	if (looking_only) {
		(void)identify(1);      /* (reads only: nothing is powered or written) */
		thread_terminate(current_thread());
		return;
	}
	/* (busy covers the bring-up too: a run's end does not cut through the supplies coming up) */
	__atomic_store_n(&busy, true, __ATOMIC_SEQ_CST);
	if (!dvdd_on()) {
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		say("sec_ts: touch screen unavailable\n");
		thread_terminate(current_thread());
		return;
	}
	power_on();
	ready = identify_any_order(IDENTITY_TRIES);
	if (ready && WIRED->glove) {
		if (glove_enable()) {
			say("sec_ts: touch: glove on\n");
		} else {
			say("sec_ts: touch: glove bit could not be written: continuing without it\n");
		}
	}
	if (ready && !command(SEC_TS_CMD_SENSE_ON)) {
		say("sec_ts: the sense-on command was not acknowledged\n");
		ready = false;
	}
	if (!ready) {
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		say("sec_ts: touch screen unavailable\n");
		power_off();
		thread_terminate(current_thread());
		return;
	}
	__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
	say("sec_ts: touch screen ready, %u x %u, %u fingers; the event stack is read when its line is low, and every %u ms anyway\n",
	    panel_x, panel_y, contacts, POLL_FALLBACK_MS);
	if (!irq_initialized && sec_ts_irq_init(sec_ts_irq_route_wanted()) != 0) {
		say("sec_ts: no touch interrupt route: polling\n");
	}
	for (unsigned tick = 1;; tick++) {
		__atomic_store_n(&busy, true, __ATOMIC_SEQ_CST);
		if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
			__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
			break;
		}
		/* (the line low says a report waits, so the stack is read now; every fallback tick it
		 * is read anyway, in case a pulse was missed between looks or the line never says) */
		bool line_low = !gpio_get(PIN_INT);	/* active low: vendor 0x2008 = LEVEL_LOW|ONESHOT */
		if (line_low || tick % (POLL_FALLBACK_MS / POLL_MS) == 0) {
			if (line_low && !first_irq_said) {
				first_irq_said = true;
				say("sec_ts: interrupt line first low (gpio%u, active low): first report waits\n", PIN_INT);
			}
			if (!read_events()) {
				if (seen.failures >= TROUBLE_READS) {
					say("sec_ts: %u reads in a row failed: the polling ends\n", seen.failures);
					__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
					break;
				}
			} else {
				seen.failures = 0;
				sec_ts_irq_drained();   /* (a route on: pending cleared, INTID unmasked only now) */
			}
		}
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		if (tick % (60 * 1000 / POLL_MS) == 0) {
			say("sec_ts: so far %u reports, %u events, %u positions, %u reads failed, %u interrupts; the interrupt line reads %s\n",
			    seen.reports, seen.events, seen.positions, seen.reads_failed,
			    __atomic_load_n(&irq_handler_count, __ATOMIC_SEQ_CST), gpio_get(PIN_INT) ? "high" : "low");
		}
		if (irq_route != SEC_TS_IRQ_ROUTE_NONE) {
			(void)sec_ts_irq_wait(POLL_MS); /* (an interrupt wakes it inside the tick; the tick and its fallback count as before) */
		} else {
			wait_ms(POLL_MS);
		}
	}
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		release_all();          /* (after the run's end no one is listening to the posts) */
	}
	power_off();
	thread_terminate(current_thread());
}

void
hakios_sec_ts_init(void)
{
	const struct hakios_board *b = hakios_board();
	int32_t enabled = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || !enabled) {
		return;
	}
	/* (called only on a board that lists "touch-sec-ts": bsd/dev/board/drivers.c) */
	if (b == NULL || b->pins.tlmm == 0) {
		say("sec_ts: disabled: the SoC file does not say where the pins are (pins { })\n");
		return;
	}
	if (WIRED->sda == WIRED->scl || WIRED->address == 0) {
		say("sec_ts: disabled: the board file does not say how the controller is wired (touch-i2c { })\n");
		return;
	}
	contacts = WIRED->contacts;
	panel_x = WIRED->max_x;
	panel_y = WIRED->max_y;
	if (contacts == 0 || contacts > 10 || panel_x == 0 || panel_y == 0 || panel_x > 0x1000 || panel_y > 0x1000) {
		say("sec_ts: disabled: touch-i2c { } contacts %u and coordinates %u x %u: 1 to 10 fingers, and coordinates of 1 to "
		    "0x1000, are what a report can say\n", contacts, panel_x, panel_y);
		return;
	}
	__atomic_store_n(&started, true, __ATOMIC_SEQ_CST);
	if (kernel_thread_start(sec_ts_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		__atomic_store_n(&started, false, __ATOMIC_SEQ_CST);
		say("sec_ts: cannot start the touch screen's thread\n");
	}
}

/*
 * At the run's end and on a panic's way out (osfmk/arm64/loader_return.c): no more polling, a transfer
 * cut off in its middle ended and the bus's pins given back, and the analog supply switched off again.
 * Spins, with interrupts off, a bounded time.
 */
void
hakios_sec_ts_quiesce(void)
{
	unsigned clocks = 0;

	if (!__atomic_load_n(&started, __ATOMIC_SEQ_CST)) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	sec_ts_irq_quiesce();   /* (a route on: mask + disable + wake the waiter; NONE: nothing, the spin below is as it was) */
	for (unsigned i = 0; i < 100 && __atomic_load_n(&busy, __ATOMIC_SEQ_CST); i++) {
		spin_us(1000);
	}
	if (tlmm == 0) {
		return;
	}
	if (__atomic_load_n(&on_bus, __ATOMIC_SEQ_CST)) {
		i2c_gpio_stop(&i2c_bus);
		bus_give_back();
		if (!i2c_gpio_level(PIN_SDA) || !i2c_gpio_level(PIN_SCL)) {
			bool came_back = i2c_gpio_unwedge(&i2c_bus, &clocks);

			bus_give_back();
			say("sec_ts: at the run's end: a transfer cut off: the bus %s after %u clocks\n",
			    came_back ? "came back" : "IS NOT AT REST", clocks);
		}
	}
	if (__atomic_load_n(&powered, __ATOMIC_SEQ_CST)) {
		say("sec_ts: at the run's end: %u reports, %u events, %u positions\n", seen.reports, seen.events, seen.positions);
	}
	power_off();
}
