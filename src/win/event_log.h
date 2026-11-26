// Windows Event Log: writing events and (un)registering the event source.
#pragma once

#include "win/unique_handle.h"

#include <initializer_list>
#include <string>

namespace winsvc {

// Writes events under the "Application" log using our message table.
class EventLogWriter
{
public:
    explicit EventLogWriter(const wchar_t* sourceName);

    bool IsOpen() const { return handle_.valid(); }

    // `type` is EVENTLOG_INFORMATION_TYPE / EVENTLOG_WARNING_TYPE / EVENTLOG_ERROR_TYPE.
    // `inserts` replace %1, %2, ... in the message template for `eventId`.
    bool Write(WORD type, DWORD eventId, std::initializer_list<std::wstring> inserts);

private:
    UniqueEventSourceHandle handle_;
};

// Creates HKLM\SYSTEM\CurrentControlSet\Services\EventLog\Application\<source>
// with EventMessageFile = `messageFile` (our exe). Needs administrator rights.
DWORD InstallEventSource(const wchar_t* sourceName, const std::wstring& messageFile);

// Deletes that key. Returns NO_ERROR if it did not exist.
DWORD RemoveEventSource(const wchar_t* sourceName);

} // namespace winsvc
