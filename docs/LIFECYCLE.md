# Windows service lifecycle: what a service actually receives

This document explains the lifecycle that `winsvc` implements and the parts of
Windows behaviour that most samples get wrong: stop vs. shutdown vs. preshutdown,
sleep and hibernate, and Fast Startup.

**How to read it.** Statements marked **(verify)** are ones I am not certain
hold on every Windows version, or that I could not confirm from documentation
alone. Treat them as hypotheses and confirm them on your target OS. This
template makes that easy because every notification is written to the log.
Statements marked **(observed)** were checked on the development machine
(Windows 11 Pro, build 26300).

---

## 1. Process and thread model

```mermaid
sequenceDiagram
    participant SCM as Service Control Manager
    participant Main as main thread<br/>(dispatcher)
    participant SM as ServiceMain thread<br/>(runner)
    participant W as worker thread

    SCM->>Main: CreateProcess("winsvc.exe --service")
    Main->>SCM: StartServiceCtrlDispatcherW(table)
    Note over Main: blocks for the service's whole life
    SCM->>SM: ServiceMain(argc, argv) on a new thread
    SM->>SCM: RegisterServiceCtrlHandlerExW(HandlerEx, &ctx)
    SM->>SCM: SetServiceStatus(START_PENDING, checkpoint 1)
    SM->>W: start worker (std::thread)
    SM->>SCM: SetServiceStatus(RUNNING)
    SCM->>Main: HandlerEx(SERVICE_CONTROL_STOP)
    Main->>SM: ControlQueue.Push(Stop)  (returns at once)
    SM->>SCM: SetServiceStatus(STOP_PENDING, checkpoint 1..n)
    SM->>W: SetEvent(stop) and wait for exit
    W-->>SM: exited
    SM->>SCM: SetServiceStatus(STOPPED) - last action
    SCM-->>Main: StartServiceCtrlDispatcherW returns
```

| Thread | Created by | Runs | Must not |
|---|---|---|---|
| main / dispatcher | the process | `StartServiceCtrlDispatcherW`, then **`HandlerEx`** for every control | block: the SCM waits for `HandlerEx` to return |
| ServiceMain | the SCM dispatcher | `ServiceRunner::Run`, owns all `SetServiceStatus` decisions | return before reporting `SERVICE_STOPPED` |
| worker | `ServiceRunner` | your work (`WorkerConfig::onTick`) | ignore the stop event |

`HandlerEx` only pushes a request into `ControlQueue` and returns `NO_ERROR`.
One thread (ServiceMain) makes every lifecycle decision, so "stop" and "pause"
arriving together cannot race.

The process must call `StartServiceCtrlDispatcherW` soon after it starts. The
SCM waits about 30 s by default; the registry value `ServicesPipeTimeout`
changes this **(verify the default on your OS; the value was not set on the
development machine (observed))**. Keep `main()` short in `--service` mode.

## 2. States and status reporting

```mermaid
stateDiagram-v2
    [*] --> START_PENDING: StartServiceW
    START_PENDING --> RUNNING: worker started
    START_PENDING --> STOPPED: start failed (exit code)
    RUNNING --> PAUSE_PENDING: PAUSE
    PAUSE_PENDING --> PAUSED: worker confirmed
    PAUSED --> CONTINUE_PENDING: CONTINUE
    CONTINUE_PENDING --> RUNNING: worker confirmed
    RUNNING --> STOP_PENDING: STOP / PRESHUTDOWN / SHUTDOWN / worker failed
    PAUSED --> STOP_PENDING: STOP / PRESHUTDOWN / SHUTDOWN
    STOP_PENDING --> STOPPED: worker exited or budget expired
    STOPPED --> [*]
```

The rules `StatusTracker` enforces (unit-tested in `tests/unit/test_status_tracker.cpp`):

* **Pending states** (`*_PENDING`) carry a `dwCheckPoint` that increases on every
  report and a `dwWaitHint` (ms). The contract is that the checkpoint must move
  before the wait hint expires. Tools that wait for a service (including
  `winsvc stop`, see `PendingWaitMonitor`) treat a stalled checkpoint as "hung".
