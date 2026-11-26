// Names and limits shared by every layer. Rename the service here.
#pragma once

#include <cstdint>

namespace winsvc {

// Key name under HKLM\SYSTEM\CurrentControlSet\Services, and the name used with sc.exe.
inline constexpr wchar_t kServiceName[] = L"WinSvcTemplate";
inline constexpr wchar_t kDisplayName[] = L"Win Service Template";
inline constexpr wchar_t kDescription[] =
    L"Reference Windows service: correct lifecycle, preshutdown, power and session handling.";

// Virtual service account: a per-service identity with no password to manage.
// Windows creates it on demand from the service name ("NT SERVICE\<name>").
inline constexpr wchar_t kServiceAccount[] = L"NT SERVICE\\WinSvcTemplate";

// Event Log source (registered under ...\Services\EventLog\Application\<source>).
inline constexpr wchar_t kEventSourceName[] = L"WinSvcTemplate";

// Logs go to %ProgramData%\<kProductDirName>\logs\<kLogBaseName>.
inline constexpr wchar_t kProductDirName[] = L"WinSvcTemplate";
inline constexpr wchar_t kLogBaseName[] = L"winsvc.log";
inline constexpr std::uint64_t kLogMaxBytes = 1024 * 1024; // rotate at 1 MiB
inline constexpr unsigned kLogMaxBackups = 5;              // keep winsvc.1.log .. winsvc.5.log

// Preshutdown timeout accepted by `install --preshutdown-timeout`.
// These bounds are this template's sanity limits, not Windows limits.
inline constexpr std::uint32_t kDefaultPreshutdownTimeoutMs = 30'000;
inline constexpr std::uint32_t kMinPreshutdownTimeoutMs = 1'000;
inline constexpr std::uint32_t kMaxPreshutdownTimeoutMs = 600'000;

// Test hook limits.
inline constexpr std::uint32_t kMaxCrashAfterSeconds = 3'600;
inline constexpr std::uint32_t kMaxSlowStopMs = 600'000;

} // namespace winsvc
