# UFSDxe, the A71's own

`UFSDxe.efi` is the driver the phone's stock XBL DXE volume contains, not the
phoenix (SM8250) binary the rest of `Binaries/` comes from. The phoenix one,
flashed on 2026-12-03, was logged as `Loading driver ... UFSDxe.efi` and then
reset with `TZBSP_ERR_FATAL_SMMU_FAULT` before any block device appeared. This
file is the phone's own build of the same driver family for SM6150.

| | |
| --- | --- |
| Source | `xbl.img` (slotless, `/dev/block/sda` partition from the stock backup), DXE firmware volume inside the gzip GUIDed section |
| Stock XBL version | `BOOT.XF.3.1-00270-SM6150LZB-1`, `OEM_IMAGE_VERSION_STRING=VPDJR1010` |
| FFS file GUID | `0D35CD8E-97EA-4F9A-96AF-0F0D89F76567` |
| PE | AArch64 PE32+, boot-service driver, 114,688 bytes |
| sha256 | `064d4a6b9c5c28cba54082533be379049261a2a3e3812febd55802c46a038778` |
| DEPEX | `02 d0c7e5f4 39d2 cb47 aacd 7f66ef763238 08` = `PUSH f4e5c7d0-d239-47cb-aacd-7f66ef763238; END`, i.e. `gEfiSMEMProtocolGuid` (SmemDxe installs it, APRIORI entry 10; UFSDxe is 28) |

`scripts/extract-stock-ufsdxe.py` rebuilds this file from a stock `xbl.img`.
