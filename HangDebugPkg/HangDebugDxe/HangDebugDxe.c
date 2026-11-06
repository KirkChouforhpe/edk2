/** @file
  HangDebugDxe: resident boot hang logger.

  Keeps a ring buffer log in EfiReservedMemoryType memory of
    - boot and runtime services calls with their caller address,
    - progress and error status codes,
    - boot milestones (EndOfDxe, ReadyToBoot, ExitBootServices),
    - a periodic heartbeat that reports calls which never returned.

  The buffer address is kept in an NV variable. On the next boot the driver
  claims the same pages again, and if the old log is still intact (warm
  reset), it publishes a copy as the previous boot log before starting a new
  one.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "HangDebugDxe.h"

#define HANG_DEBUG_PENDING_WINDOW  1024
#define HANG_DEBUG_PENDING_MAX     8

HANG_DEBUG_LOG_HEADER  *mHangDebugLog;

STATIC EFI_RSC_HANDLER_PROTOCOL  *mRscHandler;
STATIC VOID                      *mRscHandlerRegistration;
STATIC UINT32                    mLastActivity;
STATIC UINT32                    mLastHeartbeatWriteIndex;
STATIC UINT32                    mIdleHeartbeats;
STATIC BOOLEAN                   mHangReported;
STATIC BOOLEAN                   mExitBootServicesSeen;

/**
  Write one entry for the boot processor.

  @return Sequence number of the new entry.
**/
UINT32
HangDebugLog (
  IN UINT16  Type,
  IN UINT64  Address,
  IN UINT64  Data0,
  IN UINT64  Data1
  )
{
  return HangDebugLogWrite (mHangDebugLog, Type, 0, Address, Data0, Data1);
}

/**
  Print a formatted message to the serial port when PcdHangDebugSerialEcho is set.
**/
VOID
EFIAPI
HangDebugEcho (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8    Buffer[256];
  UINTN    Length;
  VA_LIST  Marker;

  if (!PcdGetBool (PcdHangDebugSerialEcho)) {
    return;
  }

  Length = AsciiSPrint (Buffer, sizeof (Buffer), "[HangDebug] ");
  VA_START (Marker, Format);
  Length += AsciiVSPrint (Buffer + Length, sizeof (Buffer) - Length, Format, Marker);
  VA_END (Marker);
  SerialPortWrite ((UINT8 *)Buffer, Length);
}

STATIC
VOID
EchoEntry (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log,
  IN CONST HANG_DEBUG_LOG_ENTRY   *Entry
  )
{
  CHAR8  Line[200];

  HangDebugLogFormatEntry (Log, Entry, Line, sizeof (Line));
  HangDebugEcho ("  %a\n", Line);
}

STATIC
VOID
EchoPendingCalls (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  )
{
  UINT32  Pending[HANG_DEBUG_PENDING_MAX];
  UINTN   Count;
  UINTN   Index;

  Count = HangDebugLogFindPendingCalls (Log, HANG_DEBUG_PENDING_WINDOW, Pending, ARRAY_SIZE (Pending));
  HangDebugEcho ("%u call(s) without return, newest first:\n", Count);
  for (Index = 0; Index < Count; Index++) {
    EchoEntry (Log, HangDebugLogGetEntry (Log, Pending[Index]));
  }
}

