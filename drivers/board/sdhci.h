/*
 * The SDHCI sector API (drivers/board/sdhci.c): what a driver that
 * needs card sectors (an MSC gadget's backing store, say) calls instead of
 * speaking CMD17/CMD24 itself. The contract is the one in sdhci.c's definition:
 * 0 on success, -1 said and refused otherwise, buf caller-owned at 512
 * bytes per sector, and no card identified (sdmmc>=2 has not run to
 * success) means no reads at all.
 */
#ifndef HAKIOS_SDHCI_H
#define HAKIOS_SDHCI_H

#include <stdint.h>

int hakios_sdhci_read_sectors(uint64_t lba, uint32_t count, uint8_t *buf);
int hakios_sdhci_write_sectors(uint64_t lba, uint32_t count, const uint8_t *buf);
uint32_t hakios_sdhci_sector_count(void);

#endif /* HAKIOS_SDHCI_H */
