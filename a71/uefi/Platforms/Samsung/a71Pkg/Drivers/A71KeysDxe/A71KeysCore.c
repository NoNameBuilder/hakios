/** @file
  Board button decoding for the Galaxy A71.  See A71KeysCore.h.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "A71KeysCore.h"

#include <Library/BaseMemoryLib.h>

STATIC
CONST A71_KEY  mKeyFor[A71_KEY_COUNT] = {
  { 0, CHAR_CARRIAGE_RETURN }, // power: Enter
  { SCAN_DOWN, 0 },            // volume down: next entry
  { SCAN_UP, 0 },              // volume up: previous entry
};

STATIC
BOOLEAN
ReadKey (
  IN  A71_KEYS  *Keys,
  IN  UINTN      Index
  )
{
  EFI_STATUS  Status;
  UINT8       Pressed;

  switch (Index) {
    case A71_KEY_POWER:
      if (Keys->Hardware.Power == NULL) {
        return Keys->Stable[Index];
      }

      Status = Keys->Hardware.Power (0, &Pressed);
      break;
    case A71_KEY_VOLUME_DOWN:
      if (Keys->Hardware.VolumeDown == NULL) {
        return Keys->Stable[Index];
      }

      Status = Keys->Hardware.VolumeDown (0, &Pressed);
      break;
    case A71_KEY_VOLUME_UP:
      if (Keys->Hardware.VolumeUp == NULL) {
        return Keys->Stable[Index];
      }

      Status = Keys->Hardware.VolumeUp (0, &Pressed);
      break;
    default:
      return Keys->Stable[Index];
  }

  if (EFI_ERROR (Status)) {
    return Keys->Stable[Index];
  }

  return Pressed != 0;
}

STATIC
VOID
Push (
  IN OUT A71_KEYS  *Keys,
  IN     UINTN      Index
  )
{
  UINTN  Next;

  Next = (Keys->Head + 1) % A71_KEYS_QUEUE_SIZE;
  if (Next == Keys->Tail) {
    return;
  }

  Keys->Queue[Keys->Head] = mKeyFor[Index];
  Keys->Head              = Next;
  Keys->Pushed++;
}

VOID
A71KeysInit (
  OUT A71_KEYS           *Keys,
  IN  A71_KEYS_HARDWARE  *Hardware
  )
{
  UINTN  Index;

  ZeroMem (Keys, sizeof (*Keys));
  if (Hardware != NULL) {
    CopyMem (&Keys->Hardware, Hardware, sizeof (*Hardware));
  }

  //
  // Adopt the state the hardware is in now without emitting a key: a finger
  // already on the power button when the driver loads must not answer the
  // menu's first question.
  //
  for (Index = 0; Index < A71_KEY_COUNT; Index++) {
    Keys->Stable[Index] = ReadKey (Keys, Index);
    Keys->Count[Index]  = 0;
  }
}

VOID
A71KeysPoll (
  IN OUT A71_KEYS  *Keys
  )
{
  UINTN    Index;
  BOOLEAN  Raw;

  for (Index = 0; Index < A71_KEY_COUNT; Index++) {
    Raw = ReadKey (Keys, Index);
    if (Raw == Keys->Stable[Index]) {
      Keys->Count[Index] = 0;
      continue;
    }

    if (++Keys->Count[Index] < (Raw ? A71_KEYS_STABLE_POLLS : A71_KEYS_RELEASE_POLLS)) {
      continue;
    }

    Keys->Count[Index]  = 0;
    Keys->Stable[Index] = Raw;
    if (Raw) {
      Push (Keys, Index);
    }
  }
}

BOOLEAN
A71KeysHasKey (
  IN A71_KEYS  *Keys
  )
{
  return Keys->Head != Keys->Tail;
}

BOOLEAN
A71KeysPop (
  IN OUT A71_KEYS  *Keys,
  OUT A71_KEY      *Key
  )
{
  if (Keys->Head == Keys->Tail) {
    return FALSE;
  }

  *Key     = Keys->Queue[Keys->Tail];
  Keys->Tail = (Keys->Tail + 1) % A71_KEYS_QUEUE_SIZE;
  return TRUE;
}

VOID
A71KeysSnapshot (
  IN  A71_KEYS  *Keys,
  OUT BOOLEAN   States[A71_KEY_COUNT]
  )
{
  UINTN  Index;

  for (Index = 0; Index < A71_KEY_COUNT; Index++) {
    States[Index] = ReadKey (Keys, Index);
  }
}

VOID
A71KeysFlushAdopt (
  IN OUT A71_KEYS       *Keys,
  IN     CONST BOOLEAN  States[A71_KEY_COUNT]
  )
{
  UINTN  Index;

  Keys->Head = 0;
  Keys->Tail = 0;
  for (Index = 0; Index < A71_KEY_COUNT; Index++) {
    Keys->Stable[Index] = States[Index];
    Keys->Count[Index]  = 0;
  }
}

VOID
A71KeysFlush (
  IN OUT A71_KEYS  *Keys
  )
{
  BOOLEAN  States[A71_KEY_COUNT];

  A71KeysSnapshot (Keys, States);
  A71KeysFlushAdopt (Keys, States);
}
