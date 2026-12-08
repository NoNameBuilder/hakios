/** @file
  SerialPortLib that appends the EDK2 debug log to Samsung's sec_log buffer.

  The buffer lives at 0xA1600000 (2 MiB, sec_log=0x200000@0xA1600000) and its
  first 16 bytes are struct sec_log_buf { u32 boot_cnt; u32 magic; u32 idx;
  u32 prev_idx; char buf[] } with magic "LOGM". The kernel exposes buf[0..idx]
  as /proc/last_kmsg, and the buffer survives a reset, so the log is readable
  from recovery after a crash. A71Pkg maps the region as reserved/uncacheable.

  Copyright (c) 2026, UniXNU-a71 contributors. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/SerialPortLib.h>

#define SEC_LOG_BASE   0xA1600000U
#define SEC_LOG_SIZE   0x200000U
#define SEC_LOG_HEADER 0x10U
#define SEC_LOG_MAGIC  0x4D474F4CU  // "LOGM"

STATIC
UINT32 *
SecLogField (
  IN UINTN  Offset
  )
{
  return (UINT32 *)(UINTN)(SEC_LOG_BASE + Offset);
}

RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  return RETURN_SUCCESS;
}

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  UINT8  *Buf;
  UINTN  Capacity;
  UINTN  Index;
  UINTN  At;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  if (*SecLogField (4) != SEC_LOG_MAGIC) {
    return 0;
  }

  //
  // Every module has its own copy of this library, so an index cached in one
  // of them goes stale as soon as another writes: the log then keeps two
  // pointers and /proc/last_kmsg stops at the lower one, hiding whole
  // modules (the shim's own traces were lost this way). Read the index every
  // call; boot services are single threaded, so read, write, then store holds.
  //
  Index = *SecLogField (8);
  Buf      = (UINT8 *)(UINTN)(SEC_LOG_BASE + SEC_LOG_HEADER);
  Capacity = SEC_LOG_SIZE - SEC_LOG_HEADER;

  if (Index >= Capacity) {
    Index = 0;
  }

  for (At = 0; At < NumberOfBytes; At++) {
    if (Index >= Capacity) {
      Index = 0;
    }

    Buf[Index++] = Buffer[At];
  }

  *SecLogField (8) = (UINT32)Index;
  return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  return 0;
}

BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  return FALSE;
}

RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
