/** @file
  HangDebugDump: print the HangDebug log from the UEFI Shell.

  Usage: HangDebugDump [-p] [-n <count>] [-a] [-i] [-s]
    -p          Print the previous boot log (kept across a warm reset).
    -n <count>  Print the newest <count> entries (default 64).
    -a          Print all entries still in the ring.
    -i          Print the image table.
    -s          Skip heartbeat and SMI sample entries.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>

#include <Guid/HangDebugLog.h>

#include <Library/BaseLib.h>
#include <Library/HangDebugLogLib.h>
#include <Library/ShellCEntryLib.h>
#include <Library/UefiLib.h>

#define DEFAULT_COUNT  64
#define PENDING_MAX    16
#define HOT_SPOT_MAX   8

typedef struct {
  CONST HANG_DEBUG_IMAGE_RECORD    *Image;
  UINT32                           Hits;
} HOT_SPOT;

STATIC
VOID
PrintHeader (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN BOOLEAN                      Previous
  )
{
  UINT32  Flags;

  Flags = Log->Flags;
  Print (L"HangDebug %s log at 0x%p, boot %u\n", Previous ? L"previous boot" : L"current", Log, Log->BootCount);
  Print (
    L"  %u entries written, ring holds %u, %u images, TSC %lu kHz, %lu SMIs\n",
    Log->WriteIndex,
    Log->EntryCount,
    Log->ImageCount,
    DivU64x32 (Log->TscFrequency, 1000),
    Log->SmiCount
    );
  Print (
    L"  Reached: EndOfDxe=%d ReadyToBoot=%d ExitBootServices called=%d done=%d\n",
    (Flags & HANG_DEBUG_FLAG_END_OF_DXE) != 0,
    (Flags & HANG_DEBUG_FLAG_READY_TO_BOOT) != 0,
    (Flags & HANG_DEBUG_FLAG_EBS_CALLED) != 0,
    (Flags & HANG_DEBUG_FLAG_EBS_DONE) != 0
    );
  Print (
    L"  SMM sampling=%d periodic SMI=%d\n\n",
    (Flags & HANG_DEBUG_FLAG_SMM_ATTACHED) != 0,
    (Flags & HANG_DEBUG_FLAG_PERIODIC_SMI) != 0
    );
}

STATIC
VOID
PrintEntry (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN CONST HANG_DEBUG_LOG_ENTRY   *Entry
  )
{
  CHAR8  Line[200];

  HangDebugLogFormatEntry (Log, Entry, Line, sizeof (Line));
  Print (L"%a\n", Line);
}

STATIC
VOID
PrintImages (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  CONST HANG_DEBUG_IMAGE_RECORD  *Table;
  UINT32                         Index;

  Table = (CONST HANG_DEBUG_IMAGE_RECORD *)((UINTN)Log + Log->ImageOffset);
  Print (L"Images:\n");
  for (Index = 0; Index < Log->ImageCount; Index++) {
    Print (L"  0x%010lx 0x%08lx %a\n", Table[Index].ImageBase, Table[Index].ImageSize, Table[Index].Name);
  }

  Print (L"\n");
}

/**
  Count which image the SMI samples land in. Samples that keep hitting one
  place usually show where the system is stuck.
**/
STATIC
VOID
PrintHotSpots (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  HOT_SPOT                       Spots[HOT_SPOT_MAX];
  UINTN                          SpotCount;
  UINT32                         Unknown;
  UINT32                         Total;
  UINT32                         Sequence;
  UINTN                          Index;
  CONST HANG_DEBUG_LOG_ENTRY     *Entry;
  CONST HANG_DEBUG_IMAGE_RECORD  *Image;

  SpotCount = 0;
  Unknown   = 0;
  Total     = 0;
  for (Sequence = HangDebugLogOldestSequence (Log); Sequence != 0 && Sequence <= Log->WriteIndex; Sequence++) {
    Entry = HangDebugLogGetEntry (Log, Sequence);
    if ((Entry == NULL) || (Entry->Type != HANG_DEBUG_TYPE_SMI_SAMPLE)) {
      continue;
    }

    Total++;
    Image = HangDebugLogFindImage (Log, Entry->Address);
    if (Image == NULL) {
      Unknown++;
      continue;
    }

    for (Index = 0; Index < SpotCount; Index++) {
      if (Spots[Index].Image == Image) {
        Spots[Index].Hits++;
        break;
      }
    }

    if ((Index == SpotCount) && (SpotCount < HOT_SPOT_MAX)) {
      Spots[SpotCount].Image = Image;
      Spots[SpotCount].Hits  = 1;
      SpotCount++;
    }
  }

  if (Total == 0) {
    return;
  }

  Print (L"SMI samples by image (%u samples):\n", Total);
  for (Index = 0; Index < SpotCount; Index++) {
    Print (L"  %5u  %a\n", Spots[Index].Hits, Spots[Index].Image->Name);
  }

  Print (L"  %5u  <not in image table: OS loader after relocation, kernel, or unknown>\n\n", Unknown);
}

