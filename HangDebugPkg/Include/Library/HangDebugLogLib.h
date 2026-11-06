/** @file
  Lock free helpers to initialize, write and parse the HangDebug log.

  All functions only touch the log buffer, so they are safe at any TPL,
  inside SMM, and after ExitBootServices.

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef HANG_DEBUG_LOG_LIB_H_
#define HANG_DEBUG_LOG_LIB_H_

#include <Guid/HangDebugLog.h>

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
  );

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
  );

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
  );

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
  );

/**
  Get the sequence of the oldest entry still present in the ring.

  @param[in] Log  Log to read.

  @return Oldest sequence number, or 0 if the log is empty.
**/
UINT32
EFIAPI
HangDebugLogOldestSequence (
  IN CONST HANG_DEBUG_LOG_HEADER  *Log
  );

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
  );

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
  );

/**
  Get a short name of an entry type, ignoring HANG_DEBUG_TYPE_RETURN.

  @param[in] Type  HANG_DEBUG_TYPE_* value.

  @return ASCII name.
**/
CONST CHAR8 *
EFIAPI
HangDebugLogTypeName (
  IN UINT16  Type
  );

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
  );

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
  );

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
  );

#endif
