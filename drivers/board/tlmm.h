/*
 * The SoC's own pins (Qualcomm's "TLMM"): a configuration register and a level register for each.
 * What the part drivers that drive pins each had a copy of. Where the pins are comes from the SoC
 * file's pins { } (hakios_board()->pins.tlmm); which pin a part is on is the part driver's.
 *
 * The file that includes this one has rd() and wr() (board/mmio.h), and says where it has the pins
 * mapped before it includes this:
 *
 *   static vm_offset_t tlmm;                   (= ml_io_map(hakios_board()->pins.tlmm, TLMM_SIZE) at its start)
 *   #define HAKIOS_TLMM tlmm
 *   #include "tlmm.h"
 *
 * Register layout: Linux drivers/pinctrl/qcom/pinctrl-msm.c.
 */
#ifndef HAKIOS_TLMM_H
#define HAKIOS_TLMM_H

#ifndef HAKIOS_TLMM
#error "say where the pins are mapped: #define HAKIOS_TLMM before including board/tlmm.h"
#endif

#define TLMM_SIZE               0x100000UL      /* 256 pins of 0x1000 each */
#define GPIO_CFG(n)             ((HAKIOS_TLMM) + 0x1000UL * (n))        /* [1:0] pull, [5:2] function, [8:6] drive, [9] output */
#define GPIO_IO(n)              ((HAKIOS_TLMM) + 0x1000UL * (n) + 4)    /* bit 0 in, bit 1 out */
#define PULL_NONE               0
#define PULL_DOWN               1
#define PULL_KEEPER             2
#define PULL_UP                 3
/* the fields of a pin's configuration, for a driver that puts one together itself */
#define CFG_PULL_UP             PULL_UP
#define CFG_FUNCTION(f)         ((uint32_t)(f) << 2)
#define CFG_DRIVE_MA(ma)        ((uint32_t)((ma) / 2 - 1) << 6)
#define CFG_OUTPUT              (1u << 9)

/* `function' 0 is a plain GPIO, the others are the SoC's own uses of the pin; `ma' the drive strength, 2 to 16 in twos */
static inline void __attribute__((unused))
gpio_configure(unsigned pin, unsigned function, unsigned pull, unsigned ma, bool output)
{
	wr(GPIO_CFG(pin), pull | CFG_FUNCTION(function) | CFG_DRIVE_MA(ma) | (output ? CFG_OUTPUT : 0));
}

static inline void __attribute__((unused))
gpio_set(unsigned pin, bool high)
{
	wr(GPIO_IO(pin), high ? 2 : 0);
}

static inline bool __attribute__((unused))
gpio_get(unsigned pin)
{
	return rd(GPIO_IO(pin)) & 1;
}

/* a plain output at that level */
static inline void __attribute__((unused))
gpio_output(unsigned pin, bool high, unsigned pull, unsigned ma)
{
	gpio_set(pin, high);            /* the level first, so that the pin never drives the wrong one */
	gpio_configure(pin, 0, pull, ma, true);
}

/* A pin's interrupt detector (Linux pinctrl-msm.c, pinctrl-sdmmagpie.c: intr_cfg +8, intr_status +0xc in the pin's
 * 0x1000; the layout goodix.c keeps for itself at its GPIO_INTR_*). The caller says the tile -- the helpers do not
 * turn a pin number into one (no such rule is known beyond gpio9's tile), and a mapping wider than the pins
 * contiguous at HAKIOS_TLMM is a separate, device-gated step. */
#define TLMM_INTR_CFG(tile)     ((HAKIOS_TLMM) + 0x1000UL * (tile) + 8)
#define TLMM_INTR_STATUS(tile)  ((HAKIOS_TLMM) + 0x1000UL * (tile) + 0xc)
#define TLMM_INTR_ENABLE        (1u << 0)
#define TLMM_INTR_POLARITY      (1u << 1)
#define TLMM_INTR_DETECTION_MASK (3u << 2)
#define TLMM_INTR_RAW_STATUS_EN (1u << 4)
#define TLMM_INTR_TARGET_MASK   (7u << 5)
#define TLMM_INTR_TARGET_KPSS   (3u << 5)     /* intr_target_kpss_val 3, in place */

/* route this tile's interrupt to the KPSS (the application processors), raw status latched either way */
static inline void __attribute__((unused))
tlmm_intr_route(unsigned tile)
{
	uint32_t val = rd(TLMM_INTR_CFG(tile));

	val &= ~TLMM_INTR_TARGET_MASK;
	val |= TLMM_INTR_TARGET_KPSS | TLMM_INTR_RAW_STATUS_EN;
	wr(TLMM_INTR_CFG(tile), val);
}

/* a low level is the event: detection and polarity both 0 */
static inline void __attribute__((unused))
tlmm_intr_level_low(unsigned tile)
{
	uint32_t val = rd(TLMM_INTR_CFG(tile));

	val &= ~(TLMM_INTR_POLARITY | TLMM_INTR_DETECTION_MASK);
	wr(TLMM_INTR_CFG(tile), val);
}

static inline uint32_t __attribute__((unused))
tlmm_intr_status(unsigned tile)
{
	return rd(TLMM_INTR_STATUS(tile));
}

/* clear the latched status, bit 0 only */
static inline void __attribute__((unused))
tlmm_intr_ack(unsigned tile)
{
	wr(TLMM_INTR_STATUS(tile), rd(TLMM_INTR_STATUS(tile)) & ~1u);
}

/* enabling clears the status first, so a pulse latched before it is not taken as one after it */
static inline void __attribute__((unused))
tlmm_intr_enable(unsigned tile, bool on)
{
	uint32_t val;

	if (on) {
		tlmm_intr_ack(tile);
	}
	val = rd(TLMM_INTR_CFG(tile));
	wr(TLMM_INTR_CFG(tile), on ? val | TLMM_INTR_ENABLE : val & ~TLMM_INTR_ENABLE);
}

#endif /* HAKIOS_TLMM_H */
