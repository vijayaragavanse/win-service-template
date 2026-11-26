#include "win/file_logger.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using namespace winsvc;
namespace fs = std::filesystem;

// A test fixture (TEST_F): every test gets its own empty temp directory,
// removed again in TearDown even if the test fails.
class FileLoggerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir_ = fs::temp_directory_path() / L"winsvc_tests" / info->name();
        fs::remove_all(dir_);
        fs::create_directories(dir_);
    }
    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    std::wstring PathOf(const wchar_t* name) const { return (dir_ / name).wstring(); }

    static std::string ReadAll(const std::wstring& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    fs::path dir_;
};

TEST_F(FileLoggerTest, CreatesMissingDirectoriesAndAppendsUtf8Lines)
{
    const auto path = PathOf(L"nested\\deeper\\app.log");
    FileLogger log(path, {0, 0});
    ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));

    EXPECT_TRUE(log.Write(LogLevel::Info, L"first"));
    EXPECT_TRUE(log.Write(LogLevel::Error, L"café")); // non-ASCII must become UTF-8
    EXPECT_TRUE(log.Flush());

    const auto text = ReadAll(path);
    EXPECT_NE(text.find("[INFO ]"), std::string::npos);
    EXPECT_NE(text.find("first\r\n"), std::string::npos);
    EXPECT_NE(text.find("caf\xC3\xA9\r\n"), std::string::npos);
}

TEST_F(FileLoggerTest, AppendsToAnExistingFileAcrossReopen)
{
    const auto path = PathOf(L"app.log");
    {
        FileLogger log(path, {0, 0});
        ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));
        log.Write(LogLevel::Info, L"one");
    }
    {
        FileLogger log(path, {0, 0});
        ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));
        log.Write(LogLevel::Info, L"two");
    }
    const auto text = ReadAll(path);
    EXPECT_LT(text.find("one"), text.find("two"));
}

TEST_F(FileLoggerTest, RotatesAndKeepsOnlyMaxBackups)
{
    const auto path = PathOf(L"app.log");
    FileLogger log(path, {200, 2}); // tiny limit: roughly two lines per file
    ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));

    for (int i = 0; i < 20; ++i)
        ASSERT_TRUE(log.Write(LogLevel::Info, L"line " + std::to_wstring(i)));

    EXPECT_TRUE(fs::exists(path));
    EXPECT_TRUE(fs::exists(PathOf(L"app.1.log")));
    EXPECT_TRUE(fs::exists(PathOf(L"app.2.log")));
    EXPECT_FALSE(fs::exists(PathOf(L"app.3.log"))) << "only maxBackups files may be kept";
    EXPECT_LE(fs::file_size(path), 200u);

    // The newest line is in the live file, an older one in the backup.
    EXPECT_NE(ReadAll(path).find("line 19"), std::string::npos);
    EXPECT_EQ(ReadAll(PathOf(L"app.2.log")).find("line 19"), std::string::npos);
}

TEST_F(FileLoggerTest, IsSafeToUseFromManyThreads)
{
    const auto path = PathOf(L"app.log");
    FileLogger log(path, {0, 0});
    ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));

    constexpr int kThreads = 8, kLines = 200;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t)
        threads.emplace_back([&log, t] {
            for (int i = 0; i < kLines; ++i)
                log.Write(LogLevel::Info, L"t" + std::to_wstring(t) + L" i" + std::to_wstring(i));
        });
    for (auto& th : threads)
        th.join();

    // Every line is complete (no interleaving inside a line).
    std::ifstream in(path);
    std::string line;
    int count = 0;
    while (std::getline(in, line))
    {
        ++count;
        EXPECT_NE(line.find("[tid "), std::string::npos);
    }
    EXPECT_EQ(count, kThreads * kLines);
}

// ---------------------------------------------------------------------------
// Negative flows
// ---------------------------------------------------------------------------
TEST_F(FileLoggerTest, WriteBeforeOpenFailsWithoutCrashing)
{
    FileLogger log(PathOf(L"app.log"), {0, 0});
    EXPECT_FALSE(log.IsOpen());
    EXPECT_FALSE(log.Write(LogLevel::Info, L"dropped"));
    EXPECT_FALSE(log.Flush());
}

TEST_F(FileLoggerTest, OpenFailsWhenThePathIsADirectory)
{
    fs::create_directories(dir_ / L"app.log");
    FileLogger log(PathOf(L"app.log"), {0, 0});
    EXPECT_NE(log.Open(), static_cast<DWORD>(NO_ERROR));
    EXPECT_FALSE(log.IsOpen());
}

TEST_F(FileLoggerTest, OpenFailsWhenParentCannotBeCreated)
{
    // A regular file where a directory is needed.
    std::ofstream(dir_ / L"blocker") << "x";
    FileLogger log(PathOf(L"blocker\\app.log"), {0, 0});
    EXPECT_EQ(log.Open(), static_cast<DWORD>(ERROR_PATH_NOT_FOUND));
}

TEST_F(FileLoggerTest, SecondWriterIsRejectedBecauseWeDoNotShareWrite)
{
    // Two processes (e.g. the service and a --console instance) must not
    // interleave into one file; the second Open fails with a sharing violation.
    const auto path = PathOf(L"app.log");
    FileLogger first(path, {0, 0});
    ASSERT_EQ(first.Open(), static_cast<DWORD>(NO_ERROR));
    FileLogger second(path, {0, 0});
    EXPECT_EQ(second.Open(), static_cast<DWORD>(ERROR_SHARING_VIOLATION));
}

TEST_F(FileLoggerTest, KeepsLoggingWhenRotationIsBlocked)
{
    const auto path = PathOf(L"app.log");
    FileLogger log(path, {200, 1});
    ASSERT_EQ(log.Open(), static_cast<DWORD>(NO_ERROR));
    log.Write(LogLevel::Info, L"fill the first file so a backup exists");
    log.Write(LogLevel::Info, L"and rotate once");
    log.Write(LogLevel::Info, L"more text to make the file big enough");
    ASSERT_TRUE(fs::exists(PathOf(L"app.1.log")));

    // Hold the backup open WITHOUT FILE_SHARE_DELETE: it can't be deleted or replaced.
    HANDLE lock = ::CreateFileW(PathOf(L"app.1.log").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    ASSERT_NE(lock, INVALID_HANDLE_VALUE);

    for (int i = 0; i < 10; ++i)
        EXPECT_TRUE(log.Write(LogLevel::Info, L"still logging " + std::to_wstring(i)));

    ::CloseHandle(lock);
    EXPECT_NE(ReadAll(path).find("still logging 9"), std::string::npos);
}
