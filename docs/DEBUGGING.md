# Debugging the service

A service is awkward to debug. Windows starts it in session 0, with no console
and under its own account, and the SCM kills it if it does not respond in time.
This template has four ways in, from easiest to most realistic.

| Situation | Use |
|---|---|
| Developing logic | [Console mode in Visual Studio](#1-console-mode-f5) |
| Bug only happens as a real service | [Attach to the running service](#2-attach-to-the-running-service) |
| Bug happens during startup | [`--wait-for-debugger`](#3-debug-startup---wait-for-debugger) |
| Crash in the field | [Crash dumps + WinDbg](#4-crash-dumps-and-windbg) |
| Hang during stop | [ProcDump snapshot](#5-other-tools) |

> **GDB?** GDB debugs Linux and MinGW binaries. This project is built with MSVC
> and produces PDB symbols. The Windows equivalents are the Visual Studio
> debugger and **WinDbg** (and `cdb`, its console version). Concepts carry over:
> `bt` ≈ `k`, `info threads` ≈ `~`, `break` ≈ `bp`, `continue` ≈ `g`.

PDBs are produced for **Debug and Release** (`/Zi` + `/DEBUG`), so release
crash dumps are readable. Keep the `.pdb` that matches each `.exe` you ship:
CI uploads both.

---

## 1. Console mode (F5)

The same `ServiceRunner` state machine runs without the SCM:

```powershell
winsvc --console                       # Ctrl+C = stop, Ctrl+Break = pause/continue
winsvc --console --slow-stop 3000      # watch STOP_PENDING handling
```

In Visual Studio (`File > Open > CMake...` or open the generated `.sln`),
`winsvc` is already the startup project and its debugger arguments are
`--console` (set in `CMakeLists.txt`), so **F5 just works**.

Limits: console mode does not receive power or session events. Those come only
from the SCM. It runs as **you**, not as `NT SERVICE\WinSvcTemplate`, so ACL
problems do not show up here. If the normal log folder is not writable (not
elevated, or the service is running and holds the file), it logs to
`%TEMP%\WinSvcTemplate\logs` and says so.

## 2. Attach to the running service

From an **elevated** Visual Studio: `Debug > Attach to Process`, tick
*Show processes from all users*, pick `winsvc.exe`.

With WinDbg (elevated):

```text
windbgx -pn winsvc.exe
```

Useful commands once attached:

```text
.sympath+ E:\path\to\build\vs2022-x64\Debug   ; our PDBs
.reload /f
~*kc            ; every thread's stack. Expect:
                ;   main thread   -> StartServiceCtrlDispatcherW (waiting for controls)
                ;   ServiceMain   -> ControlQueue::WaitPop (SleepConditionVariableSRW)
                ;   worker        -> Worker::RunLoop -> WaitForMultipleObjects
bm winsvc!*HandlerEx*    ; break on every control (try: winsvc pause in another prompt)
g               ; continue
!handle 0 f Event        ; our stop/wake/exited events
.detach         ; IMPORTANT: 'q' would terminate the service; .detach (or qd) leaves it running
```

While you sit at a breakpoint, the SCM still expects the service to respond.
A `winsvc stop` issued meanwhile will time out. That is expected.

## 3. Debug startup: `--wait-for-debugger`

Code that runs in `ServiceMain` before you can attach is the hardest to debug.
Start the service with:

```powershell
winsvc start --wait-for-debugger
```

The service logs its PID, then keeps reporting `START_PENDING` with a moving
checkpoint for up to 60 s, so the SCM does not consider it hung. Attach as in
section 2. As soon as `IsDebuggerPresent()` is true it calls `DebugBreak()`,
and you are stopped before the worker starts. `winsvc start` keeps waiting the
whole time (that is the checkpoint contract working).

The classic alternative, the `Image File Execution Options\winsvc.exe\Debugger`
registry value, starts the debugger in session 0 where you cannot see it, and
the SCM's startup timeout still applies **(verify on your OS)**. The hook is
simpler.

## 4. Crash dumps and WinDbg

Windows Error Reporting can write a full dump when any process crashes.
Enable it for `winsvc.exe` (elevated):

```powershell
New-Item -ItemType Directory -Force C:\CrashDumps
reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\winsvc.exe" /v DumpFolder /t REG_EXPAND_SZ /d C:\CrashDumps /f
reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\winsvc.exe" /v DumpType /t REG_DWORD /d 2 /f
```

`DumpType 2` = full dump. Then crash it on purpose:

```powershell
winsvc start --crash-after 2
# ~5-10 s later: C:\CrashDumps\winsvc.exe.<pid>.dmp exists, and the SCM has restarted the service
```

Open it:

```text
windbgx -z C:\CrashDumps\winsvc.exe.<pid>.dmp
.sympath+ E:\path\to\build\vs2022-x64\Debug
!analyze -v       ; full automatic analysis (downloads Microsoft symbols if configured)
.exr -1           ; the exception record
.ecxr             ; switch to the faulting context
kc                ; call stack
```

Real output from the development machine (`cdb -z <dump> -c ".exr -1; .ecxr; kc"`):

```text
ExceptionAddress: 00007ff8885b56ca (KERNELBASE!RaiseException+0x8a)
   ExceptionCode: e0575643
  ExceptionFlags: 00000081
KERNELBASE!RaiseException
winsvc!winsvc::Worker::RunLoop
winsvc!winsvc::Worker::ThreadMain
winsvc!std::invoke<void (__cdecl winsvc::Worker::*)(void),winsvc::Worker *>
winsvc!std::thread::_Invoke<...>
winsvc!thread_start<...>
```

`0xE0575643` is the template's own exception code: bit 29 is set, which marks
an application-defined code. Flags `0x81` = non-continuable. The stack points
straight at the test hook in `Worker::RunLoop`.

`cdb.exe` ships inside the WinDbg package
(`C:\Program Files\WindowsApps\Microsoft.WinDbg_*\amd64\cdb.exe`), which is
handy for scripting dump triage.

Remove the LocalDumps key when you are done.

## 5. Other tools

| Tool | Use it to |
|---|---|
| **Event Viewer** / `wevtutil qe Application "/q:*[System[Provider[@Name='WinSvcTemplate']]]" /c:10 /rd:true /f:text` | see lifecycle events (IDs 100-121); System log, source *Service Control Manager*: crashes (7031), install (7045) |
| `sc.exe qc / queryex / qfailure / qfailureflag / qprivs / qsidtype / sdshow WinSvcTemplate` | check what `install` configured |
| **Process Explorer** | *Threads* tab with symbols (set the symbol path) shows the three threads. The *Security* tab shows the token: user `NT SERVICE\WinSvcTemplate` and the trimmed privilege list |
| **Process Monitor** | filter `Process Name is winsvc.exe`, `Result is ACCESS DENIED`: finds ACL problems such as an exe in a folder the service account cannot read |
| **ProcDump** | `procdump -ma winsvc.exe` while `winsvc stop` hangs: a snapshot of every thread for later analysis; `procdump -ma -e winsvc.exe` waits for an unhandled exception |
| **Application Verifier** | enable *Basics* (handles, heaps, locks) for `winsvc.exe`, then run under a debugger. Catches handle misuse and heap corruption **(verify the exact UI/command line for your version)** |
| **AddressSanitizer** | `cmake --preset vs2022-x64 -B build/asan -DWINSVC_ENABLE_ASAN=ON`, build, `ctest --test-dir build/asan -C Debug`. All unit tests pass under ASan |

## 6. Common failures

| Symptom | Likely cause |
|---|---|
| `start` fails right away with access denied (5) (observed) | the exe is in a folder `NT SERVICE\WinSvcTemplate` cannot read (e.g. under `C:\Users\<you>`). Install from `C:\Program Files\...` or a build folder outside your profile |
| `uninstall` → 1072 "marked for deletion" | a handle to the service is open; close `services.msc`, Process Explorer, etc. |
| No log file, Event Log warning "log file unavailable" | the folder ACL was changed; reinstall or grant the service account write access |
| `--service` from a prompt → 1063 | expected: only the SCM may use `--service`; use `--console` |
| Event Viewer: "description cannot be found" | the Event Log source points at an exe that moved; run `install` again from the new location |
