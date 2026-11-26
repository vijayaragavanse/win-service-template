#include "win/logger.h"

#include <cwchar>

namespace winsvc {

Logger& Logger::Instance()
{
    // Function-local static: thread-safe initialisation since C++11 ("magic statics").
    static Logger instance;
    return instance;
}

DWORD Logger::OpenFile(const std::wstring& path, RotationPolicy policy)
{
    auto file = std::make_unique<FileLogger>(path, policy);
    const DWORD rc = file->Open();
    if (rc != NO_ERROR)
        return rc;
    std::lock_guard lock(mutex_);
    file_ = std::move(file);
    return NO_ERROR;
}

void Logger::EnableConsole(bool enabled)
{
    std::lock_guard lock(mutex_);
    console_ = enabled;
}

void Logger::Log(LogLevel level, const std::wstring& message)
{
    FileLogger* file = nullptr;
    bool console = false;
    {
        std::lock_guard lock(mutex_);
        file = file_.get();
        console = console_;
    }
    // file_ is set once during startup and lives until process exit, so using
    // the raw pointer outside the lock is safe.
    if (file)
        file->Write(level, message);
    if (console)
        std::fwprintf(level >= LogLevel::Warning ? stderr : stdout, L"[%-5ls] %ls\n", LogLevelName(level),
                      message.c_str());
}

bool Logger::Flush()
{
    std::lock_guard lock(mutex_);
    return file_ && file_->Flush();
}

std::wstring Logger::FilePath() const
{
    std::lock_guard lock(mutex_);
    return file_ ? file_->Path() : std::wstring{};
}

} // namespace winsvc