STATIC
VOID
PrintPending (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  UINT32  Pending[PENDING_MAX];
  UINTN   Count;
  UINTN   Index;

  Count = HangDebugLogFindPendingCalls (Log, 0, Pending, ARRAY_SIZE (Pending));
  Print (L"Calls without return, newest first (StartImage of the OS loader is expected here):\n");
  for (Index = 0; Index < Count; Index++) {
    PrintEntry (Log, HangDebugLogGetEntry (Log, Pending[Index]));
  }

  Print (L"\n");
}

/**
  Shell entry point.

  @param[in] Argc  Number of arguments.
  @param[in] Argv  Arguments.

  @retval 0  Success.
  @retval 1  Invalid arguments or no log found.
**/
INTN
EFIAPI
ShellAppMain (
  IN UINTN   Argc,
  IN CHAR16  **Argv
  )
{
  HANG_DEBUG_LOG_HEADER       *Log;
  BOOLEAN                     Previous;
  BOOLEAN                     All;
  BOOLEAN                     Images;
  BOOLEAN                     SkipSamples;
  UINT32                      Count;
  UINT32                      Oldest;
  UINT32                      Sequence;
  UINTN                       Index;
  UINT16                      Type;
  CONST HANG_DEBUG_LOG_ENTRY  *Entry;
  EFI_STATUS                  Status;

  Previous    = FALSE;
  All         = FALSE;
  Images      = FALSE;
  SkipSamples = FALSE;
  Count       = DEFAULT_COUNT;
  for (Index = 1; Index < Argc; Index++) {
    if (StrCmp (Argv[Index], L"-p") == 0) {
      Previous = TRUE;
    } else if (StrCmp (Argv[Index], L"-a") == 0) {
      All = TRUE;
    } else if (StrCmp (Argv[Index], L"-i") == 0) {
      Images = TRUE;
    } else if (StrCmp (Argv[Index], L"-s") == 0) {
      SkipSamples = TRUE;
    } else if ((StrCmp (Argv[Index], L"-n") == 0) && (Index + 1 < Argc)) {
      Count = (UINT32)StrDecimalToUintn (Argv[++Index]);
    } else {
      Print (L"Usage: HangDebugDump [-p] [-n <count>] [-a] [-i] [-s]\n");
      Print (L"  -p  previous boot log   -n  newest <count> entries   -a  all entries\n");
      Print (L"  -i  image table         -s  skip heartbeats and SMI samples\n");
      return 1;
    }
  }

  Status = EfiGetSystemConfigurationTable (Previous ? &gHangDebugPreviousLogGuid : &gHangDebugLogGuid, (VOID **)&Log);
  if (EFI_ERROR (Status) || !HangDebugLogIsValid (Log, MAX_UINT32)) {
    Print (L"No %s HangDebug log found\n", Previous ? L"previous boot" : L"current");
    return 1;
  }

  PrintHeader (Log, Previous);
  if (Images) {
    PrintImages (Log);
  }

  PrintHotSpots (Log);
  PrintPending (Log);

  Oldest = HangDebugLogOldestSequence (Log);
  if (Oldest == 0) {
    return 0;
  }

  if (!All && (Log->WriteIndex - Oldest + 1 > Count)) {
    Oldest = Log->WriteIndex - Count + 1;
  }

  Print (L"Entries #%u - #%u:\n", Oldest, Log->WriteIndex);
  for (Sequence = Oldest; Sequence <= Log->WriteIndex; Sequence++) {
    Entry = HangDebugLogGetEntry (Log, Sequence);
    if (Entry == NULL) {
      continue;
    }

    Type = Entry->Type & HANG_DEBUG_TYPE_MASK;
    if (SkipSamples && ((Type == HANG_DEBUG_TYPE_HEARTBEAT) || (Type == HANG_DEBUG_TYPE_SMI_SAMPLE))) {
      continue;
    }

    PrintEntry (Log, Entry);
  }

  return 0;
}