* **Stable states** (`RUNNING`, `PAUSED`, `STOPPED`) report checkpoint 0 and
  wait hint 0.
* **Controls accepted**: none while `START_PENDING` (as in the Microsoft
  sample), none while `STOP_PENDING`, none once `STOPPED`. While `STOP_PENDING`
  the SCM itself rejects a second stop with `ERROR_SERVICE_CANNOT_ACCEPT_CTRL`
  (1061) (observed with `sc stop` during a `--slow-stop`).
* **Exit codes** only mean something with `SERVICE_STOPPED`.
* **Nothing after `SERVICE_STOPPED`.** Once it is reported, the SCM may end the
  process at any time. `ServiceMain` reports it as its very last statement, and
  the log is flushed *before* the call.

How long the SCM itself tolerates a stalled checkpoint during `START_PENDING`
before it gives up on a start is **(verify)**. Do not rely on it. Keep the
checkpoint moving, which is what `--wait-for-debugger` does while it waits.

### A client-side race worth knowing (observed)

`ControlService(SERVICE_CONTROL_STOP)` returns as soon as `HandlerEx` returns.
A service that queues the request (like this one) reports `STOP_PENDING` a
moment later, so a client that queries immediately can still see `RUNNING`.
An early version of `winsvc stop` treated "not pending" as "done" and failed
intermittently. The client now waits for the *target* state and tolerates the
old state for a short grace period (`WaitForState` in `service_manager.cpp`).

## 3. Stop vs. preshutdown vs. shutdown

| | `SERVICE_CONTROL_STOP` | `SERVICE_CONTROL_PRESHUTDOWN` | `SERVICE_CONTROL_SHUTDOWN` |
|---|---|---|---|
| Sent when | an admin or tool stops the service | the system starts shutting down, **before** SHUTDOWN | the system is shutting down |
| Opt-in flag | `SERVICE_ACCEPT_STOP` | `SERVICE_ACCEPT_PRESHUTDOWN` | `SERVICE_ACCEPT_SHUTDOWN` |
| Time available | no system deadline while the checkpoint moves; we use our own 20 s budget | the configured **preshutdown timeout** (`SERVICE_CONFIG_PRESHUTDOWN_INFO`) | short, limited by `WaitToKillServiceTimeout` (5000 ms on the development machine (observed); the default differs between versions **(verify)**) |
| Other services | running | still running: dependencies such as the network are typically still available **(verify for your dependencies)** | may already be gone; no ordering guarantee |
| `winsvc` budget | `StopTimings::stopBudgetMs` = 20 s | timeout minus a margin (1/5, at most 2 s) | `StopTimings::shutdownBudgetMs` = 4 s |

**Why preshutdown matters.** A service that only handles `SHUTDOWN` gets a few
seconds, at the same moment as every other service, with no ordering. That is
not enough to flush a database or finish a transaction. Preshutdown (added in
Windows Vista) gives one notification *earlier*, while the rest of the system is
still up, plus a time window you control. The SCM waits until the service stops
or the timeout expires, whichever comes first.

**Cost of preshutdown.** It delays the user's shutdown by up to the timeout. So
`winsvc install --preshutdown-timeout <ms>` defaults to a modest 30 s and
rejects values above 10 min. The documented system default preshutdown timeout
has historically been 180 s; newer versions may use a different default
**(verify)**. It does not matter here, because `install` always sets the value
explicitly.

**What `winsvc` does.**
* It accepts both `PRESHUTDOWN` and `SHUTDOWN`. It stops completely during
  preshutdown, so normally it is already `STOPPED` when `SHUTDOWN` would arrive.
  A service that has stopped receives no further controls. `SHUTDOWN` is the
  fallback if the service is still running then.
* The runner reads the configured preshutdown timeout from the SCM at start
  (`QueryServiceConfig2W`), so a value changed later with `sc` is respected.
* If the worker does not finish within the budget, it is abandoned: the runner
  reports `STOPPED` before the SCM gives up, and the process exits.
