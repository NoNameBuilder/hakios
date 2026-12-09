/** @file
  A71 power and volume keys as EFI_SIMPLE_TEXT_INPUT_PROTOCOL.

  Stock firmware ships ButtonsDxe, which polls the PMIC PON and PMIC GPIO but
  installs no input protocol.  Its only text input is the serial console, so
  the UniXNU menu could not be driven with the phone's own buttons.  This
  driver reuses the same protocol calls (GUIDs and method offsets taken from
  the stock ButtonsDxe binary) and publishes the keys the menu understands:

    power        -> Enter
    volume down  -> Down
    volume up    -> Up

  The PON and GPIO protocols are Qualcomm's non-EFI calling convention: no
  This pointer, the PMIC device index (0) is the first argument.  The layouts
  below intentionally describe only the method offsets the stock driver uses.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>

#include "A71KeysCore.h"

//
// Installed by stock PmicDxe.efi.  ButtonsDxe locates the same GUID (its
// .data has it at 0x80b0, right after PlatformInfo and PMIC GPIO).
//
STATIC CONST EFI_GUID  mA71PmicPonProtocolGuid = {
  0x9ba45b66, 0xefa4, 0x441c, { 0xa3, 0xe4, 0xed, 0x22, 0x24, 0x78, 0x6b, 0xe2 }
};

//
// Installed by stock PmicDxe.efi; the GUID ButtonsDxe uses for PmicGpio.
//
STATIC CONST EFI_GUID  mA71PmicGpioProtocolGuid = {
  0x60759b13, 0xa8bf, 0x46fe, { 0xb7, 0xe6, 0x79, 0x7b, 0xfb, 0x33, 0x5d, 0xf3 }
};

//
// EFI_CONSOLE_IN_DEVICE_GUID.  A handle that carries it is a console input
// device.  ConSplitterDxe only binds handles that do (ConSplitterSupported),
// and ConPlatformDxe only installs it when the device path is already in the
// ConIn variable (ConPlatformTextInDriverBindingStart).  This driver appears
// after BDS has read those variables, so nobody would ever add the mark: the
// menu would keep reading the serial console and the phone's own keys would
// never reach it.  The driver installs the mark itself.
//
STATIC CONST EFI_GUID  mA71ConsoleInDeviceGuid = {
  0xd3b36f2b, 0xd551, 0x11d4, { 0x9a, 0x46, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d }
};

//
// PON protocol, as the stock driver calls it: GetPonRtStatus is method 3,
// at byte offset 24, called as
//   GetPonRtStatus (PmicDeviceIndex, Key, UINT8 *Pressed)
// where ButtonsDxe passes index 0, key 0 for KPDPWR and key 1 for RESIN.
//
typedef EFI_STATUS (EFIAPI *A71_PON_RT_STATUS) (
  IN  UINT32  PmicDeviceIndex,
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  );

typedef struct {
  UINT64                Revision;
  EFI_PHYSICAL_ADDRESS  Unused[2]; // offsets 8 and 16; not used by us
  A71_PON_RT_STATUS     GetPonRtStatus;
} A71_PMIC_PON;

//
// PMIC GPIO protocol.  ButtonsDxe calls method at byte offset 8 to set a GPIO
// to digital input (2, key - 1, 0, 0, 0, 0) and the method at byte offset 56
// to read it (2, key - 1, 0, &level).  Its VOL+ key id is 2.
//
typedef EFI_STATUS (EFIAPI *A71_GPIO_CONFIG_INPUT) (
  IN UINT32  Arg0,
  IN UINT32  Arg1,
  IN UINT32  Arg2,
  IN UINT32  Arg3,
  IN UINT32  Arg4,
  IN UINT32  Arg5
  );

typedef EFI_STATUS (EFIAPI *A71_GPIO_GET_STATUS) (
  IN  UINT32  Arg0,
  IN  UINT32  Arg1,
  IN  UINT32  Arg2,
  OUT UINT8   *Pressed
  );

typedef struct {
  UINT64                   Revision;
  A71_GPIO_CONFIG_INPUT    ConfigDigitalInput; // offset 8
  EFI_PHYSICAL_ADDRESS     Unused[5];          // offsets 16..48
  A71_GPIO_GET_STATUS      GetStatus;          // offset 56
} A71_PMIC_GPIO;

#define A71_GPIO_VOLUME_UP_ID  2
// Stock ButtonsDxe polls its keys from a 50 ms periodic timer
// (SetTimer(..., 500000) in 100 ns units); keep the same period so the
// debounce counts in A71KeysCore mean the same wall-clock times here.
#define A71_KEYS_POLL_MS       50

typedef struct {
  //
  // TextIn is first so the protocol pointer the boot manager passes back is
  // also the context pointer; KeyReset and KeyRead cast This to this struct.
  //
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL TextIn;
  A71_KEYS                       Keys;
  EFI_DEVICE_PATH_PROTOCOL       *DevicePath;
  EFI_HANDLE                     Handle;
  EFI_EVENT                      Timer;
  UINTN                          SeenPushed;
} A71_KEYS_CONTEXT;

STATIC A71_KEYS_CONTEXT  *mContext;
STATIC A71_PMIC_PON      *mPon;
STATIC A71_PMIC_GPIO     *mGpio;

//
// Hardware trace counters: the first few reads of each key and every change
// of the pressed state go to the debug log (sec_log on the phone).  Without
// this the driver can only fail silently, which is how the keys stayed dead
// through several builds with no evidence of where the chain broke.
//
STATIC UINTN    mReadCalls[3];
STATIC UINT8    mReadLast[3];
STATIC BOOLEAN  mReadLastValid[3];
STATIC UINTN    mPollCount;
STATIC UINTN    mReadKeyCount;

STATIC
VOID
TraceRead (
  IN UINTN        Index,
  IN CONST CHAR8  *Name,
  IN EFI_STATUS   Status,
  IN UINTN        Value,
  IN UINTN        Pressed
  )
{
  (VOID)Name;
  (VOID)Status;
  (VOID)Value;
  mReadCalls[Index]++;
  if ((mReadCalls[Index] <= 4) || !mReadLastValid[Index] || (mReadLast[Index] != Pressed)) {
    DEBUG (
      (DEBUG_INFO,
       "A71KEYS: %a #%u status=%r value=%u pressed=%u\n",
       Name,
       mReadCalls[Index],
       Status,
       Value,
       Pressed));
  }

  mReadLast[Index]    = (UINT8)Pressed;
  mReadLastValid[Index] = TRUE;
}

STATIC
EFI_STATUS
EFIAPI
PowerRead (
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  )
{
  EFI_STATUS  Status;

  if ((mPon == NULL) || (mPon->GetPonRtStatus == NULL)) {
    TraceRead (0, "power", EFI_NOT_READY, 0, 0);
    return EFI_NOT_READY;
  }

  (VOID)Key;
  *Pressed = 0xFF;
  Status   = mPon->GetPonRtStatus (0, 0, Pressed);
  TraceRead (0, "power", Status, *Pressed, (*Pressed != 0xFF) ? (*Pressed != 0) : 0);
  if (!EFI_ERROR (Status) && (*Pressed == 0xFF)) {
    return EFI_NOT_READY;  // success without a value: never read as pressed
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
VolumeDownRead (
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  )
{
  EFI_STATUS  Status;

  if ((mPon == NULL) || (mPon->GetPonRtStatus == NULL)) {
    TraceRead (1, "voldn", EFI_NOT_READY, 0, 0);
    return EFI_NOT_READY;
  }

  (VOID)Key;
  *Pressed = 0xFF;
  Status   = mPon->GetPonRtStatus (0, 1, Pressed);
  TraceRead (1, "voldn", Status, *Pressed, (*Pressed != 0xFF) ? (*Pressed != 0) : 0);
  if (!EFI_ERROR (Status) && (*Pressed == 0xFF)) {
    return EFI_NOT_READY;  // success without a value: never read as pressed
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
VolumeUpRead (
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  )
{
  EFI_STATUS  Status;
  UINT8       Level;

  if ((mGpio == NULL) || (mGpio->GetStatus == NULL)) {
    TraceRead (2, "volup", EFI_NOT_READY, 0, 0);
    return EFI_NOT_READY;
  }

  //
  // The stock driver's key ids are one-based for the PMIC GPIO calls; its
  // VOL+ id 2 becomes GPIO argument 1.  GetStatus returns the pin's level, not
  // a pressed flag: the key pulls the line low, so 1 means released.  Stock
  // ButtonsDxe applies the same "level != 1" inversion before it reports.
  //
  (VOID)Key;
  Level  = 0xFF;
  Status = mGpio->GetStatus (2, A71_GPIO_VOLUME_UP_ID - 1, 0, &Level);
  TraceRead (2, "volup", Status, Level, (Status == EFI_SUCCESS) ? ((Level != 1) ? 1 : 0) : 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (Level == 0xFF) {
    return EFI_NOT_READY;  // untouched sentinel: never read as pressed
  }

  *Pressed = (Level != 1) ? 1 : 0;
  return EFI_SUCCESS;
}

//
// WaitForKey must carry a notify function: the DXE core rejects
// EVT_NOTIFY_WAIT with a NULL notify (CoreCreateEventInternal), and this
// driver shipped exactly that call, so the entry point returned
// EFI_INVALID_PARAMETER ("start failed: Invalid Parameter" in sec_log) and
// no input protocol was ever installed.  The function itself does nothing:
// PollKeys sets the signal state with SignalEvent, and consumers clear it
// with CheckEvent or WaitForEvent.
//
STATIC
VOID
EFIAPI
WaitForKeyNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)Event;
  (VOID)Context;
}

STATIC
VOID
EFIAPI
PollKeys (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  A71_KEYS_CONTEXT  *Ctx;

  Ctx = Context;
  (VOID)Event;
  //
  // Run at the timer's TPL_CALLBACK, not TPL_NOTIFY: the poll talks to the
  // PMIC, and the PON/GPIO protocols are not guaranteed to be usable with
  // interrupts at notify level.  KeyRead and KeyReset raise to TPL_NOTIFY, so
  // they still cannot race with this poll.
  //
  A71KeysPoll (&Ctx->Keys);
  mPollCount++;
  if (mPollCount <= 3) {
    DEBUG ((DEBUG_INFO, "A71KEYS: poll #%u pushed=%u\n", mPollCount, Ctx->Keys.Pushed));
  }

  //
  // Signal once per new key, not once per poll while a key waits in the queue:
  // a consumer that resets its wait event must be able to block again.
  //
  if (Ctx->Keys.Pushed != Ctx->SeenPushed) {
    Ctx->SeenPushed = Ctx->Keys.Pushed;
    DEBUG ((DEBUG_INFO, "A71KEYS: key pushed #%u, signalling WaitForKey\n", Ctx->Keys.Pushed));
    gBS->SignalEvent (Ctx->TextIn.WaitForKey);
  }
}

STATIC
EFI_STATUS
EFIAPI
KeyReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  A71_KEYS_CONTEXT  *Ctx;
  BOOLEAN           States[A71_KEY_COUNT];
  EFI_TPL           OldTpl;

  (VOID)ExtendedVerification;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Ctx = (A71_KEYS_CONTEXT *)This;
  //
  // Snapshot the hardware BEFORE raising: the PMIC protocols are not
  // guaranteed usable at TPL_NOTIFY (see PollKeys), but clearing the queue
  // and adopting the snapshot must be atomic against that poll timer, which
  // needs the raise.  A press that lands in between is a genuinely new
  // press after the snapshot; anything queued by then is discarded anyway.
  //
  A71KeysSnapshot (&Ctx->Keys, States);
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  A71KeysFlushAdopt (&Ctx->Keys, States);
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
KeyRead (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  A71_KEYS_CONTEXT  *Ctx;
  A71_KEY           Decoded;
  EFI_TPL           OldTpl;

  if ((This == NULL) || (Key == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Ctx    = (A71_KEYS_CONTEXT *)This;
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (!A71KeysPop (&Ctx->Keys, &Decoded)) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }

  gBS->RestoreTPL (OldTpl);

  Key->ScanCode    = Decoded.ScanCode;
  Key->UnicodeChar = Decoded.UnicodeChar;
  mReadKeyCount++;
  DEBUG (
    (DEBUG_INFO,
     "A71KEYS: KeyRead #%u scan=%u unicode=%u\n",
     mReadKeyCount,
     Key->ScanCode,
     Key->UnicodeChar));
  return EFI_SUCCESS;
}

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} A71_KEYS_DEVICE_PATH;
#pragma pack()

STATIC A71_KEYS_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x37f3e0a1, 0x6a4c, 0x4b21, { 0x9d, 0x62, 0x40, 0x8a, 0x7c, 0x11, 0x9e, 0x5a } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
EFI_STATUS
StartInput (
  VOID
  )
{
  EFI_STATUS        Status;
  A71_KEYS_CONTEXT  *Ctx;

  if (mContext != NULL) {
    return EFI_SUCCESS;
  }

  Status = gBS->LocateProtocol ((EFI_GUID *)&mA71PmicPonProtocolGuid, NULL, (VOID **)&mPon);
  DEBUG ((DEBUG_INFO, "A71KEYS: StartInput PON locate=%r ptr=%p\n", Status, mPon));
  if (EFI_ERROR (Status) || (mPon == NULL) || (mPon->GetPonRtStatus == NULL)) {
    mPon = NULL;
    return EFI_NOT_READY;
  }

  //
  // Volume up is a PMIC GPIO; power and volume down only need PON.  A missing
  // GPIO protocol costs one key, not the driver.
  //
  Status = gBS->LocateProtocol ((EFI_GUID *)&mA71PmicGpioProtocolGuid, NULL, (VOID **)&mGpio);
  DEBUG ((DEBUG_INFO, "A71KEYS: StartInput GPIO locate=%r ptr=%p\n", Status, mGpio));
  if (EFI_ERROR (Status)) {
    mGpio = NULL;
  }

  if ((mGpio != NULL) && (mGpio->ConfigDigitalInput != NULL)) {
    //
    // The stock ButtonsDxe already configured VOL+ as a digital input; repeat
    // it so this driver does not depend on that driver's successful load.
    //
    Status = mGpio->ConfigDigitalInput (2, A71_GPIO_VOLUME_UP_ID - 1, 0, 0, 0, 0);
    DEBUG ((DEBUG_INFO, "A71KEYS: GPIO config input=%r\n", Status));
  }

  Ctx = AllocateZeroPool (sizeof (*Ctx));
  if (Ctx == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Ctx->TextIn.Reset         = KeyReset;
  Ctx->TextIn.ReadKeyStroke = KeyRead;
  Ctx->DevicePath           = (EFI_DEVICE_PATH_PROTOCOL *)&mDevicePath;
  {
    A71_KEYS_HARDWARE  Hardware;

    Hardware.Power      = PowerRead;
    Hardware.VolumeDown = VolumeDownRead;
    Hardware.VolumeUp   = VolumeUpRead;
    A71KeysInit (&Ctx->Keys, &Hardware);
  }

  Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_CALLBACK, WaitForKeyNotify, NULL, &Ctx->TextIn.WaitForKey);
  DEBUG ((DEBUG_INFO, "A71KEYS: CreateEvent WaitForKey=%r event=%p\n", Status, Ctx->TextIn.WaitForKey));
  if (EFI_ERROR (Status)) {
    goto Fail;
  }

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, PollKeys, Ctx, &Ctx->Timer);
  DEBUG ((DEBUG_INFO, "A71KEYS: CreateEvent Timer=%r event=%p\n", Status, Ctx->Timer));
  if (EFI_ERROR (Status)) {
    goto Fail;
  }

  Status = gBS->SetTimer (Ctx->Timer, TimerPeriodic, A71_KEYS_POLL_MS * 10000);
  DEBUG ((DEBUG_INFO, "A71KEYS: SetTimer periodic=%r\n", Status));
  if (EFI_ERROR (Status)) {
    goto Fail;
  }

  mContext = Ctx;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Ctx->Handle,
                  &gEfiSimpleTextInProtocolGuid,
                  &Ctx->TextIn,
                  &gEfiDevicePathProtocolGuid,
                  Ctx->DevicePath,
                  //
                  // Mark the handle as a console input device.  Installing the
                  // mark also lets ConPlatformDxe skip the ConIn-variable
                  // check that would otherwise drop this device.
                  //
                  &mA71ConsoleInDeviceGuid,
                  NULL,
                  NULL
                  );
  DEBUG ((DEBUG_INFO, "A71KEYS: InstallMultiple=%r handle=%p\n", Status, Ctx->Handle));
  if (EFI_ERROR (Status)) {
    mContext = NULL;
    //
    // InstallMultiple may have installed some interfaces (and created the
    // handle) before failing; uninstall them before Fail frees the pool the
    // installed interfaces point into.
    //
    if (Ctx->Handle != NULL) {
      gBS->UninstallMultipleProtocolInterfaces (
             &Ctx->Handle,
             &gEfiSimpleTextInProtocolGuid,
             &Ctx->TextIn,
             &gEfiDevicePathProtocolGuid,
             Ctx->DevicePath,
             &mA71ConsoleInDeviceGuid,
             NULL,
             NULL
             );
    }

    goto Fail;
  }

  //
  // BDS connects controllers before this driver installs its protocols when
  // it had to wait for PON, so ask for the console drivers to bind now.
  // ConSplitterDxe is what turns the mark above into gST->ConIn.
  //
  Status = gBS->ConnectController (Ctx->Handle, NULL, NULL, TRUE);
  DEBUG ((DEBUG_INFO, "A71KEYS: ConnectController=%r\n", Status));

  return EFI_SUCCESS;

Fail:
  if (Ctx->Timer != NULL) {
    gBS->CloseEvent (Ctx->Timer);
  }

  if (Ctx->TextIn.WaitForKey != NULL) {
    gBS->CloseEvent (Ctx->TextIn.WaitForKey);
  }

  FreePool (Ctx);
  return Status;
}

STATIC
VOID
EFIAPI
PonArrived (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  (VOID)Context;
  DEBUG ((DEBUG_INFO, "A71KEYS: PON arrived, starting input\n"));
  Status = StartInput ();
  DEBUG ((DEBUG_INFO, "A71KEYS: PonArrived StartInput=%r\n", Status));
  (VOID)Status;
  gBS->CloseEvent (Event);
}

EFI_STATUS
EFIAPI
A71KeysEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;
  VOID        *Registration;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  Status = StartInput ();
  DEBUG ((DEBUG_INFO, "A71KEYS: entry StartInput=%r\n", Status));
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }

  //
  // Only a missing PON protocol is worth waiting for; it is installed by
  // PmicDxe, which this driver may be dispatched before.  Any other failure
  // (no memory, timer) is a real load failure and must be reported, not turned
  // into a forever wait for a protocol that is already there.
  //
  if (Status != EFI_NOT_READY) {
    return Status;
  }

  //
  // The PON protocol is installed by PmicDxe, which this driver may be
  // dispatched before.  Wait for it instead of failing the load.
  //
  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, PonArrived, NULL, &Event);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->RegisterProtocolNotify (
                  (EFI_GUID *)&mA71PmicPonProtocolGuid,
                  Event,
                  &Registration
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (Event);
  }

  return EFI_SUCCESS;
}
