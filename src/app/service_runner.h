// The service lifecycle state machine, independent of how it is hosted.
//
// Service mode and console mode both create a ServiceRunner; they differ only
// in the StatusReporter (SetServiceStatus vs. console output) and in who
// pushes into the ControlQueue (HandlerEx vs. the console Ctrl+C handler).
// Unit tests use a fake reporter to drive the real state machine.
#pragma once

#include "app/worker.h"
#include "core/control_queue.h"
#include "core/stop_policy.h"

#include <windows.h>

#include <chrono>
#include <cstdint>

namespace winsvc {

class StatusReporter
{
public:
    virtual ~StatusReporter() = default;
    // `state` is a SERVICE_* state; the reporter manages checkpoints.
    virtual void Report(DWORD state, DWORD waitHintMs = 0, DWORD exitCode = NO_ERROR) = 0;
};

struct RunnerConfig
{
    RuntimeOptions hooks;
    std::uint32_t preshutdownTimeoutMs = 30'000;
    StopTimings stopTimings;
    std::chrono::milliseconds tickInterval{5'000};
    std::function<void(std::uint64_t)> onTick; // forwarded to the worker
    DWORD pauseTimeoutMs = 5'000;
    DWORD startWaitHintMs = 3'000;
    DWORD waitForDebuggerMaxMs = 60'000;
};

class ServiceRunner
{
public:
    ServiceRunner(RunnerConfig config, StatusReporter& reporter, ControlQueue& queue);

    // Runs START_PENDING -> RUNNING <-> PAUSED -> STOP_PENDING and returns the
    // exit code the host should report with SERVICE_STOPPED. Does NOT report
    // SERVICE_STOPPED itself: the host must do that as its very last action.
    DWORD Run();

    // Stop reason that ended the last Run() (for logging/tests).
    StopReason LastStopReason() const { return lastStopReason_; }

private:
    void WaitForDebuggerIfRequested();
    DWORD StopWorker(class Worker& worker, StopReason reason, bool& abandoned);

    RunnerConfig config_;
    StatusReporter& reporter_;
    ControlQueue& queue_;
    StopReason lastStopReason_ = StopReason::Stop;
};

} // namespace winsvc