STATIC
VOID
GetImageName (
  IN  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage,
  OUT CHAR8                      *Name,
  IN  UINTN                      NameSize
  )
{
  CHAR8                     *Pdb;
  CHAR8                     *Start;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_DEVICE_PATH_PROTOCOL  *Last;
  EFI_GUID                  *FileGuid;
  CHAR16                    *Path;
  CHAR16                    *PathStart;

  Pdb = PeCoffLoaderGetPdbPointer (LoadedImage->ImageBase);
  if (Pdb != NULL) {
    for (Start = Pdb; *Pdb != '\0'; Pdb++) {
      if ((*Pdb == '/') || (*Pdb == '\\')) {
        Start = Pdb + 1;
      }
    }

    for (Index = 0; Index < NameSize - 1 && Start[Index] != '\0' && Start[Index] != '.'; Index++) {
      Name[Index] = Start[Index];
    }

    Name[Index] = '\0';
    return;
  }

  Last = NULL;
  for (Node = LoadedImage->FilePath; Node != NULL && !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    Last = Node;
  }

  if (Last != NULL) {
    FileGuid = EfiGetNameGuidFromFwVolDevicePathNode ((MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Last);
    if (FileGuid != NULL) {
      AsciiSPrint (Name, NameSize, "%g", FileGuid);
      return;
    }

    if ((DevicePathType (Last) == MEDIA_DEVICE_PATH) && (DevicePathSubType (Last) == MEDIA_FILEPATH_DP)) {
      Path      = ((FILEPATH_DEVICE_PATH *)Last)->PathName;
      PathStart = Path;
      for ( ; *Path != L'\0'; Path++) {
        if ((*Path == L'\\') || (*Path == L'/')) {
          PathStart = Path + 1;
        }
      }

      for (Index = 0; Index < NameSize - 1 && PathStart[Index] != L'\0'; Index++) {
        Name[Index] = (CHAR8)PathStart[Index];
      }

      Name[Index] = '\0';
      return;
    }
  }

  AsciiStrCpyS (Name, NameSize, "Unknown");
}

STATIC
VOID
RecordLoadedImage (
  IN EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage
  )
{
  CHAR8  Name[HANG_DEBUG_IMAGE_NAME_SIZE];

  if ((LoadedImage == NULL) || (LoadedImage->ImageBase == NULL)) {
    return;
  }

  GetImageName (LoadedImage, Name, sizeof (Name));
  HangDebugLogAddImage (mHangDebugLog, (UINTN)LoadedImage->ImageBase, LoadedImage->ImageSize, Name);
}

/**
  Add the image behind an image handle to the image table.

  @param[in] ImageHandle  Image handle.

  @return Image base, or 0 if the handle is not an image.
**/
UINT64
HangDebugRecordImageHandle (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  EFI_STATUS                 Status;

  Status = mHangDebugOrgHandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) {
    return 0;
  }

  RecordLoadedImage (LoadedImage);
  return (UINTN)LoadedImage->ImageBase;
}

/**
  Refresh the image table from the debug image info table.

  Does not allocate memory, so it is safe on the ExitBootServices() path.
**/
VOID
HangDebugSnapshotDebugImageTable (
  VOID
  )
{
  EFI_DEBUG_IMAGE_INFO_TABLE_HEADER  *Table;
  EFI_STATUS                         Status;
  UINT32                             Index;

  Status = EfiGetSystemConfigurationTable (&gEfiDebugImageInfoTableGuid, (VOID **)&Table);
  if (EFI_ERROR (Status) || (Table->EfiDebugImageInfoTable == NULL)) {
    return;
  }

  for (Index = 0; Index < Table->TableSize; Index++) {
    if ((Table->EfiDebugImageInfoTable[Index].NormalImage != NULL) &&
        (Table->EfiDebugImageInfoTable[Index].NormalImage->ImageInfoType == EFI_DEBUG_IMAGE_INFO_TYPE_NORMAL))
    {
      RecordLoadedImage (Table->EfiDebugImageInfoTable[Index].NormalImage->LoadedImageProtocolInstance);
    }
  }
}

/**
  Refresh the image table from all loaded image protocol instances. This
  also catches SMM drivers, which have a loaded image protocol in the UEFI
  handle database but are not in the debug image info table.
**/
STATIC
VOID
SnapshotLoadedImages (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;
  EFI_STATUS  Status;

  HangDebugSnapshotDebugImageTable ();

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiLoadedImageProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    HangDebugRecordImageHandle (Handles[Index]);
  }

  FreePool (Handles);
}

/**
  Called by the ExitBootServices() hook before the original service runs.
**/
VOID
HangDebugOnExitBootServicesCall (
  VOID
  )
{
  mHangDebugLog->Flags |= HANG_DEBUG_FLAG_EBS_CALLED;
  HangDebugSnapshotDebugImageTable ();
  HangDebugRemoveRuntimeHooks ();
  if (!mExitBootServicesSeen) {
    mExitBootServicesSeen = TRUE;
    HangDebugEcho ("ExitBootServices called, only SMM sampling continues after this point\n");
  }
}

