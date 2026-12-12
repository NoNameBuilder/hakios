/*
 * The microSD SDHCI host (soc: sdhci { }, SDCC2): a probe, not a card driver.
 *
 * sdmmc=1    the GCC SDCC2 clocks on (below) and the host controller's
 *            version and capability registers read and said. Nothing else:
 *            no card is initialised, no command is sent, no interrupt taken.
 *
 * sdmmc=6    as sdmmc=5, plus the UHS-I speed attempt right after
 *            identify (below), plus a guarded write test: only a blank card
 *            (no MBR signature, no EFI PART, sector 0 all zero) gets a
 *            pattern written to sector 0, read back and compared, then
 *            zeroed again. Any other card: refused, nothing written.
 *            The write API itself (hakios_sdhci_write_sectors) is
 *            general; blank-card policy lives in this probe path.
 *            The UHS attempt (sdmmc=6 only, before the first data read
 *            so the reads below run at whatever speed it leaves):
 *            SCR (ACMD51) gates spec version/spec3, CMD6 CHECK reads
 *            the 64-byte switch status (support byte 13 valid only
 *            with spec3, as mmc_read_switch() takes it), CMD6 SET
 *            group 0 to SDR104 (3) with CMD19/DLL tuning, else SDR50
 *            (2) untuned -- the sdhci-msm tuning-needed gate -- else
 *            refused untouched. HC2 timing bits + the 1.8 V bit are
 *            set and the GCC clock raised to the F-table's 208/100
 *            MHz entries; sector 0 is re-read at speed as proof.
 *            ANY failure restores the identification clock, clears
 *            the HC2 bits and CMD6-sets group 0 back to 0.
 *   ponytail: 1.8 V signaling is the HC2 bit only (the slot's IO
 *   regulator level is the bootloader's, as the HS200 attempt's);
 *   mainline's CMD11 voltage-switch handshake inside identify is
 *   not done -- a wrong IO level shows as switch/tuning failure
 *   and the restore above runs. HS (50 MHz) and SDR12/25/DDR50
 *   wait for a consumer.
 *
 * sdmmc=5    as sdmmc=4, plus: when the MBR carries a protective 0xee
 *            entry, LBA 1 is read and said as a GPT header (signature,
 *            revision, header size, my-LBA, entries-LBA/count/size,
 *            header CRC checked) and the first entries sector's first
 *            four present entries said. No 0xee: the sdmmc=4 MBR say
 *            is the whole parse.
 *
 * sdmmc=4    identification, then sector 0 read through the sector-read
 *            API below (hakios_sdhci_read_sectors(), for a future MSC
 *            gadget to share) and its MBR said entry by entry; a type
 *            0xee entry is said as a GPT protective MBR. Still no writes.
 *
 * sdmmc=3    identification, then one single-block PIO read of block 0
 *            (512 bytes through the data port, no DMA): the first 32 and
 *            last 16 bytes said, with the bytes at 510-511 as the MBR
 *            signature check. Nothing is written to the card.
 *   ponytail: no DMA (SDMA/ADMA unprogrammed), no writes, and no CMD18:
 *   the read API loops CMD17 per sector, so no CMD12 stop is ever needed.
 *   Still at the 400 kHz identification clock unless sdmmc=6's UHS
 *   attempt (above) succeeds.
 *
 * sdmmc=2    identification only (below): the SDCC2 clocks on at the
 *            400 kHz identification rate, the host software-reset, bus
 *            power on at 3.3 V, then CMD0/CMD8/ACMD41/CMD2/CMD3/CMD9/
 *            CMD7(/CMD16) and the card's RCA and capacity said. No data
 *            block is ever transferred.
 *   ponytail: data transfer and a block layer when an MMC core exists to
 *   register the card with; the clock is raised only by sdmmc=6's UHS
 *   attempt (else identification rate), until then.
 *
 * emmc=1/2/3/4/5/6 the SDCC1 host's eMMC, read-only probe paths: the
 *            GCC SDCC1 clocks on at the 400 kHz identification rate, host
 *            reset, power on, then CMD0/CMD1 (sector mode)/CMD2/CMD3
 *            (RCA 1)/CMD9/CMD7(/CMD16) as mmc_attach_mmc()/mmc_init_card()
 *            (drivers/mmc/core/mmc.c) walk an eMMC, the CSD capacity said,
 *            and sector 0 read back once by PIO and said (first 32 bytes,
 *            the 510 signature -- a GPT protective MBR on a stock part).
 *            The card is powered off on the way out, and the sector-read
 *            API above is NOT pointed at it: that stays the microSD card's.
 *            At emmc=2, after select, CMD8 (SEND_EXT_CSD, mmc_get_ext_csd()
 *            via mmc_send_adtc_data(): arg 0, R1, one 512-byte block) is
 *            read once by the same PIO harness and the capacity is taken
 *            from SEC_COUNT (EXT_CSD_SEC_COUNT, mmc_decode_ext_csd()) when
 *            nonzero -- the figure that supersedes the CSD's above ~2 GiB
 *            -- else the CSD's stands. hakios_emmc_sector_count() says
 *            the winning figure when the APIs are armed (emmc>=6), else
 *            0; it is NOT wired to the MSC gadget (that
 *            stays the microSD card's: eMMC-as-MSC would expose the
 *            boot-critical userdata/system areas to a host).
 *            At emmc=3, after the sector-0 proof, a protective 0xee MBR
 *            entry leads into the same GPT say sdmmc=5 uses, over the
 *            eMMC reader: LBA 1's header (EFI PART, header CRC) and the
 *            entries table streamed sector by sector (up to eight
 *            present entries said; the entries CRC is checked when the
 *            whole table fits the 64 KiB cap, else said unchecked).
 *            At emmc=4 the boot1 partition is then visited read-only:
 *            CMD6 SWITCH writes PARTITION_CONFIG's access bits to boot1
 *            (the byte's boot_ack/enable bits preserved; mainline's
 *            block.c part switch), its sector 0 is read and said raw,
 *            and the access is switched back to the user area (the
 *            restore mmc_init_card() does at mmc.c) with a re-read of
 *            user sector 0 as proof. A failed switch still tries the
 *            restore.
 *            At emmc=5 the HS200 timing switch is attempted last, over
 *            the retained EXT_CSD: bus width 8 and HS_TIMING=2 by CMD6,
 *            the SDCC1 apps clock raised to the table's 192 MHz entry
 *            (the nearest the F-table has to the 200 MHz nominal), the
 *            CM DLL initialized and tuned phase by phase with CMD21
 *            (mainline sdhci_msm_execute_tuning()'s shape), and sector
 *            0 re-read at speed as proof. ANY failure clocks back to
 *            the 400 kHz identification rate, switches HS_TIMING and
 *            the bus width back, and says the legacy restore -- the
 *            card is never left half-switched.
 *            At emmc=6 the write-capable bounds are said and dry-checked
 *            by compare only (a past-end lba refused); no probe path
 *            ever issues CMD24 -- eMMC writes exist only inside
 *            hakios_emmc_write_sectors(), called by a driver, armed
 *            by that identification. GPT and user areas are untouched
 *            by every probe here.
 *   ponytail: 1.8 V signaling is the HC2 bit only (the IO regulator
 *   level is the bootloader's, as stock's HS200_1p8v mode implies);
 *   the HS400/DDR steps and clock rates above 192 MHz wait for a
 *   consumer. Data reads stay read-only.
 *            Read-only, as everywhere here.
 *   ponytail: HS200/HS400 speeds, bus width and tuning wait for a consumer
 *   above identification (the eMMC's fast modes are 1.8 V work). The
 *   probes issue no eMMC writes: CMD24 on SDCC1 lives only in
 *   hakios_emmc_write_sectors(), armed at emmc=6 (above).
 *
 * Why probe only: there is no MMC/SD core in this tree -- no mmc host API,
 * no block layer under it, nothing for a card init (CMD0/CMD8/ACMD41) to
 * register with. Inventing that core is a second driver, not part of this one.
 *   ponytail: identified and (at sdmmc=3) read by PIO below; a block
 *   layer and DMA wait for an MMC core (it is sdhci-msm.c + sdhci.c in
 *   Linux's drivers/mmc/host, on a core this tree has not got).
 *
 * What is turned on, in the order Linux's sdhci-msm probe turns it on
 * (drivers/mmc/host/sdhci-msm.c: core reset, then the iface and core clocks):
 * the SDCC2 apps clock's rate generator set to the TCXO (source 0 in
 * gcc_parent_map_6, pre_div 1 -> 19200000 Hz, gcc_sdcc2_apps_clk_src's table),
 * then the AHB (iface) and apps (core) branches. Every offset is the SoC
 * file's sdhci { } (gcc-sm7150.c; gcc-sdmmagpie.c, the stock 4.14 driver, has
 * the same offsets word for word). No GCC BCR is pulsed: neither reset list
 * has an SDCC entry (gcc_sm7150_resets / gcc_sdmmagpie_resets), and
 * sdhci_msm_gcc_reset takes its reset as optional.
 *
 * The controller's own numbers, from the running tree (live.dts): SDCC2 at
 * 0x8804000, window 0x1000, bus width 4, hc_irq SPI 204, pwr_irq SPI 222,
 * clocks iface/core; and from the A71 overlay, card detect on TLMM GPIO 88
 * (the final overlay revision; an earlier fragment uses GPIO 69). The
 * register map is the SDCC v5 one (live.dts compatible "qcom,sdhci-msm-v5";
 * sdhci_msm_v5_offset in sdhci-msm.c) plus the standard SDHCI capability and
 * version registers (sdhci.h).
 *
 * Nothing here is done unless sdmmc=1 (probe), =2 (identification), =3
 * (block 0), =4 (MBR), =5 (GPT), =6 (write test) or emmc=1/2/3/4/5/6
 * (the eMMC's identification, =2 adding the EXT_CSD read, =3 the GPT
 * parse, =4 the boot1 read, =5 the HS200 attempt, =6 the write-bounds
 * probe: bounds said, nothing written)
 * asks for it, and every
 * failure is said and left there:
 * the boot carries on.
 * At sdmmc=2 a failed command halts the sequence and says so; nothing is
 * reported as identified that was not.
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <libkern/crc.h>			/* crc32(): the GPT header CRC (ufs.c) */
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>

#include "kernel.h"
#include "board.h"
#include "regulator.h"	/* hakios_regulator_on(): the SDCC2 IO rail vote (sdmmc=7) */
#include "log.h"
#include "sdhci.h"				/* hakios_sdhci_read_sectors(): the read API */

HAKIOS_DEFINE_SAY(ml_get_interrupts_enabled())

#include "mmio.h"

static vm_offset_t tlmm;
#define HAKIOS_TLMM tlmm
#include "tlmm.h"				/* gpio_get(): the card-detect pin (sdhci { } cd_gpio) */

/* the standard SDHCI registers (drivers/mmc/host/sdhci.h) */
#define SDHCI_CAPABILITIES	0x40
#define SDHCI_CAPABILITIES_1	0x44
#define SDHCI_HOST_VERSION	0xfe

/* the SDCC v5 vendor registers (sdhci_msm_v5_offset, drivers/mmc/host/sdhci-msm.c) */
#define SDCC_MCI_VERSION	0x318	/* core_mci_version */
#define SDCC_GENERICS		0x320	/* core_generics */
#define SDCC_DLL_CONFIG		0x200	/* core_dll_config */
#define SDCC_DLL_STATUS		0x208	/* core_dll_status */
#define SDCC_VENDOR_SPEC	0x20c	/* core_vendor_spec */
#define SDCC_VENDOR_SPEC2	0x210	/* core_vendor_spec_func2 */
#define SDCC_VENDOR_CAPS0	0x21c	/* core_vendor_spec_capabilities0 */
#define SDCC_PWRCTL_STATUS	0x240	/* core_pwrctl_status */
#define SDCC_PWRCTL_CTL		0x24c	/* core_pwrctl_ctl */
#define SDCC_VENDOR_SPEC3	0x250	/* core_vendor_spec3 */

/* the MCI version's majors and minor (CORE_MCI_VERSION's fields, sdhci-msm.c) */
#define SDCC_VERSION_MAJOR_SHIFT	28
#define SDCC_VERSION_MAJOR_MASK		(0xfu << SDCC_VERSION_MAJOR_SHIFT)
#define SDCC_VERSION_MINOR_MASK		0xffu

#define CBCR_ENABLE		(1u << 0)
#define CBCR_OFF		(1u << 31)
#define GCC_SIZE		0x1f0000	/* gcc-sm7150's reg size (sm7150.dtsi) */

/* the standard SDHCI host registers and fields (drivers/mmc/host/sdhci.h).
 * Only 32-bit accesses exist in this tree (mmio.h), so the 16-bit command
 * register is written as the top half of the word at 0x0c (TRANSFER_MODE is
 * its low half: sdhci.h:37,53), the clock control as the low half of the
 * word at 0x2c (SDHCI_CLOCK_CONTROL :144, SOFTWARE_RESET byte at 0x2f
 * :158), and the power byte as bits [15:8] of the word at 0x28
 * (SDHCI_POWER_CONTROL :124). */
#define SDHCI_ARGUMENT		0x08
#define SDHCI_XFER_CMD		0x0c	/* TRANSFER_MODE (low) | COMMAND (high) */
#define SDHCI_RESPONSE		0x10
#define SDHCI_PRESENT_STATE	0x24
#define SDHCI_CMD_INHIBIT	0x00000001u
#define SDHCI_CARD_PRESENT	0x00010000u
#define SDHCI_CD_LVL		0x00040000u
#define SDHCI_HOST_POWER	0x28	/* HOST_CONTROL byte | POWER_CONTROL byte */
#define SDHCI_POWER_ON		0x01u
#define SDHCI_POWER_330		0x0eu
#define SDHCI_CLOCK_RESET	0x2c	/* CLOCK_CONTROL (low) | TIMEOUT/SOFTWARE_RESET bytes */
#define SDHCI_CLOCK_INT_EN	0x0001u
#define SDHCI_CLOCK_INT_STABLE	0x0002u
#define SDHCI_CLOCK_CARD_EN	0x0004u
#define SDHCI_RESET_ALL_BYTE	(1u << 24)	/* SDHCI_RESET_ALL (0x01) in byte 0x2f */
#define SDHCI_INT_STATUS	0x30
#define SDHCI_INT_RESPONSE	0x00000001u
#define SDHCI_INT_ERROR_MASK	0xffff8000u
#define SDHCI_INT_NORMAL_MASK	0x00007fffu
#define SDHCI_CMD_RESP_NONE	0x00u
#define SDHCI_CMD_RESP_LONG	0x01u
#define SDHCI_CMD_RESP_SHORT	0x02u
#define SDHCI_CMD_RESP_SHORT_BUSY	0x03u	/* short response, DAT0 busy after (R1b: CMD6) */
#define SDHCI_CMD_CRC		0x08u
#define SDHCI_CMD_INDEX		0x10u
#define SDHCI_CMD_DATA		0x20u
#define SDHCI_MAKE_CMD(c, f)	((((c) & 0xffu) << 8) | ((f) & 0xffu))

/* the card identification constants (include/linux/mmc/mmc.h, sd.h, host.h;
 * drivers/mmc/core/sd_ops.c, sd.c) */
