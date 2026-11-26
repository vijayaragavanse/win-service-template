#include "core/pending_wait.h"

#include <gtest/gtest.h>

using namespace winsvc;
using Verdict = PendingWaitMonitor::Verdict;

constexpr std::uint64_t kNoLimit = UINT64_MAX;

TEST(PendingWaitMonitor, KeepsWaitingWhileCheckpointAdvances)
{
    PendingWaitMonitor m(0, 1, kNoLimit);
    // Wait hint 3 s; checkpoint moves every 2.5 s -> never stalls.
    for (std::uint32_t i = 2; i < 50; ++i)
        EXPECT_EQ(m.Update(i * 2'500ull, i, 3'000).verdict, Verdict::KeepWaiting);
}

TEST(PendingWaitMonitor, TimesOutWhenCheckpointStallsBeyondWaitHint)
{
    PendingWaitMonitor m(0, 5, kNoLimit);
    EXPECT_EQ(m.Update(2'000, 5, 3'000).verdict, Verdict::KeepWaiting);
    EXPECT_EQ(m.Update(3'000, 5, 3'000).verdict, Verdict::KeepWaiting) << "exactly at the hint is still OK";
    EXPECT_EQ(m.Update(3'001, 5, 3'000).verdict, Verdict::TimedOut);
}

TEST(PendingWaitMonitor, ProgressResetsTheStallTimer)
{
    PendingWaitMonitor m(0, 1, kNoLimit);
    EXPECT_EQ(m.Update(2'900, 1, 3'000).verdict, Verdict::KeepWaiting);
    EXPECT_EQ(m.Update(2'950, 2, 3'000).verdict, Verdict::KeepWaiting); // progress at 2950
    EXPECT_EQ(m.Update(5'900, 2, 3'000).verdict, Verdict::KeepWaiting); // 2950 ms since progress
    EXPECT_EQ(m.Update(6'000, 2, 3'000).verdict, Verdict::TimedOut);    // 3050 ms since progress
}

TEST(PendingWaitMonitor, CheckpointResetCountsAsProgress)
{
    PendingWaitMonitor m(0, 9, kNoLimit);
    EXPECT_EQ(m.Update(2'000, 1, 3'000).verdict, Verdict::KeepWaiting);
    EXPECT_EQ(m.Update(4'500, 1, 3'000).verdict, Verdict::KeepWaiting);
}

TEST(PendingWaitMonitor, ZeroWaitHintGetsAMinimumGracePeriod)
{
    PendingWaitMonitor m(0, 0, kNoLimit);
    EXPECT_EQ(m.Update(500, 0, 0).verdict, Verdict::KeepWaiting);
    EXPECT_EQ(m.Update(PendingWaitMonitor::kMinWaitHintMs + 1, 0, 0).verdict, Verdict::TimedOut);
}

TEST(PendingWaitMonitor, OverallLimitWinsEvenWithProgress)
{
    PendingWaitMonitor m(1'000, 0, 10'000);
    EXPECT_EQ(m.Update(5'000, 1, 3'000).verdict, Verdict::KeepWaiting);
    EXPECT_EQ(m.Update(11'000, 2, 3'000).verdict, Verdict::Overdue);
}

TEST(PendingWaitMonitor, PollIntervalIsATenthOfTheHintClamped)
{
    PendingWaitMonitor m(0, 0, kNoLimit);
    EXPECT_EQ(m.Update(0, 0, 5'000).sleepMs, 500u);
    EXPECT_EQ(m.Update(0, 1, 1'000).sleepMs, PendingWaitMonitor::kMinPollMs);
    EXPECT_EQ(m.Update(0, 2, 600'000).sleepMs, PendingWaitMonitor::kMaxPollMs);
}
