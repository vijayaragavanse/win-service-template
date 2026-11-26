# win-service-template

[![build](https://github.com/vijayaragavanse/win-service-template/actions/workflows/build.yml/badge.svg)](https://github.com/vijayaragavanse/win-service-template/actions/workflows/build.yml)
![C++17](https://img.shields.io/badge/C%2B%2B-17-blue)
![Windows](https://img.shields.io/badge/platform-Windows%2010%2B-lightgrey)
![License: MIT](https://img.shields.io/badge/license-MIT-green)

A small, production-quality **Windows service template in C++17**. It gets the
**service lifecycle** right: stop, preshutdown, shutdown, pause/continue,
power and session events. That is the part most samples get wrong.

One executable installs, controls and runs the service. It has no runtime
dependencies (only GoogleTest, for tests) and comes with 104 unit tests, an
end-to-end smoke test against the real Service Control Manager, and CI.

---

## What problem it solves

A Windows service looks simple: a loop in a background process. In practice
most samples break in the situations that matter in production:

| Common mistake | Consequence | What this template does |
|---|---|---|
| Ignores `PRESHUTDOWN`, handles only `SHUTDOWN` | a few seconds to clean up while other services disappear; data loss at shutdown | stops during **preshutdown** with a configurable timeout and a safety margin |
| Reports `STOP_PENDING` once, then goes silent | the SCM and tools decide the service is hung | re-reports `STOP_PENDING` with an **increasing checkpoint** and a wait hint until the worker exits |
| Does real work inside the control handler | `sc stop` and system shutdown hang | `HandlerEx` only **queues** the request and returns at once |
| `while (!stop) { Sleep(100); }` | wasted CPU, slow reaction to stop | worker **blocks in the kernel** on a stop event: zero CPU while idle, instant stop |
| Event Log without a message file | Event Viewer: "description cannot be found" | real **message table** compiled by `mc.exe` and embedded in the exe |
| Runs as LocalSystem, unquoted path | security findings in any review | **virtual account**, minimal privileges, quoted image path, scoped log-folder ACL |
| No recovery configuration | a crash means the service stays down | **restart on failure**, including non-crash failures, and **delayed auto-start** |

## Features

* Commands: `install`, `uninstall`, `start`, `stop`, `pause`, `continue`,
  `status`, and `--console` for debugging. The exit code is the Win32 error code.
* `RegisterServiceCtrlHandlerEx` handling `STOP`, `SHUTDOWN`, `PRESHUTDOWN`
  (configurable timeout), `PAUSE`/`CONTINUE`, `POWEREVENT` (suspend/resume) and
  `SESSIONCHANGE`.
* Correct `*_PENDING` reporting: checkpoints, wait hints, accepted controls,
  nothing after `STOPPED`.
* Worker thread with RAII ownership, stop event, pause/resume handshake, and
  graceful shutdown within a per-reason budget.
* Logging to the **Windows Event Log** (source registered on install) and to a
  **rotating UTF-8 log file** in `%ProgramData%\WinSvcTemplate\logs`.
* Install-time configuration: recovery actions, delayed auto-start, preshutdown
  timeout, service SID, required privileges, log-folder ACL, all rolled back if
  any step fails.
* Debugging hooks: `--wait-for-debugger`, `--crash-after`, `--slow-stop`
  (compile them out with `-DWINSVC_ENABLE_TEST_HOOKS=OFF`).

## Lifecycle

```mermaid
stateDiagram-v2
    direction LR
    [*] --> START_PENDING: StartServiceW
    START_PENDING --> RUNNING: worker started
    START_PENDING --> STOPPED: start failed
    RUNNING --> PAUSE_PENDING: PAUSE
    PAUSE_PENDING --> PAUSED: worker confirmed
    PAUSED --> CONTINUE_PENDING: CONTINUE
    CONTINUE_PENDING --> RUNNING: worker confirmed
    RUNNING --> STOP_PENDING: STOP / PRESHUTDOWN / SHUTDOWN / worker failed
    PAUSED --> STOP_PENDING: STOP / PRESHUTDOWN / SHUTDOWN
    STOP_PENDING --> STOP_PENDING: checkpoint++ every 1 s
    STOP_PENDING --> STOPPED: worker exited (or budget expired)
    STOPPED --> [*]

    note right of RUNNING
        POWEREVENT and SESSIONCHANGE
        are handled without a state change
    end note
```

How a stop flows through the threads:

```mermaid
sequenceDiagram
    participant SCM
    participant H as HandlerEx<br/>(dispatcher thread)
    participant R as ServiceRunner<br/>(ServiceMain thread)
    participant W as Worker thread

    SCM->>H: SERVICE_CONTROL_PRESHUTDOWN
    H->>R: queue.Push(Preshutdown)
    H-->>SCM: NO_ERROR (immediately)
    R->>SCM: STOP_PENDING (checkpoint 1, wait hint 3 s)
    R->>W: SetEvent(stop)
    loop every 1 s until the worker exits or the budget expires
        R->>SCM: STOP_PENDING (checkpoint n+1)
    end
    W-->>R: exited (cleanup done)
    R->>SCM: STOPPED (last action)
```

[`docs/LIFECYCLE.md`](docs/LIFECYCLE.md) covers the details: shutdown vs.
preshutdown, sleep/hibernate, Modern Standby, why **Fast Startup** is a hybrid
shutdown and what a service actually receives. Uncertain points are marked
*verify*.

## Build

**Prerequisites**

* Windows 10/11 or Server 2016+
* Visual Studio 2022 with *Desktop development with C++* (includes CMake and vcpkg)
* For the tests: vcpkg (`VCPKG_ROOT` is set automatically in a
  *Developer PowerShell for VS 2022*)
* Python 3.8+ for the smoke test (no packages needed)

**Build and run the unit tests** (from a Developer PowerShell):

```powershell
cmake --preset vs2022-x64          # configure; vcpkg fetches GoogleTest
cmake --build --preset debug       # or: release
ctest --preset debug               # 104 unit tests
```

**Service only, no vcpkg needed:**

```powershell
cmake --preset vs2022-x64-notests
cmake --build --preset notests-release
```

Output: `build\<preset>\<Debug|Release>\winsvc.exe`. In Visual Studio,
**F5 runs the service in console mode**.

## Usage

Run from an **elevated** prompt (*Run as administrator*), except `status`,
`--console` and `help`:

```powershell
winsvc install                              # preshutdown timeout 30 s
winsvc install --preshutdown-timeout 60000  # or choose one (1000 to 600000 ms)
winsvc start
winsvc status
winsvc pause
winsvc continue
winsvc stop
winsvc uninstall                            # stops it first if running
winsvc --console                            # run in the foreground (Ctrl+C stops)
```

```text
> winsvc status
Service:      WinSvcTemplate (Win Service Template)
State:        RUNNING
Process ID:   61916
Accepts:      STOP PAUSE_CONTINUE SHUTDOWN POWEREVENT SESSIONCHANGE PRESHUTDOWN
Exit code:    0
Start type:   Automatic (Delayed Start)
Account:      NT SERVICE\WinSvcTemplate
Binary:       "C:\Program Files\WinSvcTemplate\winsvc.exe" --service
Preshutdown:  30000 ms
Recovery:     restart after 5000 ms, restart after 10000 ms, restart after 30000 ms; reset after 86400 s
Log folder:   C:\ProgramData\WinSvcTemplate\logs
```

**Exit codes** are Win32 error codes, so scripts can react precisely:

| Code | Meaning |
|---|---|
| 0 | success |
| 5 | access denied: run elevated |
| 87 | invalid command-line argument |
| 1056 | already running |
| 1060 | not installed |
| 1062 | not running |
| 1063 | `--service` used outside the SCM |
| 1072 | marked for deletion: close `services.msc` |
| 1073 | already installed |

> **Install location:** the service runs as `NT SERVICE\WinSvcTemplate`, which
> must be able to read the exe. Install from a location such as
> `C:\Program Files\WinSvcTemplate\`, not from your user profile.

**Runtime test hooks** (passed via `start` or `--console`):

```powershell
winsvc start --slow-stop 5000        # cleanup takes 5 s: watch the checkpoints move
winsvc start --crash-after 5         # crash after 5 s: the SCM restarts the service
winsvc start --wait-for-debugger     # hold START_PENDING until a debugger attaches
```

## Tests

| Layer | What | How |
|---|---|---|
| Unit (GoogleTest, 104 tests) | parser, status rules, checkpoint monitor, stop budgets, rotation, RAII handles, file logger, worker threading, and the full lifecycle state machine driven by a fake status reporter | `ctest --preset debug` (runs in CI) |
| End-to-end (54 checks) | real install → start → pause → continue → stop → slow stop → crash + recovery → uninstall, plus negative cases (double install, double start, stop when stopped, ...) | `python tests\smoke_test.py` |

> ⚠️ **The smoke test needs an elevated prompt** (Run as administrator). It
> installs and removes a real service named `WinSvcTemplate` and always cleans
> up, even when a check fails. Options: `--exe PATH`, `--skip-recovery`, `--keep`.

Negative flows are covered at both levels: invalid and out-of-range arguments,
duplicate options, reports after `STOPPED`, stalled checkpoints, unwritable
log paths, sharing violations, blocked log rotation, pause after the worker
exited, worker exceptions, and a hung cleanup that must be abandoned at the
deadline.

GoogleTest features used: `TEST`, fixtures (`TEST_F`), value-parameterised
tests (`TEST_P` + `INSTANTIATE_TEST_SUITE_P`), `GTEST_SKIP`, test discovery
with `gtest_discover_tests`.

## Debugging

[`docs/DEBUGGING.md`](docs/DEBUGGING.md): console mode, attaching Visual Studio
or WinDbg to the running service, debugging startup with `--wait-for-debugger`,
crash dumps via WER LocalDumps analysed with WinDbg/cdb (with real output),
ProcDump, Process Explorer/Monitor, Application Verifier and AddressSanitizer
(`-DWINSVC_ENABLE_ASAN=ON`; all unit tests pass under ASan).

## Design decisions

* **One thread owns the lifecycle.** `HandlerEx` runs on the SCM dispatcher
  thread and must return fast, so it only pushes into a `ControlQueue`. The
  `ServiceRunner` on the `ServiceMain` thread makes every state decision. There
  are no races between controls and no blocking in the handler.
* **Host-independent state machine.** `ServiceRunner` reports state through a
  `StatusReporter` interface. The SCM host calls `SetServiceStatus`, console
  mode prints, and the unit tests use a fake. The real lifecycle logic is
  tested without admin rights.
* **Pure logic separated from Win32 calls** (`src/core`): parsing, status rules,
  checkpoint monitoring, stop budgets and rotation planning are plain functions
  with exhaustive tests. `src/win` wraps the OS; `src/app` holds the worker and
  runner.
* **C++17, so no `std::jthread`.** The worker is a `std::thread` owned RAII-style
  (the destructor signals and joins) plus a manual-reset stop event. The thread
  blocks in `WaitForMultipleObjects([stop, wake], timeout = time to next tick)`.
  The stop event is at index 0, and the lowest signalled index wins, so stop has
  priority.
* **Exit-code policy for recovery.** `SERVICE_CONFIG_FAILURE_ACTIONS_FLAG` makes
  the SCM restart the service when it stops with a non-zero exit code. Worker
  failures report non-zero (restart). Requested stops report 0 even when cleanup
  timed out, so the SCM never restarts a service an admin stopped.
* **A hung worker is abandoned, not waited for.** After the budget the runner
  reports `STOPPED`, deliberately leaks the `Worker` object (the thread may
  still use it) and lets the process exit.
* **Least privilege.** Virtual account `NT SERVICE\WinSvcTemplate` (no password),
  unrestricted service SID, `SeChangeNotifyPrivilege` only, and write access
  granted on the log folder alone.
* **Install is transactional.** A `ScopeExit` guard deletes the service and the
  Event Log source if any configuration step fails.
* **Zero runtime dependencies, static CRT.** The exe runs on a clean machine
  without the VC++ Redistributable. GoogleTest comes from vcpkg (manifest
  feature `tests`) and is used only by the tests.
* **Toolchain pinning.** An overlay triplet pins vcpkg to the v143 toolset.
  Without it, a side-by-side newer Visual Studio built GoogleTest against a
  newer STL and the test link failed (`__std_rotate`). CI is pinned to
  `windows-2022` for the same reason.
* **Event IDs equal MessageIds.** The message file uses severity `Success` and
  no facility, so Event Viewer shows ID 100 for `MSG_SERVICE_STARTED`. The level
  comes from `ReportEventW`'s type.

## Project layout

```text
src/
  main.cpp                 command dispatch (wmain)
  core/                    pure logic, unit-tested
    cli.*                  command line and runtime options
    status_tracker.*       SERVICE_STATUS rules (checkpoints, accepted controls)
    pending_wait.*         client-side checkpoint/wait-hint monitor
    stop_policy.*          stop budget per reason
    control_queue.*        HandlerEx -> runner hand-off
    log_rotation.*         rotation decision, naming and plan
    service_names.*        SCM constants -> text
  win/                     Win32 wrappers
    service_host.*         StartServiceCtrlDispatcherW, ServiceMain, HandlerEx, console host
    service_manager.*      install/uninstall/start/stop/status (SCM APIs, ACLs)
    event_log.*            ReportEventW, event source registration
    file_logger.*          rotating UTF-8 log file
    logger.*               logging facade (file + console + Event Log)
    unique_handle.h        RAII for HANDLE / SC_HANDLE / event source
  app/
    worker.*               the cancellable worker thread (put your work in onTick)
    service_runner.*       the lifecycle state machine
  res/messages.mc          Event Log message table (mc.exe)
tests/
  unit/                    GoogleTest suites
  smoke_test.py            end-to-end test (admin)
docs/                      LIFECYCLE.md, DEBUGGING.md, INTERVIEW_NOTES.md
triplets/                  vcpkg overlay triplet (static, v143)
```

## Using it as a starting point

1. Rename the service in `src/core/constants.h` (name, display name, account,
   Event Log source, folder).
2. Put your work in `WorkerConfig::onTick` (or replace `Worker::RunLoop`). Keep
   blocking calls interruptible, or check the stop event between steps.
3. Add privileges your code needs to `kPrivileges` in `service_manager.cpp`.
4. Build shipping binaries with `-DWINSVC_ENABLE_TEST_HOOKS=OFF`.

## Known limitations

* **One service per process** (`SERVICE_WIN32_OWN_PROCESS`); shared-process
  hosting is not implemented.
* **Console mode gets no power or session events.** Only the SCM delivers them,
  so test those paths as a real service.
* **Abandoned workers skip cleanup.** If the worker ignores the stop event past
  the budget, its cleanup never runs. The process exits.
* **Fixed timeouts.** Stop/shutdown budgets and recovery delays are constants;
  only the preshutdown timeout is configurable (and read back from the SCM).
* **The installer does not copy files.** The service runs the exe from where
  `install` was run, and the service account must be able to read that path.
* **Size-based log rotation only**: no time-based rotation or compression. The
  log file is not shared for writing, so a `--console` instance next to a
  running service logs to `%TEMP%` instead.
* **English-only** Event Log messages; no ETW/TraceLogging provider.
* **No SCM triggers, dependencies or custom service security descriptor.**
* **Suspend handling must be quick**; heavy work on `PBT_APMSUSPEND` is not
  supported (see LIFECYCLE.md).
* **Verified on Windows 11 Pro (build 26300) only.** Windows Server and older
  Windows 10 builds are untested. Fast Startup and Modern Standby behaviour is
  documented with *verify* notes and has not been confirmed on hardware.
* **Test hooks are on by default** (it is a template for development). Turn them
  off for shipping.

## License

[MIT](LICENSE)