STATIC
VOID
EFIAPI
OnHeartbeat (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  Activity;
  UINT32  Threshold;

  Activity = mHangDebugLog->LastActivitySequence;
  if (Activity != mLastActivity) {
    mLastActivity   = Activity;
    mIdleHeartbeats = 0;
    mHangReported   = FALSE;
  } else {
    mIdleHeartbeats++;
  }

  HangDebugLog (HANG_DEBUG_TYPE_HEARTBEAT, 0, mHangDebugLog->WriteIndex - mLastHeartbeatWriteIndex, mIdleHeartbeats);
  mLastHeartbeatWriteIndex = mHangDebugLog->WriteIndex;

  Threshold = PcdGet32 (PcdHangDebugStallHeartbeats);
  if ((Threshold == 0) || (mIdleHeartbeats < Threshold) || mHangReported) {
    return;
  }

  //
  // Report once per idle period. The milestone counts as activity, so keep
  // it out of the idle tracking.
  //
  mHangReported = TRUE;
  HangDebugLog (HANG_DEBUG_TYPE_MILESTONE, 0, HANG_DEBUG_MILESTONE_STALL_DETECTED, mIdleHeartbeats);
  mLastActivity = mHangDebugLog->LastActivitySequence;

  HangDebugEcho ("No activity for %u heartbeats (waiting for input is also reported here)\n", mIdleHeartbeats);
  EchoPendingCalls (mHangDebugLog);
}

STATIC
EFI_STATUS
EFIAPI
OnStatusCode (
  IN EFI_STATUS_CODE_TYPE   CodeType,
  IN EFI_STATUS_CODE_VALUE  Value,
  IN UINT32                 Instance,
  IN EFI_GUID               *CallerId,
  IN EFI_STATUS_CODE_DATA   *Data
  )
{
  if ((CodeType & EFI_STATUS_CODE_TYPE_MASK) == EFI_DEBUG_CODE) {
    return EFI_SUCCESS;
  }

  HangDebugLog (HANG_DEBUG_TYPE_STATUS_CODE, 0, CodeType | LShiftU64 (Instance, 32), Value);

  //
  // This handler is boot time only. Unregister on the ExitBootServices
  // progress code, like StatusCodeHandlerRuntimeDxe does, so the status
  // codes reported inside ExitBootServices() are still logged.
  //
  if (((CodeType & EFI_STATUS_CODE_TYPE_MASK) == EFI_PROGRESS_CODE) &&
      (Value == (EFI_SOFTWARE_EFI_BOOT_SERVICE | EFI_SW_BS_PC_EXIT_BOOT_SERVICES)))
  {
    mRscHandler->Unregister (OnStatusCode);
  }

  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
OnRscHandlerInstalled (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  Status = gBS->LocateProtocol (&gEfiRscHandlerProtocolGuid, NULL, (VOID **)&mRscHandler);
  if (EFI_ERROR (Status)) {
    return;
  }

  gBS->CloseEvent (Event);
  Status = mRscHandler->Register (OnStatusCode, TPL_HIGH_LEVEL);
  DEBUG ((DEBUG_INFO, "HangDebugDxe: status code handler registered - %r\n", Status));
}

STATIC
VOID
EFIAPI
OnEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mHangDebugLog->Flags |= HANG_DEBUG_FLAG_END_OF_DXE;
  HangDebugLog (HANG_DEBUG_TYPE_MILESTONE, 0, HANG_DEBUG_MILESTONE_END_OF_DXE, 0);
  HangDebugEcho ("EndOfDxe\n");
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mHangDebugLog->Flags |= HANG_DEBUG_FLAG_READY_TO_BOOT;
  HangDebugLog (HANG_DEBUG_TYPE_MILESTONE, 0, HANG_DEBUG_MILESTONE_READY_TO_BOOT, 0);
  SnapshotLoadedImages ();
  HangDebugEcho ("ReadyToBoot, %u images recorded\n", mHangDebugLog->ImageCount);
}

STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HangDebugLog (HANG_DEBUG_TYPE_MILESTONE, 0, HANG_DEBUG_MILESTONE_EBS_EVENT, 0);
}

/**
  Keep a copy of the previous boot log and print a short summary of it.
**/
STATIC
VOID
SavePreviousLog (
  IN CONST HANG_DEBUG_LOG_HEADER  *Previous,
  IN UINTN                        Pages
  )
{
  EFI_PHYSICAL_ADDRESS   Address;
  HANG_DEBUG_LOG_HEADER  *Copy;
  EFI_STATUS             Status;
  UINT32                 Flags;

  Status = gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData, Pages, &Address);
  if (EFI_ERROR (Status)) {
    return;
  }

  Copy = (HANG_DEBUG_LOG_HEADER *)(UINTN)Address;
  CopyMem (Copy, Previous, Previous->BufferSize);
  Status = gBS->InstallConfigurationTable (&gHangDebugPreviousLogGuid, Copy);
  if (EFI_ERROR (Status)) {
    gBS->FreePages (Address, Pages);
    return;
  }

  Flags = Copy->Flags;
  HangDebugEcho (
    "Previous boot log (boot %u): %u entries, EndOfDxe=%u ReadyToBoot=%u EBS called=%u done=%u SMM=%u, %lu SMIs\n",
    Copy->BootCount,
    Copy->WriteIndex,
    (Flags & HANG_DEBUG_FLAG_END_OF_DXE) != 0,
    (Flags & HANG_DEBUG_FLAG_READY_TO_BOOT) != 0,
    (Flags & HANG_DEBUG_FLAG_EBS_CALLED) != 0,
    (Flags & HANG_DEBUG_FLAG_EBS_DONE) != 0,
    (Flags & HANG_DEBUG_FLAG_SMM_ATTACHED) != 0,
    Copy->SmiCount
    );
  EchoPendingCalls (Copy);
}

