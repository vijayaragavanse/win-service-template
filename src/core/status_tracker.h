// Builds the SERVICE_STATUS values a service reports with SetServiceStatus,
// enforcing the rules most samples get wrong:
//
//  * Pending states (START/STOP/PAUSE/CONTINUE_PENDING) carry a checkpoint that
//    increases on every report, plus a wait hint. The SCM treats a service whose
//    checkpoint does not move within the wait hint as hung.
//  * Stable states (RUNNING/PAUSED/STOPPED) have checkpoint 0 and wait hint 0.
//  * No controls are accepted while START_PENDING (per the Microsoft sample),
//    while STOP_PENDING, or once STOPPED.
//  * Exit codes are only meaningful with SERVICE_STOPPED.
//  * Nothing may be reported after SERVICE_STOPPED: the SCM may already be
//    tearing the process down.
//
// Pure logic and not thread-safe: the caller serialises access.
#pragma once

#include <windows.h>

#include <optional>

namespace winsvc {

class StatusTracker
{
public:
    // `acceptedControls`: SERVICE_ACCEPT_* flags used in RUNNING/PAUSED states.
    explicit StatusTracker(DWORD acceptedControls);

    // Returns the status to pass to SetServiceStatus, or std::nullopt if the
    // report is not allowed (unknown state, or already STOPPED).
    // `serviceSpecificExitCode` != 0 sets dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR.
    std::optional<SERVICE_STATUS> Report(DWORD state, DWORD waitHintMs = 0, DWORD win32ExitCode = NO_ERROR,
                                         DWORD serviceSpecificExitCode = 0);

    const SERVICE_STATUS& Current() const { return status_; }
    bool IsStopped() const { return stopped_; }

    static bool IsPendingState(DWORD state);

private:
    DWORD accepted_;
    SERVICE_STATUS status_{};
    bool stopped_ = false;
};

} // namespace winsvc