#define SD_CMD0_GO_IDLE		0
#define SD_CMD2_SEND_CID	2	/* MMC_ALL_SEND_CID, R2 */
#define SD_CMD3_SEND_RCA	3	/* SD_SEND_RELATIVE_ADDR, R6 */
#define SD_CMD7_SELECT		7	/* MMC_SELECT_CARD, R1 */
#define SD_CMD8_SEND_IF_COND	8	/* SD_SEND_IF_COND, R7 */
#define SD_CMD9_SEND_CSD	9	/* MMC_SEND_CSD, R2 */
#define SD_CMD16_SET_BLOCKLEN	16	/* MMC_SET_BLOCKLEN, R1 */
#define MMC_CMD1_SEND_OP_COND	1	/* MMC_SEND_OP_COND, R3 (include/linux/mmc/mmc.h:32) */
#define MMC_OCR_SECTOR_MODE	(1u << 30)	/* the (1 << 30) mmc_init_card() adds to its op-cond arg */
#define MMC_RCA_EMMC		1u	/* card->rca = 1 for MMC (mmc.c, mmc_init_card) */
#define MMC_CMD8_SEND_EXT_CSD	8	/* MMC_SEND_EXT_CSD, R1+data (include/linux/mmc/mmc.h:39) */
#define EXT_CSD_REV		192	/* RO (mmc.h:283) */
#define EXT_CSD_CARD_TYPE	196	/* RO (mmc.h:285) */
#define EXT_CSD_SEC_CNT	212	/* RO, 4 bytes little-endian (mmc.h:293) */
#define EXT_CSD_PART_CONFIG	179	/* R/W (mmc.h:277) */
#define EXT_CSD_PART_SWITCH_TIME	199	/* RO, 10 ms units (mmc.h:288) */
#define EXT_CSD_BOOT_MULT	226	/* RO, boot partition size in 128 KiB units (mmc.h:299) */
#define EXT_CSD_PART_CONFIG_ACC_MASK	0x7u	/* bits [2:0]: access partition (mmc.h:337) */
#define EXT_CSD_PART_CONFIG_ACC_USER	0x0u	/* the user area (mmc.h:338 class) */
#define EXT_CSD_PART_CONFIG_ACC_BOOT0	0x1u	/* boot partition 1 (mmc.h:338) */
#define MMC_CMD6_SWITCH		6	/* MMC_SWITCH, R1b (mmc.h:37) */
#define MMC_CMD13_SEND_STATUS	13	/* MMC_SEND_STATUS, R1 */
#define MMC_SWITCH_MODE_WRITE_BYTE	0x03u	/* set the byte to value (mmc.h:432) */
#define MMC_R1_SWITCH_ERROR	(1u << 7)	/* R1_SWITCH_ERROR (mmc.h:156) */
#define MMC_R1_READY_FOR_DATA	(1u << 8)	/* R1_READY_FOR_DATA (mmc.h:155) */
#define MMC_R1_STATE_TRAN	4u	/* R1_CURRENT_STATE field value (mmc.h:159,166-176) */
#define MMC_R1_ERRORS		((1u << 31) | (1u << 30) | (1u << 29) | (1u << 26) | (1u << 21) | (1u << 20) | (1u << 19))	/* CMD_ERRORS (block.c:1335-1345; bits mmc.h:137-147) */
#define EXT_CSD_BUS_WIDTH	183	/* R/W (mmc.h:279) */
#define EXT_CSD_HS_TIMING	185	/* R/W (mmc.h:281) */
#define EXT_CSD_GENERIC_CMD6_TIME	248	/* RO, 10 ms units (mmc.h:310) */
#define EXT_CSD_TIMING_LEGACY	0	/* backed-out timing (mmc.c HS200 err path) */
#define EXT_CSD_TIMING_HS200	2	/* EXT_CSD_TIMING_HS200 (mmc.h:379) */
#define EXT_CSD_BUS_WIDTH_1	0	/* EXT_CSD_BUS_WIDTH_1 (mmc.h:370) */
#define EXT_CSD_BUS_WIDTH_8	2	/* EXT_CSD_BUS_WIDTH_8 (mmc.h:372) */
#define EXT_CSD_CARD_TYPE_HS200	0x30u	/* HS200_1_8V|HS200_1_2V bits (mmc.h:359-363) */
#define MMC_CMD21_SEND_TUNING_BLOCK	21	/* MMC_SEND_TUNING_BLOCK, R1 */
#define SD_CMD6_SWITCH_FUNC	6	/* SD_SWITCH, adtc R1 (sd.h:22); arg packing sd_ops.c:363-378 */
#define SD_CMD19_SEND_TUNING_BLOCK	19	/* MMC_SEND_TUNING_BLOCK, R1 (mmc.h:55) */
#define SD_CMD51_SEND_SCR	51	/* SD_APP_SEND_SCR, adtc R1 (sd.h:33) */
#define SD_UHS_SDR50_SPEED	2u	/* UHS_SDR50_BUS_SPEED (card.h:165) */
#define SD_UHS_SDR104_SPEED	3u	/* UHS_SDR104_BUS_SPEED (card.h:166) */
#define SD_MODE_UHS_SDR50	(1u << 2)	/* SD_MODE_UHS_SDR50 (card.h:172) */
#define SD_MODE_UHS_SDR104	(1u << 3)	/* SD_MODE_UHS_SDR104 (card.h:173) */
#define SD_SCR_SPEC_VER_1	1u	/* SCR_SPEC_VER_1 (sd.h:72) */
#define SDHCI_HC2_UHS_MASK	(7u << 16)	/* HC2 bits[2:0] in the 0x3c word (sdhci.h:227) */
#define SDHCI_HOST_CONTROL2_WORD	0x3c	/* word holding HC2 at bits[23:16] (sdhci.h:226) */
#define SDHCI_HC2_VOLTAGE_180	(1u << 19)	/* HC2 bit3, 1.8 V signaling (in the 0x3c word) */
#define SDHCI_HOST_CTRL_4BITBUS	0x02u	/* HOST_CONTROL byte (sdhci.h:112) */
#define SDHCI_HOST_CTRL_8BITBUS	0x20u	/* HOST_CONTROL byte (sdhci.h:120) */
/* SDCC v5 vendor space (sdhci_msm_v5_offset, sdhci-msm.c:192-219) */
#define SDCC_DLL_CONFIG		0x200
#define SDCC_DLL_STATUS		0x208
#define SDCC_VENDOR_SPEC	0x20c
#define SDCC_DLL_CONFIG_2	0x254
#define SDCC_DLL_CONFIG_3	0x258
#define SDCC_DLL_USR_CTL	0x388
#define SDCC_CORE_DLL_LOCK	(1u << 7)	/* CORE_DLL_LOCK (sdhci-msm.c:54) */
#define SDCC_CORE_DLL_EN	(1u << 16)	/* CORE_DLL_EN (:56) */
#define SDCC_CORE_CDR_EN	(1u << 17)
#define SDCC_CORE_CK_OUT_EN	(1u << 18)
#define SDCC_CORE_CDR_EXT_EN	(1u << 19)
#define SDCC_CORE_DLL_PDN	(1u << 29)
#define SDCC_CORE_DLL_RST	(1u << 30)
#define SDCC_CDR_SELEXT_SHIFT	20	/* (:128) */
#define SDCC_CDR_SELEXT_MASK	(0xfu << SDCC_CDR_SELEXT_SHIFT)
#define SDCC_CMUX_PHASE_SHIFT	24	/* (:130-131) */
#define SDCC_CMUX_PHASE_MASK	(7u << SDCC_CMUX_PHASE_SHIFT)
#define SDCC_VENDOR_CLK_PWRSAVE	(1u << 1)	/* CORE_CLK_PWRSAVE (:77) */
#define SD_CMD17_READ_SINGLE	17	/* MMC_READ_SINGLE_BLOCK, R1 (mmc.h:53) */
#define SD_CMD24_WRITE_SINGLE	24	/* MMC_WRITE_BLOCK, R1 (mmc.h:63) */
#define SDHCI_BLOCK_SIZE_COUNT	0x04	/* BLOCK_SIZE (low) | BLOCK_COUNT (high) (sdhci.h:30,33) */
#define SDHCI_MAKE_BLKSZ(dma, blksz) (((dma) << 12) | ((blksz) & 0xfffu))
#define SDHCI_TRNS_BLK_CNT_EN	0x02u
#define SDHCI_TRNS_READ		0x10u
#define SDHCI_BUFFER_PORT	0x20	/* SDHCI_BUFFER, the data port (sdhci.h:78) */
#define SDHCI_DATA_INHIBIT	0x00000002u
#define SDHCI_DATA_AVAILABLE	0x00000800u
#define SDHCI_SPACE_AVAILABLE	0x00000400u	/* buffer write-ready (sdhci.h:88) */
#define SDHCI_INT_DATA_END	0x00000002u
#define SD_BLOCK_LEN		512u
#define SD_CMD41_APP_OP_COND	41	/* SD_APP_OP_COND, R3 */
#define SD_CMD11_SWITCH_VOLTAGE	11	/* SD_SWITCH_VOLTAGE, R1 ac (sd.h:16) */
#define SD_OCR_S18R		(1u << 24)	/* 1.8V switching request/accepted (sd.h:40-41) */
#define SDHCI_PRESENT_DAT0	(1u << 20)	/* PRESENT_STATE DAT0 level (sdhci.h:98) */
#define SD_CMD55_APP_CMD	55	/* MMC_APP_CMD, R1 */
#define SD_R1_APP_CMD		(1u << 5)
#define SD_OCR_BUSY		0x80000000u	/* MMC_CARD_BUSY */
#define SD_OCR_CCS		(1u << 30)
#define SD_OCR_VOLTAGE_32_34	0x00300000u	/* MMC_VDD_32_33 | MMC_VDD_33_34 (host.h:386-387) */
#define SD_IF_COND_ARG		0x1aau	/* voltage supplied (bit 8) | check pattern 0xaa (sd_ops.c:229) */
#define SD_IF_COND_PATTERN	0xaau

/* a branch on, its halt bit clear within 10 ms; the dwc3/adreno idiom */
static bool
cbcr_on(vm_offset_t base, uint32_t off)
{
	wr(base + off, rd(base + off) | CBCR_ENABLE);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + off) & CBCR_OFF)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* an RCG's cfg written (cmd+4) and the update taken, its bit clear in 10 ms */
static bool
rcgr_set(vm_offset_t base, uint32_t cmd, uint32_t cfg)
{
	wr(base + cmd + 4, cfg);
	wr(base + cmd, rd(base + cmd) | 1u);		/* RCG_UPDATE (clk-rcg2.c) */
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}


/* the SDCC2 apps clock at the 400 kHz identification rate: the freq table's
 * F(400000, P_BI_TCXO, 12, 1, 4) (gcc_sdcc2_apps_clk_src, gcc-sm7150.c), put
 * into the RCGR the way clk-rcg2.c puts it (__clk_rcg2_configure_mnd):
 * M at +8, ~N at +12, ~D at +16, the config (hid_div register value
 * pre_div*2-1 = 23, source TCXO = 0, dual-edge mode) at +4, then the update.
 * 19.2 MHz * 2/(23+1) * 1/4 = 400 kHz, inside the cards' 100-400 kHz
 * identification range; no other table entry is that slow. */
