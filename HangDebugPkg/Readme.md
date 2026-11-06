# HangDebugPkg

A resident debug tool for boot hangs, for example a system that hangs while
the OS loader spins under the logo. It answers two questions:

1. Did the hang happen before or after `ExitBootServices()`?
2. Which call never returned, or where are the CPUs spinning?

## Modules

| Module | Type | Purpose |
|---|---|---|
| `HangDebugDxe` | DXE_DRIVER | Ring buffer log of boot services calls, status codes and milestones. Reports calls that never returned on the serial port. |
| `HangDebugSmm` | DXE_SMM_DRIVER | Samples RIP/RSP of every CPU from SMM. Keeps working after `ExitBootServices()` and while code spins with interrupts disabled. |
| `HangDebugDump` | UEFI_APPLICATION | Prints the current log, or the log of the previous boot, from the UEFI Shell. |
| `HangDebugLogLib` | BASE library | Lock free writer and parser of the log, shared by all modules. |

## How it works

- The log is one `EfiReservedMemoryType` buffer: writable from DXE and SMM,
  not reused by the OS. Its address is kept in the NV variable
  `HangDebugLogAddress`. On the next boot `HangDebugDxe` claims the same
  pages again. If the old log is still intact (warm reset, memory not
  cleared), it is published as the previous boot log before a new log
  starts, and a summary is printed on the serial port.
- Every hooked service writes one entry when it is called and one return
  entry that points back to the call. A call without a return entry is a
  call that never came back. The caller is stored as a return address and
  printed as `Image+Offset`.
- A `TPL_NOTIFY` heartbeat runs every second. After
  `PcdHangDebugStallHeartbeats` heartbeats without new activity it prints the
  pending calls. Waiting for a key press (Boot Manager, Shell) is reported
  too, this is expected.
- `HangDebugSmm` registers a root SMI handler. It counts all SMIs and takes a
  sample of every CPU at most once per `PcdHangDebugSmiSampleIntervalMs`. If
  the platform produces `EFI_SMM_PERIODIC_TIMER_DISPATCH2_PROTOCOL`, a
  periodic SMI keeps samples coming even when nothing else triggers an SMI.

## Adding it to a platform

DSC:

```
[LibraryClasses]
  HangDebugLogLib|HangDebugPkg/Library/HangDebugLogLib/HangDebugLogLib.inf

[Components]
  HangDebugPkg/HangDebugDxe/HangDebugDxe.inf
  HangDebugPkg/HangDebugSmm/HangDebugSmm.inf             # platforms with SMM
  HangDebugPkg/Application/HangDebugDump/HangDebugDump.inf
```

FDF, in the DXE FV:

```
INF  HangDebugPkg/HangDebugDxe/HangDebugDxe.inf
INF  HangDebugPkg/HangDebugSmm/HangDebugSmm.inf
```

`HangDebugDxe` needs the variable and metronome architectural protocols.
`HangDebugSmm` needs `HangDebugDxe` and `EFI_SMM_CPU_PROTOCOL`. Copy
`HangDebugDump.efi` to a USB stick or put it in the FV.

## Debugging a hang

1. Reproduce the hang. Watch the serial port for `[HangDebug]` lines.
2. Press the reset button (warm reset). A cold reset or power cycle loses
   the DRAM content, and so does a platform that clears memory at boot.
3. On the next boot, read the summary on the serial port, or run
   `HangDebugDump -p` in the Shell.

Reading the result:

| Observation | Meaning |
|---|---|
| `ExitBootServices called=0` | The hang is in firmware or in the OS loader before `ExitBootServices()`. Look at the pending calls. |
| A pending `ConnectCtrl`, `LocateProtocol`, `WaitForEvent`... | That call never returned. `from` shows the caller. |
| `ExitBootServices done=1` | Firmware handed over to the OS. Look at the SMI samples: RIPs outside the image table are in the OS loader or kernel. Then suspect ACPI (AML loops in `_INI`/`_STA`), SMI handlers, MTRRs or the memory map. |
| SMI count grows quickly, few other entries | SMI storm. |
| Heartbeats stop, no pending call | Something spins at `TPL_HIGH_LEVEL` or with interrupts disabled. Only SMI samples show where. |

`HangDebugDump` options:

```
HangDebugDump [-p] [-n <count>] [-a] [-i] [-s]
  -p          previous boot log
  -n <count>  newest <count> entries (default 64)
  -a          all entries still in the ring
  -i          image table
  -s          skip heartbeat and SMI sample entries
```

## PCDs

| PCD | Default | Meaning |
|---|---|---|
| `PcdHangDebugLogPages` | 64 | Log size in pages (about 6000 entries). |
| `PcdHangDebugImageMax` | 256 | Image records used to resolve addresses. |
| `PcdHangDebugHookMask` | `0x0003019F` | Hooked services, see `HangDebugPkg.dec`. `OpenProtocol`, `HandleProtocol`, `Stall` and the allocation services are off by default because they fill the ring quickly. |
| `PcdHangDebugHeartbeatMs` | 1000 | Heartbeat period, 0 disables it. |
| `PcdHangDebugStallHeartbeats` | 5 | Idle heartbeats before a hang report, 0 disables it. |
| `PcdHangDebugSerialEcho` | TRUE | Print milestones and hang reports on the serial port. |
| `PcdHangDebugSmiPeriod` | 1000000 | Periodic SMI period in 100 ns units. |
| `PcdHangDebugSmiSampleIntervalMs` | 100 | Minimum time between two SMI samples, 0 samples on every SMI. |

## Limitations

- Calls made inside DXE core do not go through the service tables and are
  not seen. Neither are calls from drivers that cached a service pointer
  before `HangDebugDxe` loaded.
- Only boot services, and the variable services before
  `ExitBootServices()`, are hooked. After `ExitBootServices()` only the SMM
  samples continue.
- The variable services hooks live in boot services code. They are removed
  in `ExitBootServices()`. If another driver hooked on top of them, they
  cannot be removed and a warning is printed.
- Without a periodic SMI source (OVMF has none), SMM samples are only taken
  when some other SMI happens.
- `HangDebugSmm` writes into a buffer that DXE allocated. It checks the
  buffer at load time and checks the log layout before each write, but it
  is a debug tool and must not ship in production firmware.
