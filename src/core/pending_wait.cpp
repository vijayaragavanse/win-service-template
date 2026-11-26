#include "core/pending_wait.h"

#include <algorithm>

namespace winsvc {

PendingWaitMonitor::PendingWaitMonitor(std::uint64_t nowMs, std::uint32_t checkPoint,
                                       std::uint64_t overallLimitMs)
    : startMs_(nowMs), lastProgressMs_(nowMs), lastCheckPoint_(checkPoint), overallLimitMs_(overallLimitMs)
{
}

PendingWaitMonitor::Decision PendingWaitMonitor::Update(std::uint64_t nowMs, std::uint32_t checkPoint,
                                                        std::uint32_t waitHintMs)
{
    if (nowMs - startMs_ >= overallLimitMs_)
        return {Verdict::Overdue, 0};

    // Any change counts as progress. (A service restarting its pending phase
    // may legitimately reset the checkpoint to a lower value.)
    if (checkPoint != lastCheckPoint_)
    {
        lastCheckPoint_ = checkPoint;
        lastProgressMs_ = nowMs;
    }

    const std::uint32_t hint = std::max(waitHintMs, kMinWaitHintMs);
    if (nowMs - lastProgressMs_ > hint)
        return {Verdict::TimedOut, 0};

    return {Verdict::KeepWaiting, std::clamp(hint / 10, kMinPollMs, kMaxPollMs)};
}

} // namespace winsvc
