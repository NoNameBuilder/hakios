/* Host unit test for the A71 key driver's UEFI glue.
 *
 * The decoder already has its own test (keys_test.c).  This one includes
 * A71KeysDxe.c itself and replaces gBS with a recorder, so it checks the parts
 * that only appear on the phone: the timer must be created as a timer event,
 * the poll period, the protocol pair that is installed, the wait-for-PON retry,
 * and that every failure closes its events and frees its context.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "A71KeysDxe.c"

#include "glueshim/fakebs.h"

typedef struct {
  UINT32             Type;
  EFI_TPL            NotifyTpl;
  EFI_EVENT_NOTIFY   Notify;
  VOID               *Context;
  UINT64             Period;
  EFI_TIMER_DELAY    Delay;
  int                Closed;
  int                Signaled;
} FAKE_EVENT;

STATIC struct {
  EFI_STATUS  PonStatus;
  EFI_STATUS  GpioStatus;
  EFI_STATUS  CreateStatus;
  EFI_STATUS  TimerStatus;
  EFI_STATUS  InstallStatus;
  VOID        *Pon;
  VOID        *Gpio;

  INTN        Created;
  INTN        Closed;
  INTN        Signals;
  INTN        Installs;
  INTN        Uninstalls;
  INTN        RegisterCalls;
  INTN        Connects;
  EFI_HANDLE  ConnectHandle;
  BOOLEAN     ConnectRecursive;
  EFI_STATUS  ConnectStatus;

  EFI_EVENT   NotifyEvent;
  VOID        *NotifyGuid;

  EFI_GUID    *Guid[4];
  VOID        *Iface[4];
  INTN        Pairs;

  INTN        GpioConfigCalls;
  UINT32      GpioConfigArg[6];

  EFI_TPL     CurrentTpl;
  EFI_TPL     MaxHwTpl;   /* highest TPL at which a PMIC hardware read happened */
} F;

STATIC UINT8   gPower;
STATIC UINT8   gDown;
STATIC UINT8   gUp;
STATIC UINT32  gGpioStatusArgs[3];

