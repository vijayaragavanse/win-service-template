# Interview notes: every key call, and why

A study sheet for explaining this code. Each entry gives what the call does,
why it is used where it is, and the mistake people usually make.

## Service Control Manager: the service side (`src/win/service_host.cpp`)

| Call | What / why | Common mistake |
|---|---|---|
| `StartServiceCtrlDispatcherW(table)` | Connects the process to the SCM. Blocks until every service in the table has stopped; while blocked, this (main) thread delivers controls to `HandlerEx`. | Calling it late (heavy init first). The SCM waits only so long (`ServicesPipeTimeout`, ~30 s default). Calling it from a console gives 1063. |
| `ServiceMain(argc, argv)` | Runs on a **new thread** created by the dispatcher. `argv[0]` is the service name; the rest come from `StartServiceW`. | Doing all the work here without registering a handler first. Returning before reporting `STOPPED`. |
| `RegisterServiceCtrlHandlerExW(name, HandlerEx, ctx)` | Registers the control handler. **Ex** gives `dwEventType` + `lpEventData` (power/session events) and a context pointer, so no global is needed in the handler. Returns a `SERVICE_STATUS_HANDLE`. | Closing the status handle (it must not be closed). Using the non-Ex version and missing event data. |
| `HandlerEx(control, eventType, eventData, ctx)` | Called on the dispatcher thread. Must return quickly. `INTERROGATE` → `NO_ERROR`; unknown → `ERROR_CALL_NOT_IMPLEMENTED`. | Blocking in the handler (stops `sc stop` and shutdown). Keeping `lpEventData` pointers after returning. |
| `SetServiceStatus(handle, &status)` | Tells the SCM our state. Pending states need an increasing `dwCheckPoint` and a `dwWaitHint`. The struct is copied. | Checkpoint not increasing; accepting controls in `START_PENDING`; doing anything after reporting `STOPPED`. |

## Service Control Manager: the admin side (`src/win/service_manager.cpp`)

| Call | What / why | Common mistake |
|---|---|---|
| `OpenSCManagerW(nullptr, nullptr, access)` | Handle to the SCM database. Request **only** the rights needed (`SC_MANAGER_CONNECT`, `SC_MANAGER_CREATE_SERVICE`). | `SC_MANAGER_ALL_ACCESS` everywhere, so even `status` needs admin. |
| `CreateServiceW(...)` | Registers the service: `SERVICE_WIN32_OWN_PROCESS`, `SERVICE_AUTO_START`, **quoted** binary path, account `NT SERVICE\<name>`, password `nullptr`. | Unquoted path with spaces (the "unquoted service path" vulnerability). LocalSystem by default. |
| `ChangeServiceConfig2W(DESCRIPTION / DELAYED_AUTO_START_INFO / FAILURE_ACTIONS / FAILURE_ACTIONS_FLAG / PRESHUTDOWN_INFO / SERVICE_SID_INFO / REQUIRED_PRIVILEGES_INFO)` | Everything `CreateService` cannot set. `SC_ACTION_RESTART` needs `SERVICE_START` on the handle. `FAILURE_ACTIONS_FLAG` = also recover on non-zero exit codes. | Forgetting the flag (recovery only on crashes). Forgetting `SERVICE_START` access (FAILURE_ACTIONS fails). |
| `OpenServiceW(scm, name, access)` | Handle to one service with minimal rights. | Asking for `SERVICE_ALL_ACCESS`. |
| `StartServiceW(svc, n, args)` | Asks the SCM to start the service; returns once the process is launched (`START_PENDING`). Args reach `ServiceMain` after the name. | Assuming the service is running when it returns. |
| `ControlService(svc, STOP/PAUSE/CONTINUE)` | Sends a control; returns when `HandlerEx` returns, **not** when the state changes. | Not waiting; or treating "still RUNNING" right after the call as failure (see LIFECYCLE.md §2). |
| `QueryServiceStatusEx(SC_STATUS_PROCESS_INFO)` | State + checkpoint + wait hint + **PID**. | Using the old `QueryServiceStatus` (no PID). |
| `QueryServiceConfigW` / `QueryServiceConfig2W` | Two-call pattern: first call fails with `ERROR_INSUFFICIENT_BUFFER` and returns the size. | Fixed-size buffers. |
| `DeleteService(svc)` | **Marks** for deletion; removed once stopped and all handles closed. | Expecting immediate removal; `services.msc` open → 1072. |
| `CloseServiceHandle` | Closes SCM/service handles (via `UniqueServiceHandle`). | Leaking them (keeps "marked for deletion" alive). |

## Event Log (`src/win/event_log.cpp`, `src/res/messages.mc`)

| Item | What / why |
|---|---|
| `mc.exe` | Compiles `messages.mc` → `messages.h` (IDs), `messages.rc` + `MSG00409.bin` (resource). The exe embeds the table. |
| Registry `...\EventLog\Application\<source>` | `EventMessageFile` = our exe, `TypesSupported` = 7. Without it Event Viewer cannot format our events. |
| `RegisterEventSourceW` / `ReportEventW` / `DeregisterEventSource` | Open, write (ID + insert strings), close. The **text is not stored** in the event, only ID + inserts. |
| Severity bits | Kept 0 so Event Viewer's Event ID equals the MessageId; level comes from `wType`. |

