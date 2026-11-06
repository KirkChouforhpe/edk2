/** @file
  HangDebugSmm: sample the instruction pointer of every CPU from SMM.

  A root SMI handler counts every SMI and, at most once per
  PcdHangDebugSmiSampleIntervalMs, writes the RIP and RSP saved in each
  CPU's SMM save state into the log produced by HangDebugDxe. When the
  platform produces the periodic timer dispatch protocol, a periodic SMI
  makes sure samples keep coming, so a hang is visible even
    - after ExitBootServices, while the OS loader or kernel runs,
    - while DXE code spins at TPL_HIGH_LEVEL or with interrupts disabled.

  A fast rising SMI count with few other entries points at an SMI storm.

  This is a debug tool: SMM writes into a buffer that DXE allocated. The
  buffer is checked once at load time, and the log geometry is checked
  before each write, but do not ship this driver in production firmware.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiSmm.h>

#include <Guid/HangDebugLog.h>
#include <Protocol/SmmCpu.h>
#include <Protocol/SmmPeriodicTimerDispatch2.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HangDebugLogLib.h>
#include <Library/PcdLib.h>
#include <Library/SmmMemLib.h>
#include <Library/SmmServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC HANG_DEBUG_LOG_HEADER  *mLog;
STATIC HANG_DEBUG_LOG_HEADER  mGeometry;
STATIC EFI_SMM_CPU_PROTOCOL   *mSmmCpu;
STATIC UINT64                 mSampleIntervalTsc;
STATIC UINT64                 mLastSampleTsc;
STATIC VOID                   *mPeriodicTimerRegistration;

/**
  Check that nobody outside SMM moved the log since it was validated, so
  the writes stay inside the buffer that was checked at load time.
**/
STATIC
BOOLEAN
IsLogUnchanged (
  VOID
  )
{
  return (BOOLEAN)((mLog->Signature == HANG_DEBUG_LOG_SIGNATURE) &&
                   (mLog->BufferSize == mGeometry.BufferSize) &&
                   (mLog->EntryOffset == mGeometry.EntryOffset) &&
                   (mLog->EntrySize == mGeometry.EntrySize) &&
                   (mLog->EntryCount == mGeometry.EntryCount));
}

STATIC
VOID
SampleCpus (
  VOID
  )
{
  UINT64      Now;
  UINT64      Rip;
  UINT64      Rsp;
  UINTN       Index;
  EFI_STATUS  Status;

  Now = AsmReadTsc ();
  if ((mSampleIntervalTsc != 0) && (mLastSampleTsc != 0) && (Now - mLastSampleTsc < mSampleIntervalTsc)) {
    return;
  }

  mLastSampleTsc = Now;
  for (Index = 0; Index < gSmst->NumberOfCpus; Index++) {
    Rip    = 0;
    Rsp    = 0;
    Status = mSmmCpu->ReadSaveState (mSmmCpu, sizeof (Rip), EFI_SMM_SAVE_STATE_REGISTER_RIP, Index, &Rip);
    if (EFI_ERROR (Status)) {
      continue;
    }

    mSmmCpu->ReadSaveState (mSmmCpu, sizeof (Rsp), EFI_SMM_SAVE_STATE_REGISTER_RSP, Index, &Rsp);
    HangDebugLogWrite (mLog, HANG_DEBUG_TYPE_SMI_SAMPLE, (UINT16)Index, Rip, Rsp, mLog->SmiCount);
  }
}

/**
  Root SMI handler, runs on every SMI.

  @retval EFI_WARN_INTERRUPT_SOURCE_PENDING  This handler never quiesces a source.
**/
STATIC
EFI_STATUS
EFIAPI
RootSmiHandler (
  IN     EFI_HANDLE  DispatchHandle,
  IN     CONST VOID  *Context        OPTIONAL,
  IN OUT VOID        *CommBuffer     OPTIONAL,
  IN OUT UINTN       *CommBufferSize OPTIONAL
  )
{
  if (IsLogUnchanged ()) {
    mLog->SmiCount++;
    SampleCpus ();
  }

  return EFI_WARN_INTERRUPT_SOURCE_PENDING;
}

