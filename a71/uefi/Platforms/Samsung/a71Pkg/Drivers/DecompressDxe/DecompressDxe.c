/** @file
  EFI Decompress Protocol over the firmware's UEFI decompression library.

  Mu_Basecore ships no DecompressDxe, but UniXNURamDiskDxe needs the protocol
  to decode the `uefi-chunks` payload ramdisk, which is Tiano-compressed in
  1 MiB chunks. This is the standard edk2 driver over UefiDecompressLib.

  Copyright (c) 2006 - 2018, Intel Corporation. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>

#include <Protocol/Decompress.h>

#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDecompressLib.h>

/**
  Retrieves the size of the uncompressed buffer and the size of the scratch
  buffer needed to decompress it.

  @param[in]  This               The protocol instance pointer.
  @param[in]  Source             The compressed data.
  @param[in]  SourceSize         The size of the compressed data.
  @param[out] DestinationSize    The size of the uncompressed data.
  @param[out] ScratchSize        The size of the scratch space required.

  @retval EFI_SUCCESS            The sizes were returned.
  @retval EFI_INVALID_PARAMETER  Source or an output pointer was NULL.
  @retval EFI_UNSUPPORTED        The compressed data is not valid.
**/
EFI_STATUS
EFIAPI
DecompressGetInfo (
  IN  EFI_DECOMPRESS_PROTOCOL  *This,
  IN  VOID                     *Source,
  IN  UINT32                   SourceSize,
  OUT UINT32                   *DestinationSize,
  OUT UINT32                   *ScratchSize
  )
{
  if ((Source == NULL) || (DestinationSize == NULL) || (ScratchSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  return UefiDecompressGetInfo (Source, SourceSize, DestinationSize, ScratchSize);
}

/**
  Decompresses a compressed source buffer into a destination buffer.

  @param[in]     This             The protocol instance pointer.
  @param[in]     Source           The compressed data.
  @param[in]     SourceSize       The size of the compressed data.
  @param[in,out] Destination      The destination buffer.
  @param[in]     DestinationSize  The size of the destination buffer.
  @param[in,out] Scratch          The scratch buffer.
  @param[in]     ScratchSize      The size of the scratch buffer.

  @retval EFI_SUCCESS            The data was decompressed.
  @retval EFI_INVALID_PARAMETER  A pointer argument was NULL.
  @retval EFI_UNSUPPORTED        The compressed data is not valid.
**/
EFI_STATUS
EFIAPI
Decompress (
  IN     EFI_DECOMPRESS_PROTOCOL  *This,
  IN     VOID                     *Source,
  IN     UINT32                   SourceSize,
  IN OUT VOID                     *Destination,
  IN     UINT32                   DestinationSize,
  IN OUT VOID                     *Scratch,
  IN     UINT32                   ScratchSize
  )
{
  UINT32  NeededDestination;
  UINT32  NeededScratch;
  EFI_STATUS  Status;

  if ((Source == NULL) || (Destination == NULL) || (Scratch == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  //
  // The legacy 3-argument UefiDecompress() writes exactly the size its
  // Tiano header declares and never sees DestinationSize or ScratchSize:
  // a caller that undersized either buffer would be overrun silently.
  // Ask the header first (bounded by SourceSize) and refuse any buffer
  // smaller than the header needs. Our one caller already checks this
  // way; the protocol must not rely on every caller doing so.
  //
  Status = UefiDecompressGetInfo (Source, SourceSize, &NeededDestination, &NeededScratch);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((NeededDestination > DestinationSize) || (NeededScratch > ScratchSize)) {
    return EFI_INVALID_PARAMETER;
  }

  return UefiDecompress (Source, Destination, Scratch);
}

STATIC EFI_DECOMPRESS_PROTOCOL  mDecompress = {
  DecompressGetInfo,
  Decompress
};

/**
  Installs the EFI Decompress Protocol.

  @param[in] ImageHandle  The firmware allocated handle for the EFI image.
  @param[in] SystemTable  A pointer to the EFI System Table.

  @retval EFI_SUCCESS  The protocol was installed.
  @retval others       The protocol could not be installed.
**/
EFI_STATUS
EFIAPI
DecompressDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return gBS->InstallMultipleProtocolInterfaces (
                &ImageHandle,
                &gEfiDecompressProtocolGuid,
                &mDecompress,
                NULL
                );
}
