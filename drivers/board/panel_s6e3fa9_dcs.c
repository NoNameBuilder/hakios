/*
 * The S6E3FA9 DCS tables (board/panel_s6e3fa9.h): the on/off commands the panel driver
 * replays. The bytes are the transcription in panel_s6e3fa9_init.inc, kept unmodified
 * with its attribution (Samsung, GPL version 2 only; see that file's head):
 * each row's payload is at bytes[7..], its length is (bytes[5] << 8) | bytes[6] and its
 * delay is byte 4 (the inc's delay_ms), sent high-speed for on and low-power for off.
 */
#include "panel_s6e3fa9.h"
#include "panel_s6e3fa9_init.inc"

const struct hakios_panel_tx hakios_panel_tx_on_cmds[] = {
	{ (const uint8_t *)(s6e3fa9_tx_on[0].bytes + 7), (s6e3fa9_tx_on[0].bytes[5] << 8) | s6e3fa9_tx_on[0].bytes[6], s6e3fa9_tx_on[0].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[1].bytes + 7), (s6e3fa9_tx_on[1].bytes[5] << 8) | s6e3fa9_tx_on[1].bytes[6], s6e3fa9_tx_on[1].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[2].bytes + 7), (s6e3fa9_tx_on[2].bytes[5] << 8) | s6e3fa9_tx_on[2].bytes[6], s6e3fa9_tx_on[2].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[3].bytes + 7), (s6e3fa9_tx_on[3].bytes[5] << 8) | s6e3fa9_tx_on[3].bytes[6], s6e3fa9_tx_on[3].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[4].bytes + 7), (s6e3fa9_tx_on[4].bytes[5] << 8) | s6e3fa9_tx_on[4].bytes[6], s6e3fa9_tx_on[4].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[5].bytes + 7), (s6e3fa9_tx_on[5].bytes[5] << 8) | s6e3fa9_tx_on[5].bytes[6], s6e3fa9_tx_on[5].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[6].bytes + 7), (s6e3fa9_tx_on[6].bytes[5] << 8) | s6e3fa9_tx_on[6].bytes[6], s6e3fa9_tx_on[6].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[7].bytes + 7), (s6e3fa9_tx_on[7].bytes[5] << 8) | s6e3fa9_tx_on[7].bytes[6], s6e3fa9_tx_on[7].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[8].bytes + 7), (s6e3fa9_tx_on[8].bytes[5] << 8) | s6e3fa9_tx_on[8].bytes[6], s6e3fa9_tx_on[8].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[9].bytes + 7), (s6e3fa9_tx_on[9].bytes[5] << 8) | s6e3fa9_tx_on[9].bytes[6], s6e3fa9_tx_on[9].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[10].bytes + 7), (s6e3fa9_tx_on[10].bytes[5] << 8) | s6e3fa9_tx_on[10].bytes[6], s6e3fa9_tx_on[10].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[11].bytes + 7), (s6e3fa9_tx_on[11].bytes[5] << 8) | s6e3fa9_tx_on[11].bytes[6], s6e3fa9_tx_on[11].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[12].bytes + 7), (s6e3fa9_tx_on[12].bytes[5] << 8) | s6e3fa9_tx_on[12].bytes[6], s6e3fa9_tx_on[12].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[13].bytes + 7), (s6e3fa9_tx_on[13].bytes[5] << 8) | s6e3fa9_tx_on[13].bytes[6], s6e3fa9_tx_on[13].delay_ms, true },
	{ (const uint8_t *)(s6e3fa9_tx_on[14].bytes + 7), (s6e3fa9_tx_on[14].bytes[5] << 8) | s6e3fa9_tx_on[14].bytes[6], s6e3fa9_tx_on[14].delay_ms, true },
};
const unsigned hakios_panel_tx_on_count = sizeof(s6e3fa9_tx_on) / sizeof(s6e3fa9_tx_on[0]);

const struct hakios_panel_tx hakios_panel_tx_off_cmds[] = {
	{ (const uint8_t *)(s6e3fa9_tx_off[0].bytes + 7), (s6e3fa9_tx_off[0].bytes[5] << 8) | s6e3fa9_tx_off[0].bytes[6], s6e3fa9_tx_off[0].delay_ms, false },
	{ (const uint8_t *)(s6e3fa9_tx_off[1].bytes + 7), (s6e3fa9_tx_off[1].bytes[5] << 8) | s6e3fa9_tx_off[1].bytes[6], s6e3fa9_tx_off[1].delay_ms, false },
};
const unsigned hakios_panel_tx_off_count = sizeof(s6e3fa9_tx_off) / sizeof(s6e3fa9_tx_off[0]);
