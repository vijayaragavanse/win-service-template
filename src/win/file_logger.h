// Thread-safe, size-rotated UTF-8 log file.
#pragma once

#include "core/log_rotation.h"
#include "win/unique_handle.h"

#include <cstdint>
#include <mutex>
#include <string>

namespace winsvc {

enum class LogLevel
{
    Debug,
    Info,
    Warning,
    Error
};

const wchar_t* LogLevelName(LogLevel level);

class FileLogger
{
public:
    FileLogger(std::wstring path, RotationPolicy policy);

    FileLogger(const FileLogger&) = delete;
    FileLogger& operator=(const FileLogger&) = delete;

    // Creates the parent directory and opens the file for appending.
    // Returns NO_ERROR or the Win32 error code.
    DWORD Open();

    // Thread-safe. Returns false if the file is not open or the write failed.
    bool Write(LogLevel level, const std::wstring& message);

    // FlushFileBuffers: forces data to disk (used before suspend and on stop).
    bool Flush();

    bool IsOpen() const;
    const std::wstring& Path() const { return path_; }

private:
    DWORD OpenLocked();
    void RotateLocked();

    const std::wstring path_;
    const RotationPolicy policy_;

    mutable std::mutex mutex_;
    UniqueFileHandle file_;
    std::uint64_t size_ = 0;
    // If a rotation fails (e.g. a backup is locked), retry only after another
    // maxBytes of output instead of on every line.
    std::uint64_t nextRotationAttempt_ = 0;
};

} // namespace winsvc