## Kernel objects and threads (`src/app/worker.cpp`)

| Call | What / why |
|---|---|
| `CreateEventW(nullptr, TRUE, FALSE, nullptr)` | **Manual-reset** stop event: stays signalled, every waiter sees it. |
| `CreateEventW(nullptr, FALSE, FALSE, nullptr)` | **Auto-reset** wake event: one `SetEvent` wakes the worker once ("a request is queued"). |
| `WaitForMultipleObjects(2, {stop, wake}, FALSE, timeout)` | Blocks in the kernel, no CPU. If several handles are signalled, returns the **lowest index**, so stop (index 0) wins. Timeout = time until the next tick. |
| `WaitForSingleObject(exited, ms)` | Timed wait for the worker, which `std::thread::join` cannot do. |
| `RaiseException(0xE0575643, EXCEPTION_NONCONTINUABLE, ...)` | Test crash with an application-defined code (bit 29 set). Not caught by C++ `catch(...)` under `/EHsc`, so the process really crashes. |

## Files, security, misc (`src/win/*.cpp`)

| Call | What / why |
|---|---|
| `CreateFileW(FILE_APPEND_DATA, FILE_SHARE_READ \| FILE_SHARE_DELETE, OPEN_ALWAYS)` | Atomic appends, readers can tail, others may rename. No `FILE_SHARE_WRITE`, so a second writer gets a sharing violation instead of interleaving lines. |
| `MoveFileExW(MOVEFILE_REPLACE_EXISTING)` / `DeleteFileW` | Rotation; the file must be closed first. |
| `FlushFileBuffers` | Forces data to disk (before suspend, at stop). |
| `GetNamedSecurityInfoW` → `SetEntriesInAclW` → `SetNamedSecurityInfoW` | Read DACL, **merge** one ACE for the service account (inheritable), write back. Free with `LocalFree`. |
| `SHGetKnownFolderPath(FOLDERID_ProgramData)` | Correct way to find `C:\ProgramData`; free with `CoTaskMemFree`. |
| `GetModuleFileNameW` | Exe path; loop because it truncates silently at the buffer size. |
| `FormatMessageW(ALLOCATE_BUFFER \| FROM_SYSTEM \| IGNORE_INSERTS)` | Error text; `LocalFree` the buffer. |
| `WideCharToMultiByte(CP_UTF8, ...)` | Measure, then convert. The log file is UTF-8. |
| `SetConsoleCtrlHandler` | Console mode: Ctrl+C → stop, Ctrl+Break → pause toggle; `CTRL_CLOSE_EVENT` must finish within a few seconds. |

## C++ points

* **RAII handles** (`UniqueHandle<Traits>`): move-only; traits encode the invalid
  value (`nullptr` vs `INVALID_HANDLE_VALUE`) and the close function.
* **NVI idiom** in `StatusReporter`: default arguments on a virtual function are
  bound to the static type and not inherited. The public non-virtual `Report()`
  owns the defaults, and the private virtual `DoReport()` is overridden.
* **Magic statics**: `Logger::Instance()` uses a function-local static, which is
  thread-safe to initialise since C++11.
* **`std::condition_variable` with a predicate** handles spurious wake-ups; notify
  after unlocking.
* **Deliberate leak** of an abandoned `Worker` (`unique_ptr::release`): its
  detached thread may still touch it, and the process is about to exit.
* **`ScopeExit`** (CTAD in C++17) for transactional install with rollback.

## Likely questions, short answers

**Why not do the work in `HandlerEx`?** It runs on the dispatcher thread and the
SCM waits for it; blocking it stalls `sc stop`, other controls and shutdown.

**Difference between SHUTDOWN and PRESHUTDOWN?** Preshutdown comes first, while
other services still run, with a configurable timeout. Shutdown comes late,
with a few seconds and no ordering. Stop during preshutdown.

**What are checkpoint and wait hint?** A progress counter and a promise ("next
progress within N ms") for pending states. A stalled checkpoint past the wait
hint means hung.

**How do you avoid busy-waiting?** Block on kernel objects
(`WaitForMultipleObjects`) or a condition variable, with timeouts computed from
real deadlines, never `Sleep` in a loop.

**What happens on sleep / hibernate?** The service is frozen, not stopped. You
get `PBT_APMSUSPEND` and `PBT_APMRESUMEAUTOMATIC` and cannot veto suspend.

**What is Fast Startup to a service?** A hybrid shutdown: users are logged off,
but the kernel session with all services is hibernated. Expect no stop/start
(LIFECYCLE.md §5, marked verify).

**Why a virtual account?** Per-service identity, no password, not an admin, and
ACLs can target it (`NT SERVICE\WinSvcTemplate`).

**Why does the recovery restart not crash again?** The SCM restarts without the
original start arguments, so `--crash-after` is not repeated (observed).

**How would you debug a crash in production?** WER LocalDumps (full dump) + the
matching PDB, then WinDbg: `!analyze -v`, `.ecxr`, `kc`.

**How do you test a service without admin rights?** Push the logic out of the
Win32 glue: the lifecycle state machine runs against a fake `StatusReporter` in
unit tests. The real SCM path is covered by the admin smoke test.