* Preshutdown order between services can be set with the registry value
  `HKLM\SYSTEM\CurrentControlSet\Control\PreshutdownOrder` **(verify the
  format before using it)**. This template does not touch it.

### Exit code policy (and why it matters for recovery)

`install` sets restart-on-failure plus `SERVICE_CONFIG_FAILURE_ACTIONS_FLAG`.
With that flag, the SCM runs recovery not only when the process **crashes**,
but also when the service reports `SERVICE_STOPPED` with a **non-zero exit code**.

* Worker failed on its own → non-zero exit code → the SCM restarts the service.
* Stop requested (stop, preshutdown, shutdown) → exit code 0, **even if
  cleanup timed out**. A non-zero code would make the SCM restart a service the
  admin just stopped. The timeout is still logged as an error event (ID 102).

Observed on Windows 11: after `--crash-after`, the SCM logged event 7031
("terminated unexpectedly ... Restart the service") and started a new process.
The restart received **no start arguments** (`argc` was 1), so test hooks never
repeat and cannot cause a crash loop.

## 4. Sleep, hibernate and Modern Standby

Services are **not stopped** when the machine sleeps or hibernates. The whole
system, services included, is frozen and later thawed. A service that wants to
know asks for `SERVICE_ACCEPT_POWEREVENT` and receives
`SERVICE_CONTROL_POWEREVENT` with a `PBT_*` event type:

| Event | Meaning | What `winsvc` does |
|---|---|---|
| `PBT_APMSUSPEND` | the system is about to suspend (sleep or hibernate) | logs it, flushes the log file |
| `PBT_APMRESUMEAUTOMATIC` | the system resumed (sent on every resume) | logs it; this is the place to re-validate network connections, cached time, leases |
| `PBT_APMRESUMESUSPEND` | resume caused by the user (input); sent after `RESUMEAUTOMATIC` **(verify)** | logged (debug) |
| `PBT_APMPOWERSTATUSCHANGE` | AC/battery change | logged (debug) |
| `PBT_POWERSETTINGCHANGE` | only after `RegisterPowerSettingNotification` | not registered |

Points to know:

* **You cannot veto suspend.** Since Windows Vista, returning
  `BROADCAST_QUERY_DENY` no longer blocks it.
* **Very little time.** Handle `PBT_APMSUSPEND` quickly. For applications the
  documented allowance is about 2 seconds; that the same applies to services is
  **(verify)**. `winsvc` does only a log flush.
* **Hibernate (S4)** looks the same to a service as sleep (suspend, then resume).
  Memory is written to disk instead of kept powered.
* **Time jumps.** After resume, wall-clock time has jumped. The worker schedules
  its next tick with `max(nextTick + interval, now)`, so it runs **one** tick
  after resume, not a burst of missed ones. Whether `std::chrono::steady_clock`
  (QueryPerformanceCounter on MSVC) counts the time spent asleep is
  **(verify)**. Do not build timeouts that assume either behaviour.
* **Modern Standby (S0 low-power idle).** On this class of hardware (the
  development machine is one (observed): `powercfg /a` lists "Standby (S0 Low
  Power Idle)" and no S3), "sleep" is not a classic system suspend. Whether and
  when a service receives `PBT_APMSUSPEND`/`PBT_APMRESUMEAUTOMATIC`, and how
  service processes are throttled during standby, is **(verify)**. Test on
  your target hardware.

## 5. Fast Startup is a hybrid shutdown

**What it is.** With Fast Startup enabled (the default on many client PCs,
including the development machine: `HiberbootEnabled = 1` (observed)),
choosing **Shut down** does not do a full shutdown:

1. User sessions are logged off: applications close as in a normal shutdown.
2. The **kernel session (session 0), which contains all services, is
   hibernated** to `hiberfil.sys`, not shut down.
3. On the next power-on, Windows restores that hibernated kernel session
   instead of booting from scratch, then shows the logon screen.

So it is "half shutdown (users), half hibernate (kernel and services)". Hence
the name hybrid shutdown, and `shutdown /hybrid` on the command line.

