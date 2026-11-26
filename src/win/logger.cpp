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

void Logger::OpenEventLog(const wchar_t* sourceName)
{
    auto writer = std::make_unique<EventLogWriter>(sourceName);
    std::lock_guard lock(mutex_);
    eventLog_ = std::move(writer);
}

void Logger::Event(LogLevel level, DWORD eventId, const std::wstring& text,
                   std::initializer_list<std::wstring> inserts)
{
    Log(level, text);

    EventLogWriter* writer = nullptr;
    {
        std::lock_guard lock(mutex_);
        writer = eventLog_.get();
    }
    if (!writer)
        return;
    const WORD type = level == LogLevel::Error     ? EVENTLOG_ERROR_TYPE
                      : level == LogLevel::Warning ? EVENTLOG_WARNING_TYPE
                                                   : EVENTLOG_INFORMATION_TYPE;
    writer->Write(type, eventId, inserts);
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
    {
        FILE* out = level >= LogLevel::Warning ? stderr : stdout;
        std::fwprintf(out, L"[%-5ls] %ls\n", LogLevelName(level), message.c_str());
        // Redirected stdout is fully buffered by the CRT; flush so output is
        // not lost if the process is killed while being debugged.
        std::fflush(out);
    }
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
