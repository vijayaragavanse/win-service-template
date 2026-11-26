#include "core/log_rotation.h"

#include <cwchar>

namespace winsvc {

bool ShouldRotate(std::uint64_t currentBytes, std::uint64_t pendingBytes, const RotationPolicy& policy)
{
    if (policy.maxBytes == 0 || currentBytes == 0)
        return false;
    // Written as a subtraction to avoid overflow in currentBytes + pendingBytes.
    if (currentBytes >= policy.maxBytes)
        return true;
    return pendingBytes > policy.maxBytes - currentBytes;
}

std::wstring RotatedName(const std::wstring& basePath, unsigned index)
{
    const std::wstring suffix = L"." + std::to_wstring(index);

    // Only treat a dot as an extension separator if it is in the file-name
    // part, i.e. after the last path separator ("C:\my.dir\log" has no extension).
    const size_t lastSep = basePath.find_last_of(L"\\/");
    const size_t dot = basePath.find_last_of(L'.');
    const bool hasExtension = dot != std::wstring::npos && (lastSep == std::wstring::npos || dot > lastSep) &&
                              dot != (lastSep == std::wstring::npos ? 0 : lastSep + 1); // ".hidden" is a name

    if (!hasExtension)
        return basePath + suffix;
    return basePath.substr(0, dot) + suffix + basePath.substr(dot);
}

std::vector<RotationStep> BuildRotationPlan(const std::wstring& basePath, unsigned maxBackups)
{
    std::vector<RotationStep> plan;
    if (maxBackups == 0)
    {
        plan.push_back({RotationStep::Kind::Delete, basePath, {}});
        return plan;
    }
    plan.push_back({RotationStep::Kind::Delete, RotatedName(basePath, maxBackups), {}});
    for (unsigned i = maxBackups - 1; i >= 1; --i)
        plan.push_back({RotationStep::Kind::Move, RotatedName(basePath, i), RotatedName(basePath, i + 1)});
    plan.push_back({RotationStep::Kind::Move, basePath, RotatedName(basePath, 1)});
    return plan;
}

std::wstring FormatLogLine(const LogTimestamp& ts, const wchar_t* level, std::uint32_t threadId,
                           const std::wstring& message)
{
    wchar_t prefix[96];
    std::swprintf(prefix, sizeof(prefix) / sizeof(prefix[0]), L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%-5ls] [tid %u] ",
                  ts.year, ts.month, ts.day, ts.hour, ts.minute, ts.second, ts.millisecond, level, threadId);
    return prefix + message;
}

} // namespace winsvc
