#include "app/worker.h"

#include <gtest/gtest.h>

#include <atomic>
#include <stdexcept>

using namespace winsvc;
using namespace std::chrono_literals;

namespace {
WorkerConfig FastConfig(std::chrono::milliseconds tick = 10ms)
{
    WorkerConfig c;
    c.tickInterval = tick;
    c.onTick = [](std::uint64_t) {};
    return c;
}

ULONGLONG MsSince(ULONGLONG start)
{
    return ::GetTickCount64() - start;
}
} // namespace

TEST(Worker, StopsPromptlyBecauseItNeverBusyWaits)
{
    Worker w(FastConfig(1h)); // next tick is an hour away: the thread is blocked in the kernel
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    const auto start = ::GetTickCount64();
    w.RequestStop();
    EXPECT_TRUE(w.WaitForExit(2'000));
    EXPECT_LT(MsSince(start), 500u);
    EXPECT_EQ(w.ExitCode(), static_cast<DWORD>(NO_ERROR));
}

TEST(Worker, DestructorStopsAndJoins)
{
    std::atomic<int> ticks{0};
    {
        auto cfg = FastConfig(5ms);
        cfg.onTick = [&](std::uint64_t) { ++ticks; };
        Worker w(cfg);
        ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
        std::this_thread::sleep_for(50ms);
    } // ~Worker: RequestStop + join
    const int after = ticks.load();
    std::this_thread::sleep_for(30ms);
    EXPECT_EQ(ticks.load(), after) << "no ticks after destruction";
    EXPECT_GT(after, 0);
}

TEST(Worker, TicksAdvanceAndStopWhilePaused)
{
    Worker w(FastConfig(5ms));
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    std::this_thread::sleep_for(60ms);
    EXPECT_GT(w.Ticks(), 2u);

    ASSERT_TRUE(w.Pause(1'000));
    EXPECT_TRUE(w.IsPaused());
    const auto frozen = w.Ticks();
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(w.Ticks(), frozen) << "a paused worker does no work";

    ASSERT_TRUE(w.Resume(1'000));
    EXPECT_FALSE(w.IsPaused());
    std::this_thread::sleep_for(50ms);
    EXPECT_GT(w.Ticks(), frozen);
}

TEST(Worker, StopWhilePausedWorks)
{
    Worker w(FastConfig());
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    ASSERT_TRUE(w.Pause(1'000));
    w.RequestStop();
    EXPECT_TRUE(w.WaitForExit(1'000));
}

TEST(Worker, DeliversPowerAndSessionNotificationsOnTheWorkerThread)
{
    Worker w(FastConfig(1h));
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    w.NotifyPowerEvent(PBT_APMSUSPEND);
    w.NotifyPowerEvent(PBT_APMRESUMEAUTOMATIC);
    w.NotifySessionChange(WTS_SESSION_LOCK, 1);
    for (int i = 0; i < 100 && w.NotificationsHandled() < 3; ++i)
        std::this_thread::sleep_for(5ms);
    EXPECT_EQ(w.NotificationsHandled(), 3u);
}

TEST(Worker, ThrowingWorkEndsTheWorkerAndReportsIt)
{
    std::atomic<DWORD> reported{0};
    auto cfg = FastConfig(5ms);
    cfg.onTick = [](std::uint64_t) { throw std::runtime_error("disk full"); };
    Worker w(cfg, [&](DWORD code) { reported = code; });
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    ASSERT_TRUE(w.WaitForExit(2'000));
    EXPECT_EQ(w.ExitCode(), static_cast<DWORD>(ERROR_UNHANDLED_EXCEPTION));
    for (int i = 0; i < 100 && reported == 0; ++i) // callback runs just after the exited event
        std::this_thread::sleep_for(5ms);
    EXPECT_EQ(reported.load(), static_cast<DWORD>(ERROR_UNHANDLED_EXCEPTION));
}

TEST(Worker, RequestedStopDoesNotTriggerTheFailureCallback)
{
    bool called = false;
    Worker w(FastConfig(), [&](DWORD) { called = true; });
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    w.RequestStop();
    ASSERT_TRUE(w.WaitForExit(1'000));
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(called);
}

// ---------------------------------------------------------------------------
// Negative flows
// ---------------------------------------------------------------------------
TEST(Worker, StartTwiceIsRejected)
{
    Worker w(FastConfig());
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    EXPECT_EQ(w.Start(), static_cast<DWORD>(ERROR_ALREADY_INITIALIZED));
}

TEST(Worker, PauseBeforeStartFails)
{
    Worker w(FastConfig());
    EXPECT_FALSE(w.Pause(10));
}

TEST(Worker, PauseAfterExitFailsFast)
{
    Worker w(FastConfig());
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    w.RequestStop();
    ASSERT_TRUE(w.WaitForExit(1'000));
    const auto start = ::GetTickCount64();
    EXPECT_FALSE(w.Pause(2'000));
    EXPECT_LT(MsSince(start), 500u) << "must not wait for a handshake that cannot happen";
}

TEST(Worker, WaitForExitTimesOutWhileCleanupRuns)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled out";
#else
    auto cfg = FastConfig(1h);
    cfg.hooks.slowStopMs = 300;
    Worker w(cfg);
    ASSERT_EQ(w.Start(), static_cast<DWORD>(NO_ERROR));
    w.RequestStop();
    EXPECT_FALSE(w.WaitForExit(50)) << "cleanup still running";
    EXPECT_TRUE(w.WaitForExit(2'000));
#endif
}

TEST(Worker, NeverStartedWorkerIsTreatedAsExited)
{
    Worker w(FastConfig());
    EXPECT_TRUE(w.WaitForExit(0));
}
