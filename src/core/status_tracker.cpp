#include "core/status_tracker.h"

namespace winsvc {

StatusTracker::StatusTracker(DWORD acceptedControls) : accepted_(acceptedControls)
{
    status_.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    // Before the first report the SCM considers us START_PENDING.
    status_.dwCurrentState = SERVICE_START_PENDING;
}

bool StatusTracker::IsPendingState(DWORD state)
{
    return state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING || state == SERVICE_PAUSE_PENDING ||
           state == SERVICE_CONTINUE_PENDING;
}

std::optional<SERVICE_STATUS> StatusTracker::Report(DWORD state, DWORD waitHintMs, DWORD win32ExitCode,
                                                    DWORD serviceSpecificExitCode)
{
    if (stopped_)
        return std::nullopt;

    const bool pending = IsPendingState(state);
    if (!pending && state != SERVICE_RUNNING && state != SERVICE_PAUSED && state != SERVICE_STOPPED)
        return std::nullopt;

    SERVICE_STATUS next = status_;
    if (pending)
    {
        // Same pending state again = progress: bump the checkpoint.
        // Entering a new pending state starts counting from 1.
        next.dwCheckPoint = (status_.dwCurrentState == state && status_.dwCheckPoint != 0) ? status_.dwCheckPoint + 1 : 1;
        next.dwWaitHint = waitHintMs;
    }
    else
    {
        next.dwCheckPoint = 0;
        next.dwWaitHint = 0;
    }
    next.dwCurrentState = state;

    if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING || state == SERVICE_STOPPED)
        next.dwControlsAccepted = 0;
    else
        next.dwControlsAccepted = accepted_;

    if (state == SERVICE_STOPPED)
    {
        if (serviceSpecificExitCode != 0)
        {
            next.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
            next.dwServiceSpecificExitCode = serviceSpecificExitCode;
        }
        else
        {
            next.dwWin32ExitCode = win32ExitCode;
            next.dwServiceSpecificExitCode = 0;
        }
        stopped_ = true;
    }
    else
    {
        next.dwWin32ExitCode = NO_ERROR;
        next.dwServiceSpecificExitCode = 0;
    }

    status_ = next;
    return status_;
}

} // namespace winsvc
