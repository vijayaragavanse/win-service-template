// Client-side wait for a service that is in a *_PENDING state.
//
// The documented contract (see "Starting a Service" / "Stopping a Service" in
// the Win32 docs): while pending, the service must increase dwCheckPoint
// before dwWaitHint milliseconds pass. If the checkpoint does not move within
// the wait hint, the caller may treat the service as hung.
//
// Pure logic: the caller supplies the clock and the observed status, which
// makes the timeout behaviour testable without a real service.
#pragma once

#include <cstdint>

namespace winsvc {

class PendingWaitMonitor
{
public:
    enum class Verdict
    {
        KeepWaiting,
        TimedOut, // checkpoint stalled for longer than the wait hint
        Overdue,  // checkpoints keep moving but the overall limit was reached
    };

    struct Decision
    {
        Verdict verdict;
        std::uint32_t sleepMs; // how long to sleep before polling again (KeepWaiting only)
    };

    // Minimum grace period, so a service that reports dwWaitHint = 0 is not
    // declared hung on the very first poll.
    static constexpr std::uint32_t kMinWaitHintMs = 1'000;
    // Poll interval = wait hint / 10, clamped. The Microsoft sample clamps to
    // 1-10 s; we use a lower floor so CLI commands return promptly.
    static constexpr std::uint32_t kMinPollMs = 200;
    static constexpr std::uint32_t kMaxPollMs = 10'000;

    PendingWaitMonitor(std::uint64_t nowMs, std::uint32_t checkPoint, std::uint64_t overallLimitMs);

    Decision Update(std::uint64_t nowMs, std::uint32_t checkPoint, std::uint32_t waitHintMs);

private:
    std::uint64_t startMs_;
    std::uint64_t lastProgressMs_;
    std::uint32_t lastCheckPoint_;
    std::uint64_t overallLimitMs_;
};

} // namespace winsvc
