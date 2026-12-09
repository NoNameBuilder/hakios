/* Minimal UEFI surface for compiling the A71 key driver's glue on the host.
 *
 * This is a unit-test double, not a UEFI implementation: it declares exactly
 * the types and services A71KeysDxe.c touches, so the glue (event creation,
 * protocol install, retry on a late PMIC) runs under the test in glue_test.c.
 */
#ifndef A71_KEYS_GLUE_UEFI_H_
#define A71_KEYS_GLUE_UEFI_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef char      CHAR8;
typedef uint16_t  CHAR16;
typedef uint8_t   BOOLEAN;
typedef uint64_t  UINTN;
typedef int64_t   INTN;
typedef UINTN     EFI_STATUS;
typedef UINTN     EFI_TPL;
typedef uint64_t  EFI_PHYSICAL_ADDRESS;
typedef void      VOID;

typedef struct {
  UINT32  Data1;
  UINT16  Data2;
  UINT16  Data3;
  UINT8   Data4[8];
} EFI_GUID;

#define IN
#define OUT
#define CONST  const
#define STATIC static
#define EFIAPI
#define TRUE   1
#define FALSE  0

#ifndef NULL
#define NULL ((void *)0)
#endif

#define EFI_SUCCESS            0
#define EFI_INVALID_PARAMETER  ((EFI_STATUS)2 | ((EFI_STATUS)1 << 63))
#define EFI_NOT_READY          ((EFI_STATUS)6 | ((EFI_STATUS)1 << 63))
#define EFI_NOT_FOUND          ((EFI_STATUS)14 | ((EFI_STATUS)1 << 63))
#define EFI_OUT_OF_RESOURCES   ((EFI_STATUS)9 | ((EFI_STATUS)1 << 63))

#define EFI_ERROR(Status)  (((INTN)(Status)) < 0)

typedef VOID *EFI_HANDLE;
typedef VOID *EFI_EVENT;

typedef VOID (EFIAPI *EFI_EVENT_NOTIFY) (
  EFI_EVENT  Event,
  VOID       *Context
  );

#define EVT_TIMER          0x80000000U
#define EVT_NOTIFY_WAIT    0x00000100U
#define EVT_NOTIFY_SIGNAL  0x00000200U

#define TPL_APPLICATION  4
#define TPL_CALLBACK     8
#define TPL_NOTIFY       16
#define TPL_HIGH_LEVEL   31

typedef enum {
  TimerCancel,
  TimerPeriodic,
  TimerRelative
} EFI_TIMER_DELAY;

typedef struct {
  UINT8  Type;
  UINT8  SubType;
  UINT8  Length[2];
} EFI_DEVICE_PATH_PROTOCOL;

typedef struct {
  EFI_DEVICE_PATH_PROTOCOL  Header;
  EFI_GUID                  Guid;
} VENDOR_DEVICE_PATH;

typedef struct {
  UINT16  ScanCode;
  CHAR16  UnicodeChar;
} EFI_INPUT_KEY;

typedef struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
typedef struct _EFI_SYSTEM_TABLE            EFI_SYSTEM_TABLE;

typedef EFI_STATUS (EFIAPI *EFI_INPUT_RESET) (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  );

typedef EFI_STATUS (EFIAPI *EFI_INPUT_READ_KEY) (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  );

struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
  EFI_INPUT_RESET      Reset;
  EFI_INPUT_READ_KEY   ReadKeyStroke;
  EFI_EVENT            WaitForKey;
};

typedef struct {
  EFI_STATUS (EFIAPI *CreateEvent) (
    UINT32             Type,
    EFI_TPL            NotifyTpl,
    EFI_EVENT_NOTIFY   NotifyFunction,
    VOID               *NotifyContext,
    EFI_EVENT          *Event
    );
  EFI_STATUS (EFIAPI *SetTimer) (
    EFI_EVENT        Event,
    EFI_TIMER_DELAY  Type,
    UINT64           TriggerTime
    );
  EFI_STATUS (EFIAPI *SignalEvent) (EFI_EVENT Event);
  EFI_STATUS (EFIAPI *CloseEvent) (EFI_EVENT Event);
  EFI_TPL    (EFIAPI *RaiseTPL) (EFI_TPL NewTpl);
  VOID       (EFIAPI *RestoreTPL) (EFI_TPL OldTpl);
  EFI_STATUS (EFIAPI *LocateProtocol) (
    EFI_GUID  *Protocol,
    VOID      *Registration,
    VOID      **Interface
    );
  EFI_STATUS (EFIAPI *RegisterProtocolNotify) (
    EFI_GUID  *Protocol,
    EFI_EVENT Event,
    VOID      **Registration
    );
  EFI_STATUS (EFIAPI *InstallMultipleProtocolInterfaces) (
    EFI_HANDLE  *Handle,
    ...
    );
  EFI_STATUS (EFIAPI *UninstallMultipleProtocolInterfaces) (
    EFI_HANDLE  *Handle,
    ...
    );
  EFI_STATUS (EFIAPI *ConnectController) (
    EFI_HANDLE                 ControllerHandle,
    EFI_HANDLE                *DriverImageHandle,
    EFI_DEVICE_PATH_PROTOCOL  *RemainingDevicePath,
    BOOLEAN                    Recursive
    );
} EFI_BOOT_SERVICES;

extern EFI_BOOT_SERVICES  *gBS;

extern EFI_GUID  gEfiSimpleTextInProtocolGuid;
extern EFI_GUID  gEfiDevicePathProtocolGuid;

VOID *
EFIAPI
AllocateZeroPool (
  IN UINTN  Size
  );

VOID
EFIAPI
FreePool (
  IN VOID  *Buffer
  );

VOID
ZeroMem (
  void  *Buffer,
  UINTN  Length
  );

VOID
CopyMem (
  void        *Destination,
  const void  *Source,
  UINTN        Length
  );

#define HARDWARE_DEVICE_PATH             1
#define HW_VENDOR_DP                     4
#define END_DEVICE_PATH_TYPE             0x7f
#define END_ENTIRE_DEVICE_PATH_SUBTYPE   0xff

#define CHAR_CARRIAGE_RETURN  0x000D
#define SCAN_UP               0x0001
#define SCAN_DOWN             0x0002

#endif
