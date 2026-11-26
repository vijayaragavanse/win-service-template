#include "core/cli.h"

#include <limits>

namespace winsvc {
namespace {

// ASCII-only lowercase. Command names are ASCII; avoiding towlower keeps the
// result independent of the current C locale.
std::wstring ToLowerAscii(std::wstring_view s)
{
    std::wstring out(s);
    for (auto& ch : out)
    {
        if (ch >= L'A' && ch <= L'Z')
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

std::optional<Command> LookupCommand(const std::wstring& name)
{
    struct Entry
    {
        const wchar_t* name;
        Command command;
    };
    static constexpr Entry kCommands[] = {
        {L"install", Command::Install},  {L"uninstall", Command::Uninstall},
        {L"start", Command::Start},      {L"stop", Command::Stop},
        {L"pause", Command::Pause},      {L"continue", Command::Continue},
        {L"status", Command::Status},    {L"--console", Command::Console},
        {L"console", Command::Console},  {L"--service", Command::Service},
        {L"help", Command::Help},        {L"--help", Command::Help},
        {L"-h", Command::Help},          {L"/?", Command::Help},
    };
    for (const auto& e : kCommands)
    {
        if (name == e.name)
            return e.command;
    }
    return std::nullopt;
}

// Reads the value following option args[i]. Advances i on success.
bool ReadBoundedValue(const std::vector<std::wstring>& args, size_t& i, std::uint32_t minValue,
                      std::uint32_t maxValue, std::uint32_t& out, std::wstring& error)
{
    const std::wstring& option = args[i];
    if (i + 1 >= args.size())
    {
        error = L"missing value for " + option;
        return false;
    }
    const std::wstring& text = args[i + 1];
    std::uint32_t value = 0;
    if (!ParseUInt32(text, value))
    {
        error = L"invalid number for " + option + L": '" + text + L"'";
        return false;
    }
    if (value < minValue || value > maxValue)
    {
        error = option + L" must be between " + std::to_wstring(minValue) + L" and " +
                std::to_wstring(maxValue) + L" (got " + text + L")";
        return false;
    }
    out = value;
    ++i;
    return true;
}

} // namespace

bool ParseUInt32(std::wstring_view text, std::uint32_t& out)
{
    if (text.empty() || text.size() > 10) // 4294967295 has 10 digits
        return false;

    std::uint64_t value = 0;
    for (wchar_t ch : text)
    {
        if (ch < L'0' || ch > L'9')
            return false;
        value = value * 10 + static_cast<std::uint64_t>(ch - L'0');
    }
    if (value > std::numeric_limits<std::uint32_t>::max())
        return false;

    out = static_cast<std::uint32_t>(value);
    return true;
}

std::optional<RuntimeOptions> ParseRuntimeOptions(const std::vector<std::wstring>& args,
                                                  std::wstring& error)
{
#if !defined(WINSVC_ENABLE_TEST_HOOKS)
    // Shipping build: there are no runtime options at all.
    if (!args.empty())
    {
        error = L"unknown option '" + args[0] + L"' (test hooks are disabled in this build)";
        return std::nullopt;
    }
    return RuntimeOptions{};
#else
    RuntimeOptions options;
    bool seenCrash = false, seenSlow = false, seenWait = false;

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::wstring option = ToLowerAscii(args[i]);

        if (option == L"--crash-after")
        {
            if (seenCrash)
            {
                error = L"duplicate option " + args[i];
                return std::nullopt;
            }
            seenCrash = true;
            if (!ReadBoundedValue(args, i, 1, kMaxCrashAfterSeconds, options.crashAfterSeconds, error))
                return std::nullopt;
        }
        else if (option == L"--slow-stop")
        {
            if (seenSlow)
            {
                error = L"duplicate option " + args[i];
                return std::nullopt;
            }
            seenSlow = true;
            if (!ReadBoundedValue(args, i, 1, kMaxSlowStopMs, options.slowStopMs, error))
                return std::nullopt;
        }
        else if (option == L"--wait-for-debugger")
        {
            if (seenWait)
            {
                error = L"duplicate option " + args[i];
                return std::nullopt;
            }
            seenWait = true;
            options.waitForDebugger = true;
        }
        else
        {
            error = L"unknown option '" + args[i] + L"'";
            return std::nullopt;
        }
    }
    return options;
#endif
}

ParseResult ParseCommandLine(const std::vector<std::wstring>& args)
{
    ParseResult result;
    CommandLine cl;

    if (args.empty())
    {
        result.value = cl; // no arguments -> help
        return result;
    }

    const auto command = LookupCommand(ToLowerAscii(args[0]));
    if (!command)
    {
        result.error = L"unknown command '" + args[0] + L"'";
        return result;
    }
    cl.command = *command;
    const std::vector<std::wstring> rest(args.begin() + 1, args.end());

    switch (cl.command)
    {
    case Command::Install: {
        bool seenTimeout = false;
        for (size_t i = 0; i < rest.size(); ++i)
        {
            if (ToLowerAscii(rest[i]) != L"--preshutdown-timeout")
            {
                result.error = L"unknown option for install: '" + rest[i] + L"'";
                return result;
            }
            if (seenTimeout)
            {
                result.error = L"duplicate option " + rest[i];
                return result;
            }
            seenTimeout = true;
            if (!ReadBoundedValue(rest, i, kMinPreshutdownTimeoutMs, kMaxPreshutdownTimeoutMs,
                                  cl.preshutdownTimeoutMs, result.error))
                return result;
        }
        break;
    }
    case Command::Start:
    case Command::Console: {
        auto runtime = ParseRuntimeOptions(rest, result.error);
        if (!runtime)
            return result;
        cl.runtime = *runtime;
        if (cl.command == Command::Start)
            cl.forwardedArgs = rest; // validated above; the service re-parses them
        break;
    }
    default:
        // Every other command takes no arguments.
        if (!rest.empty())
        {
            result.error = L"unexpected argument '" + rest[0] + L"'";
            return result;
        }
        break;
    }

    result.value = std::move(cl);
    return result;
}

std::wstring UsageText()
{
    std::wstring text =
        L"Usage: winsvc <command> [options]\n"
        L"\n"
        L"Commands (install/uninstall/start/stop/pause/continue need an elevated prompt):\n"
        L"  install [--preshutdown-timeout <ms>]   Register the service (default timeout " +
        std::to_wstring(kDefaultPreshutdownTimeoutMs) +
        L" ms)\n"
        L"  uninstall                              Stop (if running) and remove the service\n"
        L"  start [runtime options]                Start the service\n"
        L"  stop                                   Stop the service and wait until it has stopped\n"
        L"  pause | continue                       Pause or resume the worker\n"
        L"  status                                 Print state and configuration\n"
        L"  --console [runtime options]            Run in this console for debugging (Ctrl+C stops)\n"
        L"  help                                   Show this text\n";
#if defined(WINSVC_ENABLE_TEST_HOOKS)
    text +=
        L"\n"
        L"Runtime options (test/debug hooks):\n"
        L"  --crash-after <seconds>   Crash deliberately (tests recovery and crash dumps)\n"
        L"  --slow-stop <ms>          Simulate slow cleanup (tests STOP_PENDING checkpoints)\n"
        L"  --wait-for-debugger       Stay in START_PENDING until a debugger attaches (max 60 s)\n";
#endif
    text += L"\nExit code: 0 on success, otherwise a Win32 error code (e.g. 1060 = not installed).\n";
    return text;
}

} // namespace winsvc
