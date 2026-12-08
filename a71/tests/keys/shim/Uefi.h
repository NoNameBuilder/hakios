/* Minimal UEFI surface for compiling A71KeysCore.c on the host. */
#ifndef A71_KEYS_HOST_UEFI_H_
#define A71_KEYS_HOST_UEFI_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef uint16_t  CHAR16;
typedef uint8_t   BOOLEAN;
typedef uint64_t  UINTN;
typedef int64_t   INTN;
typedef UINTN     EFI_STATUS;
typedef void      VOID;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define IN
#define OUT
#define CONST  const
#define STATIC static

#define TRUE   1
#define FALSE  0

#define EFIAPI

#define EFI_SUCCESS           0
#define EFI_INVALID_PARAMETER ((EFI_STATUS)2 | ((EFI_STATUS)1 << 63))
#define EFI_NOT_READY         ((EFI_STATUS)6 | ((EFI_STATUS)1 << 63))

#define EFI_ERROR(Status)  (((INTN)(Status)) < 0)

#define CHAR_CARRIAGE_RETURN  0x000D
#define SCAN_UP               0x0001
#define SCAN_DOWN             0x0002

void
ZeroMem (
  void  *Buffer,
  UINTN  Length
  );

void
CopyMem (
  void        *Destination,
  const void  *Source,
  UINTN        Length
  );

#endif
