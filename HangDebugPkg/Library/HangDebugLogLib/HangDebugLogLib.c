/** @file
  Lock free helpers to initialize, write and parse the HangDebug log.

  Writers claim a slot with an atomic increment of WriteIndex, so DXE code
  that is interrupted by an SMI never shares a slot with the SMM writer.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi/UefiBaseType.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/SynchronizationLib.h>
#include <Library/HangDebugLogLib.h>

#define HANG_DEBUG_LOG_ALIGNMENT  64
#define HANG_DEBUG_LOG_MIN_ENTRY  16

STATIC CONST CHAR8  *mTypeNames[] = {
  "?",               // 0x0000
  "Milestone",       // 0x0001
  "Heartbeat",       // 0x0002
  "StatusCode",      // 0x0003
  "SmiSample",       // 0x0004
  "?",               // 0x0005
  "?",               // 0x0006
  "?",               // 0x0007
  "?",               // 0x0008
  "?",               // 0x0009
  "?",               // 0x000A
  "?",               // 0x000B
  "?",               // 0x000C
  "?",               // 0x000D
  "?",               // 0x000E
  "?",               // 0x000F
  "LoadImage",       // 0x0010
  "StartImage",      // 0x0011
  "ConnectCtrl",     // 0x0012
  "DisconnectCtrl",  // 0x0013
  "LocateProtocol",  // 0x0014
  "OpenProtocol",    // 0x0015
  "HandleProtocol",  // 0x0016
  "InstallProtocol", // 0x0017
  "WaitForEvent",    // 0x0018
  "Stall",           // 0x0019
  "AllocatePages",   // 0x001A
  "AllocatePool",    // 0x001B
  "SignalEvent",     // 0x001C
  "ExitBootSvcs",    // 0x001D
  "?",               // 0x001E
  "?",               // 0x001F
  "GetVariable",     // 0x0020
  "SetVariable",     // 0x0021
};

STATIC
HANG_DEBUG_LOG_ENTRY *
HangDebugLogSlot (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN UINT32                       Sequence
  )
{
  return (HANG_DEBUG_LOG_ENTRY *)((UINTN)Log + Log->EntryOffset +
                                  (UINTN)((Sequence - 1) % Log->EntryCount) * Log->EntrySize);
}

STATIC
HANG_DEBUG_IMAGE_RECORD *
HangDebugLogImageTable (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  return (HANG_DEBUG_IMAGE_RECORD *)((UINTN)Log + Log->ImageOffset);
}

/**
  Initialize an empty log in the given buffer.

  @param[out] Log         Buffer to initialize.
  @param[in]  BufferSize  Size of the buffer in bytes.
  @param[in]  ImageMax    Number of image records to reserve.
  @param[in]  BootCount   Boot count to store in the header.

  @retval TRUE   The log was initialized.
  @retval FALSE  The buffer is too small.
**/
BOOLEAN
EFIAPI
HangDebugLogInitialize (
  OUT HANG_DEBUG_LOG_HEADER  *Log,
  IN  UINTN                  BufferSize,
  IN  UINT32                 ImageMax,
  IN  UINT32                 BootCount
  )
{
  UINTN  ImageOffset;
  UINTN  EntryOffset;

  if ((Log == NULL) || (BufferSize > MAX_UINT32)) {
    return FALSE;
  }

  ImageOffset = ALIGN_VALUE (sizeof (HANG_DEBUG_LOG_HEADER), HANG_DEBUG_LOG_ALIGNMENT);
  EntryOffset = ALIGN_VALUE (ImageOffset + (UINTN)ImageMax * sizeof (HANG_DEBUG_IMAGE_RECORD), HANG_DEBUG_LOG_ALIGNMENT);
  if ((EntryOffset >= BufferSize) ||
      ((BufferSize - EntryOffset) / sizeof (HANG_DEBUG_LOG_ENTRY) < HANG_DEBUG_LOG_MIN_ENTRY))
  {
    return FALSE;
  }

  ZeroMem (Log, BufferSize);
  Log->Version     = HANG_DEBUG_LOG_VERSION;
  Log->BufferSize  = (UINT32)BufferSize;
  Log->HeaderSize  = sizeof (HANG_DEBUG_LOG_HEADER);
  Log->ImageOffset = (UINT32)ImageOffset;
  Log->ImageMax    = ImageMax;
  Log->EntryOffset = (UINT32)EntryOffset;
  Log->EntrySize   = sizeof (HANG_DEBUG_LOG_ENTRY);
  Log->EntryCount  = (UINT32)((BufferSize - EntryOffset) / sizeof (HANG_DEBUG_LOG_ENTRY));
  Log->BootCount   = BootCount;
  Log->BootTsc     = AsmReadTsc ();

  //
  // Publish the signature last so a reader never sees a half initialized log.
  //
  MemoryFence ();
  Log->Signature = HANG_DEBUG_LOG_SIGNATURE;
  return TRUE;
}