/**
  Periodic timer SMI handler. It only exists to make SMIs happen, the root
  handler takes the samples.

  @retval EFI_SUCCESS  Always.
**/
STATIC
EFI_STATUS
EFIAPI
PeriodicSmiHandler (
  IN     EFI_HANDLE  DispatchHandle,
  IN     CONST VOID  *Context        OPTIONAL,
  IN OUT VOID        *CommBuffer     OPTIONAL,
  IN OUT UINTN       *CommBufferSize OPTIONAL
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
RegisterPeriodicSmi (
  IN EFI_SMM_PERIODIC_TIMER_DISPATCH2_PROTOCOL  *Dispatch
  )
{
  EFI_SMM_PERIODIC_TIMER_REGISTER_CONTEXT  Context;
  UINT64                                   *Interval;
  UINT64                                   Chosen;
  EFI_HANDLE                               Handle;
  EFI_STATUS                               Status;

  //
  // Intervals come longest first. Take the longest one that is not longer
  // than the requested period, or the shortest one if all are longer.
  //
  Context.Period = PcdGet64 (PcdHangDebugSmiPeriod);
  Chosen         = 0;
  Interval       = NULL;
  while (TRUE) {
    Status = Dispatch->GetNextShorterInterval (Dispatch, &Interval);
    if (EFI_ERROR (Status) || (Interval == NULL)) {
      break;
    }

    Chosen = *Interval;
    if (Chosen <= Context.Period) {
      break;
    }
  }

  if (Chosen == 0) {
    return EFI_UNSUPPORTED;
  }

  Context.SmiTickInterval = Chosen;
  Status                  = Dispatch->Register (Dispatch, PeriodicSmiHandler, &Context, &Handle);
  if (!EFI_ERROR (Status)) {
    mLog->Flags |= HANG_DEBUG_FLAG_PERIODIC_SMI;
    HangDebugLogWrite (
      mLog,
      HANG_DEBUG_TYPE_MILESTONE,
      (UINT16)gSmst->CurrentlyExecutingCpu,
      0,
      HANG_DEBUG_MILESTONE_PERIODIC_SMI,
      Chosen
      );
  }

  DEBUG ((DEBUG_INFO, "HangDebugSmm: periodic SMI every %lu00 ns - %r\n", Chosen, Status));
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
OnPeriodicTimerDispatch (
  IN CONST EFI_GUID  *Protocol,
  IN VOID            *Interface,
  IN EFI_HANDLE      Handle
  )
{
  RegisterPeriodicSmi ((EFI_SMM_PERIODIC_TIMER_DISPATCH2_PROTOCOL *)Interface);
  gSmst->SmmRegisterProtocolNotify (&gEfiSmmPeriodicTimerDispatch2ProtocolGuid, NULL, &mPeriodicTimerRegistration);
  return EFI_SUCCESS;
}

/**
  Entry point of HangDebugSmm.

  @param[in] ImageHandle  Image handle of this driver.
  @param[in] SystemTable  EFI system table.

  @retval EFI_SUCCESS  Sampling is set up.
  @retval Others       The log of HangDebugDxe is not usable.
**/
EFI_STATUS
EFIAPI
HangDebugSmmEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  HANG_DEBUG_LOG_HEADER                      *Log;
  EFI_SMM_PERIODIC_TIMER_DISPATCH2_PROTOCOL  *Dispatch;
  EFI_HANDLE                                 Handle;
  EFI_STATUS                                 Status;

  //
  // The depex makes sure HangDebugDxe already published the log. Only
  // the entry point may use boot services.
  //
  Status = gBS->LocateProtocol (&gHangDebugLogGuid, NULL, (VOID **)&Log);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!SmmIsBufferOutsideSmmValid ((UINTN)Log, sizeof (*Log)) ||
      !SmmIsBufferOutsideSmmValid ((UINTN)Log, Log->BufferSize))
  {
    DEBUG ((DEBUG_ERROR, "HangDebugSmm: log at 0x%p overlaps SMRAM\n", Log));
    return EFI_SECURITY_VIOLATION;
  }

  CopyMem (&mGeometry, Log, sizeof (mGeometry));
  if (!HangDebugLogIsValid (&mGeometry, mGeometry.BufferSize) ||
      !HangDebugLogIsValid (Log, mGeometry.BufferSize))
  {
    return EFI_VOLUME_CORRUPTED;
  }

  Status = gSmst->SmmLocateProtocol (&gEfiSmmCpuProtocolGuid, NULL, (VOID **)&mSmmCpu);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mLog               = Log;
  mSampleIntervalTsc = DivU64x32 (MultU64x32 (mGeometry.TscFrequency, PcdGet32 (PcdHangDebugSmiSampleIntervalMs)), 1000);

  Status = gSmst->SmiHandlerRegister (RootSmiHandler, NULL, &Handle);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mLog->Flags |= HANG_DEBUG_FLAG_SMM_ATTACHED;
  HangDebugLogWrite (
    mLog,
    HANG_DEBUG_TYPE_MILESTONE,
    (UINT16)gSmst->CurrentlyExecutingCpu,
    0,
    HANG_DEBUG_MILESTONE_SMM_ATTACHED,
    gSmst->NumberOfCpus
    );

  Status = gSmst->SmmLocateProtocol (&gEfiSmmPeriodicTimerDispatch2ProtocolGuid, NULL, (VOID **)&Dispatch);
  if (!EFI_ERROR (Status)) {
    RegisterPeriodicSmi (Dispatch);
  } else {
    gSmst->SmmRegisterProtocolNotify (&gEfiSmmPeriodicTimerDispatch2ProtocolGuid, OnPeriodicTimerDispatch, &mPeriodicTimerRegistration);
  }

  DEBUG ((DEBUG_INFO, "HangDebugSmm: attached to log at 0x%p, %u CPUs\n", mLog, gSmst->NumberOfCpus));
  return EFI_SUCCESS;
}
