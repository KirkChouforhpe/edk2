/** @file
  Boot and runtime services hooks of HangDebugDxe.

  Every hook logs one entry before calling the original service and one
  return entry after it. The return entry points back to the call entry, so
  a call that never returned is easy to find.

  Calls made by DXE core itself do not go through the service tables and
  are not seen. Drivers that cached a service pointer before HangDebugDxe
  loaded are not seen either.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "HangDebugDxe.h"

#define LOG_CALL(Type, Data0, Data1) \
  HangDebugLog ((Type), (UINT64)(UINTN)RETURN_ADDRESS (0), (UINT64)(Data0), (UINT64)(Data1))

#define LOG_RETURN(Type, Status, CallSequence) \
  HangDebugLog ((Type) | HANG_DEBUG_TYPE_RETURN, (UINT64)(UINTN)RETURN_ADDRESS (0), (UINT64)(Status), (CallSequence))

EFI_HANDLE_PROTOCOL  mHangDebugOrgHandleProtocol;

STATIC EFI_IMAGE_LOAD                  mOrgLoadImage;
STATIC EFI_IMAGE_START                 mOrgStartImage;
STATIC EFI_CONNECT_CONTROLLER          mOrgConnectController;
STATIC EFI_DISCONNECT_CONTROLLER       mOrgDisconnectController;
STATIC EFI_LOCATE_PROTOCOL             mOrgLocateProtocol;
STATIC EFI_OPEN_PROTOCOL               mOrgOpenProtocol;
STATIC EFI_INSTALL_PROTOCOL_INTERFACE  mOrgInstallProtocolInterface;
STATIC EFI_WAIT_FOR_EVENT              mOrgWaitForEvent;
STATIC EFI_STALL                       mOrgStall;
STATIC EFI_ALLOCATE_PAGES              mOrgAllocatePages;
STATIC EFI_ALLOCATE_POOL               mOrgAllocatePool;
STATIC EFI_SIGNAL_EVENT                mOrgSignalEvent;
STATIC EFI_EXIT_BOOT_SERVICES          mOrgExitBootServices;
STATIC EFI_GET_VARIABLE                mOrgGetVariable;
STATIC EFI_SET_VARIABLE                mOrgSetVariable;

STATIC
VOID
PackGuid (
  IN  CONST EFI_GUID  *Guid,
  OUT UINT64          *Data
  )
{
  Data[0] = 0;
  Data[1] = 0;
  if (Guid != NULL) {
    CopyMem (Data, Guid, sizeof (EFI_GUID));
  }
}

STATIC
VOID
PackName (
  IN  CONST CHAR16  *Name,
  OUT UINT64        *Data
  )
{
  UINTN  Index;

  Data[0] = 0;
  Data[1] = 0;
  if (Name == NULL) {
    return;
  }

  for (Index = 0; Index < sizeof (UINT64) * 2 / sizeof (CHAR16) && Name[Index] != L'\0'; Index++) {
    ((CHAR16 *)Data)[Index] = Name[Index];
  }
}

STATIC
EFI_STATUS
EFIAPI
HookLoadImage (
  IN  BOOLEAN                   BootPolicy,
  IN  EFI_HANDLE                ParentImageHandle,
  IN  EFI_DEVICE_PATH_PROTOCOL  *DevicePath   OPTIONAL,
  IN  VOID                      *SourceBuffer OPTIONAL,
  IN  UINTN                     SourceSize,
  OUT EFI_HANDLE                *ImageHandle
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_LOAD_IMAGE, BootPolicy, (UINTN)ParentImageHandle);
  Status   = mOrgLoadImage (BootPolicy, ParentImageHandle, DevicePath, SourceBuffer, SourceSize, ImageHandle);
  if (!EFI_ERROR (Status) && (ImageHandle != NULL)) {
    HangDebugRecordImageHandle (*ImageHandle);
  }

  LOG_RETURN (HANG_DEBUG_TYPE_LOAD_IMAGE, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookStartImage (
  IN  EFI_HANDLE  ImageHandle,
  OUT UINTN       *ExitDataSize,
  OUT CHAR16      **ExitData    OPTIONAL
  )
{
  UINT32                         Sequence;
  UINT64                         ImageBase;
  CONST HANG_DEBUG_IMAGE_RECORD  *Image;
  EFI_STATUS                     Status;

  ImageBase = HangDebugRecordImageHandle (ImageHandle);
  Sequence  = LOG_CALL (HANG_DEBUG_TYPE_START_IMAGE, (UINTN)ImageHandle, ImageBase);
  Image     = HangDebugLogFindImage (mHangDebugLog, ImageBase);
  HangDebugEcho ("StartImage %a (base 0x%lx)\n", (Image != NULL) ? Image->Name : "?", ImageBase);
  Status = mOrgStartImage (ImageHandle, ExitDataSize, ExitData);
  LOG_RETURN (HANG_DEBUG_TYPE_START_IMAGE, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookConnectController (
  IN  EFI_HANDLE                ControllerHandle,
  IN  EFI_HANDLE                *DriverImageHandle    OPTIONAL,
  IN  EFI_DEVICE_PATH_PROTOCOL  *RemainingDevicePath  OPTIONAL,
  IN  BOOLEAN                   Recursive
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_CONNECT_CONTROLLER, (UINTN)ControllerHandle, Recursive);
  Status   = mOrgConnectController (ControllerHandle, DriverImageHandle, RemainingDevicePath, Recursive);
  LOG_RETURN (HANG_DEBUG_TYPE_CONNECT_CONTROLLER, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookDisconnectController (
  IN  EFI_HANDLE  ControllerHandle,
  IN  EFI_HANDLE  DriverImageHandle  OPTIONAL,
  IN  EFI_HANDLE  ChildHandle        OPTIONAL
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_DISCONNECT_CTRL, (UINTN)ControllerHandle, (UINTN)DriverImageHandle);
  Status   = mOrgDisconnectController (ControllerHandle, DriverImageHandle, ChildHandle);
  LOG_RETURN (HANG_DEBUG_TYPE_DISCONNECT_CTRL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookLocateProtocol (
  IN  EFI_GUID  *Protocol,
  IN  VOID      *Registration OPTIONAL,
  OUT VOID      **Interface
  )
{
  UINT64      Data[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackGuid (Protocol, Data);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_LOCATE_PROTOCOL, Data[0], Data[1]);
  Status   = mOrgLocateProtocol (Protocol, Registration, Interface);
  LOG_RETURN (HANG_DEBUG_TYPE_LOCATE_PROTOCOL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookOpenProtocol (
  IN  EFI_HANDLE  Handle,
  IN  EFI_GUID    *Protocol,
  OUT VOID        **Interface  OPTIONAL,
  IN  EFI_HANDLE  AgentHandle,
  IN  EFI_HANDLE  ControllerHandle,
  IN  UINT32      Attributes
  )
{
  UINT64      Data[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackGuid (Protocol, Data);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_OPEN_PROTOCOL, Data[0], Data[1]);
  Status   = mOrgOpenProtocol (Handle, Protocol, Interface, AgentHandle, ControllerHandle, Attributes);
  LOG_RETURN (HANG_DEBUG_TYPE_OPEN_PROTOCOL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookHandleProtocol (
  IN  EFI_HANDLE  Handle,
  IN  EFI_GUID    *Protocol,
  OUT VOID        **Interface
  )
{
  UINT64      Data[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackGuid (Protocol, Data);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_HANDLE_PROTOCOL, Data[0], Data[1]);
  Status   = mHangDebugOrgHandleProtocol (Handle, Protocol, Interface);
  LOG_RETURN (HANG_DEBUG_TYPE_HANDLE_PROTOCOL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookInstallProtocolInterface (
  IN OUT EFI_HANDLE          *Handle,
  IN     EFI_GUID            *Protocol,
  IN     EFI_INTERFACE_TYPE  InterfaceType,
  IN     VOID                *Interface
  )
{
  UINT64      Data[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackGuid (Protocol, Data);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_INSTALL_PROTOCOL, Data[0], Data[1]);
  Status   = mOrgInstallProtocolInterface (Handle, Protocol, InterfaceType, Interface);
  LOG_RETURN (HANG_DEBUG_TYPE_INSTALL_PROTOCOL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookWaitForEvent (
  IN  UINTN      NumberOfEvents,
  IN  EFI_EVENT  *Event,
  OUT UINTN      *Index
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_WAIT_FOR_EVENT, NumberOfEvents, (Event != NULL) ? (UINTN)Event[0] : 0);
  Status   = mOrgWaitForEvent (NumberOfEvents, Event, Index);
  LOG_RETURN (HANG_DEBUG_TYPE_WAIT_FOR_EVENT, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookStall (
  IN  UINTN  Microseconds
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_STALL, Microseconds, 0);
  Status   = mOrgStall (Microseconds);
  LOG_RETURN (HANG_DEBUG_TYPE_STALL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookAllocatePages (
  IN     EFI_ALLOCATE_TYPE     Type,
  IN     EFI_MEMORY_TYPE       MemoryType,
  IN     UINTN                 Pages,
  IN OUT EFI_PHYSICAL_ADDRESS  *Memory
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_ALLOCATE_PAGES, (UINT32)Type | LShiftU64 ((UINT32)MemoryType, 32), Pages);
  Status   = mOrgAllocatePages (Type, MemoryType, Pages, Memory);
  LOG_RETURN (HANG_DEBUG_TYPE_ALLOCATE_PAGES, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookAllocatePool (
  IN  EFI_MEMORY_TYPE  PoolType,
  IN  UINTN            Size,
  OUT VOID             **Buffer
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_ALLOCATE_POOL, PoolType, Size);
  Status   = mOrgAllocatePool (PoolType, Size, Buffer);
  LOG_RETURN (HANG_DEBUG_TYPE_ALLOCATE_POOL, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookSignalEvent (
  IN  EFI_EVENT  Event
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  Sequence = LOG_CALL (HANG_DEBUG_TYPE_SIGNAL_EVENT, (UINTN)Event, 0);
  Status   = mOrgSignalEvent (Event);
  LOG_RETURN (HANG_DEBUG_TYPE_SIGNAL_EVENT, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookExitBootServices (
  IN  EFI_HANDLE  ImageHandle,
  IN  UINTN       MapKey
  )
{
  UINT32      Sequence;
  EFI_STATUS  Status;

  //
  // Nothing on this path may allocate memory, or MapKey would go stale.
  //
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_EXIT_BOOT_SERVICES, (UINTN)ImageHandle, MapKey);
  HangDebugOnExitBootServicesCall ();
  Status = mOrgExitBootServices (ImageHandle, MapKey);
  LOG_RETURN (HANG_DEBUG_TYPE_EXIT_BOOT_SERVICES, Status, Sequence);
  if (!EFI_ERROR (Status)) {
    mHangDebugLog->Flags |= HANG_DEBUG_FLAG_EBS_DONE;
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookGetVariable (
  IN     CHAR16    *VariableName,
  IN     EFI_GUID  *VendorGuid,
  OUT    UINT32    *Attributes OPTIONAL,
  IN OUT UINTN     *DataSize,
  OUT    VOID      *Data       OPTIONAL
  )
{
  UINT64      Name[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackName (VariableName, Name);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_GET_VARIABLE, Name[0], Name[1]);
  Status   = mOrgGetVariable (VariableName, VendorGuid, Attributes, DataSize, Data);
  LOG_RETURN (HANG_DEBUG_TYPE_GET_VARIABLE, Status, Sequence);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HookSetVariable (
  IN  CHAR16    *VariableName,
  IN  EFI_GUID  *VendorGuid,
  IN  UINT32    Attributes,
  IN  UINTN     DataSize,
  IN  VOID      *Data
  )
{
  UINT64      Name[2];
  UINT32      Sequence;
  EFI_STATUS  Status;

  PackName (VariableName, Name);
  Sequence = LOG_CALL (HANG_DEBUG_TYPE_SET_VARIABLE, Name[0], Name[1]);
  Status   = mOrgSetVariable (VariableName, VendorGuid, Attributes, DataSize, Data);
  LOG_RETURN (HANG_DEBUG_TYPE_SET_VARIABLE, Status, Sequence);
  return Status;
}

#define HOOK(Mask, Bit, Table, Field, Org, Hook) \
  do {                                           \
    if (((Mask) & (Bit)) != 0) {                 \
      Org            = (Table)->Field;           \
      (Table)->Field = Hook;                     \
    }                                            \
  } while (FALSE)

STATIC
VOID
UpdateTableCrc (
  IN OUT EFI_TABLE_HEADER  *Header
  )
{
  Header->CRC32 = 0;
  gBS->CalculateCrc32 (Header, Header->HeaderSize, &Header->CRC32);
}

/**
  Hook the boot and runtime services selected by Mask.

  @param[in] Mask  PcdHangDebugHookMask value.
**/
VOID
HangDebugInstallHooks (
  IN UINT32  Mask
  )
{
  EFI_TPL  OldTpl;

  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);

  mHangDebugOrgHandleProtocol = gBS->HandleProtocol;
  if ((Mask & HANG_DEBUG_HOOK_HANDLE_PROTOCOL) != 0) {
    gBS->HandleProtocol = HookHandleProtocol;
  }

  HOOK (Mask, HANG_DEBUG_HOOK_LOAD_IMAGE, gBS, LoadImage, mOrgLoadImage, HookLoadImage);
  HOOK (Mask, HANG_DEBUG_HOOK_START_IMAGE, gBS, StartImage, mOrgStartImage, HookStartImage);
  HOOK (Mask, HANG_DEBUG_HOOK_CONNECT_CONTROLLER, gBS, ConnectController, mOrgConnectController, HookConnectController);
  HOOK (Mask, HANG_DEBUG_HOOK_DISCONNECT_CTRL, gBS, DisconnectController, mOrgDisconnectController, HookDisconnectController);
  HOOK (Mask, HANG_DEBUG_HOOK_LOCATE_PROTOCOL, gBS, LocateProtocol, mOrgLocateProtocol, HookLocateProtocol);
  HOOK (Mask, HANG_DEBUG_HOOK_OPEN_PROTOCOL, gBS, OpenProtocol, mOrgOpenProtocol, HookOpenProtocol);
  HOOK (Mask, HANG_DEBUG_HOOK_INSTALL_PROTOCOL, gBS, InstallProtocolInterface, mOrgInstallProtocolInterface, HookInstallProtocolInterface);
  HOOK (Mask, HANG_DEBUG_HOOK_WAIT_FOR_EVENT, gBS, WaitForEvent, mOrgWaitForEvent, HookWaitForEvent);
  HOOK (Mask, HANG_DEBUG_HOOK_STALL, gBS, Stall, mOrgStall, HookStall);
  HOOK (Mask, HANG_DEBUG_HOOK_ALLOCATE_PAGES, gBS, AllocatePages, mOrgAllocatePages, HookAllocatePages);
  HOOK (Mask, HANG_DEBUG_HOOK_ALLOCATE_POOL, gBS, AllocatePool, mOrgAllocatePool, HookAllocatePool);
  HOOK (Mask, HANG_DEBUG_HOOK_SIGNAL_EVENT, gBS, SignalEvent, mOrgSignalEvent, HookSignalEvent);
  mOrgExitBootServices  = gBS->ExitBootServices;
  gBS->ExitBootServices = HookExitBootServices;
  UpdateTableCrc (&gBS->Hdr);

  HOOK (Mask, HANG_DEBUG_HOOK_GET_VARIABLE, gRT, GetVariable, mOrgGetVariable, HookGetVariable);
  HOOK (Mask, HANG_DEBUG_HOOK_SET_VARIABLE, gRT, SetVariable, mOrgSetVariable, HookSetVariable);
  UpdateTableCrc (&gRT->Hdr);

  gBS->RestoreTPL (OldTpl);
}

/**
  Remove the runtime services hooks.

  The hooks live in boot services code, so they must be gone before the OS
  calls runtime services.
**/
VOID
HangDebugRemoveRuntimeHooks (
  VOID
  )
{
  if ((mOrgGetVariable != NULL) && (gRT->GetVariable == HookGetVariable)) {
    gRT->GetVariable = mOrgGetVariable;
    mOrgGetVariable  = NULL;
  }

  if ((mOrgSetVariable != NULL) && (gRT->SetVariable == HookSetVariable)) {
    gRT->SetVariable = mOrgSetVariable;
    mOrgSetVariable  = NULL;
  }

  //
  // If another driver hooked on top of us, our hook stays in its chain.
  // Report it, the OS would then call into freed boot services code.
  //
  if ((mOrgGetVariable != NULL) || (mOrgSetVariable != NULL)) {
    HangDebugEcho ("WARNING: variable services re-hooked by another driver, cannot unhook\n");
  }

  UpdateTableCrc (&gRT->Hdr);
}
