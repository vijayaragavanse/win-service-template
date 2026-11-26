#include "win/service_host.h"

#include "app/service_runner.h"
#include "core/constants.h"
#include "core/service_names.h"
#include "core/status_tracker.h"
#include "messages.h"
#include "win/logger.h"
#include "win/service_manager.h"
#include "win/win_util.h"

#include <atomic>
#include <cwchar>
#include <mutex>
#include <vector>

namespace winsvc {
namespace {

// Controls we accept while RUNNING or PAUSED.
// We accept both PRESHUTDOWN and SHUTDOWN: preshutdown is where we really stop;
// SHUTDOWN only arrives if we are somehow still running at that point.
constexpr DWORD kAcceptedControls = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PAUSE_CONTINUE | SERVICE_ACCEPT_SHUTDOWN |
                                    SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_POWEREVENT |
                                    SERVICE_ACCEPT_SESSIONCHANGE;

// Opens the log file, falling back to %TEMP% if the normal folder is not
// writable (e.g. --console from a non-elevated prompt, or the service is
// already running and holds the file).
void InitLogging(bool console)
{
    auto& log = Logger::Instance();
    log.EnableConsole(console);
    log.OpenEventLog(kEventSourceName);

    const RotationPolicy policy{kLogMaxBytes, kLogMaxBackups};
    const std::wstring primary = DefaultLogDirectory();
    DWORD rc = primary.empty() ? ERROR_PATH_NOT_FOUND
                               : log.OpenFile(primary + L"\\" + kLogBaseName, policy);
    if (rc == NO_ERROR)
        return;

    if (console)
    {
        wchar_t temp[MAX_PATH + 1] = {};
        const DWORD len = ::GetTempPathW(MAX_PATH + 1, temp);
        if (len > 0 && len <= MAX_PATH)
        {
            const std::wstring fallback = std::wstring(temp) + kProductDirName + L"\\logs";
            if (log.OpenFile(fallback + L"\\" + kLogBaseName, policy) == NO_ERROR)
            {
                LogWarning(L"cannot write to " + primary + L" (" + FormatWin32Error(rc) + L"); logging to " +
                           fallback);
                return;
            }
        }
    }
    // Service mode with no log file: we still have the Event Log.
    log.Event(LogLevel::Warning, MSG_GENERIC, L"log file unavailable",
              {L"Log file unavailable in " + primary + L": " + FormatWin32Error(rc)});
}

// ===========================================================================
// Service mode
// ===========================================================================

struct ServiceContext
{
    SERVICE_STATUS_HANDLE statusHandle = nullptr;
    std::mutex statusMutex; // HandlerEx thread and ServiceMain thread may both report
    StatusTracker tracker{kAcceptedControls};
    ControlQueue queue;
};

// ServiceMain has a fixed signature with no context parameter, so the context
// must be reachable through a global. HandlerEx gets it via lpContext instead.
ServiceContext* g_service = nullptr;

class ScmStatusReporter : public StatusReporter
{
public:
    explicit ScmStatusReporter(ServiceContext& ctx) : ctx_(ctx) {}

private:
    void DoReport(DWORD state, DWORD waitHintMs, DWORD exitCode) override
    {
        std::lock_guard lock(ctx_.statusMutex);
        const auto status = ctx_.tracker.Report(state, waitHintMs, exitCode);
        if (!status)
        {
            LogError(L"refusing to report " + ServiceStateName(state) + L" after STOPPED");
            return;
        }
        // Log before reporting: after SERVICE_STOPPED we must not do anything.
        if (status->dwCheckPoint <= 1) // log state changes, not every checkpoint
            LogDebug(L"status -> " + ServiceStateName(state));
        if (state == SERVICE_STOPPED)
            Logger::Instance().Flush();
        // SetServiceStatus copies the struct; it does not keep our pointer.
        if (!::SetServiceStatus(ctx_.statusHandle, const_cast<SERVICE_STATUS*>(&*status)) &&
            state != SERVICE_STOPPED)
            LogError(L"SetServiceStatus failed: " + FormatWin32Error(::GetLastError()));
    }

