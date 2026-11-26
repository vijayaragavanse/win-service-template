// Drives the real lifecycle state machine with a fake StatusReporter:
// no SCM, no admin rights, runs in CI.
#include "app/service_runner.h"

#include <gtest/gtest.h>

#include <future>
#include <mutex>
#include <stdexcept>
#include <vector>

using namespace winsvc;
using namespace std::chrono_literals;

namespace {

struct Reported
{
    DWORD state;
    DWORD waitHint;
    DWORD exitCode;
};

class FakeReporter : public StatusReporter
{
private:
    void DoReport(DWORD state, DWORD waitHintMs, DWORD exitCode) override
    {
        std::lock_guard lock(mutex_);
        reports_.push_back({state, waitHintMs, exitCode});
        cv_.notify_all();
    }

public:
    // Waits until `state` has been reported at least once.
    bool WaitFor(DWORD state, std::chrono::milliseconds timeout = 2s)
    {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] {
            for (const auto& r : reports_)
                if (r.state == state)
                    return true;
            return false;
        });
    }

    std::vector<DWORD> States() const
    {
        std::lock_guard lock(mutex_);
        std::vector<DWORD> s;
        for (const auto& r : reports_)
            if (s.empty() || s.back() != r.state) // collapse repeated checkpoints
                s.push_back(r.state);
        return s;
    }

    size_t Count(DWORD state) const
    {
        std::lock_guard lock(mutex_);
        size_t n = 0;
        for (const auto& r : reports_)
            n += r.state == state;
        return n;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Reported> reports_;
};

RunnerConfig FastConfig()
{
    RunnerConfig c;
    c.tickInterval = 10ms;
    c.onTick = [](std::uint64_t) {};
    c.stopTimings.checkpointIntervalMs = 50;
    c.stopTimings.stopBudgetMs = 2'000;
    c.stopTimings.shutdownBudgetMs = 500;
    c.preshutdownTimeoutMs = 1'000;
    return c;
}

// Runs the runner on a background thread, like ServiceMain would.
struct Harness
{
    explicit Harness(RunnerConfig config) : runner(std::move(config), reporter, queue)
    {
        result = std::async(std::launch::async, [this] { return runner.Run(); });
    }
    FakeReporter reporter;
    ControlQueue queue;
    ServiceRunner runner;
    std::future<DWORD> result;
};

} // namespace

TEST(ServiceRunner, StartRunStopHappyPath)
{
    Harness h(FastConfig());
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::Stop});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(NO_ERROR));

    const std::vector<DWORD> expected{SERVICE_START_PENDING, SERVICE_RUNNING, SERVICE_STOP_PENDING};
    EXPECT_EQ(h.reporter.States(), expected) << "the runner never reports STOPPED; the host does";
    EXPECT_EQ(h.runner.LastStopReason(), StopReason::Stop);
}

TEST(ServiceRunner, PauseAndContinue)
{
    Harness h(FastConfig());
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::Pause});
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_PAUSED));
    h.queue.Push({ControlRequest::Continue});
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_CONTINUE_PENDING));
    h.queue.Push({ControlRequest::Stop});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);

    const std::vector<DWORD> expected{SERVICE_START_PENDING, SERVICE_RUNNING,  SERVICE_PAUSE_PENDING,
                                      SERVICE_PAUSED,        SERVICE_CONTINUE_PENDING, SERVICE_RUNNING,
                                      SERVICE_STOP_PENDING};
    EXPECT_EQ(h.reporter.States(), expected);
}

TEST(ServiceRunner, PowerAndSessionEventsDoNotChangeState)
{
    Harness h(FastConfig());
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::PowerEvent, PBT_APMSUSPEND});
    h.queue.Push({ControlRequest::PowerEvent, PBT_APMRESUMEAUTOMATIC});
    h.queue.Push({ControlRequest::SessionChange, WTS_SESSION_LOGON, 3});
    h.queue.Push({ControlRequest::Stop});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    const std::vector<DWORD> expected{SERVICE_START_PENDING, SERVICE_RUNNING, SERVICE_STOP_PENDING};
    EXPECT_EQ(h.reporter.States(), expected);
}

TEST(ServiceRunner, PreshutdownStopsWithinItsBudget)
{
    Harness h(FastConfig());
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::Preshutdown});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(NO_ERROR));
    EXPECT_EQ(h.runner.LastStopReason(), StopReason::Preshutdown);
}

TEST(ServiceRunner, SlowCleanupReportsMovingCheckpoints)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled out";
#else
    auto cfg = FastConfig();
    cfg.hooks.slowStopMs = 400; // 400 ms cleanup, checkpoint every 50 ms
    Harness h(cfg);
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::Stop});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(NO_ERROR));
    EXPECT_GE(h.reporter.Count(SERVICE_STOP_PENDING), 4u) << "STOP_PENDING must be re-reported while waiting";
#endif
}

// ---------------------------------------------------------------------------
// Negative flows
// ---------------------------------------------------------------------------
TEST(ServiceRunner, ContinueWhileRunningAndDoublePauseAreIgnored)
{
    Harness h(FastConfig());
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    h.queue.Push({ControlRequest::Continue}); // not paused: ignored
    h.queue.Push({ControlRequest::Pause});
    h.queue.Push({ControlRequest::Pause}); // already paused: ignored
    h.queue.Push({ControlRequest::Stop});  // stop while paused
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(NO_ERROR));
    EXPECT_EQ(h.reporter.Count(SERVICE_PAUSE_PENDING), 1u);
    EXPECT_EQ(h.reporter.Count(SERVICE_CONTINUE_PENDING), 0u);
}

TEST(ServiceRunner, WorkerFailureStopsWithNonZeroExitCodeSoRecoveryRuns)
{
    auto cfg = FastConfig();
    cfg.onTick = [](std::uint64_t) { throw std::runtime_error("boom"); };
    Harness h(cfg);
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(ERROR_UNHANDLED_EXCEPTION));
    EXPECT_EQ(h.runner.LastStopReason(), StopReason::WorkerFailed);
}

TEST(ServiceRunner, HungCleanupIsAbandonedAtTheBudgetButStillExitsCleanly)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled out";
#else
    auto cfg = FastConfig();
    cfg.hooks.slowStopMs = 3'000;         // cleanup takes 3 s...
    cfg.stopTimings.shutdownBudgetMs = 300; // ...but shutdown allows only 300 ms
    Harness h(cfg);
    ASSERT_TRUE(h.reporter.WaitFor(SERVICE_RUNNING));
    const auto start = ::GetTickCount64();
    h.queue.Push({ControlRequest::Shutdown});
    ASSERT_EQ(h.result.wait_for(5s), std::future_status::ready);
    const auto elapsed = ::GetTickCount64() - start;
    EXPECT_GE(elapsed, 250u);
    EXPECT_LT(elapsed, 1'500u) << "must give up at the budget, not wait for the worker";
    // A requested stop reports 0 even on timeout, so the SCM does not restart us.
    EXPECT_EQ(h.result.get(), static_cast<DWORD>(NO_ERROR));
#endif
}
