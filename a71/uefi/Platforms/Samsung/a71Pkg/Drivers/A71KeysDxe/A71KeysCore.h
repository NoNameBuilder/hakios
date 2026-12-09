/** @file
  Board button decoding for the Galaxy A71, free of UEFI protocol plumbing so
  the same code can run in a host harness.

  The A71 has no keypad controller the firmware can talk to: the power key is
  the PMIC's KPDPWR input, volume down is the PMIC's RESIN input, and volume up
  is a PMIC GPIO.  The stock ButtonsDxe polls exactly those three sources (its
  ButtonsLib.c: ReadRealTimeIRQStatus(0) for power, ReadRealTimeIRQStatus(1)
  for VOL-, ReadGpioStatus(2) for VOL+); this file only adds the edge
  detection and the mapping onto the menu's Up/Down/Enter keys.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef A71_KEYS_CORE_H_
#define A71_KEYS_CORE_H_

#include <Uefi.h>

#define A71_KEYS_QUEUE_SIZE  8

//
// How many consecutive polls a raw state has to hold before it is believed.
// The poll period is the stock ButtonsDxe one (its timer is SetTimer with
// 500000 = 50 ms, and its ProcessButtonEvents edge-detects between polls);
// stock consumers read the resulting level for key combos, while the
// UniXNU menu needs one event per press, so presses and releases are
// debounced here instead.
//
// Press: 2 polls (100 ms). Release: 4 polls (200 ms) before the key can
// fire again. On the phone the raw volume-down level dropped out for
// 120-160 ms stretches in the middle of what the user felt as one press
// (sec_log 20261208-224957), each drop-out pushing a second key and moving
// the menu twice; deliberate repeat taps in the same logs leave the key
// released for 240 ms or more. 200 ms sits between the two.
//
#define A71_KEYS_STABLE_POLLS   2
#define A71_KEYS_RELEASE_POLLS  4

#define A71_KEY_COUNT  3
#define A71_KEY_POWER  0
#define A71_KEY_VOLUME_DOWN  1
#define A71_KEY_VOLUME_UP  2

typedef struct {
  UINT16    ScanCode;
  CHAR16    UnicodeChar;
} A71_KEY;

//
// Returns EFI_SUCCESS and writes 1 while the key is down, 0 while it is up.
// Any error leaves the key at its previous state.
//
typedef EFI_STATUS (EFIAPI *A71_KEY_READ) (
  IN  UINT32  Key,
  OUT UINT8   *Pressed
  );

typedef struct {
  A71_KEY_READ    Power;      // KPDPWR, stock ReadRealTimeIRQStatus(0)
  A71_KEY_READ    VolumeDown; // RESIN, stock ReadRealTimeIRQStatus(1)
  A71_KEY_READ    VolumeUp;   // PMIC GPIO, stock ReadGpioStatus(2)
} A71_KEYS_HARDWARE;

typedef struct {
  A71_KEYS_HARDWARE    Hardware;
  A71_KEY              Queue[A71_KEYS_QUEUE_SIZE];
  UINTN                Head;
  UINTN                Tail;
  UINTN                Pushed;   // keys ever queued; lets the driver signal once per key
  BOOLEAN              Stable[A71_KEY_COUNT];
  UINT8                Count[A71_KEY_COUNT];
} A71_KEYS;

VOID
A71KeysInit (
  OUT A71_KEYS           *Keys,
  IN  A71_KEYS_HARDWARE  *Hardware
  );

VOID
A71KeysPoll (
  IN OUT A71_KEYS  *Keys
  );

BOOLEAN
A71KeysHasKey (
  IN A71_KEYS  *Keys
  );

BOOLEAN
A71KeysPop (
  IN OUT A71_KEYS  *Keys,
  OUT A71_KEY      *Key
  );

VOID
A71KeysFlush (
  IN OUT A71_KEYS  *Keys
  );

//
// The two halves of a flush, split for the TextIn Reset path: reading the
// hardware is only guaranteed at or below TPL_CALLBACK (see PollKeys in
// A71KeysDxe.c), while adopting the snapshot and clearing the queue must be
// atomic against the poll timer, which needs TPL_NOTIFY.  A71KeysFlush is
// exactly Snapshot followed by FlushAdopt, for callers already at a safe TPL.
//
VOID
A71KeysSnapshot (
  IN  A71_KEYS  *Keys,
  OUT BOOLEAN   States[A71_KEY_COUNT]
  );

VOID
A71KeysFlushAdopt (
  IN OUT A71_KEYS       *Keys,
  IN     CONST BOOLEAN  States[A71_KEY_COUNT]
  );

#endif