    ServiceContext& ctx_;
};

// Runs on the dispatcher (main) thread. Must return quickly: the SCM waits
// for it, and a slow handler makes `sc stop` and shutdown hang.
DWORD WINAPI HandlerEx(DWORD control, DWORD eventType, LPVOID eventData, LPVOID context)
{
    auto* ctx = static_cast<ServiceContext*>(context);
    switch (control)
    {
    case SERVICE_CONTROL_INTERROGATE:
        // The SCM wants our current status; returning NO_ERROR is enough
        // (it uses the last status we reported).
        return NO_ERROR;

    case SERVICE_CONTROL_STOP:
        ctx->queue.Push({ControlRequest::Stop});
        return NO_ERROR;
    case SERVICE_CONTROL_PRESHUTDOWN:
        ctx->queue.Push({ControlRequest::Preshutdown});
        return NO_ERROR;
    case SERVICE_CONTROL_SHUTDOWN:
        ctx->queue.Push({ControlRequest::Shutdown});
        return NO_ERROR;
    case SERVICE_CONTROL_PAUSE:
        ctx->queue.Push({ControlRequest::Pause});
        return NO_ERROR;
    case SERVICE_CONTROL_CONTINUE:
        ctx->queue.Push({ControlRequest::Continue});
        return NO_ERROR;

    case SERVICE_CONTROL_POWEREVENT:
        // eventType is PBT_*. For PBT_POWERSETTINGCHANGE eventData points to a
        // POWERBROADCAST_SETTING; we do not register for power settings.
        // Since Vista a service can no longer veto suspend (BROADCAST_QUERY_DENY is ignored).
        ctx->queue.Push({ControlRequest::PowerEvent, eventType});
        return NO_ERROR;

    case SERVICE_CONTROL_SESSIONCHANGE: {
        // eventData -> WTSSESSION_NOTIFICATION, valid only during this call:
        // copy what we need now, never keep the pointer.
        const auto* n = static_cast<const WTSSESSION_NOTIFICATION*>(eventData);
        ctx->queue.Push({ControlRequest::SessionChange, eventType, n ? n->dwSessionId : 0});
        return NO_ERROR;
    }

    default:
        // Required: unknown or unaccepted controls return this code.
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

// Runs on a thread created by the SCM dispatcher.
void WINAPI ServiceMain(DWORD argc, LPWSTR* argv)
{
    ServiceContext& ctx = *g_service;

    // First thing: register the handler. Until we do, the SCM cannot talk to us.
    ctx.statusHandle = ::RegisterServiceCtrlHandlerExW(kServiceName, HandlerEx, &ctx);
    if (!ctx.statusHandle)
    {
        Logger::Instance().Event(LogLevel::Error, MSG_SERVICE_FAILED, L"RegisterServiceCtrlHandlerExW failed",
                                 {L"RegisterServiceCtrlHandlerExW: " + FormatWin32Error(::GetLastError())});
        return; // nothing else we can do: without a status handle we cannot report
    }
    // The status handle is owned by the SCM and must NOT be closed.

    ScmStatusReporter reporter(ctx);
    reporter.Report(SERVICE_START_PENDING, 3'000);

    // argv[0] is the service name; argv[1..] come from StartServiceW.
    std::vector<std::wstring> args;
    std::wstring argText;
    for (DWORD i = 0; i < argc; ++i)
    {
        argText += L" [" + std::wstring(argv[i]) + L"]";
        if (i > 0)
            args.emplace_back(argv[i]);
    }
    LogInfo(L"ServiceMain: pid " + std::to_wstring(::GetCurrentProcessId()) + L", argc " + std::to_wstring(argc) +
            L", argv" + argText);

    std::wstring error;
    const auto options = ParseRuntimeOptions(args, error);
    if (!options)
    {
        Logger::Instance().Event(LogLevel::Error, MSG_SERVICE_FAILED, L"invalid start arguments: " + error,
                                 {L"invalid start arguments: " + error});
        Logger::Instance().Flush();
        reporter.Report(SERVICE_STOPPED, 0, ERROR_INVALID_PARAMETER);
        return;
    }

    RunnerConfig config;
    config.hooks = *options;
    DWORD preshutdownMs = kDefaultPreshutdownTimeoutMs;
    const DWORD rc = QueryPreshutdownTimeout(preshutdownMs);
    if (rc != NO_ERROR)
        LogWarning(L"could not read preshutdown timeout (" + FormatWin32Error(rc) + L"); assuming " +
                   std::to_wstring(preshutdownMs) + L" ms");
    config.preshutdownTimeoutMs = preshutdownMs;

    ServiceRunner runner(config, reporter, ctx.queue);
    const DWORD exitCode = runner.Run();

    // Must be the last thing we do. After SERVICE_STOPPED the SCM may
    // terminate the process at any moment, so no cleanup or logging after it.
    reporter.Report(SERVICE_STOPPED, 0, exitCode);
}

// ===========================================================================
// Console mode
// ===========================================================================

ControlQueue* g_consoleQueue = nullptr;
HANDLE g_consoleDone = nullptr;
std::atomic<bool> g_consolePaused{false};

class ConsoleStatusReporter : public StatusReporter
{
private:
    void DoReport(DWORD state, DWORD waitHintMs, DWORD exitCode) override
    {
        const auto status = tracker_.Report(state, waitHintMs, exitCode);
        if (status && status->dwCheckPoint <= 1)
            LogInfo(L"[console] status -> " + ServiceStateName(state));
    }

    StatusTracker tracker_{kAcceptedControls};
};

// Runs on a separate thread the system creates for console control events.
BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType)
{
    switch (ctrlType)
    {
    case CTRL_C_EVENT:
        g_consoleQueue->Push({ControlRequest::Stop});
        return TRUE; // handled: do not terminate the process
    case CTRL_BREAK_EVENT: {
        // Toggle pause so pause/continue can be debugged without the SCM.
        const bool wasPaused = g_consolePaused.exchange(!g_consolePaused.load());
        g_consoleQueue->Push({wasPaused ? ControlRequest::Continue : ControlRequest::Pause});
        return TRUE;
    }
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        // The process is terminated as soon as this handler returns (or after
        // a few seconds), so wait here for a clean stop.
        g_consoleQueue->Push({ControlRequest::Stop});
        ::WaitForSingleObject(g_consoleDone, 4'000);
        return TRUE;
    default:
        return FALSE;
    }
}

} // namespace

int RunAsService()
{
    InitLogging(false);
    LogInfo(L"process started in service mode, pid " + std::to_wstring(::GetCurrentProcessId()));

    static ServiceContext context;
    g_service = &context;

    // SERVICE_WIN32_OWN_PROCESS: one entry. The service name is ignored for
    // own-process services, but must still be a valid string.
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), ServiceMain},
        {nullptr, nullptr},
    };

