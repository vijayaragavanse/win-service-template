#include "core/cli.h"

#include <gtest/gtest.h>

using namespace winsvc;

namespace {
CommandLine ParseOk(std::vector<std::wstring> args)
{
    auto r = ParseCommandLine(args);
    EXPECT_TRUE(r.ok()) << "unexpected error: " << r.error;
    return r.value.value_or(CommandLine{});
}
} // namespace

// ---------------------------------------------------------------------------
// ParseUInt32
// ---------------------------------------------------------------------------
TEST(ParseUInt32, AcceptsPlainDecimal)
{
    std::uint32_t v = 0;
    EXPECT_TRUE(ParseUInt32(L"0", v));
    EXPECT_EQ(v, 0u);
    EXPECT_TRUE(ParseUInt32(L"30000", v));
    EXPECT_EQ(v, 30000u);
    EXPECT_TRUE(ParseUInt32(L"4294967295", v));
    EXPECT_EQ(v, 4294967295u);
}

TEST(ParseUInt32, RejectsGarbageAndOverflow)
{
    std::uint32_t v = 7;
    for (const wchar_t* bad : {L"", L"-1", L"+1", L" 1", L"1 ", L"1.5", L"0x10", L"abc", L"4294967296",
                               L"99999999999"})
    {
        EXPECT_FALSE(ParseUInt32(bad, v)) << "accepted: " << bad;
        EXPECT_EQ(v, 7u) << "output must be untouched on failure";
    }
}

// ---------------------------------------------------------------------------
// Positive flows
// ---------------------------------------------------------------------------
TEST(ParseCommandLine, NoArgumentsMeansHelp)
{
    EXPECT_EQ(ParseOk({}).command, Command::Help);
}

TEST(ParseCommandLine, RecognisesEveryCommand)
{
    EXPECT_EQ(ParseOk({L"install"}).command, Command::Install);
    EXPECT_EQ(ParseOk({L"uninstall"}).command, Command::Uninstall);
    EXPECT_EQ(ParseOk({L"start"}).command, Command::Start);
    EXPECT_EQ(ParseOk({L"stop"}).command, Command::Stop);
    EXPECT_EQ(ParseOk({L"pause"}).command, Command::Pause);
    EXPECT_EQ(ParseOk({L"continue"}).command, Command::Continue);
    EXPECT_EQ(ParseOk({L"status"}).command, Command::Status);
    EXPECT_EQ(ParseOk({L"--console"}).command, Command::Console);
    EXPECT_EQ(ParseOk({L"--service"}).command, Command::Service);
    EXPECT_EQ(ParseOk({L"/?"}).command, Command::Help);
}

TEST(ParseCommandLine, CommandsAreCaseInsensitive)
{
    EXPECT_EQ(ParseOk({L"INSTALL"}).command, Command::Install);
    EXPECT_EQ(ParseOk({L"--Console"}).command, Command::Console);
}

TEST(ParseCommandLine, InstallUsesDefaultPreshutdownTimeout)
{
    EXPECT_EQ(ParseOk({L"install"}).preshutdownTimeoutMs, kDefaultPreshutdownTimeoutMs);
}

TEST(ParseCommandLine, InstallAcceptsPreshutdownTimeoutAtBounds)
{
    EXPECT_EQ(ParseOk({L"install", L"--preshutdown-timeout", L"1000"}).preshutdownTimeoutMs, 1000u);
    EXPECT_EQ(ParseOk({L"install", L"--preshutdown-timeout", L"600000"}).preshutdownTimeoutMs, 600000u);
}

TEST(ParseCommandLine, StartWithoutOptionsForwardsNothing)
{
    const auto cl = ParseOk({L"start"});
    EXPECT_TRUE(cl.forwardedArgs.empty());
    EXPECT_EQ(cl.runtime, RuntimeOptions{});
}

TEST(ParseCommandLine, StartForwardsRuntimeOptionsVerbatim)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled out";
#else
    const auto cl = ParseOk({L"start", L"--slow-stop", L"4000", L"--crash-after", L"5"});
    EXPECT_EQ(cl.runtime.slowStopMs, 4000u);
    EXPECT_EQ(cl.runtime.crashAfterSeconds, 5u);
    EXPECT_FALSE(cl.runtime.waitForDebugger);
    const std::vector<std::wstring> expected{L"--slow-stop", L"4000", L"--crash-after", L"5"};
    EXPECT_EQ(cl.forwardedArgs, expected);
#endif
}

