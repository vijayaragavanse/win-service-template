// Command-line parsing. Pure logic: no Win32 calls, fully unit-tested.
#pragma once

#include "core/constants.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace winsvc {

enum class Command
{
    Help,
    Install,
    Uninstall,
    Start,
    Stop,
    Pause,
    Continue,
    Status,
    Console, // run in the foreground for debugging
    Service, // launched by the SCM (the ImagePath contains "--service")
};

// Options that change how the running service behaves. They arrive either from
// `winsvc start <opts>` (forwarded through StartServiceW to ServiceMain's argv)
// or from `winsvc --console <opts>`. All of them are test/debug hooks.
struct RuntimeOptions
{
    std::uint32_t crashAfterSeconds = 0; // raise an unhandled exception after N s (0 = off)
    std::uint32_t slowStopMs = 0;        // pretend cleanup takes this long on stop
    bool waitForDebugger = false;        // hold START_PENDING until a debugger attaches

    bool operator==(const RuntimeOptions& o) const
    {
        return crashAfterSeconds == o.crashAfterSeconds && slowStopMs == o.slowStopMs &&
               waitForDebugger == o.waitForDebugger;
    }
};

struct CommandLine
{
    Command command = Command::Help;
    std::uint32_t preshutdownTimeoutMs = kDefaultPreshutdownTimeoutMs; // install only
    RuntimeOptions runtime;                                            // start / --console
    std::vector<std::wstring> forwardedArgs;                           // start: passed to StartServiceW
};

// Either a parsed CommandLine or a human-readable error.
struct ParseResult
{
    std::optional<CommandLine> value;
    std::wstring error;

    bool ok() const { return value.has_value(); }
};

// `args` excludes argv[0].
ParseResult ParseCommandLine(const std::vector<std::wstring>& args);

// Parses runtime options only (used for ServiceMain's argv, after argv[0]).
// Returns std::nullopt and fills `error` on failure.
std::optional<RuntimeOptions> ParseRuntimeOptions(const std::vector<std::wstring>& args,
                                                  std::wstring& error);

// Strict decimal parse: digits only, no sign, no whitespace, no overflow.
bool ParseUInt32(std::wstring_view text, std::uint32_t& out);

std::wstring UsageText();

} // namespace winsvc
