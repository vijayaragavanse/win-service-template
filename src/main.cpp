// winsvc - entry point and command dispatch.
//
// wmain (not main) so command-line arguments arrive as UTF-16, the native
// string type of every Win32 "W" API we call.
//
// Exit codes: 0 on success, otherwise a Win32 error code. This lets scripts
// distinguish "not installed" (1060) from "access denied" (5) and so on.

#include "core/cli.h"
#include "version.h"
#include "win/service_host.h"
#include "win/service_manager.h"

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

using namespace winsvc;

int wmain(int argc, wchar_t* argv[])
{
    const std::vector<std::wstring> args(argv + 1, argv + argc);
    const ParseResult parsed = ParseCommandLine(args);
    if (!parsed.ok())
    {
        std::fwprintf(stderr, L"error: %ls\n\n%ls", parsed.error.c_str(), UsageText().c_str());
        return ERROR_INVALID_PARAMETER;
    }

    const CommandLine& cl = *parsed.value;
    switch (cl.command)
    {
    case Command::Help:
        std::fwprintf(stdout, L"winsvc %ls\n\n%ls", WINSVC_VERSION_WSTRING, UsageText().c_str());
        return 0;
    case Command::Install:
        return static_cast<int>(InstallService({cl.preshutdownTimeoutMs}));
    case Command::Uninstall:
        return static_cast<int>(UninstallService());
    case Command::Start:
        return static_cast<int>(StartServiceAndWait(cl.forwardedArgs));
    case Command::Stop:
        return static_cast<int>(StopServiceAndWait());
    case Command::Pause:
        return static_cast<int>(PauseServiceAndWait());
    case Command::Continue:
        return static_cast<int>(ContinueServiceAndWait());
    case Command::Status:
        return static_cast<int>(PrintServiceStatus());
    case Command::Console:
        return RunAsConsole(cl.runtime);
    case Command::Service:
        return RunAsService();
    }
    return ERROR_INVALID_PARAMETER; // unreachable: every Command is handled above
}
