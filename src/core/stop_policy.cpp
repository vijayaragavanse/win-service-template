#include "core/stop_policy.h"

#include <algorithm>

namespace winsvc {

const wchar_t* StopReasonName(StopReason reason)
{
    switch (reason)
    {
    case StopReason::Stop:
        return L"stop requested";
    case StopReason::Preshutdown:
        return L"system preshutdown";
    case StopReason::Shutdown:
        return L"system shutdown";
    case StopReason::WorkerFailed:
        return L"worker failed";
    }
    return L"unknown";
}

StopPlan PlanStop(StopReason reason, std::uint32_t preshutdownTimeoutMs, const StopTimings& timings)
{
    StopPlan plan{};
    plan.checkpointIntervalMs = std::max<std::uint32_t>(timings.checkpointIntervalMs, 1);
    // Wait hint = 3 checkpoint intervals: slack in case our thread is delayed.
    plan.waitHintMs = plan.checkpointIntervalMs * 3;

    switch (reason)
    {
    case StopReason::Preshutdown: {
        const std::uint32_t margin = std::min<std::uint32_t>(2'000, preshutdownTimeoutMs / 5);
        plan.budgetMs = preshutdownTimeoutMs - margin;
        break;
    }
    case StopReason::Shutdown:
        plan.budgetMs = timings.shutdownBudgetMs;
        break;
    case StopReason::Stop:
    case StopReason::WorkerFailed:
        plan.budgetMs = timings.stopBudgetMs;
        break;
    }
    return plan;
}

} // namespace winsvc
