/* Host harness for the A71 button decoder.
 *
 * Feeds the same A71KeysPoll/A71KeysPop calls the DXE driver makes, with fake
 * PMIC reads, and checks the menu-visible keys: power = Enter, volume down =
 * Down, volume up = Up, one key per press, no repeats while held, no key on a
 * failed PMIC read.
 */
#include <stdio.h>
#include <stdlib.h>

#include "A71KeysCore.h"

static UINT8  gPower;
static UINT8  gDown;
static UINT8  gUp;
static UINT32 gPowerCalls;
static UINT32 gDownCalls;
static UINT32 gUpCalls;

static EFI_STATUS
EFIAPI
ReadPower (
  UINT32  Key,
  UINT8   *Pressed
  )
{
  (void)Key;
  gPowerCalls++;
  *Pressed = gPower;
  return EFI_SUCCESS;
}

static EFI_STATUS
EFIAPI
ReadDown (
  UINT32  Key,
  UINT8   *Pressed
  )
{
  (void)Key;
  gDownCalls++;
  *Pressed = gDown;
  return EFI_SUCCESS;
}

static EFI_STATUS
EFIAPI
ReadUp (
  UINT32  Key,
  UINT8   *Pressed
  )
{
  (void)Key;
  gUpCalls++;
  *Pressed = gUp;
  return EFI_SUCCESS;
}

static EFI_STATUS
EFIAPI
ReadFails (
  UINT32  Key,
  UINT8   *Pressed
  )
{
  (void)Key;
  (void)Pressed;
  return EFI_NOT_READY;
}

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
ResetInputs (void)
{
  gPower = 0;
  gDown  = 0;
  gUp    = 0;
}

static void
PollTwice (
  A71_KEYS  *Keys
  )
{
  A71KeysPoll (Keys);
  A71KeysPoll (Keys);
}

// Poll long enough for a release to be believed (see A71KeysCore.h).
static void
PollRelease (
  A71_KEYS  *Keys
  )
{
  for (UINTN i = 0; i < A71_KEYS_RELEASE_POLLS; i++) {
    A71KeysPoll (Keys);
  }
}

static void
InitKeys (
  A71_KEYS  *Keys
  )
{
  A71_KEYS_HARDWARE  Hardware;

  Hardware.Power      = ReadPower;
  Hardware.VolumeDown = ReadDown;
  Hardware.VolumeUp   = ReadUp;
  ResetInputs ();
  A71KeysInit (Keys, &Hardware);
}

static A71_KEY
PopOne (
  A71_KEYS  *Keys
  )
{
  A71_KEY  Key;

  Key.ScanCode    = 0xFFFF;
  Key.UnicodeChar = 0xFFFF;
  CHECK (A71KeysPop (Keys, &Key), "expected a key in the queue");
  return Key;
}

static void
TestIdle (void)
{
  A71_KEYS  Keys;

  InitKeys (&Keys);
  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "idle buttons produced a key");
}

static void
TestPowerEdge (void)
{
  A71_KEYS  Keys;
  A71_KEY   Key;

  InitKeys (&Keys);

  gPower = 1;
  A71KeysPoll (&Keys);
  CHECK (!A71KeysHasKey (&Keys), "power key registered before debounce");

  A71KeysPoll (&Keys);
  CHECK (A71KeysHasKey (&Keys), "power press did not register");
  Key = PopOne (&Keys);
  CHECK (Key.ScanCode == 0, "power must have ScanCode 0, got %u", Key.ScanCode);
  CHECK (Key.UnicodeChar == CHAR_CARRIAGE_RETURN,
         "power must be Enter, got U+%04X", Key.UnicodeChar);
  CHECK (!A71KeysHasKey (&Keys), "power press produced more than one key");

  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "held power key repeated");

  // A short released blip in the middle of a held press (seen on the
  // phone) must not re-arm the key: the press after it is the same press.
  gPower = 0;
  PollTwice (&Keys);
  gPower = 1;
  PollTwice (&Keys);
  CHECK (!A71KeysHasKey (&Keys), "release blip produced a second key");

  // A real release re-arms it.
  gPower = 0;
  PollRelease (&Keys);
  gPower = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "second power press did not register");
  (void)PopOne (&Keys);

  gPower = 0;
  PollRelease (&Keys);
}

static void
TestVolume (void)
{
  A71_KEYS  Keys;
  A71_KEY   Key;

  InitKeys (&Keys);

  gDown = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "volume down did not register");
  Key = PopOne (&Keys);
  CHECK (Key.ScanCode == SCAN_DOWN, "volume down must be Down, got 0x%04X", Key.ScanCode);
  CHECK (!A71KeysHasKey (&Keys), "volume down produced more than one key");
  gDown = 0;
  PollRelease (&Keys);

  gUp = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "volume up did not register");
  Key = PopOne (&Keys);
  CHECK (Key.ScanCode == SCAN_UP, "volume up must be Up, got 0x%04X", Key.ScanCode);
  CHECK (!A71KeysHasKey (&Keys), "volume up produced more than one key");
  gUp = 0;
  PollRelease (&Keys);
}

