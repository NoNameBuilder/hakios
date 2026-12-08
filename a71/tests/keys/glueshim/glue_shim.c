/* Host support for the A71 key glue test: memory helpers and the two GUIDs
 * the driver installs.  Allocation is counted so the failure paths can be
 * checked for leaks.
 */
#include <Uefi.h>

#include <stdlib.h>

INTN  gAllocLive;
INTN  gAllocFail;

EFI_GUID  gEfiSimpleTextInProtocolGuid = {
  0x387477c1, 0x69c7, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};

EFI_GUID  gEfiDevicePathProtocolGuid = {
  0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};

void
ZeroMem (
  void  *Buffer,
  UINTN  Length
  )
{
  memset (Buffer, 0, Length);
}

void
CopyMem (
  void        *Destination,
  const void  *Source,
  UINTN        Length
  )
{
  memmove (Destination, Source, Length);
}

VOID *
EFIAPI
AllocateZeroPool (
  IN UINTN  Size
  )
{
  VOID  *Buffer;

  if (gAllocFail) {
    return NULL;
  }

  Buffer = calloc (1, Size);
  if (Buffer != NULL) {
    gAllocLive++;
  }

  return Buffer;
}

VOID
EFIAPI
FreePool (
  IN VOID  *Buffer
  )
{
  if (Buffer != NULL) {
    gAllocLive--;
    free (Buffer);
  }
}