**What a service actually receives.** I expect the following, but it is
**(verify)**. I did not perform a Fast Startup cycle while writing this:

* `SESSIONCHANGE` notifications (`WTS_SESSION_LOGOFF`, ...) as users are logged off.
* **No `PRESHUTDOWN` and no `SHUTDOWN`.** The service is not being shut down.
* Most likely the same power notifications as hibernate:
  `PBT_APMSUSPEND` before, `PBT_APMRESUMEAUTOMATIC` after power-on.
* **No new process and no new `ServiceMain`** on power-on. The service simply
  continues. System uptime also keeps counting across such a "shutdown".

**Consequences for service design.**
* Do not assume "service start = machine boot". Do once-per-boot work on resume
  too, or detect a boot differently.
* Do not rely on preshutdown/shutdown to persist important state. Persist it on
  `PBT_APMSUSPEND` as well, or better, continuously.
* **Restart** always performs a full shutdown and boot. So does
  `shutdown /s /t 0` (without `/hybrid`) and Shift+click on Shut down
  **(verify on your Windows version)**.

**How to verify with this template** (takes 5 minutes):

1. `winsvc install` and `winsvc start` (elevated).
2. Check Fast Startup is on:
   `reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power" /v HiberbootEnabled`.
3. Start menu → Shut down. Power on again and log in.
4. Read `C:\ProgramData\WinSvcTemplate\logs\winsvc.log`: look for `power event`,
   `session`, `preshutdown`, and whether a new `ServiceMain: pid` line appeared.
5. Repeat with **Restart** to see the difference.

Please update this section with your results.

## 6. Session change notifications

With `SERVICE_ACCEPT_SESSIONCHANGE` the service receives
`SERVICE_CONTROL_SESSIONCHANGE` with a `WTS_*` event type (logon, logoff, lock,
unlock, remote connect, ...). `lpEventData` points to a
`WTSSESSION_NOTIFICATION` **that is only valid during the call**, so
`HandlerEx` copies `dwSessionId` into the queue entry and never keeps the
pointer.

Services run in session 0 and cannot show UI on the user's desktop (session 0
isolation). Session notifications are how a service learns that a user arrived
or left, for example to start a per-user helper process.

## 7. Timeouts used by `winsvc`

| Setting | Value | Where |
|---|---|---|
| START_PENDING wait hint | 3 s | `RunnerConfig::startWaitHintMs` |
| STOP_PENDING checkpoint interval / wait hint | 1 s / 3 s | `StopTimings`, `PlanStop` |
| Normal stop budget | 20 s | `StopTimings::stopBudgetMs` |
| Shutdown budget | 4 s | `StopTimings::shutdownBudgetMs` |
| Preshutdown budget | timeout − min(2 s, timeout/5) | `PlanStop` |
| Pause/continue handshake | 5 s | `RunnerConfig::pauseTimeoutMs` |
| Recovery | restart after 5 s, 10 s, 30 s; reset after 1 day | `service_manager.cpp` |
| Client wait (CLI) | checkpoint rule + 5 s grace + 5 min cap | `WaitForState`, `PendingWaitMonitor` |

## 8. Observed on the development machine

Windows 11 Pro, build 26300, VS 2022 17.14:

* `StartServiceW(svc, 2, {"--slow-stop", "2500"})` → `ServiceMain` received
  `argc = 3`, `argv[0] = "WinSvcTemplate"`. The SCM prepends the service name.
* A recovery restart passes no arguments (`argc = 1`).
* About 5 s passed between the crash and the process exit (Windows Error
  Reporting), then 5 s of restart delay.
* Event Viewer shows full descriptions (IDs 100/101) from the embedded
  message table.
* The service token runs as `NT SERVICE\WinSvcTemplate` with
  `SeChangeNotifyPrivilege` as its only required privilege (`sc qprivs`).
* An exe under `C:\Users\<user>\...` installs fine, but `StartServiceW` fails with
  access denied (5): the virtual account cannot read the profile folder.
* `WaitToKillServiceTimeout` = 5000, `HiberbootEnabled` = 1,
  `ServicesPipeTimeout` not set.