STATIC
EFI_STATUS
EFIAPI
FakePonStatus (
  IN  UINT32  PmicDeviceIndex,
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  )
{
  if (F.CurrentTpl > F.MaxHwTpl) {
    F.MaxHwTpl = F.CurrentTpl;
  }

  if (PmicDeviceIndex != 0) {
    return EFI_INVALID_PARAMETER;
  }

  if (Key == 0) {
    *Pressed = gPower;
  } else if (Key == 1) {
    *Pressed = gDown;
  } else {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FakeGpioConfig (
  IN UINT32  Arg0,
  IN UINT32  Arg1,
  IN UINT32  Arg2,
  IN UINT32  Arg3,
  IN UINT32  Arg4,
  IN UINT32  Arg5
  )
{
  F.GpioConfigCalls++;
  F.GpioConfigArg[0] = Arg0;
  F.GpioConfigArg[1] = Arg1;
  F.GpioConfigArg[2] = Arg2;
  F.GpioConfigArg[3] = Arg3;
  F.GpioConfigArg[4] = Arg4;
  F.GpioConfigArg[5] = Arg5;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FakeGpioStatus (
  IN  UINT32  Arg0,
  IN  UINT32  Arg1,
  IN  UINT32  Arg2,
  OUT UINT8   *Pressed
  )
{
  if (F.CurrentTpl > F.MaxHwTpl) {
    F.MaxHwTpl = F.CurrentTpl;
  }

  gGpioStatusArgs[0] = Arg0;
  gGpioStatusArgs[1] = Arg1;
  gGpioStatusArgs[2] = Arg2;
  if ((Arg0 != 2) || (Arg1 != A71_GPIO_VOLUME_UP_ID - 1)) {
    return EFI_INVALID_PARAMETER;
  }

  *Pressed = gUp ? 0 : 1;   /* raw level: the key pulls the line low */
  return EFI_SUCCESS;
}

STATIC A71_PMIC_PON  mFakePon = { 0, { 0, 0 }, FakePonStatus };

STATIC A71_PMIC_GPIO  mFakeGpio = {
  0,
  FakeGpioConfig,
  { 0, 0, 0, 0, 0 },
  FakeGpioStatus
};

/* ---- the fake boot services ------------------------------------------------- */

STATIC EFI_STATUS
EFIAPI
FakeCreateEvent (
  UINT32             Type,
  EFI_TPL            NotifyTpl,
  EFI_EVENT_NOTIFY   NotifyFunction,
  VOID               *NotifyContext,
  EFI_EVENT          *Event
  )
{
  FAKE_EVENT  *E;

  if (EFI_ERROR (F.CreateStatus)) {
    return F.CreateStatus;
  }

  //
  // Mirror CoreCreateEventInternal: a WAIT or SIGNAL type event with no
  // notify function (or a notify TPL at/below application level) is invalid.
  // The real driver shipped exactly that for WaitForKey and every load on
  // hardware failed with Invalid Parameter while this fake accepted it.
  //
  if (((Type & (EVT_NOTIFY_WAIT | EVT_NOTIFY_SIGNAL)) != 0) &&
      ((NotifyFunction == NULL) || (NotifyTpl <= TPL_APPLICATION) || (NotifyTpl >= TPL_HIGH_LEVEL))) {
    return EFI_INVALID_PARAMETER;
  }

  E               = calloc (1, sizeof (*E));
  E->Type         = Type;
  E->NotifyTpl    = NotifyTpl;
  E->Notify       = NotifyFunction;
  E->Context      = NotifyContext;
  *Event          = E;
  F.Created++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeSetTimer (
  EFI_EVENT        Event,
  EFI_TIMER_DELAY  Type,
  UINT64           TriggerTime
  )
{
  FAKE_EVENT  *E = Event;

  if (EFI_ERROR (F.TimerStatus)) {
    return F.TimerStatus;
  }

  E->Delay  = Type;
  E->Period = TriggerTime;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeSignalEvent (
  EFI_EVENT  Event
  )
{
  FAKE_EVENT  *E = Event;

  E->Signaled = 1;
  F.Signals++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeCloseEvent (
  EFI_EVENT  Event
  )
{
  FAKE_EVENT  *E = Event;

  if (E != NULL) {
    E->Closed = 1;
    F.Closed++;
  }

  return EFI_SUCCESS;
}

STATIC EFI_TPL
EFIAPI
FakeRaiseTPL (
  EFI_TPL  NewTpl
  )
{
  EFI_TPL  OldTpl;

  OldTpl         = F.CurrentTpl;
  F.CurrentTpl   = NewTpl;
  return OldTpl;
}

STATIC VOID
EFIAPI
FakeRestoreTPL (
  EFI_TPL  OldTpl
  )
{
  F.CurrentTpl = OldTpl;
}

STATIC EFI_STATUS
EFIAPI
FakeLocateProtocol (
  EFI_GUID  *Protocol,
  VOID      *Registration,
  VOID      **Interface
  )
{
  (VOID)Registration;

  if (memcmp (Protocol, &mA71PmicPonProtocolGuid, sizeof (*Protocol)) == 0) {
    if (EFI_ERROR (F.PonStatus) || (F.Pon == NULL)) {
      return EFI_NOT_FOUND;
    }

    *Interface = F.Pon;
    return EFI_SUCCESS;
  }

  if (memcmp (Protocol, &mA71PmicGpioProtocolGuid, sizeof (*Protocol)) == 0) {
    if (EFI_ERROR (F.GpioStatus) || (F.Gpio == NULL)) {
      return EFI_NOT_FOUND;
    }

    *Interface = F.Gpio;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC EFI_STATUS
EFIAPI
FakeRegisterProtocolNotify (
  EFI_GUID  *Protocol,
  EFI_EVENT Event,
  VOID      **Registration
  )
{
  F.RegisterCalls++;
  F.NotifyEvent = Event;
  F.NotifyGuid  = Protocol;
  if (Registration != NULL) {
    *Registration = (VOID *)0x1;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeInstallMultipleProtocolInterfaces (
  EFI_HANDLE  *Handle,
  ...
  )
{
  va_list   Args;
  EFI_GUID  *Guid;
  VOID      *Iface;

  if (EFI_ERROR (F.InstallStatus)) {
    *Handle = (EFI_HANDLE)0x1234;  // partial install created the handle before failing
    return F.InstallStatus;
  }

  F.Pairs = 0;
  va_start (Args, Handle);
  while ((Guid = va_arg (Args, EFI_GUID *)) != NULL) {
    Iface = va_arg (Args, VOID *);
    if (F.Pairs < 4) {
      F.Guid[F.Pairs]  = Guid;
      F.Iface[F.Pairs] = Iface;
    }

    F.Pairs++;
  }

  va_end (Args);

  *Handle = (EFI_HANDLE)0x1234;
  F.Installs++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeUninstallMultipleProtocolInterfaces (
  EFI_HANDLE  *Handle,
  ...
  )
{
  (VOID)Handle;
  F.Uninstalls++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
FakeConnectController (
  EFI_HANDLE                 ControllerHandle,
  EFI_HANDLE                *DriverImageHandle,
  EFI_DEVICE_PATH_PROTOCOL  *RemainingDevicePath,
  BOOLEAN                    Recursive
  )
{
  (VOID)DriverImageHandle;
  (VOID)RemainingDevicePath;

  F.Connects++;
  F.ConnectHandle    = ControllerHandle;
  F.ConnectRecursive = Recursive;
  return F.ConnectStatus;
}

STATIC EFI_BOOT_SERVICES  mBS = {
  FakeCreateEvent,
  FakeSetTimer,
  FakeSignalEvent,
  FakeCloseEvent,
  FakeRaiseTPL,
  FakeRestoreTPL,
  FakeLocateProtocol,
  FakeRegisterProtocolNotify,
  FakeInstallMultipleProtocolInterfaces,
  FakeUninstallMultipleProtocolInterfaces,
  FakeConnectController
};

EFI_BOOT_SERVICES  *gBS = &mBS;

/* ---- helpers ---------------------------------------------------------------- */

static int  gFailures;

#define CHECK(Cond, ...)                                \
  do {                                                  \
    if (!(Cond)) {                                      \
      printf ("FAIL: ");                                \
      printf (__VA_ARGS__);                             \
      printf ("\n");                                    \
      gFailures++;                                      \
    }                                                   \
  } while (0)

static void
Reset (void)
{
  memset (&F, 0, sizeof (F));
  F.CurrentTpl = TPL_APPLICATION;
  F.PonStatus  = EFI_SUCCESS;
  F.GpioStatus = EFI_SUCCESS;
  gPower = gDown = gUp = 0;
  gGpioStatusArgs[0] = gGpioStatusArgs[1] = gGpioStatusArgs[2] = 0xFFFFFFFF;
  gAllocFail = 0;
}

static void
ClearDriver (void)
{
  if (mContext != NULL) {
    FreePool (mContext);
    mContext = NULL;
  }

  mPon  = NULL;
  mGpio = NULL;
}

static void
StartWithHardware (void)
{
  Reset ();
  F.Pon  = &mFakePon;
  F.Gpio = &mFakeGpio;
  CHECK (!EFI_ERROR (A71KeysEntry (NULL, NULL)), "driver entry failed");
  CHECK (mContext != NULL, "driver entry returned success without a context");
}

static FAKE_EVENT *
TimerEvent (void)
{
  return (FAKE_EVENT *)mContext->Timer;
}

static void
PollOnce (void)
{
  FAKE_EVENT  *E = TimerEvent ();

  E->Notify ((EFI_EVENT)E, E->Context);
}

static void
PollTwice (void)
{
  PollOnce ();
  PollOnce ();
}

static void
PollTimes (
  IN UINTN  Times
  )
{
  while (Times-- > 0) {
    PollOnce ();
  }
}

static EFI_STATUS
ReadKey (EFI_INPUT_KEY *Key)
{
  return mContext->TextIn.ReadKeyStroke (&mContext->TextIn, Key);
}

/* ---- tests ------------------------------------------------------------------ */

static void
TestInstall (void)
{
  StartWithHardware ();
  CHECK (F.Installs == 1, "installed %d times, expected 1", (int)F.Installs);
  CHECK (F.Pairs == 3, "installed %d protocol pairs, expected 3", (int)F.Pairs);
  CHECK (F.Guid[0] == &gEfiSimpleTextInProtocolGuid, "first protocol is not SimpleTextIn");
  CHECK (F.Iface[0] == &mContext->TextIn, "SimpleTextIn interface is not the driver's");
  CHECK (F.Guid[1] == &gEfiDevicePathProtocolGuid, "second protocol is not DevicePath");
  CHECK (F.Iface[1] == (VOID *)&mDevicePath, "DevicePath interface is not the vendor node");
  CHECK (F.Guid[2] == &mA71ConsoleInDeviceGuid, "third protocol is not the console-in mark");
  CHECK (F.Iface[2] == NULL, "the console-in mark carries an interface");
  CHECK (F.Connects == 1, "connected %d times, expected 1", (int)F.Connects);
  CHECK (F.ConnectHandle == mContext->Handle, "connect did not use the new handle");
  CHECK (F.ConnectRecursive, "connect was not recursive");

  CHECK (mContext->TextIn.Reset != NULL && mContext->TextIn.ReadKeyStroke != NULL,
         "text input methods are not filled in");
  CHECK (mContext->TextIn.WaitForKey != NULL, "WaitForKey was not created");
  {
    FAKE_EVENT  *W = mContext->TextIn.WaitForKey;

    CHECK ((W->Type & EVT_NOTIFY_WAIT) != 0, "WaitForKey event is not EVT_NOTIFY_WAIT");
    CHECK (W->Notify != NULL, "WaitForKey notify is NULL (core rejects the event)");
  }

  {
    FAKE_EVENT  *E = TimerEvent ();

    CHECK ((E->Type & EVT_TIMER) != 0, "timer event was created without EVT_TIMER");
    CHECK ((E->Type & EVT_NOTIFY_SIGNAL) != 0, "timer event does not notify");
    CHECK (E->Notify == PollKeys, "timer notify is not PollKeys");
    CHECK (E->Context == mContext, "timer context is not the driver context");
    CHECK (E->Delay == TimerPeriodic, "timer is not periodic");
    CHECK (E->Period == A71_KEYS_POLL_MS * 10000, "timer period is %llu",
           (unsigned long long)E->Period);
  }

  CHECK (F.GpioConfigCalls == 1, "VOL+ GPIO configured %d times, expected 1",
         (int)F.GpioConfigCalls);
  CHECK (F.GpioConfigArg[0] == 2 && F.GpioConfigArg[1] == A71_GPIO_VOLUME_UP_ID - 1,
         "VOL+ configured as (%u,%u), expected (2,%u)",
         F.GpioConfigArg[0], F.GpioConfigArg[1], A71_GPIO_VOLUME_UP_ID - 1);

  CHECK (mContext->TextIn.ReadKeyStroke (&mContext->TextIn, &(EFI_INPUT_KEY){ 0 }) == EFI_NOT_READY,
         "idle driver answered a key");

  gPower = 1;
  PollOnce ();
  CHECK (F.Signals == 0, "key signaled before the debounce");
  PollOnce ();
  CHECK (F.Signals == 1, "power press signaled %d times, expected 1", (int)F.Signals);

  {
    EFI_INPUT_KEY  Key;

    CHECK (ReadKey (&Key) == EFI_SUCCESS, "power press was not readable");
    CHECK (Key.ScanCode == 0 && Key.UnicodeChar == CHAR_CARRIAGE_RETURN,
           "power mapped to scan %u char U+%04X", Key.ScanCode, Key.UnicodeChar);
  }

  PollOnce ();
  CHECK (F.Signals == 1, "a held key signaled again");

  // A short released blip (contact bounce, seen on the phone) must not
  // re-arm the key: the press after it is still the same press.
  gPower = 0;
  PollTwice ();
  gPower = 1;
  PollTwice ();
  CHECK (F.Signals == 1, "release bounce signaled a second key, signals %d", (int)F.Signals);

  // A real release (held for A71_KEYS_RELEASE_POLLS polls) re-arms it.
  gPower = 0;
  PollTimes (A71_KEYS_RELEASE_POLLS);
  gPower = 1;
  PollTwice ();
  CHECK (F.Signals == 2, "a second press signaled %d times, expected 2", (int)F.Signals);

  ClearDriver ();
}

static void
TestVolume (void)
{
  EFI_INPUT_KEY  Key;

  StartWithHardware ();

  gDown = 1;
  PollTwice ();
  CHECK (ReadKey (&Key) == EFI_SUCCESS, "volume down was not readable");
  CHECK (Key.ScanCode == SCAN_DOWN && Key.UnicodeChar == 0,
         "volume down mapped to scan %u char U+%04X", Key.ScanCode, Key.UnicodeChar);

  gDown = 0;
  PollTwice ();

  // A released VOL+ reads level 1, which must not look like a held key.
  gUp = 0;
  PollTwice ();
  CHECK (ReadKey (&Key) == EFI_NOT_READY, "released VOL+ produced a key");
  CHECK (F.Signals == 1, "released VOL+ signaled %d times, expected 1", (int)F.Signals);

  gUp = 1;
  PollTwice ();
  CHECK (ReadKey (&Key) == EFI_SUCCESS, "volume up was not readable");
  CHECK (Key.ScanCode == SCAN_UP && Key.UnicodeChar == 0,
         "volume up mapped to scan %u char U+%04X", Key.ScanCode, Key.UnicodeChar);
  CHECK (gGpioStatusArgs[0] == 2 && gGpioStatusArgs[1] == A71_GPIO_VOLUME_UP_ID - 1,
         "VOL+ read as (%u,%u)", gGpioStatusArgs[0], gGpioStatusArgs[1]);

  ClearDriver ();
}

static void
TestWithoutGpio (void)
{
  EFI_INPUT_KEY  Key;

  Reset ();
  F.Pon       = &mFakePon;
  F.Gpio      = NULL;
  F.GpioStatus = EFI_NOT_FOUND;
  CHECK (!EFI_ERROR (A71KeysEntry (NULL, NULL)),
         "a missing PMIC GPIO rejected the whole driver");
  CHECK (mContext != NULL, "driver did not start without the GPIO protocol");
  CHECK (F.GpioConfigCalls == 0, "configured a GPIO that is not there");

  gUp = 1;
  PollTwice ();
  CHECK (ReadKey (&Key) == EFI_NOT_READY, "VOL+ produced a key without a GPIO");
  CHECK (F.Signals == 0, "a missing GPIO signaled a key");

  ClearDriver ();
}

static void
TestLatePon (void)
{
  FAKE_EVENT  *E;

  Reset ();
  F.Pon       = NULL;
  F.PonStatus = EFI_NOT_FOUND;

  CHECK (!EFI_ERROR (A71KeysEntry (NULL, NULL)),
         "driver refused to wait for a late PON protocol");
  CHECK (F.RegisterCalls == 1, "registered %d protocol notifies, expected 1",
         (int)F.RegisterCalls);
  CHECK (F.Installs == 0, "installed input before the PON protocol appeared");
  CHECK (F.NotifyEvent != NULL, "no notify event was kept");

  F.Pon       = &mFakePon;
  F.PonStatus = EFI_SUCCESS;
  E           = (FAKE_EVENT *)F.NotifyEvent;
  E->Notify ((EFI_EVENT)E, E->Context);

  CHECK (F.Installs == 1, "late PON did not install the input protocol");
  CHECK (E->Closed, "the PON notify event was not closed");
  CHECK (mContext != NULL, "late PON left no context");
  CHECK (F.Connects == 1, "late PON did not connect the new console handle");

  ClearDriver ();
}

static void
TestTimerFailure (void)
{
  Reset ();
  F.Pon         = &mFakePon;
  F.Gpio        = &mFakeGpio;
  F.TimerStatus = EFI_INVALID_PARAMETER;

  CHECK (A71KeysEntry (NULL, NULL) == EFI_INVALID_PARAMETER,
         "a timer failure was hidden behind the PON wait");
  CHECK (F.Installs == 0, "installed input after the timer failed");
  CHECK (F.Created == F.Closed, "%d events created, %d closed",
         (int)F.Created, (int)F.Closed);
  CHECK (gAllocLive == 0, "%d allocations leaked after the timer failed",
         (int)gAllocLive);
  CHECK (F.Connects == 0, "connected with no input protocols installed");

  ClearDriver ();
}

static void
TestReset (void)
{
  EFI_INPUT_KEY  Key;

  StartWithHardware ();

  gPower = 1;
  PollTwice ();   /* a press is now queued, unpopped */

  F.MaxHwTpl = 0;
  CHECK (!EFI_ERROR (mContext->TextIn.Reset (&mContext->TextIn, FALSE)),
         "reset failed");
  CHECK (F.MaxHwTpl < TPL_NOTIFY,
         "reset read the PMIC at TPL %u (not guaranteed at TPL_NOTIFY)", (unsigned)F.MaxHwTpl);
  CHECK (F.CurrentTpl == TPL_APPLICATION, "TPL left at %u after reset", (unsigned)F.CurrentTpl);
  CHECK (ReadKey (&Key) == EFI_NOT_READY, "reset left the queued key readable");

  PollTimes (10);
  CHECK (ReadKey (&Key) == EFI_NOT_READY, "held power re-answered after reset");

  gPower = 0;
  PollTimes (4);
  gPower = 1;
  PollTwice ();
  CHECK (ReadKey (&Key) == EFI_SUCCESS, "press after reset did not register");

  ClearDriver ();
}

static void
TestInstallFailure (void)
{
  Reset ();
  F.Pon           = &mFakePon;
  F.Gpio          = &mFakeGpio;
  F.InstallStatus = EFI_OUT_OF_RESOURCES;

  CHECK (A71KeysEntry (NULL, NULL) == EFI_OUT_OF_RESOURCES,
         "an install failure was not reported");
  CHECK (mContext == NULL, "a failed install left a context behind");
  CHECK (F.Created == F.Closed, "%d events created, %d closed",
         (int)F.Created, (int)F.Closed);
  CHECK (gAllocLive == 0, "%d allocations leaked after a failed install",
         (int)gAllocLive);
  CHECK (F.Connects == 0, "connected a handle whose install failed");
  CHECK (F.Uninstalls == 1, "partial install not uninstalled before freeing the context (%d)",
         (int)F.Uninstalls);

  ClearDriver ();
}

static void
TestAllocationFailure (void)
{
  Reset ();
  F.Pon      = &mFakePon;
  F.Gpio     = &mFakeGpio;
  gAllocFail = 1;

  CHECK (A71KeysEntry (NULL, NULL) == EFI_OUT_OF_RESOURCES,
         "an allocation failure was not reported");
  CHECK (F.Installs == 0, "installed input without a context");
  CHECK (gAllocLive == 0, "%d allocations leaked", (int)gAllocLive);

  ClearDriver ();
}

static void
TestNullProtocolMethod (void)
{
  A71_PMIC_PON  Pon = { 0, { 0, 0 }, NULL };

  Reset ();
  F.Pon = &Pon;

  CHECK (!EFI_ERROR (A71KeysEntry (NULL, NULL)),
         "driver did not wait for a PON protocol with no status method");
  CHECK (F.RegisterCalls == 1, "did not register for the protocol to appear");
  CHECK (F.Installs == 0, "used a PON protocol with no status method");

  ClearDriver ();
}

int
main (void)
{
  TestInstall ();
  TestVolume ();
  TestWithoutGpio ();
  TestLatePon ();
  TestTimerFailure ();
  TestReset ();
  TestInstallFailure ();
  TestAllocationFailure ();
  TestNullProtocolMethod ();

  if (gFailures != 0) {
    printf ("glue: %d failure(s)\n", gFailures);
    return 1;
  }

  printf ("glue: all checks passed\n");
  return 0;
}
