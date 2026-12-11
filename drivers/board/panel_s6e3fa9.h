/*
 * A Samsung S6E3FA9 AMOLED panel (the feature "panel-s6e3fa9", board/board.h), powered and
 * commanded as its board's panel { } says: the supplies vddio, lab, ibb and vdda, the GPIO
 * supplies vddi and vddr behind their pins, and the reset and TE pins.
 *
 * NOT RUN ON A PHONE. Called once from drivers/board/drivers.c (hakios_drivers_init, after
 * the backlight's start) on a board with the feature; a failure is said there and the boot
 * carries on. Its DCS command tables are in this tree (below).
 *
 * Thread context only, like everything they call: hakios_dsi_send() polls with delays and
 * takes a lock, and sleep_ms() sleeps; never from an interrupt, never at the run's end
 * (hakios_panel_s6e3fa9_quiesce() is for that).
 */
#ifndef _HAKIOS_PANEL_S6E3FA9_H
#define _HAKIOS_PANEL_S6E3FA9_H

#include <stdbool.h>
#include <stdint.h>

struct hakios_board;

/*
 * One DCS command to send, and how long the panel is then left alone. The tables themselves
 * (hakios_panel_tx_on_cmds, hakios_panel_tx_off_cmds) are defined in board/panel_s6e3fa9_dcs.c
 * from board/panel_s6e3fa9_init.inc, kept unmodified with its attribution (Samsung, GPL version
 * 2 only; see that file's head). Each row's payload is at bytes[7..], its length is
 * (bytes[5] << 8) | bytes[6] and its delay is byte 4, sent high-speed for on and low-power for
 * off (hakios_dsi_send() takes neither a payload under 2 bytes nor one of 13 or more, and its
 * rows are 2 to 10).
 */
struct hakios_panel_tx {
	const uint8_t *data;
	unsigned len;
	uint32_t delay_ms;
	bool high_speed;
};

extern const struct hakios_panel_tx hakios_panel_tx_on_cmds[];
extern const unsigned hakios_panel_tx_on_count;
extern const struct hakios_panel_tx hakios_panel_tx_off_cmds[];
extern const unsigned hakios_panel_tx_off_count;

/*
 * Power the panel described by `board' (its panel { }) and replay the on commands: NULL
 * when it is on, else what went wrong, and then what was switched on is switched off again.
 * A board that does not describe this panel (model, a supply or its millivolts, a pin) is
 * refused before any write: 0 millivolts is "not said" (board/board.h), and a
 * supply that is not said is not guessed at -- except lab and ibb both not said, where
 * what the firmware left the LCDB at is read back and adopted for this on (board/lcdb.h);
 * the readback writes nothing. Assumes the DSI clocks are already on (the
 * firmware leaves them on; there is no clocks-on call to make here, and ownership is
 * backlight.c's, board/backlight_core.h). Already on: said, and nothing touched.
 */
const char *hakios_panel_s6e3fa9_on(const struct hakios_board *board);

/*
 * Replay the off commands and power the panel down, supplies in reverse, DSI clocks off
 * once: NULL when it is off, else what went wrong (the power-down happens either way).
 * Idempotent: off when already off touches nothing.
 */
const char *hakios_panel_s6e3fa9_off(const struct hakios_board *board);

/*
 * At the run's end, with no on or off in flight: the reset low and the supplies withdrawn
 * without RPMh's lock (`leaving', as the touch drivers pass it), with no DCS send, no sleep
 * and no clocks-off (none of those may run there). Does nothing when the panel is off.
 */
void hakios_panel_s6e3fa9_quiesce(void);

#endif /* _HAKIOS_PANEL_S6E3FA9_H */
