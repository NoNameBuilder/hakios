/*
 * The WCN3990's platform pieces board/wifi3990.c left as hooks (board/wifi3990.h): the XO clock
 * voted through RPMh by its command-database name, and the MSA memory handed to the modem and
 * the WLAN VMs by a TrustZone memory-protection assignment. board/wifi3990_platform.c defines
 * them strong, over wifi3990.c's weak "not wired" defaults. wifi3990.c calls the XO and
 * assignment hooks on power-on and this release first in its rollback.
 */
#ifndef _HAKIOS_WIFI3990_PLATFORM_H
#define _HAKIOS_WIFI3990_PLATFORM_H

#include <stdint.h>

/*
 * Give `size' bytes at `address' back to HLOS alone (board/wifi3990_platform.c): the assignment's
 * undo, called first in wifi3990.c's rollback (once, when the assignment was made). NULL when
 * TrustZone has taken it back, else what went wrong.
 */
const char *hakios_wifi3990_hyp_release(uint64_t address, uint32_t size);

#endif /* _HAKIOS_WIFI3990_PLATFORM_H */
