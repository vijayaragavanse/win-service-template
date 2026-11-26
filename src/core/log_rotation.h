// Log rotation decisions and file naming. Pure logic; the file logger executes the plan.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace winsvc {

struct RotationPolicy
{
    std::uint64_t maxBytes = 0; // 0 disables rotation
    unsigned maxBackups = 0;    // number of rotated files kept (winsvc.1.log .. winsvc.N.log)
};

// True if writing `pendingBytes` more would push the file past maxBytes.
// A file that is still empty never rotates, so a single line larger than
// maxBytes is written rather than rotated forever.
bool ShouldRotate(std::uint64_t currentBytes, std::uint64_t pendingBytes, const RotationPolicy& policy);

// "C:\logs\winsvc.log", 2 -> "C:\logs\winsvc.2.log". A name without an
// extension gets the index appended: "app", 1 -> "app.1".
std::wstring RotatedName(const std::wstring& basePath, unsigned index);

struct RotationStep
{
    enum class Kind
    {
        Delete,
        Move
    };
    Kind kind;
    std::wstring from; // Delete: the file to delete. Move: source.
    std::wstring to;   // Move: destination (replaced if it exists).

    bool operator==(const RotationStep& o) const { return kind == o.kind && from == o.from && to == o.to; }
};

// Ordered steps that shift every file up by one and free the base name:
//   delete N; move N-1 -> N; ...; move 1 -> 2; move base -> 1
// With maxBackups == 0 the only step is "delete base".
std::vector<RotationStep> BuildRotationPlan(const std::wstring& basePath, unsigned maxBackups);

// One log line, without the trailing newline:
// "2026-11-26 14:03:07.123 [INFO ] [tid 4242] message"
struct LogTimestamp
{
    unsigned year, month, day, hour, minute, second, millisecond;
};
std::wstring FormatLogLine(const LogTimestamp& ts, const wchar_t* level, std::uint32_t threadId,
                           const std::wstring& message);

} // namespace winsvc
