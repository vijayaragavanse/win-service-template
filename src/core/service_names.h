// Human-readable names for SCM constants (logging and `winsvc status`).
// Unknown values are rendered as "UNKNOWN(0x...)" instead of being dropped,
// so a new Windows notification still shows up in the log.
#pragma once

#include <windows.h>

#include <string>

namespace winsvc {

std::wstring ServiceStateName(DWORD state);           // SERVICE_RUNNING -> "RUNNING"
std::wstring ControlName(DWORD control);              // SERVICE_CONTROL_STOP -> "STOP"
std::wstring PowerEventName(DWORD eventType);         // PBT_APMSUSPEND -> "SUSPEND"
std::wstring SessionEventName(DWORD eventType);       // WTS_SESSION_LOGON -> "SESSION_LOGON"
std::wstring AcceptedControlsText(DWORD accepted);    // "STOP PAUSE_CONTINUE ..."
std::wstring StartTypeName(DWORD startType, bool delayed);

} // namespace winsvc
