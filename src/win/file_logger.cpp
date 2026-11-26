#include "win/file_logger.h"

#include "win/win_util.h"

#include <filesystem>

namespace winsvc {

const wchar_t* LogLevelName(LogLevel level)
{
    switch (level)
    {
    case LogLevel::Debug:
        return L"DEBUG";
    case LogLevel::Info:
        return L"INFO";
    case LogLevel::Warning:
        return L"WARN";
    case LogLevel::Error:
        return L"ERROR";
    }
    return L"?";
}

FileLogger::FileLogger(std::wstring path, RotationPolicy policy) : path_(std::move(path)), policy_(policy)
{
}

DWORD FileLogger::Open()
{
    std::lock_guard lock(mutex_);
    const auto parent = std::filesystem::path(path_).parent_path();
    if (!parent.empty() && !CreateDirectories(parent.wstring()))
        return ERROR_PATH_NOT_FOUND;
    return OpenLocked();
}

DWORD FileLogger::OpenLocked()
{
    // FILE_APPEND_DATA (without FILE_WRITE_DATA): every WriteFile goes to the
    //   current end of file atomically, so we never need SetFilePointer.
    // FILE_SHARE_READ: others can tail/read the log while we write.
    // FILE_SHARE_DELETE: others may rename/delete it (e.g. log collectors).
    // OPEN_ALWAYS: append to an existing file or create a new one.
    HANDLE h = ::CreateFileW(path_.c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return ::GetLastError();
    file_.reset(h);

    LARGE_INTEGER size{};
    size_ = ::GetFileSizeEx(file_.get(), &size) ? static_cast<std::uint64_t>(size.QuadPart) : 0;
    nextRotationAttempt_ = 0;
    return NO_ERROR;
}

void FileLogger::RotateLocked()
{
    file_.reset(); // the file must be closed before it can be renamed

    bool ok = true;
    for (const auto& step : BuildRotationPlan(path_, policy_.maxBackups))
    {
        if (step.kind == RotationStep::Kind::Delete)
        {
            if (!::DeleteFileW(step.from.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND)
                ok = false;
        }
        else
        {
            // MOVEFILE_REPLACE_EXISTING: overwrite the destination if it still exists.
            if (!::MoveFileExW(step.from.c_str(), step.to.c_str(), MOVEFILE_REPLACE_EXISTING) &&
                ::GetLastError() != ERROR_FILE_NOT_FOUND)
                ok = false;
        }
    }

    // Reopen whatever is at the base path now: a fresh file if rotation worked,
    // the old file if it did not. Logging continues either way.
    if (OpenLocked() == NO_ERROR && !ok)
        nextRotationAttempt_ = size_ + policy_.maxBytes;
}

bool FileLogger::Write(LogLevel level, const std::wstring& message)
{
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    const LogTimestamp ts{st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds};
    const std::string line =
        ToUtf8(FormatLogLine(ts, LogLevelName(level), ::GetCurrentThreadId(), message) + L"\r\n");

    std::lock_guard lock(mutex_);
    if (!file_)
        return false;

    if (size_ >= nextRotationAttempt_ && ShouldRotate(size_, line.size(), policy_))
    {
        RotateLocked();
        if (!file_)
            return false;
    }

    DWORD written = 0;
    if (!::WriteFile(file_.get(), line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
        return false;
    size_ += written;
    return written == line.size();
}

bool FileLogger::Flush()
{
    std::lock_guard lock(mutex_);
    return file_ && ::FlushFileBuffers(file_.get()) != FALSE;
}

bool FileLogger::IsOpen() const
{
    std::lock_guard lock(mutex_);
    return file_.valid();
}

} // namespace winsvc
