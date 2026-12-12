/*
 * A regulator asked of RPMh by name, and its vote given back: the one place the touch
 * drivers (board/ft5x06.c, board/fts.c, board/goodix.c) ask for a supply.
 *
 * The semantics are board/ft5x06.c's ft5x06 supply_on/supply_off as they were: the
 * command database and RPMh's sequencer are mapped here, lazily, on first use (from
 * the SoC file's rpmh { }, board/board.h); the resource must be a regulator (its
 * address has 4 in bits 19:16); the voltage is asked verbatim, with the enable and
 * the LDO high-performance mode, in one request; *asked is set to the regulator's
 * address before the request is sent (whether it goes through or not), and cleared
 * before the withdrawal is sent; a withdrawal when *asked is 0 is a no-op; and the
 * request is sent without RPMh's lock when `leaving' (the run's end: the other
 * cores are stopped, one of them perhaps holding it).
 */
#ifndef HAKIOS_REGULATOR_H
#define HAKIOS_REGULATOR_H

#include <stdbool.h>
#include <stdint.h>

/* a regulator's registers, from its address: millivolts, enable, mode */
#ifndef VRM_VOLTAGE
#define VRM_VOLTAGE             0
#define VRM_ENABLE              4
#define VRM_MODE                8
#define VRM_MODE_LDO_HPM        7
#endif

/* what board/rpmh.h says when RPMh does not answer (a triggered request may be in force) */
#ifndef RPMH_SAYS_NO_ANSWER
#define RPMH_SAYS_NO_ANSWER     "no answer to the request"
#endif

/*
 * Ask for the regulator `name' at `millivolts'. *asked is that regulator's RPMh
 * address once the request has been sent (set before it is sent); 0 (unchanged)
 * when there is no such regulator. True when RPMh said the request is done.
 */
bool hakios_regulator_on(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving);

/* Withdraw this driver's vote for `name', if it asked (`*asked' != 0): only the enable. */
void hakios_regulator_off(const char *name, uint32_t *asked, bool leaving);

/*
 * The same asking and withdrawing, saying what went wrong instead of true/false: NULL
 * when RPMh has said done, else its words (board/rpmh.h). For board/goodix.c, whose
 * vote is withdrawn when the request was only not answered: a triggered request may
 * be in force. The withdrawal clears *asked only when RPMh has said done.
 */
const char *hakios_regulator_vote(const char *name, uint32_t millivolts, uint32_t *asked, bool leaving);
const char *hakios_regulator_withdraw(const char *name, uint32_t *asked, bool leaving);

/*
 * The RPMh address of a named resource in the command database this file maps (0: none there), and
 * one write through RPMh without its lock -- whoever sends takes hakios_rpmh_lock() around it, as
 * board/rpmh.h says. For a clock voted by name (board/wifi3990_platform.c's XO), which is no
 * regulator: its address has no 4 in bits 19:16 to check, and no voltage to ask.
 */
uint32_t hakios_regulator_cmd_db_address(const char *name);
const char *hakios_regulator_rpmh_send(const uint32_t *address, const uint32_t *data, unsigned count);

/*
 * A rail resource asked for by level (gfx.lvl & friends): its RPMh address and the levels RPMh
 * numbers it by, from the command database this file maps -- or, while the SoC file names no
 * blob (cmd_db == 0), from the board data's fallback table (address and levels, soc: rpmh { }).
 * Either of levels/count may be NULL for the address alone. 0: no such resource.
 */
uint32_t hakios_regulator_cmd_db_levels(const char *name, uint16_t *levels, unsigned max, unsigned *count);

#endif /* HAKIOS_REGULATOR_H */
