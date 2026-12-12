#ifndef HAKIOS_S2MPB03_H
#define HAKIOS_S2MPB03_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The Samsung S2MPB03 companion PMIC (board/s2mpb03.c): the camera sensors'
 * supply LDOs on the A71, behind kind HAKIOS_SUPPLY_S2MPB03 ("s2mN MVmV").
 * Probed lazily on first use, from the board's cameras { } pmic_pins.
 */
bool hakios_s2mpb03_ldo_on(unsigned n, unsigned mv);
void hakios_s2mpb03_ldo_off(unsigned n);

#endif