static void
TestBothPolls (void)
{
  A71_KEYS  Keys;

  InitKeys (&Keys);

  gPower = 1;
  gDown  = 1;
  gUp    = 1;
  PollTwice (&Keys);

  CHECK (A71KeysHasKey (&Keys), "simultaneous keys produced nothing");
  (void)PopOne (&Keys);
  CHECK (A71KeysHasKey (&Keys), "only one of three simultaneous keys survived");
  (void)PopOne (&Keys);
  CHECK (A71KeysHasKey (&Keys), "only two of three simultaneous keys survived");
  (void)PopOne (&Keys);

  ResetInputs ();
  PollRelease (&Keys);
}

static void
TestHeldAtInit (void)
{
  A71_KEYS           Keys;
  A71_KEYS_HARDWARE  Hardware;

  Hardware.Power      = ReadPower;
  Hardware.VolumeDown = ReadDown;
  Hardware.VolumeUp   = ReadUp;

  ResetInputs ();
  gPower = 1;
  A71KeysInit (&Keys, &Hardware);

  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "a key already held at load answered the menu");

  gPower = 0;
  PollRelease (&Keys);
  gPower = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "a fresh press after a held key was lost");
  (void)PopOne (&Keys);
  gPower = 0;
  PollRelease (&Keys);
}

static void
TestReadError (void)
{
  A71_KEYS           Keys;
  A71_KEYS_HARDWARE  Hardware;

  Hardware.Power      = ReadFails;
  Hardware.VolumeDown = ReadFails;
  Hardware.VolumeUp   = ReadFails;
  A71KeysInit (&Keys, &Hardware);

  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "failed PMIC reads produced a key");
}

static void
TestFlush (void)
{
  A71_KEYS  Keys;

  InitKeys (&Keys);

  gPower = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "power press did not register before flush");

  A71KeysFlush (&Keys);
  CHECK (!A71KeysHasKey (&Keys), "flush left a stale key");

  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "held power re-answered after flush");

  gPower = 0;
  PollRelease (&Keys);
  gPower = 1;
  PollTwice (&Keys);
  CHECK (A71KeysHasKey (&Keys), "press after flush did not register");
  (void)PopOne (&Keys);
  gPower = 0;
  PollRelease (&Keys);
}

static void
TestMissingHardware (void)
{
  A71_KEYS           Keys;
  A71_KEYS_HARDWARE  Hardware;

  Hardware.Power      = NULL;
  Hardware.VolumeDown = NULL;
  Hardware.VolumeUp   = NULL;

  A71KeysInit (&Keys, &Hardware);
  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "absent hardware produced a key");

  // The driver passes a filled struct, but the core must survive a NULL one.
  A71KeysInit (&Keys, NULL);
  for (int i = 0; i < 10; i++) {
    A71KeysPoll (&Keys);
  }

  CHECK (!A71KeysHasKey (&Keys), "NULL hardware produced a key");
}

static void
TestQueueFull (void)
{
  A71_KEYS           Keys;
  A71_KEYS_HARDWARE  Hardware;
  int                Popped;

  Hardware.Power      = ReadPower;
  Hardware.VolumeDown = ReadDown;
  Hardware.VolumeUp   = ReadUp;
  ResetInputs ();
  A71KeysInit (&Keys, &Hardware);

  // Ten presses into an eight-slot queue with one slot reserved: the oldest
  // pushes survive, the rest are dropped without corrupting head/tail.
  for (int Press = 0; Press < 10; Press++) {
    gPower = 1;
    PollTwice (&Keys);
    gPower = 0;
    PollRelease (&Keys);
  }

  Popped = 0;
  while (A71KeysHasKey (&Keys)) {
    A71_KEY  Key;

    CHECK (A71KeysPop (&Keys, &Key), "queue reported a key but pop failed");
    CHECK (Key.UnicodeChar == CHAR_CARRIAGE_RETURN, "queue full kept a wrong key");
    Popped++;
  }

  CHECK (Popped == A71_KEYS_QUEUE_SIZE - 1,
         "queue held %d keys, expected %d", Popped, A71_KEYS_QUEUE_SIZE - 1);
  CHECK (Keys.Pushed == (UINTN)(A71_KEYS_QUEUE_SIZE - 1),
         "pushed counter is %llu, expected %d",
         (unsigned long long)Keys.Pushed, A71_KEYS_QUEUE_SIZE - 1);
}

int
main (void)
{
  TestIdle ();
  TestPowerEdge ();
  TestVolume ();
  TestBothPolls ();
  TestHeldAtInit ();
  TestReadError ();
  TestFlush ();
  TestMissingHardware ();
  TestQueueFull ();

  CHECK (gPowerCalls > 0, "power reads were never made");
  CHECK (gDownCalls > 0, "volume down reads were never made");
  CHECK (gUpCalls > 0, "volume up reads were never made");

  if (gFailures != 0) {
    printf ("keys: %d failure(s)\n", gFailures);
    return 1;
  }

  printf ("keys: all checks passed\n");
  return 0;
}
