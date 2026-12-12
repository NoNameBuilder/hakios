/*
 * The SDHCI sector API (drivers/board/sdhci.c): what a driver that
 * needs card sectors (an MSC gadget's backing store, say) calls instead of
 * speaking CMD17/CMD24 itself. The contract is the one in sdhci.c's definition:
 * 0 on success, -1 said and refused otherwise, buf caller-owned at 512
 * bytes per sector, and no card identified (sdmmc>=2 has not run to
 * success) means no reads at all. The eMMC write API below is armed
 * only by an emmc>=6 identification; no probe path calls it.
 */
#ifndef HAKIOS_SDHCI_H
#define HAKIOS_SDHCI_H

#include <stdint.h>

int hakios_sdhci_read_sectors(uint64_t lba, uint32_t count, uint8_t *buf);
int hakios_sdhci_write_sectors(uint64_t lba, uint32_t count, const uint8_t *buf);
uint32_t hakios_sdhci_sector_count(void);
/* the eMMC's 512-byte sectors, 0 when the APIs are not armed (no emmc>=6
 * identification to success, or a hardware failure closed them), ready-
 * gated like hakios_sdhci_sector_count(): SEC_COUNT from EXT_CSD when
 * read (emmc=2), else the CSD's. Nothing wires this to the dwc3 MSC
 * gadget (that stays the microSD card's): eMMC-as-MSC would expose the
 * boot-critical userdata/system areas. */
uint32_t hakios_emmc_sector_count(void);
/* the eMMC write side, same 0/-1 contract: CMD24 per sector at the
 * timing the arming (emmc>=6) identification left. General by design:
 * which LBAs may be written is the caller's policy -- probes never
 * call it, and it is NOT wired to the dwc3 MSC gadget either. */
int hakios_emmc_write_sectors(uint64_t lba, uint32_t count, const uint8_t *buf);
/* the eMMC read side, same 0/-1 contract and emmc>=6 arming: CMD17 per
 * sector at the timing the arming identification left. Never powers the
 * card on itself; the emmc>=6 GPT say reads through it (emmc=3 stays on
 * the probe-local reader). NOT wired to the dwc3 MSC gadget either. */
int hakios_emmc_read_sectors(uint64_t lba, uint32_t count, uint8_t *buf);

#endif /* HAKIOS_SDHCI_H */