/**
  Check that a buffer holds a consistent log.

  @param[in] Log         Log to check.
  @param[in] BufferSize  Size of the buffer in bytes.

  @retval TRUE   The log header is valid.
  @retval FALSE  The buffer does not hold a valid log.
**/
BOOLEAN
EFIAPI
HangDebugLogIsValid (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN UINTN                        BufferSize
  )
{
  if ((Log == NULL) || (BufferSize < sizeof (HANG_DEBUG_LOG_HEADER))) {
    return FALSE;
  }

  if ((Log->Signature != HANG_DEBUG_LOG_SIGNATURE) ||
      (Log->Version != HANG_DEBUG_LOG_VERSION) ||
      (Log->HeaderSize != sizeof (HANG_DEBUG_LOG_HEADER)) ||
      (Log->EntrySize != sizeof (HANG_DEBUG_LOG_ENTRY)) ||
      (Log->BufferSize > BufferSize) ||
      (Log->EntryCount == 0) ||
      (Log->ImageCount > Log->ImageMax))
  {
    return FALSE;
  }

  if ((Log->ImageOffset < Log->HeaderSize) ||
      ((UINT64)Log->ImageOffset + (UINT64)Log->ImageMax * sizeof (HANG_DEBUG_IMAGE_RECORD) > Log->EntryOffset) ||
      ((UINT64)Log->EntryOffset + (UINT64)Log->EntryCount * Log->EntrySize > Log->BufferSize))
  {
    return FALSE;
  }

  return TRUE;
}

/**
  Append one entry to the ring buffer.

  @param[in] Log      Log to write to. NULL is ignored.
  @param[in] Type     HANG_DEBUG_TYPE_* value.
  @param[in] Cpu      CPU index.
  @param[in] Address  Caller or sampled instruction address.
  @param[in] Data0    Type specific data.
  @param[in] Data1    Type specific data.

  @return Sequence number of the new entry, or 0 if Log is NULL.
**/
UINT32
EFIAPI
HangDebugLogWrite (
  IN HANG_DEBUG_LOG_HEADER  *Log,
  IN UINT16                 Type,
  IN UINT16                 Cpu,
  IN UINT64                 Address,
  IN UINT64                 Data0,
  IN UINT64                 Data1
  )
{
  UINT32                Sequence;
  HANG_DEBUG_LOG_ENTRY  *Entry;
  UINT16                BaseType;

  if (Log == NULL) {
    return 0;
  }

  Sequence = InterlockedIncrement (&Log->WriteIndex);
  if (Sequence == 0) {
    //
    // Skip the reserved value 0 when the counter wraps.
    //
    Sequence = InterlockedIncrement (&Log->WriteIndex);
  }

  Entry           = HangDebugLogSlot (Log, Sequence);
  Entry->Sequence = 0;
  MemoryFence ();
  Entry->Type    = Type;
  Entry->Cpu     = Cpu;
  Entry->Tsc     = AsmReadTsc ();
  Entry->Address = Address;
  Entry->Data0   = Data0;
  Entry->Data1   = Data1;
  MemoryFence ();
  Entry->Sequence = Sequence;

  BaseType = Type & HANG_DEBUG_TYPE_MASK;
  if ((BaseType != HANG_DEBUG_TYPE_HEARTBEAT) && (BaseType != HANG_DEBUG_TYPE_SMI_SAMPLE)) {
    Log->LastActivitySequence = Sequence;
  }

  return Sequence;
}

