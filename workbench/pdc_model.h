/*
 * A model of the wake-up interrupt block (the PDC, board/pdc.h): the enable banks (0x10, four
 * words of 32 pins) and a configuration word for each of 126 pins (0x110 + 4 a pin), kept as
 * written. A read or write outside those registers is counted, and refused, as tlmm_model.h
 * refuses a fifth register of a pin.
 */
#ifndef PDC_MODEL_H
#define PDC_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define PDC_MODEL_PINS          126     /* Linux pdc.c: MAX_IRQS */
#define PDC_MODEL_BANKS         4       /* (126 / 32) + 1 */
static struct {
	uint32_t base;
	uint32_t cfg[PDC_MODEL_PINS], enable[PDC_MODEL_BANKS];
	unsigned reads, writes, elsewhere;
	void (*after_write)(void);          /* for a test with an order to note: called when the block changed */
} model;

static inline uint32_t
pdc_model_rd(vm_offset_t address)
{
	uint32_t offset;

	if (address < model.base) {
		model.elsewhere++;
		return 0;
	}
	offset = (uint32_t)(address - model.base);
	if (offset % 4 != 0 || ((offset < 0x10 || offset >= 0x10 + 4 * PDC_MODEL_BANKS) &&
	    (offset < 0x110 || offset >= 0x110 + 4 * PDC_MODEL_PINS))) {
		model.elsewhere++;
		return 0;
	}
	model.reads++;
	return offset >= 0x110 ? model.cfg[(offset - 0x110) / 4] : model.enable[(offset - 0x10) / 4];
}

static inline void
pdc_model_wr(vm_offset_t address, uint32_t value)
{
	uint32_t offset;

	if (address < model.base) {
		model.elsewhere++;
		return;
	}
	offset = (uint32_t)(address - model.base);
	if (offset % 4 != 0 || ((offset < 0x10 || offset >= 0x10 + 4 * PDC_MODEL_BANKS) &&
	    (offset < 0x110 || offset >= 0x110 + 4 * PDC_MODEL_PINS))) {
		model.elsewhere++;
		return;
	}
	model.writes++;
	if (offset >= 0x110) {
		model.cfg[(offset - 0x110) / 4] = value;
	} else {
		model.enable[(offset - 0x10) / 4] = value;
	}
	if (model.after_write != NULL) {
		model.after_write();
	}
}

/* the block at that address, nothing set in it yet */
static inline void
pdc_model_at(uint32_t base)
{
	model.base = base;
	for (unsigned i = 0; i < PDC_MODEL_PINS; i++) {
		model.cfg[i] = 0;
	}
	for (unsigned i = 0; i < PDC_MODEL_BANKS; i++) {
		model.enable[i] = 0;
	}
	model.reads = model.writes = model.elsewhere = 0;
	model.after_write = NULL;
}

#endif /* PDC_MODEL_H */
