#include "core/status_tracker.h"

#include <gtest/gtest.h>

using namespace winsvc;

namespace {
constexpr DWORD kAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PAUSE_CONTINUE | SERVICE_ACCEPT_PRESHUTDOWN;
}

TEST(StatusTracker, StartPendingAcceptsNoControlsAndCountsCheckpoints)
{
    StatusTracker t(kAccepted);
    auto s1 = t.Report(SERVICE_START_PENDING, 3000);
    ASSERT_TRUE(s1);
    EXPECT_EQ(s1->dwServiceType, static_cast<DWORD>(SERVICE_WIN32_OWN_PROCESS));
    EXPECT_EQ(s1->dwControlsAccepted, 0u);
    EXPECT_EQ(s1->dwCheckPoint, 1u);
    EXPECT_EQ(s1->dwWaitHint, 3000u);

    auto s2 = t.Report(SERVICE_START_PENDING, 3000);
    EXPECT_EQ(s2->dwCheckPoint, 2u) << "same pending state again must bump the checkpoint";
}

TEST(StatusTracker, StableStatesHaveZeroCheckpointAndWaitHint)
{
    StatusTracker t(kAccepted);
    t.Report(SERVICE_START_PENDING, 3000);
    t.Report(SERVICE_START_PENDING, 3000);
    auto running = t.Report(SERVICE_RUNNING, 9999); // a wait hint on a stable state is ignored
    ASSERT_TRUE(running);
    EXPECT_EQ(running->dwCheckPoint, 0u);
    EXPECT_EQ(running->dwWaitHint, 0u);
    EXPECT_EQ(running->dwControlsAccepted, kAccepted);
}

TEST(StatusTracker, NewPendingStateRestartsCheckpointAtOne)
{
    StatusTracker t(kAccepted);
    t.Report(SERVICE_START_PENDING, 1000);
    t.Report(SERVICE_START_PENDING, 1000);
    t.Report(SERVICE_RUNNING);
    EXPECT_EQ(t.Report(SERVICE_PAUSE_PENDING, 1000)->dwCheckPoint, 1u);
    EXPECT_EQ(t.Report(SERVICE_PAUSED)->dwCheckPoint, 0u);
    EXPECT_EQ(t.Report(SERVICE_CONTINUE_PENDING, 1000)->dwCheckPoint, 1u);
    t.Report(SERVICE_RUNNING);
    EXPECT_EQ(t.Report(SERVICE_STOP_PENDING, 3000)->dwCheckPoint, 1u);
    EXPECT_EQ(t.Report(SERVICE_STOP_PENDING, 3000)->dwCheckPoint, 2u);
    EXPECT_EQ(t.Report(SERVICE_STOP_PENDING, 3000)->dwCheckPoint, 3u);
}

TEST(StatusTracker, StopPendingAcceptsNoControls)
{
    StatusTracker t(kAccepted);
    t.Report(SERVICE_RUNNING);
    EXPECT_EQ(t.Report(SERVICE_STOP_PENDING, 3000)->dwControlsAccepted, 0u);
}

TEST(StatusTracker, PausedStillAcceptsControls)
{
    StatusTracker t(kAccepted);
    t.Report(SERVICE_RUNNING);
    EXPECT_EQ(t.Report(SERVICE_PAUSED)->dwControlsAccepted, kAccepted);
}

TEST(StatusTracker, ExitCodesOnlyOnStopped)
{
    StatusTracker t(kAccepted);
    auto r = t.Report(SERVICE_RUNNING, 0, ERROR_ACCESS_DENIED);
    EXPECT_EQ(r->dwWin32ExitCode, static_cast<DWORD>(NO_ERROR)) << "exit code ignored while running";

    auto s = t.Report(SERVICE_STOPPED, 0, ERROR_TIMEOUT);
    EXPECT_EQ(s->dwWin32ExitCode, static_cast<DWORD>(ERROR_TIMEOUT));
    EXPECT_EQ(s->dwControlsAccepted, 0u);
    EXPECT_TRUE(t.IsStopped());
}

TEST(StatusTracker, ServiceSpecificExitCode)
{
    StatusTracker t(kAccepted);
    auto s = t.Report(SERVICE_STOPPED, 0, NO_ERROR, 42);
    EXPECT_EQ(s->dwWin32ExitCode, static_cast<DWORD>(ERROR_SERVICE_SPECIFIC_ERROR));
    EXPECT_EQ(s->dwServiceSpecificExitCode, 42u);
}

// Negative flows
TEST(StatusTracker, RejectsAnyReportAfterStopped)
{
    StatusTracker t(kAccepted);
    ASSERT_TRUE(t.Report(SERVICE_STOPPED));
    EXPECT_FALSE(t.Report(SERVICE_RUNNING));
    EXPECT_FALSE(t.Report(SERVICE_STOP_PENDING, 1000));
    EXPECT_FALSE(t.Report(SERVICE_STOPPED)) << "even a second STOPPED is refused";
    EXPECT_EQ(t.Current().dwCurrentState, static_cast<DWORD>(SERVICE_STOPPED));
}

TEST(StatusTracker, RejectsUnknownStates)
{
    StatusTracker t(kAccepted);
    EXPECT_FALSE(t.Report(0));
    EXPECT_FALSE(t.Report(42));
    EXPECT_FALSE(t.IsStopped());
}