static bool
rcgr_set_ident(vm_offset_t base, uint32_t cmd)
{
	wr(base + cmd + 8, 1u);			/* M_REG: m = 1 */
	wr(base + cmd + 12, ~(4u - 1u) & 0xffu);	/* N_REG: ~(n - m) */
	wr(base + cmd + 16, ~4u & 0xffu);		/* D_REG: ~d, d = n = 4 */
	wr(base + cmd + 4, 23u | (2u << 12));		/* CFG: hid_div 23, src 0 (TCXO), dual-edge */
	wr(base + cmd, rd(base + cmd) | 1u);		/* RCG_UPDATE, as rcgr_set() */
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* the SDCC1 apps clock at the F-table's F(192000000, P_GPLL6_OUT_MAIN, 2, 0, 0)
 * entry (ftbl_gcc_sdcc1_apps_clk_src, gcc-sm7150.c:679) -- the nearest entry
 * to HS200's 200 MHz nominal (the table has no 200 MHz line; 384 MHz is
 * div 1, past HS200). Integer-only (m=n=0): __clk_rcg2_configure_mnd()
 * skips M/N/D and sets cfg = pre_div_reg (2*2-1 = 3, clk-rcg.h's F macro)
 * in bits[4:0] with the parent's selector 2 (gcc_parent_map_5:197) at
 * bits[11:8] and single-edge mode -- 768 MHz / (3+1) = 192 MHz. */
static bool
rcgr_set_192m(vm_offset_t base, uint32_t cmd)
{
	uint32_t cfg = rd(base + cmd + 4);

	cfg &= ~(0x1fu | (7u << 8) | (3u << 12));
	cfg |= 3u | (2u << 8);
	wr(base + cmd + 4, cfg);
	wr(base + cmd, rd(base + cmd) | 1u);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* an integer-only SDCC2 apps rate: clk-rcg2's m=n=0 path (cfg =
 * hid_reg (2*h-1, clk-rcg.h's F macro) bits[4:0] | parent sel bits[11:8],
 * single-edge), the UHS rates from ftbl_gcc_sdcc2_apps_clk_src
 * (gcc-sm7150.c): 208 MHz = F(208000000, P_GPLL7_OUT_MAIN, 4, 0, 0)
 * (sel 3, gcc_parent_map_6) hid 7; 100 MHz = F(100000000,
 * P_GPLL0_OUT_MAIN, 6, 0, 0) (sel 1) hid 11. */
static bool
rcgr_set_int(vm_offset_t base, uint32_t cmd, uint32_t sel, uint32_t hid)
{
	uint32_t cfg = rd(base + cmd + 4);

	cfg &= ~(0x1fu | (7u << 8) | (3u << 12));
	cfg |= hid | (sel << 8);
	wr(base + cmd + 4, cfg);
	wr(base + cmd, rd(base + cmd) | 1u);
	for (unsigned w = 0; w <= 10000; w += 100) {
		if (!(rd(base + cmd) & 1u)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* software reset-all, its bit self-clearing within 100 ms (sdhci_reset(),
 * drivers/mmc/host/sdhci.c: the bit is in byte 0x2f, the top byte of the
 * word at 0x2c; reset-all also turns the bus power off) */
static bool
sdhc_reset_all(vm_offset_t sdhc)
{
	uint32_t word = rd(sdhc + SDHCI_CLOCK_RESET);

	wr(sdhc + SDHCI_CLOCK_RESET, word | SDHCI_RESET_ALL_BYTE);
	for (unsigned w = 0; w <= 100000; w += 100) {
		if (!(rd(sdhc + SDHCI_CLOCK_RESET) & SDHCI_RESET_ALL_BYTE)) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* the internal clock on and stable within 150 ms, the card clock enabled
 * (sdhci_enable_clk(), sdhci.c: INT_EN set, INT_STABLE polled). The MSM
 * controller takes no SDHCI divider -- the GCC clock is the bus clock
 * (__sdhci_msm_set_clock(), sdhci-msm.c) -- so the divider stays 0 and the
 * 400 kHz above is what the card sees. */
static bool
sdhc_clock_on(vm_offset_t sdhc)
{
	uint32_t word = rd(sdhc + SDHCI_CLOCK_RESET);

	wr(sdhc + SDHCI_CLOCK_RESET, (word & ~0xffffu) | SDHCI_CLOCK_INT_EN);
	for (unsigned w = 0; w <= 150000; w += 100) {
		if (rd(sdhc + SDHCI_CLOCK_RESET) & SDHCI_CLOCK_INT_STABLE) {
			word = rd(sdhc + SDHCI_CLOCK_RESET);
			wr(sdhc + SDHCI_CLOCK_RESET, word | SDHCI_CLOCK_CARD_EN);
			return true;
		}
		delay(100);
	}
	return false;
}

/* the host clock gate off: the CLOCK_CONTROL low word cleared (INT_EN,
 * CARD_EN and the divider), the stop hs200's restore already does inline.
 * The unwind half of sdhc_clock_on; called after bus power-off, as
 * mainline's remove path powers off in sdhci_remove_host and gates the
 * clocks afterwards (sdhci-msm remove). A re-probe re-enables symmetric-
 * ally (sdhc_clock_on sets the bits again). */
static void
sdhc_clock_off(vm_offset_t sdhc)
{
	wr(sdhc + SDHCI_CLOCK_RESET, rd(sdhc + SDHCI_CLOCK_RESET) & ~0xffffu);
}

/* the GCC branches off: ENABLE bits cleared (adreno.c's teardown idiom),
 * no poll -- nothing reads the host again after a halt. gcc == 0 (state
 * never stored) is a no-op. */
static void
sdhc_gcc_off(vm_offset_t gcc, uint32_t ahb_cbcr, uint32_t apps_cbcr)
{
	if (gcc == 0) {
		return;
	}
	if (ahb_cbcr != 0) {
		wr(gcc + ahb_cbcr, rd(gcc + ahb_cbcr) & ~CBCR_ENABLE);
	}
	if (apps_cbcr != 0) {
		wr(gcc + apps_cbcr, rd(gcc + apps_cbcr) & ~CBCR_ENABLE);
	}
}

/* bus power at 3.3 V on, the POWER_CONTROL byte of the word at 0x28
 * (SDHCI_POWER_330 | SDHCI_POWER_ON, as sdhci_set_power_noreg() writes it,
 * sdhci.c -- the MSM ops set_power is that function) */
static void
sdhc_power(vm_offset_t sdhc, bool on)
{
	uint32_t word = rd(sdhc + SDHCI_HOST_POWER);

	if (on) {
		wr(sdhc + SDHCI_HOST_POWER,
		   (word & ~0xff00u) | ((SDHCI_POWER_330 | SDHCI_POWER_ON) << 8));
	} else {
		wr(sdhc + SDHCI_HOST_POWER, word & ~0xff00u);
	}
}

/* one command, no data: wait out CMD_INHIBIT, clear the status, send the
 * argument and the command word (with the caller's transfer mode), then poll the normal and
 * error status bits for 100 ms (sdhci_send_command()'s register sequence,
 * sdhci.c; the response-type flags are that function's MMC_RSP_* mapping:
 * R1/R6/R7 = short+CRC+index, R2 = long+CRC, R3 = short, none = none --
 * include/linux/mmc/core.h:58-66). On a 136-bit response resp[] is filled
 * the way sdhci_read_rsp_136() fills it (words reversed, CRC shift); else
 * resp[0] is the 32-bit response. False on error bits or timeout; the
 * caller halts and says so. */
static bool
sdhc_cmd(vm_offset_t sdhc, unsigned opcode, uint32_t arg, uint32_t flags,
	 uint32_t xfer_mode, uint32_t resp[4])
{
	uint32_t status;
	unsigned w;

	for (w = 0; w <= 100000; w += 100) {
		if (!(rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_CMD_INHIBIT)) {
			break;
		}
		delay(100);
	}
	if (w > 100000) {
		say("sdmmc: cmd%u: CMD_INHIBIT never cleared (PRESENT_STATE %#x)\n",
		    opcode, rd(sdhc + SDHCI_PRESENT_STATE));
		return false;
	}
	wr(sdhc + SDHCI_INT_STATUS, SDHCI_INT_NORMAL_MASK | SDHCI_INT_ERROR_MASK);
	wr(sdhc + SDHCI_ARGUMENT, arg);
	wr(sdhc + SDHCI_XFER_CMD, (SDHCI_MAKE_CMD(opcode, flags) << 16) | xfer_mode);
	for (w = 0; w <= 100000; w += 100) {
		status = rd(sdhc + SDHCI_INT_STATUS);
		if (status & SDHCI_INT_ERROR_MASK) {
			say("sdmmc: cmd%u error bits %#x (INT_STATUS %#x)\n",
			    opcode, status & SDHCI_INT_ERROR_MASK, status);
			return false;
		}
		if (status & SDHCI_INT_RESPONSE) {
			break;
		}
		delay(100);
	}
	if (w > 100000) {
		say("sdmmc: cmd%u: no response in 100 ms (INT_STATUS %#x)\n",
		    opcode, status);
		return false;
	}
	resp[0] = resp[1] = resp[2] = resp[3] = 0;
	if ((flags & 3u) == SDHCI_CMD_RESP_LONG) {
		for (unsigned i = 0; i < 4; i++) {
			resp[i] = rd(sdhc + SDHCI_RESPONSE + (3u - i) * 4u);
		}
		for (unsigned i = 0; i < 4; i++) {	/* CRC stripped, as upstream */
			resp[i] <<= 8;
			if (i != 3) {
				resp[i] |= resp[i + 1] >> 24;
			}
		}
	} else if ((flags & 3u) != SDHCI_CMD_RESP_NONE) {
		resp[0] = rd(sdhc + SDHCI_RESPONSE);
	}
	return true;
}

/* bits [start+len-1:start] of a 136-bit response the way mmc.c's
 * unstuff_bits() reads resp[] (resp[0] is the most significant word) */
static uint32_t
sd_unstuff(const uint32_t resp[4], unsigned start, unsigned len)
{
	uint32_t value = 0;

	for (unsigned b = start + len; b > start; b--) {
		unsigned from_msb = 127u - (b - 1u);

		value = (value << 1) | ((resp[from_msb / 32u] >> (31u - (from_msb % 32u))) & 1u);
	}
	return value;
}

/* defined below the API state structs: gate the stored GCC branches
 * for whichever state owns this host (stored at clock-on time, before
 * the first halt can fire; ready stays false until identification). */
static void sdhc_halt_gcc_unwind(vm_offset_t sdhc);

/* the failure exit for a command: say the halt and the status, then
 * unwind -- bus power off, host clock gate off, then the GCC branches.
 * Tokens print first, as before; nothing reads the host after. */
static void
sdhc_halt(vm_offset_t sdhc, const char *what, uint32_t status)
{
	say("sdmmc: halt: %s (INT_STATUS %#x): identification stopped\n", what, status);
	sdhc_power(sdhc, false);
	sdhc_clock_off(sdhc);
	sdhc_halt_gcc_unwind(sdhc);
}



/* one single-block PIO transfer (CMD17 read, or CMD24 when wr) of len
 * bytes, the sdhci_read_block_pio()/sdhci_write_block_pio() shape
 * (drivers/mmc/host/sdhci.c:536-613): the block size and count go in
 * first (sdhci_set_block_info() :1103-1121, DMA boundary 0 as the MSM
 * probe sets host->sdma_boundary), the command carries the data-present
 * bit (sdhci_send_command() :1723), and the transfer mode sets READ
 * only for reads (sdhci_set_transfer_mode() :1490-1491). Each word is
 * taken from / put to the data port (SDHCI_BUFFER) only while
 * PRESENT_STATE says data is available (sdhci_transfer_pio() :623-645,
 * reads) or space is available (writes, :624-628); here polled per
 * word. A write is additionally refused on CMD_ERRORS bits in its R1
 * (block.c mmc_blk_status_error()). The SD write path keeps its own
 * sdhc_write_sector() below, untouched; this shared fn serves the
 * SDCC1 side (CMD17/CMD8/CMD21 reads and the eMMC CMD24). The argument follows the card's
 * addressing, as mmc_blk_rw_rq_prep() forms it (drivers/mmc/core/
 * block.c:1700-1702): a block-addressed (CCS) card takes sector
 * addresses, a byte-addressed SDSC takes lba * SD_BLOCK_LEN; block 0 is
 * 0 either way, which is why sdmmc=3 needed no addressing choice. An
 * lba the 32-bit argument cannot name is refused before any register
 * is touched. The read ends at the data-end interrupt
 * (sdhci_finish_data()'s completion, :3500). False on any error bit,
 * timeout or unnameable lba; the caller halts. No DMA is programmed
 * (the header), and no CMD18/CMD12: one sector at a time is one CMD17,
 * needing no stop command (block.c:1706-1718 sets a stop request only
 * on the CMD18 multi-block path, and falls back to per-sector CMD17
 * reads itself, mmc_blk_read_single() :1791). */
static bool
sdhc_data_block(vm_offset_t sdhc, unsigned opcode, uint32_t arg, uint8_t *buf, unsigned len, bool is_write)
{
	uint32_t resp[4], status, word;
	unsigned w;

	wr(sdhc + SDHCI_BLOCK_SIZE_COUNT,
	   SDHCI_MAKE_BLKSZ(0, len) | (1u << 16));
	for (w = 0; w <= 100000; w += 100) {
		if (!(rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_DATA_INHIBIT)) {
			break;
		}
		delay(100);
	}
	if (w > 100000) {
		say("sdmmc: cmd%u: DATA_INHIBIT never cleared (PRESENT_STATE %#x)\n",
		    opcode, rd(sdhc + SDHCI_PRESENT_STATE));
		return false;
	}
	if (!sdhc_cmd(sdhc, opcode, arg,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX | SDHCI_CMD_DATA,
		      is_write ? SDHCI_TRNS_BLK_CNT_EN : (SDHCI_TRNS_BLK_CNT_EN | SDHCI_TRNS_READ), resp)) {
		return false;
	}
	if (is_write && (resp[0] & MMC_R1_ERRORS)) {
		say("emmc: CMD%u R1 error bits %#x\n", opcode, resp[0] & MMC_R1_ERRORS);
		return false;
	}
	for (unsigned off = 0; off < len; off += 4) {
		for (w = 0; w <= 100000; w += 100) {
			status = rd(sdhc + SDHCI_INT_STATUS);
			if (status & SDHCI_INT_ERROR_MASK) {
				return false;
			}
			if (rd(sdhc + SDHCI_PRESENT_STATE) & (is_write ? SDHCI_SPACE_AVAILABLE : SDHCI_DATA_AVAILABLE)) {
				break;
			}
			delay(100);
		}
		if (w > 100000) {
			return false;
		}
		if (is_write) {
			word = (uint32_t)buf[off] | ((uint32_t)buf[off + 1] << 8) |
			       ((uint32_t)buf[off + 2] << 16) | ((uint32_t)buf[off + 3] << 24);
			wr(sdhc + SDHCI_BUFFER_PORT, word);
		} else {
			word = rd(sdhc + SDHCI_BUFFER_PORT);
			buf[off] = (uint8_t)word;
			buf[off + 1] = (uint8_t)(word >> 8);
			buf[off + 2] = (uint8_t)(word >> 16);
			buf[off + 3] = (uint8_t)(word >> 24);
		}
	}
	for (w = 0; w <= 100000; w += 100) {
		status = rd(sdhc + SDHCI_INT_STATUS);
		if (status & SDHCI_INT_ERROR_MASK) {
			return false;
		}
		if (status & SDHCI_INT_DATA_END) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* one sector by CMD17: the argument is the lba (sector-addressed) or
 * lba*512 (byte-addressed), as sdhc_data_block()'s caller forms it */
static bool
sdhc_read_sector(vm_offset_t sdhc, uint64_t lba, bool ccs, uint8_t *buf)
{
	if (ccs) {
		if (lba > 0xffffffffull) {
			return false;
		}
		return sdhc_data_block(sdhc, SD_CMD17_READ_SINGLE, (uint32_t)lba, buf, SD_BLOCK_LEN, false);
	}
	if (lba > 0xffffffffull / SD_BLOCK_LEN) {
		return false;
	}
	return sdhc_data_block(sdhc, SD_CMD17_READ_SINGLE,
				    (uint32_t)(lba * SD_BLOCK_LEN), buf, SD_BLOCK_LEN, false);
}



/* one single-block PIO write (CMD24) of buf to sector lba, the mirror of
 * sdhc_read_sector() and of mainline's sdhci_write_block_pio()
 * (drivers/mmc/host/sdhci.c:575-613): block size/count first (count 1,
 * so no CMD12 stop is ever sent -- single-block, as on the read side),
 * the command carries the data-present bit, the transfer mode is
 * BLK_CNT_EN with the READ bit clear (sdhci_set_transfer_mode() sets
 * SDHCI_TRNS_READ only for reads, :1490-1491), and each word is packed
 * little-endian (bytes in memory order, as upstream packs scratch)
 * and written to the data port only while PRESENT_STATE says space
 * is available (sdhci_transfer_pio() polls SDHCI_SPACE_AVAILABLE for
 * writes, :624-628; here per word). The argument is formed exactly as
 * the read side forms it (CCS: sector address, SDSC: lba * len).
 * Ends at the data-end interrupt; the error poll covers the data
 * timeout/CRC bits (SDHCI_INT_DATA_TIMEOUT/CRC, sdhci.h:186-187,
 * inside INT_ERROR_MASK). False on any error bit, timeout or
 * unnameable lba; the caller halts. No DMA (the header). */
static bool
sdhc_write_sector(vm_offset_t sdhc, uint64_t lba, bool ccs, const uint8_t *buf)
{
	uint32_t resp[4], status, word, arg;
	unsigned w;

	if (ccs) {
		if (lba > 0xffffffffull) {
			return false;
		}
		arg = (uint32_t)lba;
	} else {
		if (lba > 0xffffffffull / SD_BLOCK_LEN) {
			return false;
		}
		arg = (uint32_t)(lba * SD_BLOCK_LEN);
	}

	wr(sdhc + SDHCI_BLOCK_SIZE_COUNT,
	   SDHCI_MAKE_BLKSZ(0, SD_BLOCK_LEN) | (1u << 16));
	for (w = 0; w <= 100000; w += 100) {
		if (!(rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_DATA_INHIBIT)) {
			break;
		}
		delay(100);
	}
	if (w > 100000) {
		say("sdmmc: cmd24: DATA_INHIBIT never cleared (PRESENT_STATE %#x)\n",
		    rd(sdhc + SDHCI_PRESENT_STATE));
		return false;
	}
	if (!sdhc_cmd(sdhc, SD_CMD24_WRITE_SINGLE, arg,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX | SDHCI_CMD_DATA,
		      SDHCI_TRNS_BLK_CNT_EN, resp)) {
		return false;
	}
	for (unsigned off = 0; off < SD_BLOCK_LEN; off += 4) {
		for (w = 0; w <= 100000; w += 100) {
			status = rd(sdhc + SDHCI_INT_STATUS);
			if (status & SDHCI_INT_ERROR_MASK) {
				return false;
			}
			if (rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_SPACE_AVAILABLE) {
				break;
			}
			delay(100);
		}
		if (w > 100000) {
			return false;
		}
		word = (uint32_t)buf[off] | ((uint32_t)buf[off + 1] << 8) |
		       ((uint32_t)buf[off + 2] << 16) | ((uint32_t)buf[off + 3] << 24);
		wr(sdhc + SDHCI_BUFFER_PORT, word);
	}
	for (w = 0; w <= 100000; w += 100) {
		status = rd(sdhc + SDHCI_INT_STATUS);
		if (status & SDHCI_INT_ERROR_MASK) {
			return false;
		}
		if (status & SDHCI_INT_DATA_END) {
			return true;
		}
		delay(100);
	}
	return false;
}

/* one eMMC sector by CMD24 through the generalized sdhc_data_block()
 * (write direction), then the ready-for-data poll mainline's write
 * path does (mmc_blk_card_busy(), block.c:2050-2061: CMD13 via
 * mmc_send_status(), mmc_ops.c:69-95, until mmc_ready_for_data() --
 * R1_READY_FOR_DATA bit 8 and CURRENT_STATE == TRAN (4), mmc.h:155,
 * 166-176 -- bounded by MMC_BLK_TIMEOUT_MS 10 s (block.c:78), here
 * 1000 x 10 ms). The argument follows the card's addressing as the
 * read side forms it (block.c:1700-1702). False on any failure
 * (already said where it matters); the caller halts. This is the
 * ONLY CMD24 on SDCC1 in the tree: no probe path calls it, only
 * hakios_emmc_write_sectors() below does. */
static bool
sdhc_emmc_write_sector(vm_offset_t sdhc, uint64_t lba, bool sector_mode,
		       const uint8_t *buf)
{
	uint32_t arg, resp[4];

	if (sector_mode) {
		if (lba > 0xffffffffull) {
			return false;
		}
		arg = (uint32_t)lba;
	} else {
		if (lba > 0xffffffffull / SD_BLOCK_LEN) {
			return false;
		}
		arg = (uint32_t)(lba * SD_BLOCK_LEN);
	}
	/* the cast: the write direction of sdhc_data_block() never stores */
	if (!sdhc_data_block(sdhc, SD_CMD24_WRITE_SINGLE, arg, (uint8_t *)buf,
			     SD_BLOCK_LEN, true)) {
		return false;
	}
	for (unsigned w = 0; w < 1000; w++) {
		if (!sdhc_cmd(sdhc, MMC_CMD13_SEND_STATUS, MMC_RCA_EMMC << 16,
			      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX,
			      0, resp)) {
			return false;
		}
		if (resp[0] & MMC_R1_ERRORS) {
			say("emmc: CMD13 status R1 error bits %#x after CMD24\n",
			    resp[0] & MMC_R1_ERRORS);
			return false;
		}
		if ((resp[0] & MMC_R1_READY_FOR_DATA) &&
		    (((resp[0] >> 9) & 0xfu) == MMC_R1_STATE_TRAN)) {
			return true;
		}
		delay(10000);
	}
	say("emmc: CMD24: card never ready-for-data (10 s poll)\n");
	return false;
}

/* what a successful identification (sdmmc>=2) leaves behind for the read
 * API: the mapped host, the card's RCA/CCS and its sector count from the
 * CSD decode. ready is the API's gate -- no identified card, no reads. */
static struct {
	vm_offset_t sdhc;
	uint32_t rca;
	uint32_t sectors;
	bool ccs;
	bool ready;
	vm_offset_t gcc;	/* for the API halt's GCC unwind; 0 until stored */
	uint32_t ahb_cbcr, apps_cbcr;
} sd_state;

/* the eMMC read/write APIs' gate, left behind only by an emmc>=6
 * identification (the probe paths at =1..5 power the card off as
 * before and arm nothing): the mapped SDCC1 host and its addressing,
 * held ready at whatever timing that identification ended at
 * (legacy, or HS200 if =5 switched -- the API itself never switches
 * timing). emmc_sectors is the winning capacity, as before. */
static struct {
	vm_offset_t sdhc;
	bool sector_mode;
	bool ready;
	vm_offset_t gcc;	/* for the API halt's GCC unwind; 0 until stored */
	uint32_t ahb_cbcr, apps_cbcr;
} emmc_state;
static uint32_t emmc_sectors;

/* sdhc_halt's GCC tail: the state that owns this host (matched on the
 * host base, gcc stored at clock-on) loses its branches. No match or
 * gcc == 0 (never stored): no-op, fail-soft. */
static void
sdhc_halt_gcc_unwind(vm_offset_t sdhc)
{
	if (sdhc == sd_state.sdhc) {
		sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
	} else if (sdhc == emmc_state.sdhc) {
		sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
	}
}

/* read count 512-byte sectors starting at lba into buf (caller-owned, no
 * alignment or contiguity need: PIO fills it word by word; no count cap
 * beyond the card -- an MSC CBW's 64 KiB is simply 128 CMD17s). 0 on
 * success, -1 said and refused: no identified card, a bad argument
 * (NULL, zero count, past the card's last sector, or an lba the CMD17
 * argument cannot name) is refused with the card left powered, while a
 * hardware failure mid-read halts like identification does (token,
 * power off, ready cleared). ponytail: CMD17 per sector, no CMD18 --
 * see sdhc_read_sector(); add CMD18+CMD12 only if 400 kHz PIO through
 * every sector of a real MSC transfer ever profiles as the limit. */
int
hakios_sdhci_read_sectors(uint64_t lba, uint32_t count, uint8_t *buf)
{
	if (!sd_state.ready) {
		say("sdmmc: read refused: no card identified (sdmmc>=2 first)\n");
		return -1;
	}
	if (buf == NULL || count == 0) {
		say("sdmmc: read refused: bad argument (buf %p, count %u)\n", buf, count);
		return -1;
	}
	if (sd_state.sectors != 0 &&
	    (lba >= sd_state.sectors || (uint64_t)count > sd_state.sectors - lba)) {
		say("sdmmc: read refused: lba %llu count %u past card end (%u sectors)\n",
		    lba, count, sd_state.sectors);
		return -1;
	}
	if (sd_state.ccs ? (lba + count - 1 > 0xffffffffull) :
	    (lba + count - 1 > 0xffffffffull / SD_BLOCK_LEN)) {
		say("sdmmc: read refused: lba %llu count %u unnameable in a CMD17 argument\n",
		    lba, count);
		return -1;
	}
	for (uint32_t i = 0; i < count; i++) {
		if (!sdhc_read_sector(sd_state.sdhc, lba + i, sd_state.ccs,
				       buf + (uint64_t)i * SD_BLOCK_LEN)) {
			say("sdmmc: halt: read sector %llu failed (INT_STATUS %#x): "
			    "card power off, read/write API closed\n",
			    lba + i, rd(sd_state.sdhc + SDHCI_INT_STATUS));
			sdhc_power(sd_state.sdhc, false);
			sdhc_clock_off(sd_state.sdhc);
			sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
			sd_state.ready = false;
			return -1;
		}
	}
	return 0;
}


/* write count sectors from buf at lba, CMD24 per sector (no CMD25/CMD12:
 * the single-block loop is this driver's read choice too, sdhc_read_sector).
 * The read API's contract mirrored: 0 on success, -1 said and refused for
 * no identified card / bad argument / past-card-end / unnameable lba
 * (card left powered on refusals; halted and closed on hardware failure).
 * This API is general -- *which* sectors may be written is the caller's
 * policy (an MSC WRITE(10) bounds-checks against hakios_sdhci_sector_count();
 * the sdmmc=6 probe below writes only a blank card's sector 0). */
int
hakios_sdhci_write_sectors(uint64_t lba, uint32_t count, const uint8_t *buf)
{
	if (!sd_state.ready) {
		say("sdmmc: write refused: no card identified (sdmmc>=2 first)\n");
		return -1;
	}
	if (buf == NULL || count == 0) {
		say("sdmmc: write refused: bad argument (buf %p, count %u)\n", buf, count);
		return -1;
	}
	if (sd_state.sectors != 0 &&
	    (lba >= sd_state.sectors || (uint64_t)count > sd_state.sectors - lba)) {
		say("sdmmc: write refused: lba %llu count %u past card end (%u sectors)\n",
		    lba, count, sd_state.sectors);
		return -1;
	}
	if (sd_state.ccs ? (lba + count - 1 > 0xffffffffull) :
	    (lba + count - 1 > 0xffffffffull / SD_BLOCK_LEN)) {
		say("sdmmc: write refused: lba %llu count %u unnameable in a CMD24 argument\n",
		    lba, count);
		return -1;
	}
	for (uint32_t i = 0; i < count; i++) {
		if (!sdhc_write_sector(sd_state.sdhc, lba + i, sd_state.ccs,
					buf + (uint64_t)i * SD_BLOCK_LEN)) {
			say("sdmmc: halt: write sector %llu failed (INT_STATUS %#x): "
			    "card power off, read/write API closed\n",
			    lba + i, rd(sd_state.sdhc + SDHCI_INT_STATUS));
			sdhc_power(sd_state.sdhc, false);
			sdhc_clock_off(sd_state.sdhc);
			sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
			sd_state.ready = false;
			return -1;
		}
	}
	return 0;
}

/* total 512-byte sectors on the identified card, 0 when no card is
 * identified (sdmmc>=2 has not run to success): the capacity half of the
 * read API's contract, for READ CAPACITY(10). */
uint32_t
hakios_sdhci_sector_count(void)
{
	return sd_state.ready ? sd_state.sectors : 0;
}

/* total 512-byte sectors on the identified eMMC, 0 when the read/write
 * APIs are not armed (no emmc>=6 identification has run to success, or a
 * hardware failure closed them): ready-gated like the SD twin above, so
 * the capacity is never advertised for a card that is powered off.
 * Deliberately NOT wired to the dwc3 MSC gadget: that stays backed by the
 * microSD card; an eMMC-backed MSC would expose the boot-critical
 * userdata/system areas to a USB host. */
uint32_t
hakios_emmc_sector_count(void)
{
	return emmc_state.ready ? emmc_sectors : 0;
}

/* write count eMMC sectors from buf at lba, CMD24 per sector (no
 * CMD25/CMD12, as the SD side loops CMD24; the card is ready-polled
 * after each sector by sdhc_emmc_write_sector()). The SD write API's
 * contract mirrored: 0 on success, -1 said and refused for no
 * identified card / bad argument / past-end (against
 * hakios_emmc_sector_count()) / unnameable lba (card left powered on
 * refusals; halted, powered off and closed on hardware failure).
 * Writes run at the timing the arming identification left (legacy or
 * HS200): this API never switches timing. General by design -- which
 * LBAs may be written is the caller's policy. SAFETY: no probe path
 * calls this; emmc=6 only says the bounds (below). */
int
hakios_emmc_write_sectors(uint64_t lba, uint32_t count, const uint8_t *buf)
{
	uint32_t sectors = hakios_emmc_sector_count();

	if (!emmc_state.ready) {
		say("emmc: write refused: no card identified (emmc>=6 first, write API armed)\n");
		return -1;
	}
	if (buf == NULL || count == 0) {
		say("emmc: write refused: bad argument (buf %p, count %u)\n", buf, count);
		return -1;
	}
	if (sectors != 0 &&
	    (lba >= sectors || (uint64_t)count > sectors - lba)) {
		say("emmc: write refused: lba %llu count %u past card end (%u sectors)\n",
		    lba, count, sectors);
		return -1;
	}
	if (emmc_state.sector_mode ? (lba + count - 1 > 0xffffffffull) :
	    (lba + count - 1 > 0xffffffffull / SD_BLOCK_LEN)) {
		say("emmc: write refused: lba %llu count %u unnameable in a CMD24 argument\n",
		    lba, count);
		return -1;
	}
	for (uint32_t i = 0; i < count; i++) {
		if (!sdhc_emmc_write_sector(emmc_state.sdhc, lba + i,
					    emmc_state.sector_mode,
					    buf + (uint64_t)i * SD_BLOCK_LEN)) {
			say("emmc: halt: write sector %llu failed (INT_STATUS %#x): "
			    "card power off, read/write API closed\n",
			    lba + i, rd(emmc_state.sdhc + SDHCI_INT_STATUS));
			sdhc_power(emmc_state.sdhc, false);
			sdhc_clock_off(emmc_state.sdhc);
			sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
			emmc_state.ready = false;
			return -1;
		}
	}
	return 0;
}

/* read count eMMC sectors from lba into buf, CMD17 per sector (no CMD18,
 * as the SD side loops CMD17; the probe's emmc_sector_read() is the same
 * sdhc_read_sector() call, minus this API's bounds and arming). The write
 * API's contract mirrored: 0 on success, -1 said and refused for no armed
 * card / bad argument / past-end (against hakios_emmc_sector_count()) /
 * unnameable lba (card left powered on refusals; halted, powered off and
 * closed on hardware failure). Armed only by an emmc>=6 identification,
 * which left the card powered: this API never powers the card on itself.
 * Success is silent like the write API's, save one first-success token. */
int
hakios_emmc_read_sectors(uint64_t lba, uint32_t count, uint8_t *buf)
{
	static bool emmc_read_said;
	uint32_t sectors = hakios_emmc_sector_count();

	if (!emmc_state.ready) {
		say("emmc: read refused: no card identified (emmc>=6 first, read API armed)\n");
		return -1;
	}
	if (buf == NULL || count == 0) {
		say("emmc: read refused: bad argument (buf %p, count %u)\n", buf, count);
		return -1;
	}
	if (sectors != 0 &&
	    (lba >= sectors || (uint64_t)count > sectors - lba)) {
		say("emmc: read refused: lba %llu count %u past card end (%u sectors)\n",
		    lba, count, sectors);
		return -1;
	}
	if (emmc_state.sector_mode ? (lba + count - 1 > 0xffffffffull) :
	    (lba + count - 1 > 0xffffffffull / SD_BLOCK_LEN)) {
		say("emmc: read refused: lba %llu count %u unnameable in a CMD17 argument\n",
		    lba, count);
		return -1;
	}
	for (uint32_t i = 0; i < count; i++) {
		if (!sdhc_read_sector(emmc_state.sdhc, lba + i,
				      emmc_state.sector_mode,
				      buf + (uint64_t)i * SD_BLOCK_LEN)) {
			say("emmc: halt: read sector %llu failed (INT_STATUS %#x): "
			    "card power off, read/write API closed\n",
			    lba + i, rd(emmc_state.sdhc + SDHCI_INT_STATUS));
			sdhc_power(emmc_state.sdhc, false);
			sdhc_clock_off(emmc_state.sdhc);
			sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
			emmc_state.ready = false;
			return -1;
		}
	}
	if (!emmc_read_said) {
		emmc_read_said = true;
		say("emmc: read api lba %llu count %u ok\n", lba, count);
	}
	return 0;
}

/* say a sector-0 buffer as an MBR: the signature word at 510, then the
 * four 16-byte entries at 446 (boot flag, type at +4, start LBA and
 * sector count little-endian at +8/+12). A type 0xee entry is a GPT
 * protective MBR -- said as such. Returns true iff such an entry is
 * present (the sdmmc=5 GPT parse follows it). */
static bool
sdhc_mbr_say(const uint8_t *buf)
{
	uint32_t sig = buf[510] | ((uint32_t)buf[511] << 8);
	bool protective = false;

	if (sig != 0x55aau) {
		say("sdmmc: MBR: no signature (%#x at 510): sector 0 is not an MBR\n", sig);
		return false;
	}
	say("sdmmc: MBR signature 0x55aa present\n");
	for (unsigned n = 0; n < 4; n++) {
		const uint8_t *e = buf + 446 + 16 * n;
		uint32_t lba = e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) |
			       ((uint32_t)e[11] << 24);
		uint32_t sectors = e[12] | ((uint32_t)e[13] << 8) |
				   ((uint32_t)e[14] << 16) | ((uint32_t)e[15] << 24);

		say("sdmmc: part %u type 0x%02x lba %u sectors %u\n",
		    n + 1, e[4], lba, sectors);
		if (e[4] == 0xeeu) {
			protective = true;
			say("sdmmc: part %u: GPT protective MBR (type 0xee; "
			    "sdmmc=5 parses the GPT)\n", n + 1);
		}
	}
	return protective;
}


static uint32_t
sd_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint64_t
sd_le64(const uint8_t *p)
{
	return (uint64_t)sd_le32(p) | ((uint64_t)sd_le32(p + 4) << 32);
}

/* a GPT parse over a one-sector reader: the SD card's API (sdmmc=5) and
 * the eMMC's PIO helper (emmc=3) both land one sector in the caller's
 * buffer, so the parse core is shared and only the reader, the say-tag,
 * how much of the entries table is walked and the entries-CRC cap differ.
 * tag is the say prefix ("sdmmc" / "emmc"); span walks the entries table
 * sector by sector (the SD legacy reads the one sector it holds and says
 * the rest unchecked, tokens unchanged); max_sectors (0 = the reader
 * bounds-checks itself, as the SD API does) refuses an entries table
 * past the disk before any read. Offsets are the UEFI GPT ones, as the
 * UFS driver's own GPT check reads them (drivers/board/ufs.c:1725-1745:
 * entries LBA at +72, count at +80, entry size at +84, header size at
 * +12, CRC field at +16 zeroed before crc32(0, h, header_size) -- the
 * same computation here, over the one 512-byte sector held; ufs's
 * 92..4096 guard becomes 92..512). The entries CRC sums the whole table
 * when it fits the caller's cap (one sector on the SD legacy; 64 KiB,
 * streamed per sector with crc32 chained -- libkern's crc32 is zlib's,
 * chained by seed -- on the eMMC), and is said unchecked rather than
 * half-summed past it. Entries are printed present-only (a zero type
 * GUID is an unused slot): the first max_print entries examined on the
 * legacy path, the first max_print present on the spanning path, whose
 * scan is capped at the same 128 sectors the CRC cap admits.
 * ponytail: an entry straddling a sector boundary is said and skipped
 * (entry sizes dividing 512, the stock 128, never straddle); a table
 * walk to a partition layer waits for a consumer. False only when a
 * read failed (the reader already said why, on the SD side). */
typedef bool (*sd_sector_read_fn)(void *ctx, uint64_t lba, uint8_t *buf);

static bool
sd_api_sector_read(void *ctx, uint64_t lba, uint8_t *buf)
{
	(void)ctx;
	return hakios_sdhci_read_sectors(lba, 1, buf) == 0;
}

static bool
sdhc_gpt_say_core(uint8_t *buf, sd_sector_read_fn rd, void *ctx,
		  const char *tag, unsigned max_print, bool span,
		  uint64_t crc_cap, uint32_t max_sectors, unsigned *n_present)
{
	static const char part_sig[] = "EFI PART";
	uint64_t entries_lba, my_lba, table_bytes, table_sectors;
	uint32_t revision, header_size, n_entries, entry_size, want_crc, entries_crc;
	unsigned i;

	if (n_present != NULL) {
		*n_present = 0;	/* stays 0 when the parse stops before the scan */
	}
	if (!rd(ctx, 1, buf)) {
		return false;
	}
	for (i = 0; i < 8; i++) {
		if (buf[i] != (uint8_t)part_sig[i]) {
			break;
		}
	}
	if (i != 8) {
		say("%s: gpt: no EFI PART signature at LBA 1: not a GPT header\n", tag);
		return true;
	}
	revision = sd_le32(buf + 8);
	header_size = sd_le32(buf + 12);
	want_crc = sd_le32(buf + 16);
	my_lba = sd_le64(buf + 24);
	entries_lba = sd_le64(buf + 72);
	n_entries = sd_le32(buf + 80);
	entry_size = sd_le32(buf + 84);
	entries_crc = sd_le32(buf + 88);
	say("%s: gpt: EFI PART rev %#x header-size %u my-lba %llu\n",
	    tag, revision, header_size, my_lba);
	say("%s: gpt: entries-lba %llu total-entries %u entry-size %u\n",
	    tag, entries_lba, n_entries, entry_size);
	buf[16] = buf[17] = buf[18] = buf[19] = 0;	/* the CRC field sums as zero (ufs.c) */
	if (header_size >= 92 && header_size <= SD_BLOCK_LEN) {
		uint32_t got = crc32(0, buf, header_size);

		say("%s: gpt header crc %s (%#x)\n", tag,
		    got == want_crc ? "right" : "WRONG", got);
	} else {
		say("%s: gpt header crc unchecked (header size %u outside one sector)\n",
		    tag, header_size);
	}
	if (entry_size < 56) {
		say("%s: gpt: entry size %u smaller than an entry's fixed fields: entries not parsed\n",
		    tag, entry_size);
		return true;
	}
	table_bytes = (uint64_t)n_entries * entry_size;
	table_sectors = (table_bytes + SD_BLOCK_LEN - 1) / SD_BLOCK_LEN;
	if (max_sectors != 0 &&
	    (entries_lba >= max_sectors ||
	     entries_lba + table_sectors > max_sectors)) {
		say("%s: gpt: entries at %llu (%llu bytes) past the %u sectors: not read\n",
		    tag, entries_lba, table_bytes, max_sectors);
		return true;
	}
	if (table_bytes <= crc_cap) {
		uint32_t got = 0;
		uint64_t left = table_bytes, lba = entries_lba;

		while (left != 0) {
			size_t chunk = left > SD_BLOCK_LEN ? SD_BLOCK_LEN : (size_t)left;

			if (!rd(ctx, lba++, buf)) {
				return false;
			}
			got = crc32(got, buf, chunk);
			left -= chunk;
		}
		if (span) {
			say("%s: gpt entries crc %s (%#x, %llu bytes)\n",
			    tag, got == entries_crc ? "right" : "WRONG", got, table_bytes);
		} else {
			say("%s: gpt entries crc %s (%#x, %llu bytes in one sector)\n",
			    tag, got == entries_crc ? "right" : "WRONG", got, table_bytes);
		}
	} else {
		say("%s: gpt entries crc unchecked (table %llu bytes > %s)\n",
		    tag, table_bytes,
		    span ? "64 KiB cap" : "one sector");
	}
	if (!span) {
		if (!rd(ctx, entries_lba, buf)) {
			return false;
		}
		for (i = 0; i < max_print && i < n_entries; i++) {
			const uint8_t *e = buf + (uint64_t)i * entry_size;
			bool present = false;

			if ((uint64_t)i * entry_size + 56 > SD_BLOCK_LEN) {
				say("%s: gpt: entry %u starts past the one sector read\n", tag, i + 1);
				break;
			}
			for (unsigned b = 0; b < 16; b++) {
				if (e[b] != 0) {
					present = true;
					break;
				}
			}
			if (!present) {
				continue;	/* an unused slot: a zero type GUID */
			}
			say("%s: gpt part %u first %llu last %llu (type guid %02x%02x%02x%02x...)\n",
			    tag, i + 1, sd_le64(e + 32), sd_le64(e + 40), e[0], e[1], e[2], e[3]);
		}
		return true;
	}
	{
		unsigned printed = 0;
		uint64_t scan_sectors = table_sectors < 128 ? table_sectors : 128;
		uint64_t sec;

		for (sec = 0; sec < scan_sectors && printed < max_print; sec++) {
			uint64_t first = sec * SD_BLOCK_LEN / entry_size;

			if (!rd(ctx, entries_lba + sec, buf)) {
				return false;
			}
			for (uint64_t i = first; i < n_entries; i++) {
				uint64_t off = i * entry_size;
				const uint8_t *e;
				bool present = false;

				if (off / SD_BLOCK_LEN != sec) {
					break;
				}
				e = buf + (off - sec * SD_BLOCK_LEN);
				if (off - sec * SD_BLOCK_LEN + 56 > SD_BLOCK_LEN) {
					say("%s: gpt: entry %llu straddles a sector boundary: skipped\n",
					    tag, (unsigned long long)(i + 1));
					continue;
				}
				for (unsigned b = 0; b < 16; b++) {
					if (e[b] != 0) {
						present = true;
						break;
					}
				}
				if (!present) {
					continue;
				}
				say("%s: gpt part %llu first %llu last %llu (type guid %02x%02x%02x%02x...)\n",
				    tag, (unsigned long long)(i + 1),
				    sd_le64(e + 32), sd_le64(e + 40), e[0], e[1], e[2], e[3]);
				if (++printed >= max_print) {
					break;
				}
			}
		}
		if (printed == 0) {
			say("%s: gpt: no present entries in the first %llu sector(s) read\n",
			    tag, (unsigned long long)scan_sectors);
		} else if (printed >= max_print && scan_sectors < table_sectors) {
			say("%s: gpt: %u present entries said (table continues past the scan cap)\n",
			    tag, max_print);
		}
		if (n_present != NULL) {
			*n_present = printed;
		}
	}
	return true;
}

/* sdmmc=5: the core over the SD read API, one entries sector, four
 * entries examined -- tokens as they were before the core was shared. */
static bool
sdhc_gpt_say(uint8_t *buf)
{
	return sdhc_gpt_say_core(buf, sd_api_sector_read, NULL, "sdmmc", 4,
				 false, SD_BLOCK_LEN, 0, NULL);
}

/* the one block a sdmmc=3 read lands in: file-scope, as bt_host.c's buffers
 * are, because PIO needs no contiguity (SDMA is not programmed -- the
 * ponytail in the header) and 512 bytes is a needless stack guest */
static uint8_t sd_block0[SD_BLOCK_LEN];

/* the eMMC's EXT_CSD block: static, as sd_block0 is -- half a KiB on
 * stack in a kernel thread is not missed, but the precedent is the
 * static. (emmc_sectors lives with emmc_state above.) */
static uint8_t sd_ext_csd[SD_BLOCK_LEN];

/* the sdmmc=6 write-test's readback landing pad (the pattern stays in
 * sd_block0 while this receives the card's answer) */
static uint8_t sd_verify[SD_BLOCK_LEN];


/* sdmmc=6: the only write this probe path ever issues, and only to a
 * blank card: sector 0 all zero, no MBR signature, no EFI PART at LBA 1.
 * Anything else is refused with nothing written. A blank card gets a
 * known pattern in sector 0, a byte-for-byte readback comparison, and
 * zeroes again -- sector 0 ends exactly as blank as it started, and no
 * other sector is ever touched. (The general write API above has no
 * such policy; this guard is the probe's, per the header.) False only
 * when a read/write failed at the API (already halted and said). */
static bool
sdhc_write_test(void)
{
	static const char part_sig[] = "EFI PART";
	uint32_t sig;
	unsigned i;
	bool efi;

	if (hakios_sdhci_read_sectors(0, 1, sd_block0) != 0) {
		return false;
	}
	sig = sd_block0[510] | ((uint32_t)sd_block0[511] << 8);
	if (sig == 0x55aau) {
		say("sdmmc: write-test refused, card not blank (MBR signature %#x)\n", sig);
		return true;
	}
	for (i = 0; i < SD_BLOCK_LEN; i++) {
		if (sd_block0[i] != 0) {
			break;
		}
	}
	if (i != SD_BLOCK_LEN) {
		say("sdmmc: write-test refused, card not blank "
		    "(sector 0 nonzero at byte %u: %#x)\n", i, sd_block0[i]);
		return true;
	}
	if (hakios_sdhci_read_sectors(1, 1, sd_verify) != 0) {
		return false;
	}
	efi = true;
	for (i = 0; i < 8; i++) {
		if (sd_verify[i] != (uint8_t)part_sig[i]) {
			efi = false;
			break;
		}
	}
	if (efi) {
		say("sdmmc: write-test refused, card not blank (EFI PART at LBA 1)\n");
		return true;
	}
	for (i = 0; i < SD_BLOCK_LEN; i++) {
		sd_block0[i] = (uint8_t)(0xa5u + i);
	}
	say("sdmmc: write-test: blank card confirmed; writing pattern to sector 0 "
	    "(512 bytes, byte i = 0xA5+i)\n");
	if (hakios_sdhci_write_sectors(0, 1, sd_block0) != 0) {
		return false;
	}
	if (hakios_sdhci_read_sectors(0, 1, sd_verify) != 0) {
		return false;
	}
	for (i = 0; i < SD_BLOCK_LEN; i++) {
		if (sd_verify[i] != sd_block0[i]) {
			break;
		}
	}
	if (i == SD_BLOCK_LEN) {
		say("sdmmc: write-test: readback match (sector 0, 512 bytes compared)\n");
	} else {
		say("sdmmc: write-test: readback MISMATCH at byte %u "
		    "(wrote %#x, read %#x)\n", i, sd_block0[i], sd_verify[i]);
	}
	for (i = 0; i < SD_BLOCK_LEN; i++) {
		sd_block0[i] = 0;
	}
	if (hakios_sdhci_write_sectors(0, 1, sd_block0) != 0) {
		return false;
	}
	say("sdmmc: write-test: sector 0 zeroed again (card left blank); "
	    "no other sector written\n");
	return true;
}

/* sdmmc=7: the 1.8 V signal-voltage switch, mainline's
 * mmc_set_uhs_voltage() (core.c:1210-1273) in this driver's idiom:
 * CMD11 (arg 0, R1|CRC|INDEX as MMC_RSP_R1|MMC_CMD_AC there), 1 ms,
 * the card must hold DAT0 low (card_busy, core.c:1243-1248); then the
 * IO rail vote, the HC2 1.8 V bit with the clock gated (the host
 * switch keeps it gated >=10 ms, core.c:1195-1206; the msm host
 * waits 5 ms for the rail and reads the bit back, sdhci-msm.c:
 * 2369-2377); 1 ms more, DAT0 must be high again (core.c:1259-1265).
 * There is no CMD48 in mainline -- the DAT0 level polls are the
 * check. CMD11 is one-way: once sent the card expects 1.8 V, so the
 * rail must be named before it is sent, and a failure after it
 * leaves the card needing a power cycle (mainline power-cycles,
 * core.c:1268-1272) -- the restore here clears the HC2 bit and votes
 * the rail back to 2950 mV and says so. */
static uint32_t sd_io_supply_asked;
static bool
sdhc_sd_voltage_switch(vm_offset_t sdhc, vm_offset_t gcc,
		       const struct hakios_board *board)
{
	const char *rail = board->sdhci.io_supply;
	uint32_t resp[4], word;
	bool cmd11_sent = false, voted = false;

	if (rail == NULL || rail[0] == '\0') {
		say("sdmmc: 1.8v switch failed: no IO rail named in the "
		    "profile (io_supply unsourced): refused before CMD11\n");
		return false;
	}
	/* at the identification clock, gated for the switch */
	rcgr_set_ident(gcc, board->sdhci.gcc_sdcc2_apps_src);
	sdhc_clock_on(sdhc);
	wr(sdhc + SDHCI_CLOCK_RESET, rd(sdhc + SDHCI_CLOCK_RESET) & ~0xffffu);
	cmd11_sent = sdhc_cmd(sdhc, SD_CMD11_SWITCH_VOLTAGE, 0,
			      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC |
			      SDHCI_CMD_INDEX, 0, resp) &&
		     (resp[0] & MMC_R1_ERRORS) == 0;
	delay(1000);	/* 1 ms (core.c:1240) */
	if (!cmd11_sent || (rd(sdhc + SDHCI_PRESENT_STATE) &
			    SDHCI_PRESENT_DAT0) != 0) {
		say("sdmmc: 1.8v switch failed: CMD11/DAT0-low check "
		    "(present %#x)\n", rd(sdhc + SDHCI_PRESENT_STATE));
		goto restore;
	}
	voted = hakios_regulator_on(rail, 1800, &sd_io_supply_asked, false);
	if (!voted) {
		say("sdmmc: 1.8v switch failed: IO rail %s vote at "
		    "1800 mV refused\n", rail);
		goto restore;
	}
	word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
	wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word | SDHCI_HC2_VOLTAGE_180);
	delay(5000);	/* rail settle (sdhci-msm.c:2369-2371) */
	if ((rd(sdhc + SDHCI_HOST_CONTROL2_WORD) &
	     SDHCI_HC2_VOLTAGE_180) == 0) {
		say("sdmmc: 1.8v switch failed: HC2 1.8V bit did not stick\n");
		goto restore;
	}
	delay(10000);	/* clock gated >=10 ms (core.c:1202) */
	rcgr_set_ident(gcc, board->sdhci.gcc_sdcc2_apps_src);
	sdhc_clock_on(sdhc);
	delay(1000);	/* >=1 ms (core.c:1258) */
	if ((rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_PRESENT_DAT0) == 0) {
		say("sdmmc: 1.8v switch failed: DAT0 still low after "
		    "1.8V (present %#x)\n", rd(sdhc + SDHCI_PRESENT_STATE));
		goto restore;
	}
	say("sdmmc: 1.8v switch ok: IO rail %s at 1800 mV, HC2 bit set\n",
	    rail);
	return true;

restore:
	word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
	wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word & ~SDHCI_HC2_VOLTAGE_180);
	if (sd_io_supply_asked != 0) {
		hakios_regulator_on(rail, 2950, &sd_io_supply_asked, false);
	}
	rcgr_set_ident(gcc, board->sdhci.gcc_sdcc2_apps_src);
	sdhc_clock_on(sdhc);
	say("sdmmc: 1.8v switch failed%s: HC2 bit cleared, rail back to "
	    "2950 mV if voted; card may need a power cycle\n",
	    cmd11_sent ? " after CMD11" : "");
	return false;
}

/* the vendor DLL helpers live below with the HS200 attempt; the UHS
 * attempt (SDR104) uses the same ones */
static bool sdhc_dll_init(vm_offset_t sdhc, bool tassadar, unsigned rung);
static bool sdhc_dll_phase(vm_offset_t sdhc, unsigned phase);

/* sdmmc=6: the UHS-I attempt, after identify at default timing. SCR
 * (ACMD51) gates spec version and spec3 (mmc_decode_scr, sd.c:207-231);
 * CMD6 CHECK (mode 0, argument 0, adtc) reads the 64-byte switch
 * status -- mmc_sd_switch() (sd_ops.c:340-380) marshals 64 bytes, not
 * a 512-byte block -- and with spec3 the second function's support
 * byte 13 carries the UHS modes (mmc_read_switch(), sd.c:364-372:
 * SD_MODE_UHS_SDR104/SDR50). SDR104 (function 3, 208 MHz) only with
 * tuning: the sdhci-msm gate (sdhci-msm.c:1144-1158) makes CMD19
 * tuning mandatory above 100 MHz in SDR104 -- the vendor DLL here,
 * same v5 register file and tassadar gate as the HS200 attempt,
 * rung 7 for 208 MHz -- and the middle-of-longest-good-run phase
 * search sdhci_msm_execute_tuning() makes over opcode 19 (64-byte
 * block at 4-bit, tuning_blk_pattern_4bit mmc_ops.c:27; the data
 * phase completing error-free is the verdict, as mmc_send_tuning()
 * takes it -- the pattern bytes are never compared, by the spec's
 * design). SDR50 (function 2, 100 MHz) runs untuned (the gate:
 * <=100 MHz needs no tuning unless SDHCI_SDR50_NEEDS_TUNING, which
 * no sdhci-msm variant sets). The switch is CMD6 SET group 0 (mode
 * 1 at bits [31:24], group 0 at [23:16], function at [15:8],
 * reserved 0 -- mmc_sd_switch() packing), checked against status
 * byte 16's low nibble (sd.c:406). HC2's timing bits
 * (SDHCI_CTRL_UHS_* 0x2/0x3, sdhci.h:230-231) and the 1.8 V bit go
 * in with the GCC clock at the F-table rates; the 1.8 V bit is the
 * only voltage evidence (ponytail in the header). Sector 0 is
 * re-read at speed before the success token; ANY failure restores
 * the identification clock, clears the HC2 bits and sets group 0
 * back to 0. */
static void
sdhc_sd_uhs_attempt(vm_offset_t sdhc, vm_offset_t gcc,
		    const struct hakios_board *board, uint32_t rca, bool ccs,
		    bool volt180, bool s18a)
{
	uint8_t scr[8], status[64], pattern[64];
	uint32_t resp[4], word, major, minor;
	unsigned function, phase;
	bool tassadar, ok = true;

	if (!sdhc_cmd(sdhc, SD_CMD55_APP_CMD, rca << 16,
		      SDHCI_CMD_RESP_SHORT, 0, resp) ||
	    (resp[0] & SD_R1_APP_CMD) == 0 ||
	    !sdhc_data_block(sdhc, SD_CMD51_SEND_SCR, 0, scr, 8, false)) {
		say("sdmmc: uhs: SCR (ACMD51) failed: stays default speed\n");
		return;
	}
	/* SCR layout (sd.c:223-227): spec version byte0 bits[7:4]
	 * (unstuff 56,4), spec3 byte1 bit7 (unstuff 47,1) */
	say("sdmmc: uhs: SCR spec version %u, spec3 %s\n",
	    (unsigned)(scr[0] >> 4) & 0xfu, (scr[1] & 0x80) ? "yes" : "no");
	if (((scr[0] >> 4) & 0xf) < SD_SCR_SPEC_VER_1 || (scr[1] & 0x80) == 0) {
		/* support byte 13 is spec3-only (sd.c:364); without
		 * it there is no mode to ask for. */
		say("sdmmc: uhs: card pre-spec3: UHS-I refused untouched\n");
		return;
	}
	if (!sdhc_data_block(sdhc, SD_CMD6_SWITCH_FUNC, 0, status, 64,
			     false)) {
		say("sdmmc: uhs: switch status (CMD6 CHECK) failed: stays "
		    "default speed\n");
		return;
	}
	/* byte 13: group-1 function support (sd.c:371-372) */
	if ((status[13] & (SD_MODE_UHS_SDR104 | SD_MODE_UHS_SDR50)) == 0) {
		say("sdmmc: uhs: card supports neither SDR104 nor SDR50 "
		    "(support %#x): refused untouched\n", status[13]);
		return;
	}
	say("sdmmc: uhs: switch support group 1 %#x (SDR104 %s, SDR50 %s)\n",
	    status[13], (status[13] & SD_MODE_UHS_SDR104) ? "yes" : "no",
	    (status[13] & SD_MODE_UHS_SDR50) ? "yes" : "no");
	function = (status[13] & SD_MODE_UHS_SDR104) ?
		SD_UHS_SDR104_SPEED : SD_UHS_SDR50_SPEED;
	/* sdmmc>=7: the voltage switch lands here, after the support
	 * check reads (SCR/CMD6 CHECK at 3.3 V) and before CMD6 SET --
	 * mainline switches during identify, before any speed switch
	 * (sd.c:892-894); the SET below is the first speed command.
	 * =6 keeps the HC2-bit-only attempt (96f6f9d9). */
	if (volt180) {
		if (!s18a) {
			say("sdmmc: 1.8v switch failed: card did not accept "
			    "S18A at ACMD41: refused untouched\n");
			return;
		}
		if (!sdhc_sd_voltage_switch(sdhc, gcc, board)) {
			say("sdmmc: uhs failed, default restored\n");
			return;
		}
	}

	/* CMD6 SET group 0 (mode 1) to the chosen function */
	ok = sdhc_data_block(sdhc, SD_CMD6_SWITCH_FUNC,
			     (1u << 24) | (function << 8), status, 64, false) &&
	     (status[16] & 0xf) == function;
	if (!ok) {
		say("sdmmc: uhs: CMD6 SET function %u refused (status 16 "
		    "%#x)\n", function, status[16]);
		goto restore;
	}
	/* HC2 timing + 1.8 V (the clock follows, at the end) */
	word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
	word &= ~SDHCI_HC2_UHS_MASK;
	word |= (function == SD_UHS_SDR104_SPEED ? (3u << 16) : (2u << 16)) |
		SDHCI_HC2_VOLTAGE_180;
	wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word);

	if (function == SD_UHS_SDR104_SPEED) {
		uint32_t good_mask = 0, run_len = 0, run_lo = 0,
			 best_len = 0, best_lo = 0;

		word = rd(sdhc + SDCC_MCI_VERSION);
		major = (word & SDCC_VERSION_MAJOR_MASK) >> SDCC_VERSION_MAJOR_SHIFT;
		minor = word & 0xffu;
		tassadar = major == 1 && minor >= 0x71;
		/* tuning at the 208 MHz F-table entry, DLL up;
		 * rung 7: the <=200 MHz bin covers it (no higher bin) */
		ok = rcgr_set_int(gcc, board->sdhci.gcc_sdcc2_apps_src,
				  3u, 7u) &&
		     sdhc_clock_on(sdhc) && sdhc_dll_init(sdhc, tassadar, 7u);
		if (!ok) {
			say("sdmmc: uhs: 208 MHz clock/DLL failed (status "
			    "%#x)\n", rd(sdhc + SDCC_DLL_STATUS));
			goto restore;
		}
		/* the tuning pattern is read, not matched -- the
		 * buffer only receives it (mmc_send_tuning()) */
		for (phase = 0; phase < 32; phase++) {
			pattern[2 * phase] = 0xFFu;
			pattern[2 * phase + 1] = 0x0Fu;
		}
		for (phase = 0; phase < 16 && ok; phase++) {
			ok = sdhc_dll_phase(sdhc, phase);
			if (ok && sdhc_data_block(sdhc,
						  SD_CMD19_SEND_TUNING_BLOCK,
						  0, pattern, 64, false)) {
				good_mask |= 1u << phase;
			}
		}
		if (ok) {
			for (phase = 0; phase < 16; phase++) {
				if (good_mask & (1u << phase)) {
					if (run_len == 0) {
						run_lo = phase;
					}
					if (++run_len > best_len) {
						best_len = run_len;
						best_lo = run_lo;
					}
				} else {
					run_len = 0;
				}
			}
		}
		if (!ok || best_len == 0) {
			say("sdmmc: uhs: tuning: no good CMD19 phase in "
			    "0..15 (mask %#x)\n", good_mask);
			goto restore;
		}
		phase = best_lo + best_len / 2;
		ok = sdhc_dll_phase(sdhc, phase) &&
		     sdhc_data_block(sdhc, SD_CMD19_SEND_TUNING_BLOCK, 0,
				     pattern, 64, false);
		if (!ok) {
			say("sdmmc: uhs: tuning settle phase %u failed\n",
			    phase);
			goto restore;
		}
		say("sdmmc: uhs: tuned phase %u (good mask %#x)\n", phase,
		    good_mask);
	} else {
		ok = rcgr_set_int(gcc, board->sdhci.gcc_sdcc2_apps_src,
				  1u, 11u) && sdhc_clock_on(sdhc);
		if (!ok) {
			say("sdmmc: uhs: 100 MHz clock set failed\n");
			goto restore;
		}
		say("sdmmc: uhs: SDR50 at 100 MHz (untuned per the gate)\n");
	}
	/* proof at speed: sector 0 once, same PIO read */
	if (!sdhc_read_sector(sdhc, 0, ccs, sd_block0)) {
		say("sdmmc: uhs: sector 0 readback at speed failed\n");
		goto restore;
	}
	say("sdmmc: uhs: switched (function %u), sector 0 read at "
	    "speed ok\n", function);
	return;

restore:
	/* the HS200 fallback shape, SD timing: identification clock,
	 * HC2 timing + 1.8 V cleared, group 0 back to 0 */
	rcgr_set_ident(gcc, board->sdhci.gcc_sdcc2_apps_src);
	sdhc_clock_on(sdhc);
	word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
	word &= ~(SDHCI_HC2_UHS_MASK | SDHCI_HC2_VOLTAGE_180);
	wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word);
	if (volt180 && board->sdhci.io_supply != NULL &&
	    sd_io_supply_asked != 0) {
		hakios_regulator_on(board->sdhci.io_supply, 2950,
				    &sd_io_supply_asked, false);
	}
	sdhc_data_block(sdhc, SD_CMD6_SWITCH_FUNC, (1u << 24), status, 64,
			false);
	say("sdmmc: uhs failed, default restored\n");
}

/* sdmmc=2: identify the card, and stop there. The sequence is the SD
 * attach's in drivers/mmc/core/sd.c and sd_ops.c (mmc_go_idle,
 * mmc_send_if_cond, mmc_send_app_op_cond, mmc_send_cid,
 * mmc_send_relative_addr, mmc_sd_get_csd, mmc_select_card) with the
 * register work of sdhci_send_command(). Data transfer is the deferred
 * ponytail in the header. */
static void
sdhci_card_init(const struct hakios_board *board, unsigned level)
{
	vm_offset_t gcc, sdhc;
	uint32_t size, resp[4], ocr_arg, rca = 0, sectors = 0, csd_struct;
	bool sd2 = false, ccs = false, inserted, s18a = false;
	bool read_block0 = level >= 3;

	if (board->clocks.gcc == 0 || board->sdhci.gcc_sdcc2_ahb_cbcr == 0 ||
	    board->sdhci.gcc_sdcc2_apps_cbcr == 0 || board->sdhci.gcc_sdcc2_apps_src == 0) {
		say("sdmmc: disabled: the SoC file's sdhci { } does not describe the GCC SDCC2 clocks\n");
		return;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("sdmmc: the clock controller could not be mapped\n");
		return;
	}
	size = board->sdhci.sdhc2_size != 0 ? board->sdhci.sdhc2_size : 0x1000;
	sdhc = ml_io_map(board->sdhci.sdhc2, size);
	if (sdhc == 0) {
		say("sdmmc: the SDCC2 host could not be mapped\n");
		return;
	}
	/* the apps (core) clock at the identification rate, then both branches
	 * on (the probe's sequence, at 400 kHz instead of 19.2 MHz) */
	if (!rcgr_set_ident(gcc, board->sdhci.gcc_sdcc2_apps_src)) {
		say("sdmmc: the SDCC2 identification clock did not take\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(gcc, board->sdhci.gcc_sdcc2_ahb_cbcr,
			     board->sdhci.gcc_sdcc2_apps_cbcr);
		return;
	}
	if (!cbcr_on(gcc, board->sdhci.gcc_sdcc2_ahb_cbcr) ||
	    !cbcr_on(gcc, board->sdhci.gcc_sdcc2_apps_cbcr)) {
		say("sdmmc: a SDCC2 clock stays off\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(gcc, board->sdhci.gcc_sdcc2_ahb_cbcr,
			     board->sdhci.gcc_sdcc2_apps_cbcr);
		return;
	}
	/* record the unwind targets before the first halt can fire (the
	 * API gate stays closed: ready is set only at identification) */
	sd_state.sdhc = sdhc;
	sd_state.gcc = gcc;
	sd_state.ahb_cbcr = board->sdhci.gcc_sdcc2_ahb_cbcr;
	sd_state.apps_cbcr = board->sdhci.gcc_sdcc2_apps_cbcr;
	if (!sdhc_reset_all(sdhc)) {
		say("sdmmc: halt: the host software reset never completed\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
		return;
	}
	if (!sdhc_clock_on(sdhc)) {
		say("sdmmc: halt: the host internal clock never stabilised\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
		return;
	}
	sdhc_power(sdhc, true);
	delay(10000);	/* 10 ms for the rail (mmc_power_up()'s settling) */

	/* card detect: the TLMM pin sdhci { } names (GPIO_ACTIVE_HIGH, the A71
	 * dts), read as left configured; without the pins block, the host's
	 * own present/level bits. Low either way: said, and skipped. */
	inserted = false;
	if (board->pins.tlmm != 0 && board->sdhci.cd_gpio != 0) {
		tlmm = ml_io_map(board->pins.tlmm, TLMM_SIZE);
		if (tlmm != 0) {
			inserted = gpio_get(board->sdhci.cd_gpio);
		} else {
			inserted = (rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_CARD_PRESENT) != 0 &&
				   (rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_CD_LVL) != 0;
		}
	} else {
		inserted = (rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_CARD_PRESENT) != 0 &&
			   (rd(sdhc + SDHCI_PRESENT_STATE) & SDHCI_CD_LVL) != 0;
	}
	if (!inserted) {
		say("sdmmc: no card (card detect low): identification skipped\n");
		sdhc_power(sdhc, false);
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(sd_state.gcc, sd_state.ahb_cbcr, sd_state.apps_cbcr);
		return;
	}

	/* CMD0: go to idle, no response (mmc_go_idle()) */
	if (!sdhc_cmd(sdhc, SD_CMD0_GO_IDLE, 0, SDHCI_CMD_RESP_NONE, 0, resp)) {
		sdhc_halt(sdhc, "CMD0 (go idle) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	delay(2000);

	/* CMD8: the voltage/pattern echo (mmc_send_if_cond()). A failure or a
	 * wrong pattern is the SD 1.x card's answer, not a halt: the card is
	 * then treated as pre-SD2 and ACMD41 goes out without CCS (sd.c). */
	sd2 = sdhc_cmd(sdhc, SD_CMD8_SEND_IF_COND, SD_IF_COND_ARG,
		       SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp) &&
	      (resp[0] & 0xffu) == SD_IF_COND_PATTERN;
	if (!sd2) {
		say("sdmmc: CMD8: no SD2.0 echo (SD 1.x card assumed)\n");
	}
	ccs = sd2;	/* SD_OCR_CCS is set iff CMD8 answered (sd.c: ocr |= SD_OCR_CCS) */

	/* ACMD41: each attempt is CMD55 then ACMD41, busy polled for 2 s at a
	 * 10 ms period (mmc_send_app_op_cond() + mmc_wait_for_app_cmd());
	 * CMD55 must answer with the application-command bit set. */
	ocr_arg = SD_OCR_VOLTAGE_32_34 | (ccs ? SD_OCR_CCS : 0);
	/* sdmmc>=7 asks for the 1.8 V switch (sd.c:871: the host
	 * supports UHS); =1..6 request nothing, byte-identical */
	if (level >= 7) {
		ocr_arg |= SD_OCR_S18R;
	}
	for (unsigned tries = 0; ; tries++) {
		if (!sdhc_cmd(sdhc, SD_CMD55_APP_CMD, 0,
			      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp) ||
		    (resp[0] & SD_R1_APP_CMD) == 0) {
			sdhc_halt(sdhc, "CMD55: not an SD card (no APP_CMD in the reply)",
				  rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
		if (!sdhc_cmd(sdhc, SD_CMD41_APP_OP_COND, ocr_arg,
			      SDHCI_CMD_RESP_SHORT, 0, resp)) {
			sdhc_halt(sdhc, "ACMD41 failed", rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
		if (resp[0] & SD_OCR_BUSY) {
			break;
		}
		if (tries >= 200) {
			sdhc_halt(sdhc, "ACMD41: the card never left busy (2 s)",
				  rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
		delay(10000);
	}
	ccs = (resp[0] & SD_OCR_CCS) != 0;	/* the card's own capacity status */
	s18a = (resp[0] & SD_OCR_S18R) != 0;	/* SD_ROCR_S18A (sd.h:41) */
	if (level >= 7) {
		say("sdmmc: S18A %s\n", s18a ? "accepted" : "not offered");
	}

	/* CMD2: the CID, all cards, said raw (mmc_send_cid()) */
	if (!sdhc_cmd(sdhc, SD_CMD2_SEND_CID, 0,
		      SDHCI_CMD_RESP_LONG | SDHCI_CMD_CRC, 0, resp)) {
		sdhc_halt(sdhc, "CMD2 (CID) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	say("sdmmc: CID %#08x %#08x %#08x %#08x\n", resp[0], resp[1], resp[2], resp[3]);

	/* CMD3: the card publishes its relative address (mmc_send_relative_addr()) */
	if (!sdhc_cmd(sdhc, SD_CMD3_SEND_RCA, 0,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
		sdhc_halt(sdhc, "CMD3 (RCA) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	rca = resp[0] >> 16;

	/* CMD9: the CSD, and its capacity in 512-byte sectors with
	 * mmc_decode_csd()'s arithmetic (sd.c): v1 (SDSC) from C_SIZE and
	 * C_SIZE_MULT, v2 (SDHC/SDUC) from C_SIZE alone, block addressed */
	if (!sdhc_cmd(sdhc, SD_CMD9_SEND_CSD, rca << 16,
		      SDHCI_CMD_RESP_LONG | SDHCI_CMD_CRC, 0, resp)) {
		sdhc_halt(sdhc, "CMD9 (CSD) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	csd_struct = sd_unstuff(resp, 126, 2);
	if (csd_struct == 0) {
		uint32_t m = sd_unstuff(resp, 62, 12);
		uint32_t e = sd_unstuff(resp, 47, 3);

		sectors = (1u + m) << (e + 2u);
	} else if (csd_struct == 1) {
		sectors = (1u + sd_unstuff(resp, 48, 22)) << 10;
	} else if (csd_struct == 2) {
		sectors = (1u + sd_unstuff(resp, 48, 28)) << 10;
	} else {
		sdhc_halt(sdhc, "CMD9: unknown CSD structure", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}

	/* CMD7: select the card (mmc_select_card()) */
	if (!sdhc_cmd(sdhc, SD_CMD7_SELECT, rca << 16,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
		sdhc_halt(sdhc, "CMD7 (select) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	/* CMD16: 512-byte blocks, only a byte-addressed card is told to
	 * (mmc_set_blocklen() returns at once for a block-addressed one) */
	if (!ccs) {
		if (!sdhc_cmd(sdhc, SD_CMD16_SET_BLOCKLEN, 512,
			      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
			sdhc_halt(sdhc, "CMD16 (block length 512) failed",
				  rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
	}
	/* the read API's state, left powered for whatever reads follow */
	sd_state.sdhc = sdhc;
	sd_state.rca = rca;
	sd_state.sectors = sectors;
	sd_state.ccs = ccs;
	sd_state.ready = true;
	say("sdmmc: card identified: RCA %#x, CSD structure %u (%s), %u sectors (%u MiB)%s\n",
	    rca, csd_struct, csd_struct == 0 ? "SDSC, byte addressed" : "SDHC/SDUC, block addressed",
	    sectors, sectors >> 11, ccs ? "" : ", block length set to 512");
	say("sdmmc: identification done%s\n", read_block0 ? "; block 0 follows" : ": no data block transferred (no MMC core in this tree yet)");
	/* sdmmc>=6: the UHS-I speed attempt, after identify (default
	 * timing), before the first data read below -- the reads
	 * (GPT/MBR/sectors, and =6's guarded write test) then run at
	 * whatever speed the attempt leaves. =1..5 are unchanged;
	 * the attempt's failure restores default timing. */
	if (level >= 6) {
		sdhc_sd_uhs_attempt(sdhc, gcc, board, rca, ccs, level >= 7,
				    s18a);
	}
	if (!read_block0) {
		return;
	}
	if (level >= 4) {
		/* sdmmc=4: sector 0 through the read API, said as an MBR.
		 * sdmmc=5 adds the GPT parse when the MBR is protective. */
		bool protective;

		if (hakios_sdhci_read_sectors(0, 1, sd_block0) != 0) {
			return;	/* the API already said, halted and powered off */
		}
		protective = sdhc_mbr_say(sd_block0);
		if (level >= 5) {
			if (protective) {
				if (!sdhc_gpt_say(sd_block0)) {
					return;	/* the API already said and halted */
				}
			} else {
				say("sdmmc: gpt: no protective 0xee entry: the MBR above is the whole parse\n");
			}
		}
		if (level >= 6 && !sdhc_write_test()) {
			return;	/* the API already said and halted */
		}
		say("sdmmc: block0 read done: one 512-byte PIO block%s\n",
		    level >= 6 ? "; guarded write test above (sector 0 left blank)" : "; no writes issued");
		return;
	}
	/* sdmmc=3: read block 0 by PIO and say what came back. The signature
	 * word is said as it is: a card with no MBR still reads honestly. */
	if (!sdhc_read_sector(sdhc, 0, ccs, sd_block0)) {
		sdhc_halt(sdhc, "CMD17 (read block 0) data phase failed",
			  rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	uint32_t user_sig = sd_block0[510] | ((uint32_t)sd_block0[511] << 8);
	{
		const uint32_t *words = (const uint32_t *)sd_block0;
		uint32_t sig = user_sig;

		say("sdmmc: block0 first 32 bytes: %#08x %#08x %#08x %#08x %#08x %#08x %#08x %#08x\n",
		    words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7]);
		say("sdmmc: block0 last 16 bytes: %#08x %#08x %#08x %#08x (signature %#x: %s)\n",
		    words[124], words[125], words[126], words[127], sig,
		    sig == 0x55aau ? "MBR present" : "no MBR signature");
	}
	say("sdmmc: block0 read done: one 512-byte PIO block; no writes issued\n");
}


/* emmc=1: identify the SDCC1 eMMC and read sector 0, read-only. The walk is
 * mmc_attach_mmc()'s mmc_send_op_cond() then mmc_init_card()'s (drivers/mmc/
 * core/mmc.c: go idle, op-cond with the sector-mode bit (1 << 30) added,
 * CID, set-relative-address to the eMMC's fixed RCA 1, CSD, select), with
 * the register work of sdhci_send_command() as in sdhci_card_init() above.
 * The op-cond poll is __mmc_poll_for_busy's shape, 4 ms period against a
 * 1 s bound (MMC_OP_COND_PERIOD_US / MMC_OP_COND_TIMEOUT_MS, mmc_ops.c).
 * Capacity is mmc_decode_csd()'s arithmetic (mmc.c: structure 1/2; C_SIZE
 * at [62,12], C_SIZE_MULT at [47,3], capacity (1+C_SIZE) << (MULT+2) in
 * read_blkbits units, block.c's set_capacity shift). At emmc=2 the
 * EXT_CSD SEC_COUNT supersedes it when nonzero -- mmc_decode_ext_csd()'s
 * rule for parts over about 2 GiB -- and hakios_emmc_sector_count()
 * returns the winner once the APIs are armed (emmc>=6), else 0.
 * Block length is set only for a byte-addressed part, as on the SD side.
 * No card detect: the part is non-removable (live.dts qcom,nonremovable).
 * gpt (emmc=3) adds the protective-MBR-led GPT say after the sector-0
 * proof, over emmc_sector_read() (sdhc_read_sector() on SDCC1, RCA 1)
 * bounded by the winning capacity in emmc_sectors. boot (emmc=4) adds
 * the read-only boot1 excursion last, with the user-area restore and
 * its sector-0 signature proof; sd_ext_csd[] is retained from the
 * EXT_CSD read for PARTITION_CONFIG / BOOT_MULT / switch time.
 * wr_capable (emmc=6) adds only the write-bounds say after EXT_CSD
 * (compare-only, no CMD24) and, at the end, leaves the card powered
 * with emmc_state armed for hakios_emmc_write_sectors() instead of
 * the usual power-off. When wr_capable the GPT say above arms the
 * read API before the parse and reads through it (token: gpt via
 * api); the halt returns after that point clear ready again.
 * ext_csd (emmc=2) adds the CMD8 read between select and the sector-0
 * proof; emmc=1 leaves the CSD figure as the accessor's answer.
 * The read API's state is left untouched: sd_state stays the microSD
 * card's, by design -- pointing an MSC at the boot-critical eMMC is a
 * decision for whoever writes that gadget. */
struct emmc_read_ctx {
	vm_offset_t sdhc;
	bool sector_mode;
};

static bool
emmc_sector_read(void *ctx, uint64_t lba, uint8_t *buf)
{
	struct emmc_read_ctx *c = ctx;

	return sdhc_read_sector(c->sdhc, lba, c->sector_mode, buf);
}

/* the same reader over the persistent read API (sd_api_sector_read's twin):
 * used by the GPT say when an emmc>=6 identification armed the API before
 * the parse (see the gpt block in sdhci_emmc_init). Same CMD17 sequence --
 * the API only adds its bounds/arming refusals, and on a hardware failure
 * it has already powered the card off and closed itself before the
 * caller's halt says so again. */
static bool
emmc_api_sector_read(void *ctx, uint64_t lba, uint8_t *buf)
{
	(void)ctx;
	return hakios_emmc_read_sectors(lba, 1, buf) == 0;
}

/* CMD6 SWITCH of one EXT_CSD byte to a whole new value, then
 * CMD13 for the switch-error bit: __mmc_switch()'s argument packing
 * (mmc_ops.c: WRITE_BYTE<<24 | index<<16 | value<<8 | cmd-set 0) and
 * mmc_switch_status()'s R1_SWITCH_ERROR check (mmc_ops.c), with the
 * busy poll the host cannot do replaced by the part-switch time wait
 * (10 * PART_SWITCH_TIME ms, floored at mainline's 300 ms minimum,
 * mmc.c) -- the same fallback __mmc_switch() takes when no card-busy
 * poll exists. False (already said) on any failure; the caller decides
 * whether to try the restore anyway. */
static bool
sdhc_emmc_switch(vm_offset_t sdhc, unsigned index, uint8_t value,
		 unsigned wait_ms, const char *what)
{
	uint32_t resp[4];
	uint32_t arg = (MMC_SWITCH_MODE_WRITE_BYTE << 24) |
		       ((uint32_t)index << 16) |
		       ((uint32_t)value << 8);

	if (!sdhc_cmd(sdhc, MMC_CMD6_SWITCH, arg,
		      SDHCI_CMD_RESP_SHORT_BUSY | SDHCI_CMD_CRC | SDHCI_CMD_INDEX,
		      0, resp)) {
		say("emmc: switch to %s: CMD6 failed\n", what);
		return false;
	}
	if (resp[0] & MMC_R1_SWITCH_ERROR) {
		say("emmc: switch to %s: R1 switch-error bit set (%#x)\n", what, resp[0]);
		return false;
	}
	delay((uint32_t)wait_ms * 1000u);
	if (!sdhc_cmd(sdhc, MMC_CMD13_SEND_STATUS, MMC_RCA_EMMC << 16,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX,
		      0, resp)) {
		say("emmc: switch to %s: CMD13 status failed\n", what);
		return false;
	}
	if (resp[0] & MMC_R1_SWITCH_ERROR) {
		say("emmc: switch to %s: CMD13 switch-error bit set (%#x)\n", what, resp[0]);
		return false;
	}
	return true;
}

/* the CM DLL at 192 MHz, v5 vendor space: msm_init_cm_dll()'s register
 * sequence for a generic v5 part (no saved dll_config, no 14LPP reset
 * path -- those are the sdm845 variant's, sdhci-msm.c), with the
 * tassadar block (usr_ctl + dll_config_3) taken only when the core
 * version gates it (major 1, minor >= 0x71, :2724-2727). LOCK is polled
 * 50 x 1 us as upstream polls it. False on any timeout (said). */
static bool
sdhc_dll_poll_ck(vm_offset_t sdhc, bool want)
{
	for (unsigned w = 0; w < 50; w++) {
		if (((rd(sdhc + SDCC_DLL_CONFIG) & SDCC_CORE_CK_OUT_EN) != 0) == want) {
			return true;
		}
		delay(1);
	}
	say("emmc: hs200: DLL CK_OUT_EN never became %u\n", want);
	return false;
}

static bool
sdhc_dll_init(vm_offset_t sdhc, bool tassadar, unsigned rung)
{
	uint32_t cfg;

	cfg = rd(sdhc + SDCC_VENDOR_SPEC);
	cfg &= ~SDCC_VENDOR_CLK_PWRSAVE;
	wr(sdhc + SDCC_VENDOR_SPEC, cfg);

	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg &= ~SDCC_CORE_DLL_RST;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_DLL_RST;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg &= ~SDCC_CORE_DLL_PDN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_DLL_PDN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);

	/* msm_cm_dll_set_freq()'s rung (sdhci-msm.c:605-632), caller's */
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg &= ~SDCC_CMUX_PHASE_MASK;
	cfg |= (uint32_t)rung << SDCC_CMUX_PHASE_SHIFT;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);

	if (tassadar) {
		cfg = 0x10800u | (1u << 27) | (1u << 26) | (1u << 29);
		wr(sdhc + SDCC_DLL_USR_CTL, cfg);
		cfg = rd(sdhc + SDCC_DLL_CONFIG_3);
		cfg &= ~0xffu;
		cfg |= 0x10u;	/* DLL_CONFIG_3_HIGH_FREQ_VAL (>=150 MHz) */
		wr(sdhc + SDCC_DLL_CONFIG_3, cfg);
	}
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_DLL_EN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_CK_OUT_EN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	for (unsigned w = 0; w < 50; w++) {
		if (rd(sdhc + SDCC_DLL_STATUS) & SDCC_CORE_DLL_LOCK) {
			say("sdmmc: dll locked (DLL_STATUS %#x)\n",
			    rd(sdhc + SDCC_DLL_STATUS));
			return true;
		}
		delay(1);
	}
	say("emmc: hs200: DLL never locked (DLL_STATUS %#x)\n",
	    rd(sdhc + SDCC_DLL_STATUS));
	return false;
}

/* one tuning phase: msm_config_cm_dll_phase() verbatim in shape --
 * CDR external, CK_OUT off, the grey-coded phase into CDR_SELEXT,
 * CK_OUT on, CDR internal again. */
static bool
sdhc_dll_phase(vm_offset_t sdhc, unsigned phase)
{
	static const uint8_t grey[16] = {
		0x0, 0x1, 0x3, 0x2, 0x6, 0x7, 0x5, 0x4,
		0xc, 0xd, 0xf, 0xe, 0xa, 0xb, 0x9, 0x8
	};
	uint32_t cfg;

	if (phase > 15) {
		return false;
	}
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg &= ~(SDCC_CORE_CDR_EN | SDCC_CORE_CK_OUT_EN);
	cfg |= SDCC_CORE_CDR_EXT_EN | SDCC_CORE_DLL_EN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	if (!sdhc_dll_poll_ck(sdhc, false)) {
		return false;
	}
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg &= ~SDCC_CDR_SELEXT_MASK;
	cfg |= (uint32_t)grey[phase] << SDCC_CDR_SELEXT_SHIFT;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_CK_OUT_EN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	if (!sdhc_dll_poll_ck(sdhc, true)) {
		return false;
	}
	cfg = rd(sdhc + SDCC_DLL_CONFIG);
	cfg |= SDCC_CORE_CDR_EN;
	cfg &= ~SDCC_CORE_CDR_EXT_EN;
	wr(sdhc + SDCC_DLL_CONFIG, cfg);
	return true;
}

/* emmc=5: the HS200 switch, gated and fully backed out on any failure.
 * Mainline's shape (mmc.c mmc_hs200_switch path): signal voltage attempt,
 * bus width, HS_TIMING byte, clock raise, switch-status check, then the
 * host's tuning (core.c mmc_execute_tuning -> sdhci_msm_execute_tuning:
 * DLL reset, phases 0..15 each with a CMD21 tuning block, the middle of
 * the longest good run kept). Deviations, said in the header: 1.8 V is
 * the HC2 bit only, and the rate is the table's 192 MHz entry. The
 * restore runs clock-first (the card answers at 400 kHz in any timing
 * byte), then HS_TIMING=0 / width 1 by CMD6, HC bits cleared. */
static bool
sdhci_emmc_hs200(vm_offset_t gcc, const struct hakios_board *board,
		 vm_offset_t sdhc, bool sector_mode, uint32_t user_sig)
{
	uint8_t cardtype = sd_ext_csd[EXT_CSD_CARD_TYPE];
	unsigned cmd6_ms = sd_ext_csd[EXT_CSD_REV] >= 6
		? 10u * sd_ext_csd[EXT_CSD_GENERIC_CMD6_TIME] : 500;
	uint32_t ver, major, minor, word;
	bool tassadar, width8 = false, timing = false, v18 = false, ok = true;
	unsigned good_mask = 0, best_lo = 0, best_len = 0, run_lo = 0, run_len = 0, phase;

	if ((cardtype & EXT_CSD_CARD_TYPE_HS200) == 0) {
		say("emmc: hs200 refused: CARD_TYPE %#x has no HS200\n", cardtype);
		return false;
	}
	ver = rd(sdhc + SDCC_MCI_VERSION);
	major = (ver & SDCC_VERSION_MAJOR_MASK) >> SDCC_VERSION_MAJOR_SHIFT;
	minor = ver & 0xffu;
	tassadar = major == 1 && minor >= 0x71;
	say("emmc: hs200 attempt: cardtype %#x, core ver %u.%#x (%s DLL)\n",
	    cardtype, major, minor, tassadar ? "tassadar" : "cm");

	/* 1.8 V signaling (HC2 bit3 in the 0x3c word); the IO level itself
	 * is the bootloader's -- a wrong level shows as tuning failure
	 * and the restore below clears the bit again. */
	word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
	wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word | SDHCI_HC2_VOLTAGE_180);
	v18 = true;

	/* bus width 8 (CMD21 refuses 1-bit, mmc_send_tuning()), clock
	 * stopped for the switch as mmc_select_bus_width() stops it */
	wr(sdhc + SDHCI_CLOCK_RESET, rd(sdhc + SDHCI_CLOCK_RESET) & ~0xffffu);
	ok = sdhc_emmc_switch(sdhc, EXT_CSD_BUS_WIDTH, EXT_CSD_BUS_WIDTH_8,
			      cmd6_ms, "bus width 8");
	if (ok) {
		word = rd(sdhc + SDHCI_HOST_POWER);
		word &= ~(SDHCI_HOST_CTRL_4BITBUS | SDHCI_HOST_CTRL_8BITBUS);
		word |= SDHCI_HOST_CTRL_8BITBUS;
		wr(sdhc + SDHCI_HOST_POWER, word);
		width8 = true;
		ok = rcgr_set_ident(gcc, board->sdhci.gcc_sdcc1_apps_src) &&
		     sdhc_clock_on(sdhc);
	}
	/* the timing byte, at the identification clock */
	if (ok) {
		ok = sdhc_emmc_switch(sdhc, EXT_CSD_HS_TIMING, EXT_CSD_TIMING_HS200,
				      cmd6_ms, "HS200 timing");
		timing = ok;
	}
	/* clock to the 192 MHz table entry, DLL up */
	if (ok) {
		wr(sdhc + SDHCI_CLOCK_RESET, rd(sdhc + SDHCI_CLOCK_RESET) & ~0xffffu);
		ok = rcgr_set_192m(gcc, board->sdhci.gcc_sdcc1_apps_src) &&
		     sdhc_clock_on(sdhc) && sdhc_dll_init(sdhc, tassadar, 7u);	/* 192 MHz -> <=200 MHz rung 7 */
	}
	/* tuning: phases 0..15, CMD21 (64-byte block) each; the data
	 * phase completing error-free is the host-CRC verdict, as
	 * mmc_send_tuning() takes it. sd_ext_csd is spent by now. */
	if (ok) {
		for (phase = 0; phase < 16 && ok; phase++) {
			ok = sdhc_dll_phase(sdhc, phase);
			if (ok && sdhc_data_block(sdhc, MMC_CMD21_SEND_TUNING_BLOCK,
						       0, sd_ext_csd, 64, false)) {
				good_mask |= 1u << phase;
			}
		}
	}
	if (ok) {
		for (phase = 0; phase < 16; phase++) {
			if (good_mask & (1u << phase)) {
				if (run_len == 0) {
					run_lo = phase;
				}
				if (++run_len > best_len) {
					best_len = run_len;
					best_lo = run_lo;
				}
			} else {
				run_len = 0;
			}
		}
		if (best_len == 0) {
			say("emmc: hs200: no tuning phase passed CMD21\n");
			ok = false;
		} else {
			phase = best_lo + best_len / 2;
			ok = sdhc_dll_phase(sdhc, phase) &&
			     sdhc_data_block(sdhc, MMC_CMD21_SEND_TUNING_BLOCK,
						  0, sd_ext_csd, 64, false);
			if (ok) {
				say("emmc: hs200: tuned phase %u (good mask %#x)\n",
				    phase, good_mask);
			} else {
				say("emmc: hs200: chosen phase %u verify failed\n",
				    phase);
			}
		}
	}
	/* proof at speed: sector 0 through the ordinary shim */
	if (ok) {
		ok = sdhc_read_sector(sdhc, 0, sector_mode, sd_ext_csd);
		if (ok) {
			uint32_t sig = sd_ext_csd[510] |
				       ((uint32_t)sd_ext_csd[511] << 8);

			if (sig != user_sig) {
				say("emmc: hs200: sector0 signature %#x, expected %#x\n",
				    sig, user_sig);
				ok = false;
			}
		} else {
			say("emmc: hs200: sector0 read failed at speed\n");
		}
	}
	if (!ok) {
		/* legacy restored: clock first, then the bytes back */
		wr(sdhc + SDHCI_CLOCK_RESET, rd(sdhc + SDHCI_CLOCK_RESET) & ~0xffffu);
		rcgr_set_ident(gcc, board->sdhci.gcc_sdcc1_apps_src);
		sdhc_clock_on(sdhc);
		if (timing) {
			sdhc_emmc_switch(sdhc, EXT_CSD_HS_TIMING, EXT_CSD_TIMING_LEGACY,
					 cmd6_ms, "legacy timing");
		}
		if (width8) {
			sdhc_emmc_switch(sdhc, EXT_CSD_BUS_WIDTH, EXT_CSD_BUS_WIDTH_1,
					 cmd6_ms, "bus width 1");
			word = rd(sdhc + SDHCI_HOST_POWER);
			word &= ~(SDHCI_HOST_CTRL_4BITBUS | SDHCI_HOST_CTRL_8BITBUS);
			wr(sdhc + SDHCI_HOST_POWER, word);
		}
		if (v18) {
			word = rd(sdhc + SDHCI_HOST_CONTROL2_WORD);
			wr(sdhc + SDHCI_HOST_CONTROL2_WORD, word & ~SDHCI_HC2_VOLTAGE_180);
		}
		say("emmc: hs200 failed, legacy restored\n");
		return false;
	}
	say("emmc: hs200 on: 8-bit, 192 MHz table rate, sector0 verified at speed\n");
	say("emmc: hs200: vendor_spec %#x dll_config_2 %#x (post-hs200 readback)\n",
	    rd(sdhc + SDCC_VENDOR_SPEC), rd(sdhc + SDCC_DLL_CONFIG_2));
	return true;
}

static void
sdhci_emmc_init(const struct hakios_board *board, bool ext_csd, bool gpt,
		bool boot, bool hs200, bool wr_capable)
{
	vm_offset_t gcc, sdhc;
	uint32_t size, resp[4], ocr_arg, rocr = 0, sectors = 0, csd_struct, capacity, blkbits;
	uint32_t user_sig = 0;
	bool sector_mode = false;

	if (board->clocks.gcc == 0 || board->sdhci.gcc_sdcc1_ahb_cbcr == 0 ||
	    board->sdhci.gcc_sdcc1_apps_cbcr == 0 || board->sdhci.gcc_sdcc1_apps_src == 0) {
		say("emmc: disabled: the SoC file's sdhci { } does not describe the GCC SDCC1 clocks\n");
		return;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("emmc: the clock controller could not be mapped\n");
		return;
	}
	size = board->sdhci.sdhc1_size != 0 ? board->sdhci.sdhc1_size : 0x1000;
	sdhc = ml_io_map(board->sdhci.sdhc1, size);
	if (sdhc == 0) {
		say("emmc: the SDCC1 host could not be mapped\n");
		return;
	}
	if (!rcgr_set_ident(gcc, board->sdhci.gcc_sdcc1_apps_src)) {
		say("emmc: the SDCC1 identification clock did not take\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(gcc, board->sdhci.gcc_sdcc1_ahb_cbcr,
			     board->sdhci.gcc_sdcc1_apps_cbcr);
		return;
	}
	if (!cbcr_on(gcc, board->sdhci.gcc_sdcc1_ahb_cbcr) ||
	    !cbcr_on(gcc, board->sdhci.gcc_sdcc1_apps_cbcr)) {
		say("emmc: a SDCC1 clock stays off\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(gcc, board->sdhci.gcc_sdcc1_ahb_cbcr,
			     board->sdhci.gcc_sdcc1_apps_cbcr);
		return;
	}
	/* record the unwind targets before the first halt can fire (the
	 * API gate stays closed: ready is set only by an arming below) */
	emmc_state.sdhc = sdhc;
	emmc_state.gcc = gcc;
	emmc_state.ahb_cbcr = board->sdhci.gcc_sdcc1_ahb_cbcr;
	emmc_state.apps_cbcr = board->sdhci.gcc_sdcc1_apps_cbcr;
	if (!sdhc_reset_all(sdhc)) {
		say("emmc: halt: the host software reset never completed\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
		return;
	}
	if (!sdhc_clock_on(sdhc)) {
		say("emmc: halt: the host internal clock never stabilised\n");
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
		return;
	}
	sdhc_power(sdhc, true);
	delay(10000);	/* 10 ms for the rail, as on the SD side */

	/* CMD0: go to idle, no response (mmc_go_idle()) */
	if (!sdhc_cmd(sdhc, SD_CMD0_GO_IDLE, 0, SDHCI_CMD_RESP_NONE, 0, resp)) {
		sdhc_halt(sdhc, "CMD0 (go idle) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	delay(2000);

	/* CMD1: send op-cond until the card leaves busy -- the sector-mode bit
	 * (1 << 30) in every attempt, as mmc_init_card()'s call forms it, the
	 * voltage window the host guarantee covers (R3: short, no CRC/index). */
	ocr_arg = SD_OCR_VOLTAGE_32_34 | MMC_OCR_SECTOR_MODE;
	for (unsigned tries = 0; ; tries++) {
		if (!sdhc_cmd(sdhc, MMC_CMD1_SEND_OP_COND, ocr_arg,
			      SDHCI_CMD_RESP_SHORT, 0, resp)) {
			sdhc_halt(sdhc, "CMD1 (op cond) failed", rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
		rocr = resp[0];
		if (rocr & SD_OCR_BUSY) {
			break;
		}
		if (tries >= 250) {	/* 250 x 4 ms = MMC_OP_COND_TIMEOUT_MS */
			sdhc_halt(sdhc, "CMD1: the card never left busy (1 s)",
				  rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
		delay(4000);
	}
	sector_mode = (rocr & MMC_OCR_SECTOR_MODE) != 0;

	/* CMD2: the CID, said raw (mmc_send_cid()) */
	if (!sdhc_cmd(sdhc, SD_CMD2_SEND_CID, 0,
		      SDHCI_CMD_RESP_LONG | SDHCI_CMD_CRC, 0, resp)) {
		sdhc_halt(sdhc, "CMD2 (CID) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	say("emmc: CID %#08x %#08x %#08x %#08x\n", resp[0], resp[1], resp[2], resp[3]);

	/* CMD3: hand the eMMC its fixed relative address, 1 (mmc_set_relative_addr()) */
	if (!sdhc_cmd(sdhc, SD_CMD3_SEND_RCA, MMC_RCA_EMMC << 16,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
		sdhc_halt(sdhc, "CMD3 (set RCA 1) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}

	/* CMD9: the CSD, and the capacity mmc_decode_csd() makes of it.
	 * Structure 0 is the one version that file refuses. */
	if (!sdhc_cmd(sdhc, SD_CMD9_SEND_CSD, MMC_RCA_EMMC << 16,
		      SDHCI_CMD_RESP_LONG | SDHCI_CMD_CRC, 0, resp)) {
		sdhc_halt(sdhc, "CMD9 (CSD) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	csd_struct = sd_unstuff(resp, 126, 2);
	if (csd_struct == 0) {
		sdhc_halt(sdhc, "CMD9: unrecognised CSD structure 0", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	blkbits = sd_unstuff(resp, 80, 4);
	capacity = (1u + sd_unstuff(resp, 62, 12)) << (sd_unstuff(resp, 47, 3) + 2u);
	sectors = blkbits >= 9 ? capacity << (blkbits - 9u) : capacity >> (9u - blkbits);

	/* CMD7: select the card (mmc_select_card()) */
	if (!sdhc_cmd(sdhc, SD_CMD7_SELECT, MMC_RCA_EMMC << 16,
		      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
		sdhc_halt(sdhc, "CMD7 (select) failed", rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	/* CMD16: 512-byte blocks, only a byte-addressed part is told to --
	 * a sector-addressed one already speaks in sectors */
	if (!sector_mode) {
		if (!sdhc_cmd(sdhc, SD_CMD16_SET_BLOCKLEN, 512,
			      SDHCI_CMD_RESP_SHORT | SDHCI_CMD_CRC | SDHCI_CMD_INDEX, 0, resp)) {
			sdhc_halt(sdhc, "CMD16 (block length 512) failed",
				  rd(sdhc + SDHCI_INT_STATUS));
			return;
		}
	}
	emmc_sectors = sectors;
	say("emmc: identified: OCR %#x, CSD structure %u, %u sectors (%u MiB) by CSD%s\n",
	    rocr, csd_struct, sectors, sectors >> 11,
	    sector_mode ? ", sector addressed" : ", byte addressed, block length set to 512");

	/* emmc=2 only: CMD8 SEND_EXT_CSD, arg 0, one 512-byte block --
	 * mmc_get_ext_csd()'s mmc_send_adtc_data() shape (mmc_ops.c), read
	 * here right after select as mmc_init_card() reads it (mmc.c).
	 * SEC_COUNT (212, little-endian) wins when nonzero
	 * (mmc_decode_ext_csd()); a zero keeps the CSD figure above. */
	if (ext_csd) {
		uint32_t sec_count = 0;

		if (!sdhc_data_block(sdhc, MMC_CMD8_SEND_EXT_CSD, 0, sd_ext_csd, SD_BLOCK_LEN, false)) {
			sdhc_halt(sdhc, "CMD8 (EXT_CSD) data phase failed",
				  rd(sdhc + SDHCI_INT_STATUS));
			emmc_sectors = 0;
			return;
		}
		sec_count = (uint32_t)sd_ext_csd[EXT_CSD_SEC_CNT] |
			    ((uint32_t)sd_ext_csd[EXT_CSD_SEC_CNT + 1] << 8) |
			    ((uint32_t)sd_ext_csd[EXT_CSD_SEC_CNT + 2] << 16) |
			    ((uint32_t)sd_ext_csd[EXT_CSD_SEC_CNT + 3] << 24);
		say("emmc: ext_csd rev %u cardtype %#x sectors %u (csd %u)%s\n",
		    sd_ext_csd[EXT_CSD_REV], sd_ext_csd[EXT_CSD_CARD_TYPE],
		    sec_count != 0 ? sec_count : sectors, sectors,
		    sec_count != 0 && sec_count != sectors ? " MISMATCH: SEC_COUNT wins" : "");
		if (sec_count != 0) {
			emmc_sectors = sec_count;
		}
	} else {
		say("emmc: ext_csd not read (emmc=2 adds it): CSD capacity stands\n");
	}

	/* emmc=6: write-capable say + bounds dry-check, compare only.
	 * The first past-end lba (sectors, since sectors run 0..n-1) with
	 * count 1 is tested against the winning capacity inline and
	 * refused on paper; hakios_emmc_write_sectors() is NOT called and
	 * no CMD24 is issued -- GPT and user areas stay untouched. */
	if (wr_capable) {
		uint64_t past_lba = emmc_sectors;

		say("emmc: write-capable sectors %u\n", emmc_sectors);
		say("emmc: write bounds dry-check: lba %llu count 1 %s (%u sectors): no CMD24 issued\n",
		    past_lba, past_lba + 1 > emmc_sectors ? "refused past end" : "accepted",
		    emmc_sectors);
	}

	/* the read-only proof: sector 0 once, by the same PIO read the SD side
	 * uses. Said as it comes back -- a stock eMMC's is a GPT protective
	 * MBR (type 0xee), said, never parsed here. */
	if (!sdhc_read_sector(sdhc, 0, sector_mode, sd_block0)) {
		sdhc_halt(sdhc, "CMD17 (read block 0) data phase failed",
			  rd(sdhc + SDHCI_INT_STATUS));
		return;
	}
	{
		const uint32_t *words = (const uint32_t *)sd_block0;
		uint32_t sig = sd_block0[510] | ((uint32_t)sd_block0[511] << 8);

		say("emmc: block0 first 32 bytes: %#08x %#08x %#08x %#08x %#08x %#08x %#08x %#08x\n",
		    words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7]);
		say("emmc: block0 signature %#x: %s\n", sig,
		    sig == 0x55aau ? "MBR present (GPT protective expected on eMMC)" : "no MBR signature");
	}
	if (gpt) {
		bool protective = false;

		for (unsigned n = 0; n < 4; n++) {
			if (sd_block0[446 + 16 * n + 4] == 0xee) {
				protective = true;
			}
		}
		if (!protective) {
			say("emmc: gpt: no protective 0xee entry: the MBR above is the whole parse\n");
		} else {
			struct emmc_read_ctx rc = { sdhc, sector_mode };
			unsigned n_present = 0;
			/* emmc>=6 only: arm the read API early so this parse
			 * reads through it (the end-of-probe arming below then
			 * re-arms the same state). emmc=3..5 keep the probe
			 * reader, unchanged. No fallback on refusal: a hardware
			 * failure has already powered the card off inside the
			 * API, and the bounds refusals cannot fire here (the
			 * core checks the same emmc_sectors first) -- either
			 * way the halt below is the exit, as with the probe
			 * reader. The halt returns clear ready: sdhc_halt
			 * powers off, and an armed API must not outlive it. */
			bool via_api = wr_capable;

			if (via_api) {
				emmc_state.sdhc = sdhc;
				emmc_state.sector_mode = sector_mode;
				emmc_state.ready = true;
			}
			if (!sdhc_gpt_say_core(sd_block0,
					       via_api ? emmc_api_sector_read : emmc_sector_read,
					       &rc, "emmc", 8, true, 64 * 1024,
					       emmc_sectors,
					       via_api ? &n_present : NULL)) {
				emmc_state.ready = false;
				sdhc_halt(sdhc, "emmc GPT read failed",
					  rd(sdhc + SDHCI_INT_STATUS));
				return;
			}
			if (via_api) {
				say("emmc: gpt via api entries %u\n", n_present);
			}
		}
	}
	/* emmc=4: visit boot1 read-only, last, after every user-area read
	 * above (a botched restore then costs no mis-read user data). The
	 * byte switched is the retained EXT_CSD copy's PARTITION_CONFIG
	 * with only the access bits [2:0] replaced -- boot_ack and the
	 * boot-partition enables above them ride through untouched, as
	 * mmc_blk_part_switch() forms it (block.c). The restore to user
	 * access is attempted whatever happened above it, as
	 * mmc_init_card() ensures the user default (mmc.c). */
	if (boot) {
		uint32_t boot_mult = sd_ext_csd[EXT_CSD_BOOT_MULT];
		uint8_t cfg_orig = sd_ext_csd[EXT_CSD_PART_CONFIG];
		unsigned part_ms = 10u * sd_ext_csd[EXT_CSD_PART_SWITCH_TIME];
		bool switched = false;

		if (part_ms < 300) {
			part_ms = 300;	/* MMC_MIN_PART_SWITCH_TIME (mmc.c) */
		}
		say("emmc: boot partition size %u KiB each (%u x 128 KiB, EXT_CSD_BOOT_MULT)\n",
		    boot_mult * 128u, boot_mult);
		if (boot_mult == 0) {
			say("emmc: no boot partition described (mult 0): not switched\n");
		} else {
			uint8_t boot_cfg = (uint8_t)((cfg_orig & ~EXT_CSD_PART_CONFIG_ACC_MASK) |
						      EXT_CSD_PART_CONFIG_ACC_BOOT0);

			switched = sdhc_emmc_switch(sdhc, EXT_CSD_PART_CONFIG, boot_cfg, part_ms, "boot1");
			if (switched) {
				if (sdhc_read_sector(sdhc, 0, sector_mode, sd_block0)) {
					const uint32_t *words = (const uint32_t *)sd_block0;
					uint32_t sig = sd_block0[510] |
						       ((uint32_t)sd_block0[511] << 8);

					say("emmc: boot1 block0 first 32 bytes: %#08x %#08x %#08x %#08x %#08x %#08x %#08x %#08x\n",
					    words[0], words[1], words[2], words[3],
					    words[4], words[5], words[6], words[7]);
					say("emmc: boot1 block0 signature %#x: raw bytes said only, not parsed\n",
					    sig);
				} else {
					say("emmc: boot1 sector 0 read failed\n");
				}
			}
			{
				uint8_t user_cfg = (uint8_t)(cfg_orig & ~EXT_CSD_PART_CONFIG_ACC_MASK);

				if (!sdhc_emmc_switch(sdhc, EXT_CSD_PART_CONFIG, user_cfg, part_ms, "user area")) {
					emmc_state.ready = false;	/* halt powers off (GPT may have armed early) */
					sdhc_halt(sdhc, "emmc: RESTORE to the user area failed: access may still be boot1",
						  rd(sdhc + SDHCI_INT_STATUS));
					return;
				}
			}
			/* the restore proof: user sector 0 again, sig against
			 * the one captured before the excursion (sd_block0 was
			 * reused by then; sd_ext_csd's copy is spent). */
			if (sdhc_read_sector(sdhc, 0, sector_mode, sd_ext_csd)) {
				uint32_t sig = sd_ext_csd[510] |
					       ((uint32_t)sd_ext_csd[511] << 8);

				say("emmc: user area restored: sector0 signature %#x %s\n",
				    sig, sig == user_sig ? "matches" : "MISMATCH");
			} else {
				say("emmc: user area restored but sector 0 re-read failed\n");
			}
		}
	}
	if (hs200) {
		sdhci_emmc_hs200(gcc, board, sdhc, sector_mode, user_sig);
	}
	if (wr_capable) {
		/* armed for a driver's hakios_emmc_write_sectors() call, at
		 * the timing left by the steps above; the probe itself
		 * issued no write */
		emmc_state.sdhc = sdhc;
		emmc_state.sector_mode = sector_mode;
		emmc_state.ready = true;
		say("emmc: identification done: sector 0 read once by PIO; left powered, write API armed (emmc>=6), no writes issued by probe\n");
	} else {
		say("emmc: identification done: sector 0 read once by PIO; power off, no writes issued\n");
		sdhc_power(sdhc, false);
		sdhc_clock_off(sdhc);
		sdhc_gcc_off(emmc_state.gcc, emmc_state.ahb_cbcr, emmc_state.apps_cbcr);
	}
}

void
hakios_sdhci_init(void)
{
	const struct hakios_board *board;
	static int32_t asked;
	static int32_t asked_emmc;
	vm_offset_t gcc, sdhc;
	uint32_t size, version;

	/* emmc=1..6 first: it describes a different host (SDCC1, the eMMC) and
	 * leaves the sdmmc state alone, so the two never share a run. =2 adds
	 * the EXT_CSD read (and with it the SEC_COUNT capacity), =3 the GPT
	 * parse over the eMMC reader, =4 the boot1 visit + restore, =5 the
	 * gated HS200 attempt (legacy restored on any failure), =6 the
	 * write-bounds probe (said only; arms hakios_emmc_write_sectors()). */
	if (PE_parse_boot_argn("emmc", &asked_emmc, sizeof(asked_emmc)) && asked_emmc != 0) {
		board = hakios_board();
		if (board == NULL || board->sdhci.sdhc1 == 0) {
			say("emmc: disabled: the SoC file does not say where the SDCC1 host is (sdhci { } sdhc1)\n");
			return;
		}
		sdhci_emmc_init(board, asked_emmc >= 2, asked_emmc >= 3, asked_emmc >= 4, asked_emmc >= 5, asked_emmc >= 6);
		return;
	}
	if (!PE_parse_boot_argn("sdmmc", &asked, sizeof(asked)) || asked == 0) {
		return;
	}
	board = hakios_board();
	if (board == NULL || board->sdhci.sdhc2 == 0) {
		say("sdmmc: disabled: the SoC file does not say where the SDCC2 host is (sdhci { })\n");
		return;
	}
	if (asked >= 2) {
		sdhci_card_init(board, (unsigned)asked);
		return;
	}
	if (board->clocks.gcc == 0 || board->sdhci.gcc_sdcc2_ahb_cbcr == 0 ||
	    board->sdhci.gcc_sdcc2_apps_cbcr == 0 || board->sdhci.gcc_sdcc2_apps_src == 0) {
		say("sdmmc: disabled: the SoC file's sdhci { } does not describe the GCC SDCC2 clocks\n");
		return;
	}
	gcc = ml_io_map(board->clocks.gcc, GCC_SIZE);
	if (gcc == 0) {
		say("sdmmc: the clock controller could not be mapped\n");
		return;
	}
	size = board->sdhci.sdhc2_size != 0 ? board->sdhci.sdhc2_size : 0x1000; /* the DT hc_mem window */
	sdhc = ml_io_map(board->sdhci.sdhc2, size);
	if (sdhc == 0) {
		say("sdmmc: the SDCC2 host could not be mapped\n");
		return;
	}
	/* apps (core): TCXO (source 0 in gcc_parent_map_6) at pre_div 1 -> reg 1 (19.2 MHz) */
	if (!rcgr_set(gcc, board->sdhci.gcc_sdcc2_apps_src, 1u)) {
		say("sdmmc: the SDCC2 core clock did not take\n");
		return;
	}
	if (!cbcr_on(gcc, board->sdhci.gcc_sdcc2_ahb_cbcr) ||
	    !cbcr_on(gcc, board->sdhci.gcc_sdcc2_apps_cbcr)) {
		say("sdmmc: a SDCC2 clock stays off\n");
		return;
	}
	version = rd(sdhc + SDCC_MCI_VERSION);
	say("sdmmc: SDCC2 at %#x: MCI version %#x (major %u minor %#x), HOST_VERSION %#x, "
	    "CAPABILITIES %#x %#x, GENERICS %#x, DLL cfg %#x status %#x, vendor spec %#x %#x caps0 %#x spec3 %#x, "
	    "PWRCTL status %#x ctl %#x\n",
	    board->sdhci.sdhc2, version,
	    (version & SDCC_VERSION_MAJOR_MASK) >> SDCC_VERSION_MAJOR_SHIFT,
	    version & SDCC_VERSION_MINOR_MASK,
	    rd(sdhc + SDHCI_HOST_VERSION),
	    rd(sdhc + SDHCI_CAPABILITIES), rd(sdhc + SDHCI_CAPABILITIES_1),
	    rd(sdhc + SDCC_GENERICS),
	    rd(sdhc + SDCC_DLL_CONFIG), rd(sdhc + SDCC_DLL_STATUS),
	    rd(sdhc + SDCC_VENDOR_SPEC), rd(sdhc + SDCC_VENDOR_SPEC2),
	    rd(sdhc + SDCC_VENDOR_CAPS0), rd(sdhc + SDCC_VENDOR_SPEC3),
	    rd(sdhc + SDCC_PWRCTL_STATUS), rd(sdhc + SDCC_PWRCTL_CTL));
	say("sdmmc: probe done: clocks on and registers read; no card init (no MMC core in this tree); "
	    "bus width %u, hc_irq %u, card detect GPIO %u recorded in sdhci { }\n",
	    board->sdhci.bus_width, board->sdhci.hc_irq, board->sdhci.cd_gpio);
}
