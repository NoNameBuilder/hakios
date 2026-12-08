/* Host implementations of the two memory helpers A71KeysCore.c uses. */
#include <Uefi.h>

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
