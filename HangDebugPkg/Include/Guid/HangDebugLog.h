/** @file
  Shared definitions of the HangDebug ring buffer log.

  The log lives in a single EfiReservedMemoryType buffer so that it is
  writable from both DXE and SMM, is not reclaimed by the OS, and normally
  survives a warm reset.

  Buffer layout:
    +------------------------------+  0
    | HANG_DEBUG_LOG_HEADER        |
    +------------------------------+  ImageOffset
    | HANG_DEBUG_IMAGE_RECORD[]    |  ImageMax records
    +------------------------------+  EntryOffset
    | HANG_DEBUG_LOG_ENTRY[]       |  EntryCount records (ring)
    +------------------------------+  BufferSize

  Copyright (c) 2026, Kirk Chou. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef HANG_DEBUG_LOG_H_
#define HANG_DEBUG_LOG_H_

///
/// GUID of the current boot log. Used as configuration table GUID, as the
/// GUID of the protocol published by HangDebugDxe (interface is the log
/// header), and as the vendor GUID of the NV variable holding the address.
///
#define HANG_DEBUG_LOG_GUID \
  { 0x380d4f04, 0xef70, 0x4f60, { 0xa5, 0x82, 0x42, 0xad, 0xc1, 0x6a, 0x85, 0xe3 } }

///
/// GUID of the configuration table holding a copy of the previous boot log.
///
#define HANG_DEBUG_PREVIOUS_LOG_GUID \
  { 0x90d67bd2, 0x453f, 0x4ae4, { 0x95, 0x3f, 0x88, 0xf9, 0x2a, 0xec, 0xba, 0xcb } }

#define HANG_DEBUG_LOG_ADDRESS_VARIABLE_NAME  L"HangDebugLogAddress"

#define HANG_DEBUG_LOG_SIGNATURE  SIGNATURE_32 ('H', 'D', 'B', 'G')
#define HANG_DEBUG_LOG_VERSION    1

//
// HANG_DEBUG_LOG_HEADER.Flags
//
#define HANG_DEBUG_FLAG_END_OF_DXE          BIT0
#define HANG_DEBUG_FLAG_READY_TO_BOOT       BIT1
#define HANG_DEBUG_FLAG_EBS_CALLED          BIT2
#define HANG_DEBUG_FLAG_EBS_DONE            BIT3
#define HANG_DEBUG_FLAG_SMM_ATTACHED        BIT4
#define HANG_DEBUG_FLAG_PERIODIC_SMI        BIT5
#define HANG_DEBUG_FLAG_PREVIOUS_LOG_SAVED  BIT6

//
// HANG_DEBUG_LOG_ENTRY.Type
//
// Hooked services log one entry when called and one entry, with
// HANG_DEBUG_TYPE_RETURN set, when they return. A call entry without a
// matching return entry is a call that never came back.
//
#define HANG_DEBUG_TYPE_RETURN  0x8000
#define HANG_DEBUG_TYPE_MASK    0x7FFF

#define HANG_DEBUG_TYPE_MILESTONE    0x0001 ///< Data0 = HANG_DEBUG_MILESTONE_*
#define HANG_DEBUG_TYPE_HEARTBEAT    0x0002 ///< Data0 = new entries since last heartbeat, Data1 = idle heartbeats
#define HANG_DEBUG_TYPE_STATUS_CODE  0x0003 ///< Data0 = CodeType | Instance << 32, Data1 = Value
#define HANG_DEBUG_TYPE_SMI_SAMPLE   0x0004 ///< Address = RIP, Data0 = RSP, Data1 = SMI count

//
// Boot services hooks. Address is always the return address in the caller.
// Return entries carry Data0 = EFI_STATUS, Data1 = sequence of the call entry.
//
#define HANG_DEBUG_TYPE_LOAD_IMAGE          0x0010 ///< Data0 = BootPolicy, Data1 = ParentImageHandle
#define HANG_DEBUG_TYPE_START_IMAGE         0x0011 ///< Data0 = ImageHandle, Data1 = ImageBase
#define HANG_DEBUG_TYPE_CONNECT_CONTROLLER  0x0012 ///< Data0 = ControllerHandle, Data1 = Recursive
#define HANG_DEBUG_TYPE_DISCONNECT_CTRL     0x0013 ///< Data0 = ControllerHandle, Data1 = DriverImageHandle
#define HANG_DEBUG_TYPE_LOCATE_PROTOCOL     0x0014 ///< Data0/Data1 = protocol GUID
#define HANG_DEBUG_TYPE_OPEN_PROTOCOL       0x0015 ///< Data0/Data1 = protocol GUID
#define HANG_DEBUG_TYPE_HANDLE_PROTOCOL     0x0016 ///< Data0/Data1 = protocol GUID
#define HANG_DEBUG_TYPE_INSTALL_PROTOCOL    0x0017 ///< Data0/Data1 = protocol GUID
#define HANG_DEBUG_TYPE_WAIT_FOR_EVENT      0x0018 ///< Data0 = NumberOfEvents
#define HANG_DEBUG_TYPE_STALL               0x0019 ///< Data0 = microseconds
#define HANG_DEBUG_TYPE_ALLOCATE_PAGES      0x001A ///< Data0 = AllocateType | MemoryType << 32, Data1 = pages
#define HANG_DEBUG_TYPE_ALLOCATE_POOL       0x001B ///< Data0 = PoolType, Data1 = size
#define HANG_DEBUG_TYPE_SIGNAL_EVENT        0x001C ///< Data0 = Event
#define HANG_DEBUG_TYPE_EXIT_BOOT_SERVICES  0x001D ///< Data0 = ImageHandle, Data1 = MapKey

//
// Runtime services hooks (boot time only, removed at ExitBootServices).
//
#define HANG_DEBUG_TYPE_GET_VARIABLE  0x0020 ///< Data0/Data1 = first 8 CHAR16 of the variable name
#define HANG_DEBUG_TYPE_SET_VARIABLE  0x0021 ///< Data0/Data1 = first 8 CHAR16 of the variable name

//
// HANG_DEBUG_TYPE_MILESTONE Data0 values
//
#define HANG_DEBUG_MILESTONE_DXE_LOADED      1
#define HANG_DEBUG_MILESTONE_END_OF_DXE      2
#define HANG_DEBUG_MILESTONE_READY_TO_BOOT   3
#define HANG_DEBUG_MILESTONE_EBS_EVENT       4
#define HANG_DEBUG_MILESTONE_SMM_ATTACHED    5
#define HANG_DEBUG_MILESTONE_PERIODIC_SMI    6
#define HANG_DEBUG_MILESTONE_STALL_DETECTED  7

#define HANG_DEBUG_IMAGE_NAME_SIZE  48

#pragma pack(1)

typedef struct {
  UINT64    ImageBase;
  UINT64    ImageSize;
  CHAR8     Name[HANG_DEBUG_IMAGE_NAME_SIZE];
} HANG_DEBUG_IMAGE_RECORD;

typedef struct {
  ///
  /// Global sequence number of this entry, starting from 1. Written last,
  /// so an entry whose Sequence does not match its slot is incomplete.
  ///
  volatile UINT32    Sequence;
  UINT16             Type;
  UINT16             Cpu;
  UINT64             Tsc;
  UINT64             Address;
  UINT64             Data0;
  UINT64             Data1;
} HANG_DEBUG_LOG_ENTRY;

typedef struct {
  UINT32             Signature;
  UINT32             Version;
  UINT32             BufferSize;
  UINT32             HeaderSize;
  UINT32             ImageOffset;
  UINT32             ImageMax;
  volatile UINT32    ImageCount;
  UINT32             EntryOffset;
  UINT32             EntrySize;
  UINT32             EntryCount;
  ///
  /// Number of entries ever written. The next entry gets sequence
  /// WriteIndex + 1 and goes to slot WriteIndex % EntryCount.
  ///
  volatile UINT32    WriteIndex;
  ///
  /// Sequence of the last entry that is not a heartbeat or SMI sample.
  ///
  volatile UINT32    LastActivitySequence;
  volatile UINT32    Flags;
  ///
  /// Incremented each time the buffer is reused across a reset.
  ///
  UINT32             BootCount;
  UINT64             TscFrequency;
  UINT64             BootTsc;
  volatile UINT64    SmiCount;
} HANG_DEBUG_LOG_HEADER;

#pragma pack()

extern EFI_GUID  gHangDebugLogGuid;
extern EFI_GUID  gHangDebugPreviousLogGuid;

#endif
