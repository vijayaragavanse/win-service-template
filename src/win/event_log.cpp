#include "win/event_log.h"

#include <vector>

namespace winsvc {
namespace {

struct RegKeyTraits
{
    using pointer = HKEY;
    static pointer invalid() noexcept { return nullptr; }
    static void close(pointer h) noexcept { ::RegCloseKey(h); }
};
using UniqueRegKey = UniqueHandle<RegKeyTraits>;

std::wstring SourceKeyPath(const wchar_t* sourceName)
{
    return std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\Application\\") + sourceName;
}

} // namespace

EventLogWriter::EventLogWriter(const wchar_t* sourceName)
    // nullptr server = local machine. This succeeds even if the source is not
    // registered; events then show "description cannot be found" in Event Viewer.
    : handle_(::RegisterEventSourceW(nullptr, sourceName))
{
}

bool EventLogWriter::Write(WORD type, DWORD eventId, std::initializer_list<std::wstring> inserts)
{
    if (!handle_)
        return false;

    std::vector<LPCWSTR> strings;
    strings.reserve(inserts.size());
    for (const auto& s : inserts)
        strings.push_back(s.c_str());

    // Category 0, no user SID, no binary data. The message text itself is NOT
    // stored in the event, only eventId + inserts; Event Viewer formats it
    // later from the message table in EventMessageFile.
    return ::ReportEventW(handle_.get(), type, 0, eventId, nullptr, static_cast<WORD>(strings.size()), 0,
                          strings.empty() ? nullptr : strings.data(), nullptr) != FALSE;
}

DWORD InstallEventSource(const wchar_t* sourceName, const std::wstring& messageFile)
{
    HKEY raw = nullptr;
    LSTATUS rc = ::RegCreateKeyExW(HKEY_LOCAL_MACHINE, SourceKeyPath(sourceName).c_str(), 0, nullptr,
                                   REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &raw, nullptr);
    if (rc != ERROR_SUCCESS)
        return static_cast<DWORD>(rc);
    UniqueRegKey key(raw);

    // REG_EXPAND_SZ so paths like %SystemRoot%\... would also work.
    const auto bytes = static_cast<DWORD>((messageFile.size() + 1) * sizeof(wchar_t));
    rc = ::RegSetValueExW(key.get(), L"EventMessageFile", 0, REG_EXPAND_SZ,
                          reinterpret_cast<const BYTE*>(messageFile.c_str()), bytes);
    if (rc != ERROR_SUCCESS)
        return static_cast<DWORD>(rc);

    const DWORD types = EVENTLOG_ERROR_TYPE | EVENTLOG_WARNING_TYPE | EVENTLOG_INFORMATION_TYPE;
    rc = ::RegSetValueExW(key.get(), L"TypesSupported", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&types),
                          sizeof(types));
    return static_cast<DWORD>(rc);
}

DWORD RemoveEventSource(const wchar_t* sourceName)
{
    const LSTATUS rc = ::RegDeleteKeyW(HKEY_LOCAL_MACHINE, SourceKeyPath(sourceName).c_str());
    if (rc == ERROR_FILE_NOT_FOUND)
        return NO_ERROR;
    return static_cast<DWORD>(rc);
}

} // namespace winsvc
