#include "core/control_queue.h"
#include "core/stop_policy.h"

#include <gtest/gtest.h>

#include <thread>

using namespace winsvc;
using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// ControlQueue
// ---------------------------------------------------------------------------
TEST(ControlQueue, PreservesOrder)
{
    ControlQueue q;
    q.Push({ControlRequest::Pause});
    q.Push({ControlRequest::Continue});
    q.Push({ControlRequest::Stop});
    EXPECT_EQ(q.WaitPop().request, ControlRequest::Pause);
    EXPECT_EQ(q.WaitPop().request, ControlRequest::Continue);
    EXPECT_EQ(q.WaitPop().request, ControlRequest::Stop);
    EXPECT_TRUE(q.Empty());
}

TEST(ControlQueue, CarriesEventData)
{
    ControlQueue q;
    q.Push({ControlRequest::SessionChange, WTS_SESSION_LOGON, 7});
    const auto e = q.WaitPop();
    EXPECT_EQ(e.eventType, static_cast<DWORD>(WTS_SESSION_LOGON));
    EXPECT_EQ(e.sessionId, 7u);
}

TEST(ControlQueue, TimedWaitReturnsNothingWhenEmpty)
{
    ControlQueue q;
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(q.WaitPop(50ms).has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 45ms);
}

TEST(ControlQueue, WakesABlockedWaiterFromAnotherThread)
{
    ControlQueue q;
    std::thread producer([&] {
        std::this_thread::sleep_for(30ms);
        q.Push({ControlRequest::Stop});
    });
    const auto e = q.WaitPop(5s);
    producer.join();
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->request, ControlRequest::Stop);
}

// ---------------------------------------------------------------------------
// PlanStop
// ---------------------------------------------------------------------------
TEST(PlanStop, NormalStopUsesStopBudget)
{
    StopTimings t;
    t.stopBudgetMs = 12'345;
    const auto p = PlanStop(StopReason::Stop, 30'000, t);
    EXPECT_EQ(p.budgetMs, 12'345u);
    EXPECT_EQ(p.checkpointIntervalMs, 1'000u);
    EXPECT_EQ(p.waitHintMs, 3'000u) << "wait hint leaves slack over the checkpoint interval";
}

TEST(PlanStop, PreshutdownKeepsASafetyMarginBelowTheTimeout)
{
    EXPECT_EQ(PlanStop(StopReason::Preshutdown, 30'000).budgetMs, 28'000u); // margin capped at 2 s
    EXPECT_EQ(PlanStop(StopReason::Preshutdown, 5'000).budgetMs, 4'000u);   // margin = 1/5
    EXPECT_EQ(PlanStop(StopReason::Preshutdown, 1'000).budgetMs, 800u);
    EXPECT_LT(PlanStop(StopReason::Preshutdown, 600'000).budgetMs, 600'000u);
}

TEST(PlanStop, ShutdownUsesTheShortShutdownBudget)
{
    StopTimings t;
    t.shutdownBudgetMs = 4'000;
    EXPECT_EQ(PlanStop(StopReason::Shutdown, 30'000, t).budgetMs, 4'000u);
}

TEST(PlanStop, ZeroCheckpointIntervalIsClamped)
{
    StopTimings t;
    t.checkpointIntervalMs = 0;
    EXPECT_GE(PlanStop(StopReason::Stop, 30'000, t).checkpointIntervalMs, 1u);
}