/**
  Get the entry with the given sequence number.

  @param[in] Log       Log to read.
  @param[in] Sequence  Sequence number.

  @return The entry, or NULL if it was overwritten or never completed.
**/
CONST HANG_DEBUG_LOG_ENTRY *
EFIAPI
HangDebugLogGetEntry (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN UINT32                       Sequence
  )
{
  CONST HANG_DEBUG_LOG_ENTRY  *Entry;

  if ((Log == NULL) || (Sequence == 0) || (Sequence > Log->WriteIndex)) {
    return NULL;
  }

  Entry = HangDebugLogSlot (Log, Sequence);
  if (Entry->Sequence != Sequence) {
    return NULL;
  }

  return Entry;
}

/**
  Get the sequence of the oldest entry still present in the ring.

  @param[in] Log  Log to read.

  @return Oldest sequence number, or 0 if the log is empty.
**/
UINT32
EFIAPI
HangDebugLogOldestSequence (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  UINT32  WriteIndex;

  if (Log == NULL) {
    return 0;
  }

  WriteIndex = Log->WriteIndex;
  if (WriteIndex == 0) {
    return 0;
  }

  if (WriteIndex <= Log->EntryCount) {
    return 1;
  }

  return WriteIndex - Log->EntryCount + 1;
}

/**
  Add an image record, or update the record that has the same base.

  @param[in] Log        Log to update.
  @param[in] ImageBase  Image base address.
  @param[in] ImageSize  Image size in bytes.
  @param[in] Name       ASCII image name. Truncated if too long.

  @retval TRUE   The image is recorded.
  @retval FALSE  The image table is full.
**/
BOOLEAN
EFIAPI
HangDebugLogAddImage (
  IN HANG_DEBUG_LOG_HEADER  *Log,
  IN UINT64                 ImageBase,
  IN UINT64                 ImageSize,
  IN CONST CHAR8            *Name
  )
{
  HANG_DEBUG_IMAGE_RECORD  *Table;
  HANG_DEBUG_IMAGE_RECORD  *Record;
  UINT32                   Index;

  if ((Log == NULL) || (ImageBase == 0)) {
    return FALSE;
  }

  Table  = HangDebugLogImageTable (Log);
  Record = NULL;
  for (Index = 0; Index < Log->ImageCount; Index++) {
    if (Table[Index].ImageBase == ImageBase) {
      Record = &Table[Index];
      break;
    }
  }

  if (Record == NULL) {
    if (Log->ImageCount >= Log->ImageMax) {
      return FALSE;
    }

    Record = &Table[Log->ImageCount];
  }

  Record->ImageBase = ImageBase;
  Record->ImageSize = ImageSize;
  ZeroMem (Record->Name, sizeof (Record->Name));
  if (Name != NULL) {
    AsciiStrnCpyS (Record->Name, sizeof (Record->Name), Name, sizeof (Record->Name) - 1);
  }

  if (Record == &Table[Log->ImageCount]) {
    MemoryFence ();
    Log->ImageCount++;
  }

  return TRUE;
}

/**
  Find the image record that contains an address.

  @param[in] Log      Log to search.
  @param[in] Address  Address to resolve.

  @return The image record, or NULL if no recorded image contains Address.
**/
CONST HANG_DEBUG_IMAGE_RECORD *
EFIAPI
HangDebugLogFindImage (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN UINT64                       Address
  )
{
  CONST HANG_DEBUG_IMAGE_RECORD  *Table;
  UINT32                         Index;

  if (Log == NULL) {
    return NULL;
  }

  Table = HangDebugLogImageTable (Log);
  for (Index = 0; Index < Log->ImageCount; Index++) {
    if ((Address >= Table[Index].ImageBase) &&
        (Address - Table[Index].ImageBase < Table[Index].ImageSize))
    {
      return &Table[Index];
    }
  }

  return NULL;
}

/**
  Get a short name of an entry type, ignoring HANG_DEBUG_TYPE_RETURN.

  @param[in] Type  HANG_DEBUG_TYPE_* value.

  @return ASCII name.
**/
CONST CHAR8 *
EFIAPI
HangDebugLogTypeName (
  IN UINT16  Type
  )
{
  Type &= HANG_DEBUG_TYPE_MASK;
  if (Type >= ARRAY_SIZE (mTypeNames)) {
    return "?";
  }

  return mTypeNames[Type];
}

STATIC
BOOLEAN
HangDebugLogIsHookType (
  IN UINT16  Type
  )
{
  Type &= HANG_DEBUG_TYPE_MASK;
  return (BOOLEAN)(Type >= HANG_DEBUG_TYPE_LOAD_IMAGE);
}

