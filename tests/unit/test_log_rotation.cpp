#include "core/log_rotation.h"

#include <gtest/gtest.h>

using namespace winsvc;
using Kind = RotationStep::Kind;

TEST(ShouldRotate, DisabledWhenMaxBytesIsZero)
{
    EXPECT_FALSE(ShouldRotate(10'000'000, 100, {0, 5}));
}

TEST(ShouldRotate, NeverRotatesAnEmptyFile)
{
    // A single line larger than the limit must be written, not rotated forever.
    EXPECT_FALSE(ShouldRotate(0, 5'000, {1'000, 5}));
}

TEST(ShouldRotate, RotatesOnlyWhenTheLimitWouldBeExceeded)
{
    const RotationPolicy p{1'000, 5};
    EXPECT_FALSE(ShouldRotate(900, 100, p)); // lands exactly on the limit
    EXPECT_TRUE(ShouldRotate(900, 101, p));
    EXPECT_TRUE(ShouldRotate(1'000, 1, p));
    EXPECT_TRUE(ShouldRotate(5'000, 1, p)); // already over (e.g. limit lowered)
}

TEST(ShouldRotate, NoOverflowNearUint64Max)
{
    const RotationPolicy p{UINT64_MAX, 1};
    EXPECT_FALSE(ShouldRotate(UINT64_MAX - 10, 10, p));
    EXPECT_TRUE(ShouldRotate(UINT64_MAX - 10, 11, p));
}

TEST(RotatedName, InsertsIndexBeforeExtension)
{
    EXPECT_EQ(RotatedName(L"C:\\logs\\winsvc.log", 1), L"C:\\logs\\winsvc.1.log");
    EXPECT_EQ(RotatedName(L"winsvc.log", 12), L"winsvc.12.log");
    EXPECT_EQ(RotatedName(L"a.b.log", 2), L"a.b.2.log");
}

TEST(RotatedName, HandlesNamesWithoutExtension)
{
    EXPECT_EQ(RotatedName(L"C:\\logs\\winsvc", 1), L"C:\\logs\\winsvc.1");
    // The dot belongs to the directory, not the file.
    EXPECT_EQ(RotatedName(L"C:\\my.dir\\winsvc", 3), L"C:\\my.dir\\winsvc.3");
    // A leading dot is part of the name (".hidden"), not an extension.
    EXPECT_EQ(RotatedName(L"C:\\logs\\.hidden", 1), L"C:\\logs\\.hidden.1");
}

TEST(BuildRotationPlan, ShiftsFilesFromOldestToNewest)
{
    const std::vector<RotationStep> expected{
        {Kind::Delete, L"x.3.log", L""},
        {Kind::Move, L"x.2.log", L"x.3.log"},
        {Kind::Move, L"x.1.log", L"x.2.log"},
        {Kind::Move, L"x.log", L"x.1.log"},
    };
    EXPECT_EQ(BuildRotationPlan(L"x.log", 3), expected);
}

TEST(BuildRotationPlan, SingleBackup)
{
    const std::vector<RotationStep> expected{
        {Kind::Delete, L"x.1.log", L""},
        {Kind::Move, L"x.log", L"x.1.log"},
    };
    EXPECT_EQ(BuildRotationPlan(L"x.log", 1), expected);
}

TEST(BuildRotationPlan, ZeroBackupsJustDeletesTheBaseFile)
{
    const std::vector<RotationStep> expected{{Kind::Delete, L"x.log", L""}};
    EXPECT_EQ(BuildRotationPlan(L"x.log", 0), expected);
}

TEST(FormatLogLine, HasFixedWidthPrefix)
{
    const LogTimestamp ts{2026, 1, 2, 3, 4, 5, 6};
    EXPECT_EQ(FormatLogLine(ts, L"INFO", 42, L"hello"), L"2026-01-02 03:04:05.006 [INFO ] [tid 42] hello");
    EXPECT_EQ(FormatLogLine(ts, L"ERROR", 1, L""), L"2026-01-02 03:04:05.006 [ERROR] [tid 1] ");
}