TEST(ParseCommandLine, ConsoleAcceptsRuntimeOptionsButForwardsNothing)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled out";
#else
    const auto cl = ParseOk({L"--console", L"--wait-for-debugger"});
    EXPECT_TRUE(cl.runtime.waitForDebugger);
    EXPECT_TRUE(cl.forwardedArgs.empty());
#endif
}

TEST(ParseRuntimeOptions, EmptyIsDefault)
{
    std::wstring error;
    const auto o = ParseRuntimeOptions({}, error);
    ASSERT_TRUE(o.has_value());
    EXPECT_EQ(*o, RuntimeOptions{});
}

TEST(ParseRuntimeOptions, RejectsEverythingWhenHooksDisabled)
{
#if defined(WINSVC_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "test hooks compiled in";
#else
    std::wstring error;
    EXPECT_FALSE(ParseRuntimeOptions({L"--slow-stop", L"10"}, error).has_value());
    EXPECT_NE(error.find(L"disabled"), std::wstring::npos);
#endif
}

// ---------------------------------------------------------------------------
// Negative flows: table-driven with a value-parameterised test (TEST_P).
// Each row is a command line that must be rejected with an error mentioning `expect`.
// ---------------------------------------------------------------------------
struct BadCase
{
    const char* name;
    std::vector<std::wstring> args;
    std::wstring expect;
};

class ParseCommandLineRejects : public ::testing::TestWithParam<BadCase>
{
};

TEST_P(ParseCommandLineRejects, WithMeaningfulError)
{
    const auto& c = GetParam();
    const auto r = ParseCommandLine(c.args);
    EXPECT_FALSE(r.ok());
    EXPECT_NE(r.error.find(c.expect), std::wstring::npos)
        << "error text: " << r.error;
}

INSTANTIATE_TEST_SUITE_P(
    BadInput, ParseCommandLineRejects,
    ::testing::Values(
        BadCase{"UnknownCommand", {L"restart"}, L"unknown command"},
        BadCase{"EmptyCommand", {L""}, L"unknown command"},
        BadCase{"ExtraArgToStop", {L"stop", L"now"}, L"unexpected argument"},
        BadCase{"ExtraArgToStatus", {L"status", L"-v"}, L"unexpected argument"},
        BadCase{"ArgsToServiceMode", {L"--service", L"x"}, L"unexpected argument"},
        BadCase{"InstallUnknownOption", {L"install", L"--fast"}, L"unknown option"},
        BadCase{"InstallMissingValue", {L"install", L"--preshutdown-timeout"}, L"missing value"},
        BadCase{"InstallNonNumeric", {L"install", L"--preshutdown-timeout", L"soon"}, L"invalid number"},
        BadCase{"InstallNegative", {L"install", L"--preshutdown-timeout", L"-5"}, L"invalid number"},
        BadCase{"InstallBelowMin", {L"install", L"--preshutdown-timeout", L"999"}, L"between"},
        BadCase{"InstallAboveMax", {L"install", L"--preshutdown-timeout", L"600001"}, L"between"},
        BadCase{"InstallOverflow", {L"install", L"--preshutdown-timeout", L"99999999999"}, L"invalid number"},
        BadCase{"InstallDuplicate",
                {L"install", L"--preshutdown-timeout", L"2000", L"--preshutdown-timeout", L"3000"},
                L"duplicate"},
        BadCase{"StartUnknownOption", {L"start", L"--turbo"}, L"unknown option"}),
    [](const ::testing::TestParamInfo<BadCase>& info) { return std::string(info.param.name); });

#if defined(WINSVC_ENABLE_TEST_HOOKS)
INSTANTIATE_TEST_SUITE_P(
    BadRuntimeOptions, ParseCommandLineRejects,
    ::testing::Values(BadCase{"CrashAfterZero", {L"start", L"--crash-after", L"0"}, L"between"},
                      BadCase{"CrashAfterMissing", {L"start", L"--crash-after"}, L"missing value"},
                      BadCase{"SlowStopTooLarge", {L"start", L"--slow-stop", L"600001"}, L"between"},
                      BadCase{"DuplicateWait",
                              {L"--console", L"--wait-for-debugger", L"--wait-for-debugger"},
                              L"duplicate"}),
    [](const ::testing::TestParamInfo<BadCase>& info) { return std::string(info.param.name); });
#endif

TEST(UsageText, MentionsEveryCommand)
{
    const auto text = UsageText();
    for (const wchar_t* word :
         {L"install", L"uninstall", L"start", L"stop", L"pause", L"continue", L"status", L"--console"})
        EXPECT_NE(text.find(word), std::wstring::npos);
}
