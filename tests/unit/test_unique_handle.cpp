#include "win/unique_handle.h"

#include <gtest/gtest.h>

using namespace winsvc;

namespace {
// GetHandleInformation fails on a closed handle: an easy way to prove we closed it.
bool IsOpenHandle(HANDLE h)
{
    DWORD flags = 0;
    return ::GetHandleInformation(h, &flags) != FALSE;
}

HANDLE NewEvent()
{
    return ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
} // namespace

TEST(UniqueHandle, DefaultIsInvalid)
{
    UniqueKernelHandle h;
    EXPECT_FALSE(h);
    EXPECT_EQ(h.get(), nullptr);

    UniqueFileHandle f;
    EXPECT_FALSE(f);
    EXPECT_EQ(f.get(), INVALID_HANDLE_VALUE) << "file handles use -1 as the invalid value";
}

TEST(UniqueHandle, ClosesOnDestruction)
{
    HANDLE raw = NewEvent();
    ASSERT_NE(raw, nullptr);
    {
        UniqueKernelHandle h(raw);
        EXPECT_TRUE(IsOpenHandle(raw));
    }
    EXPECT_FALSE(IsOpenHandle(raw));
}

TEST(UniqueHandle, MoveTransfersOwnershipExactlyOnce)
{
    HANDLE raw = NewEvent();
    UniqueKernelHandle a(raw);
    UniqueKernelHandle b(std::move(a));
    EXPECT_FALSE(a); // NOLINT(bugprone-use-after-move): checking the moved-from state is the point
    EXPECT_EQ(b.get(), raw);

    UniqueKernelHandle c;
    c = std::move(b);
    EXPECT_FALSE(b); // NOLINT(bugprone-use-after-move)
    EXPECT_TRUE(IsOpenHandle(raw));
    c.reset();
    EXPECT_FALSE(IsOpenHandle(raw));
}

TEST(UniqueHandle, ResetClosesThePreviousHandle)
{
    HANDLE first = NewEvent();
    HANDLE second = NewEvent();
    UniqueKernelHandle h(first);
    h.reset(second);
    EXPECT_FALSE(IsOpenHandle(first));
    EXPECT_TRUE(IsOpenHandle(second));
}

TEST(UniqueHandle, ReleaseDoesNotClose)
{
    HANDLE raw = NewEvent();
    UniqueKernelHandle h(raw);
    EXPECT_EQ(h.release(), raw);
    EXPECT_FALSE(h);
    EXPECT_TRUE(IsOpenHandle(raw));
    ::CloseHandle(raw);
}

TEST(UniqueHandle, SelfMoveAssignmentIsHarmless)
{
    HANDLE raw = NewEvent();
    UniqueKernelHandle h(raw);
    auto& alias = h;
    h = std::move(alias);
    EXPECT_TRUE(IsOpenHandle(raw));
}