/**
  Find hooked calls that have no matching return entry, newest first.

  Only the newest Window entries are searched, so the cost stays bounded
  when this runs from a timer callback.

  @param[in]  Log        Log to search.
  @param[in]  Window     Number of newest entries to search.
  @param[out] Sequences  Receives the sequences of the pending calls.
  @param[in]  Max        Number of elements in Sequences.

  @return Number of sequences returned.
**/
UINTN
EFIAPI
HangDebugLogFindPendingCalls (
  IN  CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN  UINT32                       Window,
  OUT UINT32                       *Sequences,
  IN  UINTN                        Max
  )
{
  UINT32                      Newest;
  UINT32                      Oldest;
  UINT32                      Call;
  UINT32                      Later;
  CONST HANG_DEBUG_LOG_ENTRY  *CallEntry;
  CONST HANG_DEBUG_LOG_ENTRY  *LaterEntry;
  BOOLEAN                     Returned;
  UINTN                       Count;

  if ((Log == NULL) || (Sequences == NULL) || (Max == 0)) {
    return 0;
  }

  Newest = Log->WriteIndex;
  Oldest = HangDebugLogOldestSequence (Log);
  if (Oldest == 0) {
    return 0;
  }

  if ((Window != 0) && (Newest - Oldest + 1 > Window)) {
    Oldest = Newest - Window + 1;
  }

  Count = 0;
  for (Call = Newest; Call >= Oldest && Call != 0 && Count < Max; Call--) {
    CallEntry = HangDebugLogGetEntry (Log, Call);
    if ((CallEntry == NULL) || !HangDebugLogIsHookType (CallEntry->Type) ||
        ((CallEntry->Type & HANG_DEBUG_TYPE_RETURN) != 0))
    {
      continue;
    }

    Returned = FALSE;
    for (Later = Call + 1; Later <= Newest; Later++) {
      LaterEntry = HangDebugLogGetEntry (Log, Later);
      if ((LaterEntry != NULL) &&
          ((LaterEntry->Type & HANG_DEBUG_TYPE_RETURN) != 0) &&
          (LaterEntry->Data1 == Call))
      {
        Returned = TRUE;
        break;
      }
    }

    if (!Returned) {
      Sequences[Count++] = Call;
    }
  }

  return Count;
}

/**
  Format an address as image name + offset when an image record contains it.

  @param[in]  Log         Log that holds the image records.
  @param[in]  Address     Address to format.
  @param[out] Buffer      Output buffer.
  @param[in]  BufferSize  Size of Buffer in bytes.
**/
VOID
EFIAPI
HangDebugLogFormatAddress (
  IN  CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN  UINT64                       Address,
  OUT CHAR8                        *Buffer,
  IN  UINTN                        BufferSize
  )
{
  CONST HANG_DEBUG_IMAGE_RECORD  *Image;

  Image = HangDebugLogFindImage (Log, Address);
  if (Image != NULL) {
    AsciiSPrint (Buffer, BufferSize, "%a+0x%lx", Image->Name, Address - Image->ImageBase);
  } else {
    AsciiSPrint (Buffer, BufferSize, "0x%lx", Address);
  }
}

STATIC CONST CHAR8  *mMilestoneNames[] = {
  "?",
  "HangDebugDxe loaded",
  "EndOfDxe",
  "ReadyToBoot",
  "ExitBootServices event",
  "HangDebugSmm attached",
  "Periodic SMI enabled",
  "No activity, possible hang",
};

