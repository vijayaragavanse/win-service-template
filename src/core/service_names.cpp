#include "core/service_names.h"

#include <cwchar>

namespace winsvc {
namespace {

struct Name
{
    DWORD value;
    const wchar_t* text;
};

std::wstring Unknown(DWORD value)
{
    wchar_t buf[32];
    std::swprintf(buf, 32, L"UNKNOWN(0x%lX)", static_cast<unsigned long>(value));
    return buf;
}

template <size_t N>
std::wstring Lookup(const Name (&table)[N], DWORD value)
{
    for (const auto& n : table)
    {
        if (n.value == value)
            return n.text;
    }
    return Unknown(value);
}

} // namespace

std::wstring ServiceStateName(DWORD state)
{
    static constexpr Name kStates[] = {
        {SERVICE_STOPPED, L"STOPPED"},
        {SERVICE_START_PENDING, L"START_PENDING"},
        {SERVICE_STOP_PENDING, L"STOP_PENDING"},
        {SERVICE_RUNNING, L"RUNNING"},
        {SERVICE_CONTINUE_PENDING, L"CONTINUE_PENDING"},
        {SERVICE_PAUSE_PENDING, L"PAUSE_PENDING"},
        {SERVICE_PAUSED, L"PAUSED"},
    };
    return Lookup(kStates, state);
}

std::wstring ControlName(DWORD control)
{
    static constexpr Name kControls[] = {
        {SERVICE_CONTROL_STOP, L"STOP"},
        {SERVICE_CONTROL_PAUSE, L"PAUSE"},
        {SERVICE_CONTROL_CONTINUE, L"CONTINUE"},
        {SERVICE_CONTROL_INTERROGATE, L"INTERROGATE"},
        {SERVICE_CONTROL_SHUTDOWN, L"SHUTDOWN"},
        {SERVICE_CONTROL_PARAMCHANGE, L"PARAMCHANGE"},
        {SERVICE_CONTROL_NETBINDADD, L"NETBINDADD"},
        {SERVICE_CONTROL_NETBINDREMOVE, L"NETBINDREMOVE"},
        {SERVICE_CONTROL_NETBINDENABLE, L"NETBINDENABLE"},
        {SERVICE_CONTROL_NETBINDDISABLE, L"NETBINDDISABLE"},
        {SERVICE_CONTROL_DEVICEEVENT, L"DEVICEEVENT"},
        {SERVICE_CONTROL_HARDWAREPROFILECHANGE, L"HARDWAREPROFILECHANGE"},
        {SERVICE_CONTROL_POWEREVENT, L"POWEREVENT"},
        {SERVICE_CONTROL_SESSIONCHANGE, L"SESSIONCHANGE"},
        {SERVICE_CONTROL_PRESHUTDOWN, L"PRESHUTDOWN"},
        {SERVICE_CONTROL_TIMECHANGE, L"TIMECHANGE"},
        {SERVICE_CONTROL_TRIGGEREVENT, L"TRIGGEREVENT"},
    };
    return Lookup(kControls, control);
}

std::wstring PowerEventName(DWORD eventType)
{
    static constexpr Name kEvents[] = {
        {PBT_APMSUSPEND, L"SUSPEND"},
        {PBT_APMRESUMESUSPEND, L"RESUME_SUSPEND"},
        {PBT_APMRESUMEAUTOMATIC, L"RESUME_AUTOMATIC"},
        {PBT_APMPOWERSTATUSCHANGE, L"POWER_STATUS_CHANGE"},
        {PBT_POWERSETTINGCHANGE, L"POWER_SETTING_CHANGE"},
    };
    return Lookup(kEvents, eventType);
}

std::wstring SessionEventName(DWORD eventType)
{
    static constexpr Name kEvents[] = {
        {WTS_CONSOLE_CONNECT, L"CONSOLE_CONNECT"},
        {WTS_CONSOLE_DISCONNECT, L"CONSOLE_DISCONNECT"},
        {WTS_REMOTE_CONNECT, L"REMOTE_CONNECT"},
        {WTS_REMOTE_DISCONNECT, L"REMOTE_DISCONNECT"},
        {WTS_SESSION_LOGON, L"SESSION_LOGON"},
        {WTS_SESSION_LOGOFF, L"SESSION_LOGOFF"},
        {WTS_SESSION_LOCK, L"SESSION_LOCK"},
        {WTS_SESSION_UNLOCK, L"SESSION_UNLOCK"},
        {WTS_SESSION_REMOTE_CONTROL, L"SESSION_REMOTE_CONTROL"},
        {WTS_SESSION_CREATE, L"SESSION_CREATE"},
        {WTS_SESSION_TERMINATE, L"SESSION_TERMINATE"},
    };
    return Lookup(kEvents, eventType);
}

std::wstring AcceptedControlsText(DWORD accepted)
{
    static constexpr Name kFlags[] = {
        {SERVICE_ACCEPT_STOP, L"STOP"},
        {SERVICE_ACCEPT_PAUSE_CONTINUE, L"PAUSE_CONTINUE"},
        {SERVICE_ACCEPT_SHUTDOWN, L"SHUTDOWN"},
        {SERVICE_ACCEPT_PARAMCHANGE, L"PARAMCHANGE"},
        {SERVICE_ACCEPT_NETBINDCHANGE, L"NETBINDCHANGE"},
        {SERVICE_ACCEPT_HARDWAREPROFILECHANGE, L"HARDWAREPROFILECHANGE"},
        {SERVICE_ACCEPT_POWEREVENT, L"POWEREVENT"},
        {SERVICE_ACCEPT_SESSIONCHANGE, L"SESSIONCHANGE"},
        {SERVICE_ACCEPT_PRESHUTDOWN, L"PRESHUTDOWN"},
        {SERVICE_ACCEPT_TIMECHANGE, L"TIMECHANGE"},
        {SERVICE_ACCEPT_TRIGGEREVENT, L"TRIGGEREVENT"},
    };
    std::wstring text;
    DWORD known = 0;
    for (const auto& f : kFlags)
    {
        known |= f.value;
        if (accepted & f.value)
        {
            if (!text.empty())
                text += L' ';
            text += f.text;
        }
    }
    if (const DWORD rest = accepted & ~known)
    {
        if (!text.empty())
            text += L' ';
        text += Unknown(rest);
    }
    return text.empty() ? L"(none)" : text;
}

std::wstring StartTypeName(DWORD startType, bool delayed)
{
    switch (startType)
    {
    case SERVICE_AUTO_START:
        return delayed ? L"Automatic (Delayed Start)" : L"Automatic";
    case SERVICE_DEMAND_START:
        return L"Manual";
    case SERVICE_DISABLED:
        return L"Disabled";
    case SERVICE_BOOT_START:
        return L"Boot";
    case SERVICE_SYSTEM_START:
        return L"System";
    default:
        return Unknown(startType);
    }
}

} // namespace winsvc
