/*
 * The LCD bias block (LCDB) of a PMIC -- on the phones this is for, the PM6150L's at SPMI
 * slave 5, peripheral 0xec (id 0x5ec) -- and its two rails: the positive one (LDO, the panel's
 * lab) and the negative one (NCP, its ibb), behind the one module enable the block has.
 *
 * board/lcdb.c has the registers and the sequence; this file is only what a caller is offered,
 * in board/regulator.h's form: each function says what went wrong instead of true/false --
 * "NULL when RPMh has said done, else its words (board/rpmh.h)" (regulator.h:44-51), here NULL
 * when the LCDB has taken what was asked, else the arbiter's words (SPMI_SAYS_*,
 * board/spmi.h) or this driver's when the arbiter said nothing wrong.
 *
 * Voltages are in millivolts, 4000 to 6000 on either rail: pm6150l.dtsi:185-204 names
 * lcdb_ldo/lcdb_ncp with regulator-min-microvolt 4000000 and regulator-max-microvolt 6000000.
 * (The A71 baseline recorded the minimum as UNKNOWN -- "malformed in decompile", max 6000000;
 * a71/docs/hardware-baseline.md:329-330: the dtsi above is the source for the 4000.)
 *
 * NOT RUN ON A PHONE, and nothing calls this yet: no panel driver is wired to it here.
 */
#ifndef HAKIOS_LCDB_H
#define HAKIOS_LCDB_H

#include <stdint.h>

enum hakios_lcdb_rail {
	HAKIOS_LCDB_LDO,
	HAKIOS_LCDB_NCP,
};

/* Ask for `millivolts' on rail `r' (4000 to 6000): the boost is set first, above the higher
 * of the two stored rails by its headroom, then the rail. Stored here whether or not the
 * module is on; written to the block at once either way. NULL, or what went wrong (and then
 * the stored voltage is as it was). */
const char *hakios_lcdb_voltage(enum hakios_lcdb_rail r, uint32_t millivolts);

/* Take a reference on the module for rail `r': the first sends the block through its enabling
 * sequence (board/lcdb.c), later ones only count. NULL when the module is on. */
const char *hakios_lcdb_on(enum hakios_lcdb_rail r);

/* Give one back: at the last one the module is switched off. A withdrawal with nothing taken
 * is a no-op (board/regulator.h: hakios_regulator_withdraw of an unasked regulator). */
const char *hakios_lcdb_off(enum hakios_lcdb_rail r);

/* What the block was left at, read back: NULL and mv[0..1] (LDO, NCP) only when the
 * module enable is set, the outputs are up and both voltage codes decode inside
 * 4000..6000; else what went wrong and mv[] untouched. Reads only (no write, no
 * reference, nothing stored): a rail never asked for in this run cannot be told
 * from the block never having been switched on except by the enable and outputs-up
 * bits, which is why both are required. */
const char *hakios_lcdb_left_on(uint32_t mv[2]);

#endif /* HAKIOS_LCDB_H */
