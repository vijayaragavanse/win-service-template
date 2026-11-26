// Small Win32 helpers: error text, UTF-16 -> UTF-8, known paths.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace winsvc {

// "Access is denied. (5)" - FormatMessageW text plus the numeric code.
std::wstring FormatWin32Error(DWORD error);

// UTF-16 -> UTF-8 for the log file. Invalid UTF-16 is replaced, never dropped.
std::string ToUtf8(std::wstring_view text);

// Full path of the running executable (handles paths longer than MAX_PATH).
std::wstring GetExecutablePath();

// %ProgramData% (normally C:\ProgramData). Empty string on failure.
std::wstring GetProgramDataPath();

// Creates `path` and any missing parents. True if it exists afterwards.
bool CreateDirectories(const std::wstring& path);

} // namespace winsvc
