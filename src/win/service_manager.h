// Administrative commands that talk to the Service Control Manager (SCM).
// Each returns NO_ERROR or a Win32 error code (used as the process exit code)
// and prints progress to the console.
//
// These run in the admin's console process, NOT in the service, so they
// print to stdout/stderr and never touch the service's log file.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace winsvc {

struct InstallConfig
{
    std::uint32_t preshutdownTimeoutMs;
};

DWORD InstallService(const InstallConfig& config);
DWORD UninstallService();
DWORD StartServiceAndWait(const std::vector<std::wstring>& args);
DWORD StopServiceAndWait();
DWORD PauseServiceAndWait();
DWORD ContinueServiceAndWait();
DWORD PrintServiceStatus();

// Used by the running service to learn its own preshutdown timeout.
DWORD QueryPreshutdownTimeout(DWORD& timeoutMs);

// %ProgramData%\WinSvcTemplate\logs (empty if %ProgramData% is unavailable).
std::wstring DefaultLogDirectory();

} // namespace winsvc
