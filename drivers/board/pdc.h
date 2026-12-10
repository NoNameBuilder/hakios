/*
 * The wake-up interrupt block ("PDC") between a pin and the GIC, for the one direct connection this
 * SoC routes through it: GPIO 9 (Linux pinctrl-sdmmagpie.c's dirconn table {9, 537}, and
 * pdc-sdmmagpie.c's {57, 569}: PDC pin 57 is that GPIO's, its hwirq the INTID). No table of pins to
 * direct connections is kept here: pin 57 and GPIO 9 are this SoC's, and another pin's would be
 * another, device-gated step.
 *
 * The file that includes this one has rd() and wr() (board/mmio.h), and says where the block and the
 * SPI word are before it includes this (where a block is is the includer's -- in the kernel, the
 * board's data, as pins.tlmm is for board/tlmm.h; this file names neither address):
 *
 *   static vm_offset_t pdc;                    (= ml_io_map(PDC_BASE, PDC_SIZE) at its start)
 *   #define HAKIOS_PDC pdc
 *   #define PDC_BASE <where the block is>
 *   #define PDC_SPI_CFG_BASE <where the SPI word is>
 *   #include "pdc.h"
 *
 * Register layout: Linux drivers/irqchip/qcom/pdc.c (the enable banks at 0x10, a pin's configuration
 * at 0x110 + 4 a pin; its type values, falling edge 2) and pinctrl-msm.c's msm_dirconn_irq_set_type
 * (the SPI configuration word, reached only through SCM, board/scm.h).
 *
 * Nothing here is wired to a pin or an interrupt yet: helpers only, until a caller on a device says
 * the route above is the one the hardware takes (the SPI word below, in particular).
 */
#ifndef HAKIOS_PDC_H
#define HAKIOS_PDC_H

#include "scm.h"

#ifndef HAKIOS_PDC
#error "say where the PDC is mapped: #define HAKIOS_PDC before including board/pdc.h"
#endif
#ifndef PDC_BASE
#error "say where the PDC is: #define PDC_BASE before including board/pdc.h"
#endif
#ifndef PDC_SPI_CFG_BASE
#error "say where the SPI word is: #define PDC_SPI_CFG_BASE before including board/pdc.h"
#endif

#define PDC_SIZE                0x400UL

/* GPIO 9's direct connection, named for this SoC (see the head of this file) */
#define PDC_DIRCONN_GPIO        9
#define PDC_DIRCONN_SPI         537
#define PDC_DIRCONN_INTID       569             /* the SPI + 32; PDC pin 57's hwirq in Linux */
#define PDC_DIRCONN_PIN         57

#define PDC_IRQ_CFG(pin)        ((HAKIOS_PDC) + 0x110UL + 4UL * (pin))
#define PDC_IRQ_ENABLE(bank)    ((HAKIOS_PDC) + 0x10UL + 4UL * (bank))
#define PDC_IRQ_ENABLE_BIT(pin) (1u << ((pin) % 32))

/* a pin's configuration word: the type in bits 2:0 (pdc.c's enum pdc_irq_config_bits) */
#define PDC_CFG_MASK            7u
#define PDC_CFG_FALLING_EDGE    2u

/* GPIO 9 as a falling edge: PDC pin 57's configuration word, the other bits as found (Linux's
 * qcom_pdc_gic_set_type writes the whole word; keeping the rest is the same write where they are
 * not the type, and does not presume they are nothing). */
static inline void __attribute__((unused))
pdc_dirconn_config(void)
{
	uint32_t val = rd(PDC_IRQ_CFG(PDC_DIRCONN_PIN));

	val &= ~PDC_CFG_MASK;
	val |= PDC_CFG_FALLING_EDGE;
	wr(PDC_IRQ_CFG(PDC_DIRCONN_PIN), val);
}

/* the enable bank word holding pin 57 (bank 1), bit 25 set or cleared only, the rest as found */
static inline void __attribute__((unused))
pdc_dirconn_set_enabled(bool on)
{
	uint32_t val = rd(PDC_IRQ_ENABLE(PDC_DIRCONN_PIN / 32));

	val = on ? val | PDC_IRQ_ENABLE_BIT(PDC_DIRCONN_PIN) : val & ~PDC_IRQ_ENABLE_BIT(PDC_DIRCONN_PIN);
	wr(PDC_IRQ_ENABLE(PDC_DIRCONN_PIN / 32), val);
}

static inline void __attribute__((unused))
pdc_dirconn_enable(void)
{
	pdc_dirconn_set_enabled(true);
}

static inline void __attribute__((unused))
pdc_dirconn_disable(void)
{
	pdc_dirconn_set_enabled(false);
}

/*
 * The SPI's configuration word for this interrupt (Linux pinctrl-msm.c, msm_dirconn_irq_set_type:
 * spi_cfg_regs from the pinctrl node's second register, 0x17c000f0 in sdmmagpie-pinctrl.dtsi,
 * indexed by the parent irq's hwirq -- here the INTID 569: word ((569 - 32) / 32) = 16 past the
 * base, bit (569 - 32) % 32 = 25, set for a level interrupt). Reached only through SCM:
 * hakios_scm_io_read()/hakios_scm_io_write() in board/scm.h.
 *
 * Doc-silent discrepancy, kept visible: indexing that word by the SPI (537) instead of the INTID
 * puts it elsewhere (0x17c00104, bit 16, on that reading). The INTID formula is the dirconn source's
 * own, so it is the one used here; a readback on a device must settle which the hardware takes,
 * before this is called as part of bringing the pin up.
 */
#define PDC_SPI_CFG_REG         (PDC_SPI_CFG_BASE + (((PDC_DIRCONN_INTID - 32) / 32) * 4))
#define PDC_SPI_CFG_BIT         (1u << ((PDC_DIRCONN_INTID - 32) % 32))

/* set this interrupt's bit in its SPI configuration word (level = 1), the other bits as found;
 * TrustZone's status (0: done), and nothing written if the word could not be read */
static inline int __attribute__((unused))
pdc_dirconn_spi_cfg_level(void)
{
	uint32_t val;
	int result = hakios_scm_io_read(PDC_SPI_CFG_REG, &val);

	if (result != 0) {
		return result;
	}
	return hakios_scm_io_write(PDC_SPI_CFG_REG, val | PDC_SPI_CFG_BIT);
}

#endif /* HAKIOS_PDC_H */
