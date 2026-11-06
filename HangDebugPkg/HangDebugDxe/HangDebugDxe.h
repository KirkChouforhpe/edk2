/** @file
  Internal definitions of HangDebugDxe.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef HANG_DEBUG_DXE_H_
#define HANG_DEBUG_DXE_H_

#include <PiDxe.h>

#include <Guid/DebugImageInfoTable.h>
#include <Guid/EventGroup.h>
#include <Guid/HangDebugLog.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/ReportStatusCodeHandler.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/HangDebugLogLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PeCoffGetEntryPointLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

//
// PcdHangDebugHookMask bits
//
#define HANG_DEBUG_HOOK_LOAD_IMAGE          BIT0
#define HANG_DEBUG_HOOK_START_IMAGE         BIT1
#define HANG_DEBUG_HOOK_CONNECT_CONTROLLER  BIT2
#define HANG_DEBUG_HOOK_DISCONNECT_CTRL     BIT3
#define HANG_DEBUG_HOOK_LOCATE_PROTOCOL     BIT4
#define HANG_DEBUG_HOOK_OPEN_PROTOCOL       BIT5
#define HANG_DEBUG_HOOK_HANDLE_PROTOCOL     BIT6
#define HANG_DEBUG_HOOK_INSTALL_PROTOCOL    BIT7
#define HANG_DEBUG_HOOK_WAIT_FOR_EVENT      BIT8
#define HANG_DEBUG_HOOK_STALL               BIT9
#define HANG_DEBUG_HOOK_ALLOCATE_PAGES      BIT10
#define HANG_DEBUG_HOOK_ALLOCATE_POOL       BIT11
#define HANG_DEBUG_HOOK_SIGNAL_EVENT        BIT12
#define HANG_DEBUG_HOOK_GET_VARIABLE        BIT16
#define HANG_DEBUG_HOOK_SET_VARIABLE        BIT17

extern HANG_DEBUG_LOG_HEADER  *mHangDebugLog;

///
/// HandleProtocol() before it was hooked, so internal lookups stay out of the log.
///
extern EFI_HANDLE_PROTOCOL  mHangDebugOrgHandleProtocol;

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
  );

/**
  Print a formatted message to the serial port when PcdHangDebugSerialEcho is set.
**/
VOID
EFIAPI
HangDebugEcho (
  IN CONST CHAR8  *Format,
  ...
  );

/**
  Add the image behind an image handle to the image table.

  @param[in] ImageHandle  Image handle.

  @return Image base, or 0 if the handle is not an image.
**/
UINT64
HangDebugRecordImageHandle (
  IN EFI_HANDLE  ImageHandle
  );

/**
  Refresh the image table from the debug image info table.

  Does not allocate memory, so it is safe on the ExitBootServices() path.
**/
VOID
HangDebugSnapshotDebugImageTable (
  VOID
  );

/**
  Hook the boot and runtime services selected by Mask.

  @param[in] Mask  PcdHangDebugHookMask value.
**/
VOID
HangDebugInstallHooks (
  IN UINT32  Mask
  );

/**
  Called by the ExitBootServices() hook before the original service runs.
**/
VOID
HangDebugOnExitBootServicesCall (
  VOID
  );

/**
  Remove the runtime services hooks.

  The hooks live in boot services code, so they must be gone before the OS
  calls runtime services.
**/
VOID
HangDebugRemoveRuntimeHooks (
  VOID
  );

#endif
