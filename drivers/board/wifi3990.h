/*
 * A WCN3990 radio on SNOC (radio_model 2, board/board.h): its rails switched on in board order,
 * the WLFW service on the modem's QRTR spoken to (the indications asked for, the host's
 * capabilities, the MSA memory agreed and handed to the firmware, the board data sent in
 * pieces), and the firmware's "MSA ready" and "firmware ready" waited for. Nothing after that:
 * no MLME, no mission mode; the copy engines are read (ce_probe), the CE0/CE3 src and
 * CE2 dst rings allocated and programmed (ce_init_pipes, board/wifi3990.c), and a
 * send function exists uncalled (htif_send) -- this stops where the skeleton
 * stopped, three steps past it
 * (tmp/wifi3990/wifi3990_skeleton.{c,h}), before any of that exists here.
 *
 * NOT RUN ON A PHONE, and nothing calls this yet: no drivers.c entry, no Kconfig. The message
 * descriptions are ath10k's, taken out by tools/mk-wlfw3990.sh at build time; without them
 * hakios_wifi3990_on() says so and touches nothing (board/wlfw.c's pattern).
 *
 * Thread context only, like everything it calls (the QMI helpers wait, the regulator votes,
 * the waits poll): never from an interrupt, never while another on/off of this radio runs.
 * hakios_wifi3990_quiesce() is the run's-end form, for afterwards.
 */
#ifndef _HAKIOS_WIFI3990_H
#define _HAKIOS_WIFI3990_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Power the radio the board describes (board->wifi: radio_model 2, its MSA region, the three
 * named rails and the board-data file) and run the exchange above: NULL when the firmware has
 * said it is ready, else what went wrong -- and then what was switched on is switched off
 * again in reverse. A board that does not describe this radio (another radio_model, no MSA
 * region, an unnamed rail -- the 3.3 V rail's name included, board/wifi3990.c) is refused
 * before anything is touched: a rail that is not named is not guessed at. Already on: said,
 * and nothing touched.
 */
const char *hakios_wifi3990_on(void);

/*
 * Switch the radio off: the MSA memory given back first if it was assigned (best effort: a
 * refusal neither surfaces nor keeps the rails on), then the transport, the XO, the rails in
 * reverse: NULL when it is off (it is off either way). Idempotent: off when already off
 * touches nothing, and the memory is released at most once. No message is sent to the
 * firmware: the exchange has no mode to undo before "firmware ready".
 */
const char *hakios_wifi3990_off(void);

/*
 * At the run's end, with no on or off in flight: the rails withdrawn with `leaving' set (no
 * RPMh lock, board/regulator.h) and the XO turned off, no QMI send and no wait. The transport
 * handle is left as it stands (the run is over), and so is the hypervisor assignment: no
 * release here, and a later on() assigns afresh. Does nothing when the radio is off.
 */
void hakios_wifi3990_quiesce(void);

/*
 * The mechanisms this exchange needs that the tree does not have yet, declared here and
 * defaulted weak in board/wifi3990.c to saying so (board/lx.c's pattern): whoever wires the
 * XO clock and the hypervisor assignment overrides them, and until then hakios_wifi3990_on()
 * fails at the XO and rolls back, rails and all, having touched nothing it cannot undo.
 * hakios_wifi3990_bdf() defaults to the small image's file (board/wifi.c's hakios_wifi_file,
 * as board/wlfw.c reads its files); NULL from it: the file is not there.
 */
const char *hakios_wifi3990_xo_enable(void);
void hakios_wifi3990_xo_disable(void);
const char *hakios_wifi3990_hyp_assign(uint64_t address, uint32_t size);
/* the assignment's undo (board/wifi3990_platform.h, strong there): the rollback calls it
 * once, when the assignment succeeded, first, and swallows its refusal (board/wifi3990.c) */
const char *hakios_wifi3990_hyp_release(uint64_t address, uint32_t size);
const uint8_t *hakios_wifi3990_bdf(const char *name, uint64_t *size);

#endif /* _HAKIOS_WIFI3990_H */
