// How much time the service gives its worker to stop, per stop reason.
#pragma once

#include <cstdint>

namespace winsvc {

enum class StopReason
{
    Stop,         // admin asked (sc stop / winsvc stop / services.msc)
    Preshutdown,  // system is shutting down; we have the preshutdown timeout
    Shutdown,     // late shutdown notification; very little time
    WorkerFailed, // the worker died on its own
};

const wchar_t* StopReasonName(StopReason reason);

struct StopTimings
{
    std::uint32_t stopBudgetMs = 20'000;     // our own limit for a normal stop
    // Time we assume we have after SERVICE_CONTROL_SHUTDOWN. Windows limits the
    // total time services get at shutdown (WaitToKillServiceTimeout) - verify
    // the value on your target OS; see docs/LIFECYCLE.md.
    std::uint32_t shutdownBudgetMs = 4'000;
    std::uint32_t checkpointIntervalMs = 1'000; // how often STOP_PENDING is re-reported
};

struct StopPlan
{
    std::uint32_t budgetMs;             // give up waiting for the worker after this
    std::uint32_t checkpointIntervalMs; // report progress this often
    std::uint32_t waitHintMs;           // wait hint sent with each STOP_PENDING
};

// For Preshutdown the budget is the configured preshutdown timeout minus a
// safety margin (1/5 of the timeout, at most 2 s), so we report STOPPED before
// the SCM gives up on us.
StopPlan PlanStop(StopReason reason, std::uint32_t preshutdownTimeoutMs, const StopTimings& timings = {});

} // namespace winsvc