/**
  Format one entry as a single line of ASCII text without line terminator.

  @param[in]  Log         Log that holds the entry.
  @param[in]  Entry       Entry to format.
  @param[out] Buffer      Output buffer.
  @param[in]  BufferSize  Size of Buffer in bytes.

  @return Number of ASCII characters produced, not counting the terminator.
**/
UINTN
EFIAPI
HangDebugLogFormatEntry (
  IN  CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN  CONST HANG_DEBUG_LOG_ENTRY   *Entry,
  OUT CHAR8                        *Buffer,
  IN  UINTN                        BufferSize
  )
{
  CHAR8   Where[HANG_DEBUG_IMAGE_NAME_SIZE + 24];
  CHAR8   Name[9];
  UINT64  Data[2];
  UINT64  Micro;
  UINT16  Type;
  UINTN   Length;
  UINTN   Index;

  Type = Entry->Type & HANG_DEBUG_TYPE_MASK;
  if ((Log->TscFrequency != 0) && (Entry->Tsc >= Log->BootTsc)) {
    Micro = DivU64x64Remainder (MultU64x32 (Entry->Tsc - Log->BootTsc, 1000), DivU64x32 (Log->TscFrequency, 1000), NULL);
  } else {
    Micro = 0;
  }

  HangDebugLogFormatAddress (Log, Entry->Address, Where, sizeof (Where));
  Length = AsciiSPrint (
             Buffer,
             BufferSize,
             "#%-6u %6lu.%03lums cpu%-2u %a%a ",
             Entry->Sequence,
             DivU64x32 (Micro, 1000),
             ModU64x32 (Micro, 1000),
             Entry->Cpu,
             ((Entry->Type & HANG_DEBUG_TYPE_RETURN) != 0) ? "<- " : "",
             HangDebugLogTypeName (Entry->Type)
             );

  if ((Entry->Type & HANG_DEBUG_TYPE_RETURN) != 0) {
    Length += AsciiSPrint (
                Buffer + Length,
                BufferSize - Length,
                "%r (call #%lu) from %a",
                (RETURN_STATUS)Entry->Data0,
                Entry->Data1,
                Where
                );
    return Length;
  }

  Data[0] = Entry->Data0;
  Data[1] = Entry->Data1;
  switch (Type) {
    case HANG_DEBUG_TYPE_MILESTONE:
      Length += AsciiSPrint (
                  Buffer + Length,
                  BufferSize - Length,
                  "%a",
                  (Entry->Data0 < ARRAY_SIZE (mMilestoneNames)) ? mMilestoneNames[Entry->Data0] : "?"
                  );
      break;

    case HANG_DEBUG_TYPE_HEARTBEAT:
      Length += AsciiSPrint (Buffer + Length, BufferSize - Length, "new=%lu idle=%lu", Entry->Data0, Entry->Data1);
      break;

    case HANG_DEBUG_TYPE_STATUS_CODE:
      Length += AsciiSPrint (
                  Buffer + Length,
                  BufferSize - Length,
                  "type=0x%x value=0x%08x instance=%u",
                  (UINT32)Entry->Data0,
                  (UINT32)Entry->Data1,
                  (UINT32)RShiftU64 (Entry->Data0, 32)
                  );
      break;

    case HANG_DEBUG_TYPE_SMI_SAMPLE:
      Length += AsciiSPrint (Buffer + Length, BufferSize - Length, "rip=%a rsp=0x%lx smi=%lu", Where, Entry->Data0, Entry->Data1);
      return Length;

    case HANG_DEBUG_TYPE_LOCATE_PROTOCOL:
    case HANG_DEBUG_TYPE_OPEN_PROTOCOL:
    case HANG_DEBUG_TYPE_HANDLE_PROTOCOL:
    case HANG_DEBUG_TYPE_INSTALL_PROTOCOL:
      Length += AsciiSPrint (Buffer + Length, BufferSize - Length, "%g", (EFI_GUID *)Data);
      break;

    case HANG_DEBUG_TYPE_GET_VARIABLE:
    case HANG_DEBUG_TYPE_SET_VARIABLE:
      for (Index = 0; Index < ARRAY_SIZE (Name) - 1; Index++) {
        Name[Index] = (CHAR8)((CHAR16 *)Data)[Index];
        if ((Name[Index] < 0x20) || (Name[Index] > 0x7E)) {
          break;
        }
      }

      Name[Index] = '\0';
      Length     += AsciiSPrint (Buffer + Length, BufferSize - Length, "%a%a", Name, (Index == ARRAY_SIZE (Name) - 1) ? "..." : "");
      break;

    case HANG_DEBUG_TYPE_START_IMAGE:
      HangDebugLogFormatAddress (Log, Entry->Data1, Where, sizeof (Where));
      Length += AsciiSPrint (Buffer + Length, BufferSize - Length, "handle=0x%lx image=%a", Entry->Data0, Where);
      HangDebugLogFormatAddress (Log, Entry->Address, Where, sizeof (Where));
      break;

    default:
      Length += AsciiSPrint (Buffer + Length, BufferSize - Length, "0x%lx 0x%lx", Entry->Data0, Entry->Data1);
      break;
  }

  if (Entry->Address != 0) {
    Length += AsciiSPrint (Buffer + Length, BufferSize - Length, " from %a", Where);
  }

  return Length;
}