/**
  Allocate the log, reusing the pages of the previous boot when possible.
**/
STATIC
EFI_STATUS
AllocateLog (
  VOID
  )
{
  UINTN                 Pages;
  UINTN                 Size;
  EFI_PHYSICAL_ADDRESS  Previous;
  EFI_PHYSICAL_ADDRESS  Address;
  UINTN                 DataSize;
  UINT32                BootCount;
  BOOLEAN               PreviousSaved;
  EFI_STATUS            Status;

  Pages         = PcdGet32 (PcdHangDebugLogPages);
  Size          = EFI_PAGES_TO_SIZE (Pages);
  Previous      = 0;
  Address       = 0;
  BootCount     = 0;
  PreviousSaved = FALSE;

  DataSize = sizeof (Previous);
  Status   = gRT->GetVariable (HANG_DEBUG_LOG_ADDRESS_VARIABLE_NAME, &gHangDebugLogGuid, NULL, &DataSize, &Previous);
  if (EFI_ERROR (Status) || (DataSize != sizeof (Previous)) || ((Previous & EFI_PAGE_MASK) != 0)) {
    Previous = 0;
  }

  if (Previous != 0) {
    Address = Previous;
    Status  = gBS->AllocatePages (AllocateAddress, EfiReservedMemoryType, Pages, &Address);
    if (!EFI_ERROR (Status)) {
      if (HangDebugLogIsValid ((HANG_DEBUG_LOG_HEADER *)(UINTN)Address, Size)) {
        BootCount = ((HANG_DEBUG_LOG_HEADER *)(UINTN)Address)->BootCount + 1;
        SavePreviousLog ((HANG_DEBUG_LOG_HEADER *)(UINTN)Address, Pages);
        PreviousSaved = TRUE;
      } else {
        HangDebugEcho ("No valid log at 0x%lx (cold boot or memory cleared)\n", Address);
      }
    } else {
      HangDebugEcho ("Pages of the previous log at 0x%lx are in use - %r\n", Previous, Status);
      Address = 0;
    }
  }

  if (Address == 0) {
    Status = gBS->AllocatePages (AllocateAnyPages, EfiReservedMemoryType, Pages, &Address);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  mHangDebugLog = (HANG_DEBUG_LOG_HEADER *)(UINTN)Address;
  if (!HangDebugLogInitialize (mHangDebugLog, Size, PcdGet32 (PcdHangDebugImageMax), BootCount)) {
    gBS->FreePages (Address, Pages);
    mHangDebugLog = NULL;
    return EFI_BAD_BUFFER_SIZE;
  }

  if (PreviousSaved) {
    mHangDebugLog->Flags |= HANG_DEBUG_FLAG_PREVIOUS_LOG_SAVED;
  }

  if (Address != Previous) {
    Status = gRT->SetVariable (
                    HANG_DEBUG_LOG_ADDRESS_VARIABLE_NAME,
                    &gHangDebugLogGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
                    sizeof (Address),
                    &Address
                    );
    DEBUG ((DEBUG_INFO, "HangDebugDxe: save log address 0x%lx - %r\n", Address, Status));
  }

  return EFI_SUCCESS;
}

/**
  Entry point of HangDebugDxe.

  @param[in] ImageHandle  Image handle of this driver.
  @param[in] SystemTable  EFI system table.

  @retval EFI_SUCCESS  The log is running.
  @retval Others       The log buffer could not be set up.
**/
EFI_STATUS
EFIAPI
HangDebugDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;
  EFI_HANDLE  Handle;
  UINT64      Tsc;
  UINT32      HeartbeatMs;

  mHangDebugOrgHandleProtocol = gBS->HandleProtocol;

  Status = AllocateLog ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "HangDebugDxe: cannot allocate the log - %r\n", Status));
    return Status;
  }

  Tsc = AsmReadTsc ();
  gBS->Stall (10000);
  mHangDebugLog->TscFrequency = MultU64x32 (AsmReadTsc () - Tsc, 100);

  HangDebugLog (HANG_DEBUG_TYPE_MILESTONE, 0, HANG_DEBUG_MILESTONE_DXE_LOADED, 0);

  Status = gBS->InstallConfigurationTable (&gHangDebugLogGuid, mHangDebugLog);
  ASSERT_EFI_ERROR (Status);

  //
  // HangDebugSmm depends on this protocol, its interface is the log.
  //
  Handle = NULL;
  Status = gBS->InstallProtocolInterface (&Handle, &gHangDebugLogGuid, EFI_NATIVE_INTERFACE, mHangDebugLog);
  ASSERT_EFI_ERROR (Status);

  SnapshotLoadedImages ();
  HangDebugInstallHooks (PcdGet32 (PcdHangDebugHookMask));

  EfiCreateProtocolNotifyEvent (&gEfiRscHandlerProtocolGuid, TPL_CALLBACK, OnRscHandlerInstalled, NULL, &mRscHandlerRegistration);

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnEndOfDxe, NULL, &gEfiEndOfDxeEventGroupGuid, &Event);
  ASSERT_EFI_ERROR (Status);
  Status = EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &Event);
  ASSERT_EFI_ERROR (Status);
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBootServices, NULL, &gEfiEventExitBootServicesGuid, &Event);
  ASSERT_EFI_ERROR (Status);

  //
  // TPL_NOTIFY so the heartbeat still runs while code at TPL_CALLBACK spins.
  //
  HeartbeatMs = PcdGet32 (PcdHangDebugHeartbeatMs);
  if (HeartbeatMs != 0) {
    Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnHeartbeat, NULL, &Event);
    ASSERT_EFI_ERROR (Status);
    Status = gBS->SetTimer (Event, TimerPeriodic, MultU64x32 (HeartbeatMs, 10000));
    ASSERT_EFI_ERROR (Status);
  }

  HangDebugEcho (
    "Log at 0x%p, %u entries, boot %u, TSC %lu kHz, %u images\n",
    mHangDebugLog,
    mHangDebugLog->EntryCount,
    mHangDebugLog->BootCount,
    DivU64x32 (mHangDebugLog->TscFrequency, 1000),
    mHangDebugLog->ImageCount
    );

  return EFI_SUCCESS;
}
