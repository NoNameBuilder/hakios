/*
 * A model of the SoC's pin controller (TLMM): a configuration and a level register for each of 256
 * pins, where a test says they are, and its interrupt configuration and status words (+8, +0xc,
 * kept as written). For the tests of what drives pins: a write outside a pin's four registers is
 * counted, and so is a pin made an output before anybody said which level it is to have.
 */
#ifndef TLMM_MODEL_H
#define TLMM_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define PINS            256
static struct {
	uint32_t base;
	uint32_t cfg[PINS], io[PINS], intr_cfg[PINS], intr_status[PINS];
	bool input[PINS];               /* what is outside on the pin */
	unsigned reads, writes, elsewhere;
	unsigned drove_wrong;           /* a pin became an output while its level was not the one asked for last */
	int wanted[PINS];               /* -1: nothing asked yet */
	void (*after_write)(void);      /* for a test with something on the pins: called when a pin's registers changed */
} model;

static inline uint32_t
tlmm_model_rd(vm_offset_t address)
{
	uint32_t offset = (uint32_t)(address - model.base), pin = offset / 0x1000, reg = offset % 0x1000;

	if (address < model.base || pin >= PINS || (reg != 0 && reg != 4 && reg != 8 && reg != 0xc)) {
		model.elsewhere++;
		return 0;
	}
	model.reads++;
	return reg == 0 ? model.cfg[pin] : reg == 4 ? (model.io[pin] & 2) | (model.input[pin] ? 1 : 0) :
	    reg == 8 ? model.intr_cfg[pin] : model.intr_status[pin];
}

static inline void
tlmm_model_wr(vm_offset_t address, uint32_t value)
{
	uint32_t offset = (uint32_t)(address - model.base), pin = offset / 0x1000, reg = offset % 0x1000;

	if (address < model.base || pin >= PINS || (reg != 0 && reg != 4 && reg != 8 && reg != 0xc)) {
		model.elsewhere++;
		return;
	}
	model.writes++;
	if (reg == 4) {
		model.io[pin] = value;
		model.wanted[pin] = (value & 2) ? 1 : 0;
	} else if (reg == 8) {
		model.intr_cfg[pin] = value;
	} else if (reg == 0xc) {
		model.intr_status[pin] = value;
	} else {
		if ((value & 1u << 9) && !(model.cfg[pin] & 1u << 9) && model.wanted[pin] < 0) {
			model.drove_wrong++;    /* an output before anybody said which level */
		}
		model.cfg[pin] = value;
	}
	if (model.after_write != NULL) {
		model.after_write();
	}
}

/* the pins at that address, nothing asked of any yet */
static inline void
tlmm_model_at(uint32_t base)
{
	model.base = base;
	for (unsigned i = 0; i < PINS; i++) {
		model.wanted[i] = -1;
		model.intr_cfg[i] = 0;
		model.intr_status[i] = 0;
	}
}

#endif /* TLMM_MODEL_H */
