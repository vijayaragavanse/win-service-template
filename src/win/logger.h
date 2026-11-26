// Process-wide logging facade: fans out to the rotating file, the console
// (in --console mode) and, for important events, the Windows Event Log.
//
// A singleton is deliberate: ServiceMain and HandlerEx are C callbacks with
// fixed signatures, so they cannot receive a logger by parameter.
#pragma once

#include "win/file_logger.h"

#include <memory>
#include <mutex>
#include <string>

namespace winsvc {

class Logger
{
public:
    static Logger& Instance();

    // Opens the rotating log file. Returns NO_ERROR or a Win32 error.
    // Call during startup, before other threads log (the file is not swapped later).
    DWORD OpenFile(const std::wstring& path, RotationPolicy policy);
    void EnableConsole(bool enabled);

    void Log(LogLevel level, const std::wstring& message);
    bool Flush();

    std::wstring FilePath() const;

private:
    Logger() = default;

    mutable std::mutex mutex_; // guards the members below, not the file (FileLogger locks itself)
    std::unique_ptr<FileLogger> file_;
    bool console_ = false;
};

inline void LogDebug(const std::wstring& m) { Logger::Instance().Log(LogLevel::Debug, m); }
inline void LogInfo(const std::wstring& m) { Logger::Instance().Log(LogLevel::Info, m); }
inline void LogWarning(const std::wstring& m) { Logger::Instance().Log(LogLevel::Warning, m); }
inline void LogError(const std::wstring& m) { Logger::Instance().Log(LogLevel::Error, m); }

} // namespace winsvc