    // Blocks until every service in the table has stopped. While blocked, this
    // thread receives control requests and calls HandlerEx.
    if (!::StartServiceCtrlDispatcherW(table))
    {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT)
            std::fwprintf(stderr, L"error: --service is used by the Service Control Manager.\n"
                                  L"Use 'winsvc --console' to run interactively. (1063)\n");
        else
            LogError(L"StartServiceCtrlDispatcherW failed: " + FormatWin32Error(err));
        return static_cast<int>(err);
    }
    return 0;
}

int RunAsConsole(const RuntimeOptions& options)
{
    InitLogging(true);
    LogInfo(L"console mode: Ctrl+C = stop, Ctrl+Break = pause/continue. Log file: " +
            Logger::Instance().FilePath());

    ControlQueue queue;
    g_consoleQueue = &queue;
    g_consoleDone = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!::SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE))
    {
        LogError(L"SetConsoleCtrlHandler failed: " + FormatWin32Error(::GetLastError()));
        return static_cast<int>(::GetLastError());
    }

    RunnerConfig config;
    config.hooks = options;
    config.preshutdownTimeoutMs = kDefaultPreshutdownTimeoutMs;

    ConsoleStatusReporter reporter;
    ServiceRunner runner(config, reporter, queue);
    const DWORD exitCode = runner.Run();
    reporter.Report(SERVICE_STOPPED, 0, exitCode);

    ::SetEvent(g_consoleDone);
    ::SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
    return static_cast<int>(exitCode);
}

} // namespace winsvc
