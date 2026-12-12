/*
 * The USB Type-C controller's last probe sample (drivers/board/typec.c): what a
 * driver that needs the port's orientation or vbus state (the DWC3 gadget's QMP
 * lane flip, say) calls instead of speaking SPMI itself. The sample is the one
 * typec=1 decode at boot -- ponytail: never re-read, so a cable move after boot
 * is invisible until reset; -1 means no sample was taken (typec=1 has not run,
 * or nothing was attached for the orientation).
 */
#ifndef HAKIOS_TYPEC_H
#define HAKIOS_TYPEC_H

int hakios_typec_orientation(void);   /* -1 unknown, 0 normal (CC1 active), 1 flipped (CC2 active) */
int hakios_typec_vbus_present(void);  /* -1 unknown, 0 off, 1 on (MISC_STATUS bit 5 of the sample) */

#endif /* HAKIOS_TYPEC_H */
