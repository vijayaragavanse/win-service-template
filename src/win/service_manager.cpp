#include "win/service_manager.h"

#include "core/constants.h"
#include "core/pending_wait.h"
#include "core/scope_exit.h"
#include "core/service_names.h"
#include "win/event_log.h"
#include "win/unique_handle.h"
#include "win/win_util.h"

#include <aclapi.h>

#include <cwchar>
#include <iterator>
#include <optional>
#include <vector>

namespace winsvc {
namespace {

// Upper bound for any client-side wait, even if the service keeps reporting progress.
constexpr std::uint64_t kOverallWaitLimitMs = 5 * 60 * 1000;

// Recovery: restart after 5 s, then 10 s, then 30 s for every later failure.
// The failure count resets after one day without failures.
constexpr DWORD kRestartDelaysMs[] = {5'000, 10'000, 30'000};
constexpr DWORD kFailureResetSeconds = 24 * 60 * 60;

DWORD Fail(const wchar_t* what, DWORD error)
{
    std::fwprintf(stderr, L"error: %ls failed: %ls\n", what, FormatWin32Error(error).c_str());
    return error;
}

UniqueServiceHandle OpenScm(DWORD access)
{
    // nullptr machine = local computer; nullptr database = SERVICES_ACTIVE_DATABASE.
    return UniqueServiceHandle(::OpenSCManagerW(nullptr, nullptr, access));
}

// Opens our service with exactly the rights the caller needs.
DWORD OpenOurService(DWORD access, UniqueServiceHandle& scm, UniqueServiceHandle& svc)
{
    scm = OpenScm(SC_MANAGER_CONNECT);
    if (!scm)
        return Fail(L"OpenSCManagerW", ::GetLastError());
    svc.reset(::OpenServiceW(scm.get(), kServiceName, access));
    if (!svc)
    {
        const DWORD err = ::GetLastError();
        if (err == ERROR_SERVICE_DOES_NOT_EXIST)
            std::fwprintf(stderr, L"error: service '%ls' is not installed (1060)\n", kServiceName);
        else
            Fail(L"OpenServiceW", err);
        return err;
    }
    return NO_ERROR;
}

DWORD QueryStatus(SC_HANDLE svc, SERVICE_STATUS_PROCESS& status)
{
    DWORD needed = 0;
    // SERVICE_STATUS_PROCESS (via ...Ex) also gives the process id.
    if (!::QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status), sizeof(status),
                                &needed))
        return ::GetLastError();
    return NO_ERROR;
}

// How long a service may stay in its old state after ControlService returned.
// ControlService only waits for HandlerEx to return; a service that queues the
// request (like this one) reports the pending state a moment later.
constexpr ULONGLONG kStateChangeGraceMs = 5'000;

// Polls until the service reaches `targetState` (or STOPPED, e.g. a failed
// start). While it is in `pendingState` the checkpoint / wait-hint contract
// applies. On return `status` holds the last observed status; the caller
// checks dwCurrentState.
DWORD WaitForState(SC_HANDLE svc, DWORD pendingState, DWORD targetState, SERVICE_STATUS_PROCESS& status)
{
    const ULONGLONG start = ::GetTickCount64();
    std::optional<PendingWaitMonitor> monitor; // created when the pending state is first seen
    DWORD lastPrinted = MAXDWORD;

    for (;;)
    {
        const DWORD rc = QueryStatus(svc, status);
        if (rc != NO_ERROR)
            return Fail(L"QueryServiceStatusEx", rc);

        const DWORD state = status.dwCurrentState;
        if (state == targetState || state == SERVICE_STOPPED)
            return NO_ERROR;

        const ULONGLONG now = ::GetTickCount64();
        DWORD sleepMs = PendingWaitMonitor::kMinPollMs;
        if (state == pendingState)
        {
            if (!monitor)
                monitor.emplace(now, status.dwCheckPoint, kOverallWaitLimitMs);
            const auto d = monitor->Update(now, status.dwCheckPoint, status.dwWaitHint);
            if (d.verdict == PendingWaitMonitor::Verdict::TimedOut)
            {
                std::fwprintf(stderr, L"error: service stopped reporting progress (checkpoint %lu, wait hint %lu ms)\n",
                              status.dwCheckPoint, status.dwWaitHint);
                return ERROR_SERVICE_REQUEST_TIMEOUT;
            }
            if (d.verdict == PendingWaitMonitor::Verdict::Overdue)
            {
                std::fwprintf(stderr, L"error: service still %ls after %llu s\n", ServiceStateName(state).c_str(),
                              kOverallWaitLimitMs / 1000);
                return ERROR_SERVICE_REQUEST_TIMEOUT;
            }
            sleepMs = d.sleepMs;
            if (status.dwCheckPoint != lastPrinted) // print progress, not every poll
            {
                lastPrinted = status.dwCheckPoint;
                std::fwprintf(stdout, L"  %ls (checkpoint %lu, wait hint %lu ms)\n", ServiceStateName(state).c_str(),
                              status.dwCheckPoint, status.dwWaitHint);
            }
        }
        else if (now - start > kStateChangeGraceMs)
        {
            // Still in the old state (or an unexpected one) after the grace period.
            std::fwprintf(stderr, L"error: service did not react; it is still %ls\n", ServiceStateName(state).c_str());
            return ERROR_SERVICE_REQUEST_TIMEOUT;
        }
        ::Sleep(sleepMs); // client-side polling is fine here; this is a CLI, not the service
    }
}

// The exit code a stopped service reported, decoded.
DWORD ExitCodeOf(const SERVICE_STATUS_PROCESS& s)
{
    return s.dwWin32ExitCode == ERROR_SERVICE_SPECIFIC_ERROR ? s.dwServiceSpecificExitCode : s.dwWin32ExitCode;
}

// Sends a control and waits for the expected final state.
DWORD ControlAndWait(DWORD access, DWORD control, DWORD pendingState, DWORD targetState)
{
    UniqueServiceHandle scm, svc;
    DWORD rc = OpenOurService(access | SERVICE_QUERY_STATUS, scm, svc);
    if (rc != NO_ERROR)
        return rc;

    SERVICE_STATUS ss{};
    // ControlService returns quickly: it only waits for our HandlerEx to return,
    // not for the service to reach the new state. Hence the wait loop below.
    if (!::ControlService(svc.get(), control, &ss))
    {
        rc = ::GetLastError();
        if (rc == ERROR_SERVICE_NOT_ACTIVE)
            std::fwprintf(stderr, L"error: service is not running (1062)\n");
        else
            Fail((L"ControlService(" + ControlName(control) + L")").c_str(), rc);
        return rc;
    }

    SERVICE_STATUS_PROCESS status{};
    rc = WaitForState(svc.get(), pendingState, targetState, status);
    if (rc != NO_ERROR)
        return rc;
    if (status.dwCurrentState != targetState)
    {
        std::fwprintf(stderr, L"error: expected %ls but service is %ls\n", ServiceStateName(targetState).c_str(),
                      ServiceStateName(status.dwCurrentState).c_str());
        return ERROR_INVALID_SERVICE_CONTROL;
    }
    std::fwprintf(stdout, L"Service is %ls.\n", ServiceStateName(targetState).c_str());
    if (targetState == SERVICE_STOPPED && ExitCodeOf(status) != NO_ERROR)
        std::fwprintf(stdout, L"Service reported exit code %lu.\n", ExitCodeOf(status));
    return NO_ERROR;
}

// Two-call pattern for QueryServiceConfigW / QueryServiceConfig2W: ask for the
// size first (fails with ERROR_INSUFFICIENT_BUFFER), then allocate and ask again.
template <typename QueryFn>
DWORD QueryVariableSize(QueryFn query, std::vector<BYTE>& buffer)
{
    DWORD needed = 0;
    if (!query(nullptr, 0, &needed))
    {
        const DWORD err = ::GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER)
            return err;
    }
    buffer.assign(needed, 0);
    if (!query(buffer.data(), needed, &needed))
        return ::GetLastError();
    return NO_ERROR;
}

DWORD QueryConfig2(SC_HANDLE svc, DWORD level, std::vector<BYTE>& buffer)
{
    return QueryVariableSize(
        [&](BYTE* p, DWORD size, DWORD* needed) { return ::QueryServiceConfig2W(svc, level, p, size, needed); },
        buffer);
}

DWORD ConfigureService(SC_HANDLE svc, const InstallConfig& config)
{
    SERVICE_DESCRIPTIONW description{const_cast<LPWSTR>(kDescription)};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &description))
        return Fail(L"ChangeServiceConfig2W(DESCRIPTION)", ::GetLastError());

    // Delayed auto-start: started shortly after the other auto-start services,
    // so it does not compete with them during boot.
    SERVICE_DELAYED_AUTO_START_INFO delayed{TRUE};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &delayed))
        return Fail(L"ChangeServiceConfig2W(DELAYED_AUTO_START_INFO)", ::GetLastError());

    // Recovery: what the SCM does when the service fails.
    SC_ACTION actions[std::size(kRestartDelaysMs)];
    for (size_t i = 0; i < std::size(kRestartDelaysMs); ++i)
        actions[i] = {SC_ACTION_RESTART, kRestartDelaysMs[i]};
    SERVICE_FAILURE_ACTIONSW failure{};
    failure.dwResetPeriod = kFailureResetSeconds;
    failure.cActions = static_cast<DWORD>(std::size(actions));
    failure.lpsaActions = actions;
    // SC_ACTION_RESTART requires the handle to have SERVICE_START access.
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &failure))
        return Fail(L"ChangeServiceConfig2W(FAILURE_ACTIONS)", ::GetLastError());

    // By default recovery runs only when the process dies without reporting
    // SERVICE_STOPPED. With this flag it also runs when we report STOPPED with
    // a non-zero exit code (e.g. our worker could not shut down in time).
    SERVICE_FAILURE_ACTIONS_FLAG failureFlag{TRUE};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &failureFlag))
        return Fail(L"ChangeServiceConfig2W(FAILURE_ACTIONS_FLAG)", ::GetLastError());

    // How long the SCM waits for us after SERVICE_CONTROL_PRESHUTDOWN.
    SERVICE_PRESHUTDOWN_INFO preshutdown{config.preshutdownTimeoutMs};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_PRESHUTDOWN_INFO, &preshutdown))
        return Fail(L"ChangeServiceConfig2W(PRESHUTDOWN_INFO)", ::GetLastError());

    // Put the per-service SID (NT SERVICE\WinSvcTemplate) in the token, so
    // ACLs (like the one on our log directory) can grant access to this
    // service alone.
    SERVICE_SID_INFO sidInfo{SERVICE_SID_TYPE_UNRESTRICTED};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_SERVICE_SID_INFO, &sidInfo))
        return Fail(L"ChangeServiceConfig2W(SERVICE_SID_INFO)", ::GetLastError());

    // Least privilege: the process token keeps only the privileges listed here.
    // Double-NUL-terminated multi-string. Extend if your service needs more.
    static constexpr wchar_t kPrivileges[] = L"SeChangeNotifyPrivilege\0";
    SERVICE_REQUIRED_PRIVILEGES_INFOW privileges{const_cast<LPWSTR>(kPrivileges)};
    if (!::ChangeServiceConfig2W(svc, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &privileges))
        return Fail(L"ChangeServiceConfig2W(REQUIRED_PRIVILEGES_INFO)", ::GetLastError());

    return NO_ERROR;
}

// Creates %ProgramData%\WinSvcTemplate\logs and grants the service account
// read/write/delete there (delete is needed to rotate files). The virtual
// account is not an administrator and cannot write to new ProgramData
// folders by default.
DWORD PrepareLogDirectory(const std::wstring& dir)
{
    if (dir.empty() || !CreateDirectories(dir))
        return Fail(L"creating the log directory", ERROR_PATH_NOT_FOUND);

    PACL oldDacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD rc = ::GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                       &oldDacl, nullptr, &sd);
    if (rc != ERROR_SUCCESS)
        return Fail(L"GetNamedSecurityInfoW", rc);
    ScopeExit freeSd([&] { ::LocalFree(sd); }); // oldDacl points into sd

    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT; // applies to the log files too
    access.Trustee.TrusteeForm = TRUSTEE_IS_NAME;
    access.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    access.Trustee.ptstrName = const_cast<LPWSTR>(kServiceAccount);

    PACL newDacl = nullptr;
    // Merges our ACE into a copy of the existing DACL (does not replace it).
    rc = ::SetEntriesInAclW(1, &access, oldDacl, &newDacl);
    if (rc != ERROR_SUCCESS)
        return Fail(L"SetEntriesInAclW", rc);
    ScopeExit freeDacl([&] { ::LocalFree(newDacl); });

    rc = ::SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                 nullptr, nullptr, newDacl, nullptr);
    if (rc != ERROR_SUCCESS)
        return Fail(L"SetNamedSecurityInfoW", rc);
    return NO_ERROR;
}

// True if `path` is below %USERPROFILE% (where profile ACLs typically keep
// other accounts, including virtual service accounts, out).
bool IsUnderUserProfile(const std::wstring& path)
{
    wchar_t profile[MAX_PATH + 1] = {};
    const DWORD len = ::GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH + 1);
    if (len == 0 || len > MAX_PATH)
        return false;
    // Compare the long, canonical form of both paths (8.3 names like VIJAYA~1 differ textually).
    auto canonical = [](const std::wstring& p) {
        std::wstring out(32'768, L'\0');
        const DWORD n = ::GetLongPathNameW(p.c_str(), out.data(), static_cast<DWORD>(out.size()));
        out.resize(n > 0 && n < out.size() ? n : 0);
        return out.empty() ? p : out;
    };
    const std::wstring root = canonical(profile) + L"\\";
    const std::wstring full = canonical(path);
    return full.size() > root.size() &&
           ::CompareStringOrdinal(full.c_str(), static_cast<int>(root.size()), root.c_str(),
                                  static_cast<int>(root.size()), TRUE) == CSTR_EQUAL;
}

} // namespace

std::wstring DefaultLogDirectory()
{
    const std::wstring programData = GetProgramDataPath();
    if (programData.empty())
        return {};
    return programData + L"\\" + kProductDirName + L"\\logs";
}

DWORD InstallService(const InstallConfig& config)
{
    const std::wstring exe = GetExecutablePath();
    if (exe.empty())
        return Fail(L"GetModuleFileNameW", ::GetLastError());

    // Quoted path: without quotes, "C:\Program Files\App\winsvc.exe" could make
    // Windows try "C:\Program.exe" first (the "unquoted service path" weakness).
    const std::wstring commandLine = L"\"" + exe + L"\" --service";

    if (IsUnderUserProfile(exe))
        std::fwprintf(stderr,
                      L"warning: %ls is inside a user profile. The service account %ls usually\n"
                      L"         cannot read it there, and 'start' will fail with access denied (5).\n"
                      L"         Copy winsvc.exe to e.g. C:\\Program Files\\%ls and install from there.\n",
                      exe.c_str(), kServiceAccount, kProductDirName);

    UniqueServiceHandle scm = OpenScm(SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm)
        return Fail(L"OpenSCManagerW (run from an elevated prompt)", ::GetLastError());

    UniqueServiceHandle svc(::CreateServiceW(scm.get(), kServiceName, kDisplayName,
                                             SERVICE_CHANGE_CONFIG | SERVICE_START | DELETE,
                                             SERVICE_WIN32_OWN_PROCESS, // one service per process
                                             SERVICE_AUTO_START,        // + delayed flag below
                                             SERVICE_ERROR_NORMAL,      // log a failure at boot, continue booting
                                             commandLine.c_str(),
                                             nullptr, // no load-order group
                                             nullptr, // no tag
                                             nullptr, // no dependencies
                                             kServiceAccount,
                                             nullptr)); // virtual accounts have no password
    if (!svc)
    {
        const DWORD err = ::GetLastError();
        if (err == ERROR_SERVICE_EXISTS)
            std::fwprintf(stderr, L"error: service '%ls' is already installed (1073)\n", kServiceName);
        else
            Fail(L"CreateServiceW", err);
        return err;
    }

    // If anything below fails, undo everything so we never leave a
    // half-configured service behind.
    ScopeExit rollback([&] {
        std::fwprintf(stderr, L"Rolling back: removing the partially installed service.\n");
        ::DeleteService(svc.get());
        RemoveEventSource(kEventSourceName);
    });

    DWORD rc = ConfigureService(svc.get(), config);
    if (rc != NO_ERROR)
        return rc;

    rc = InstallEventSource(kEventSourceName, exe);
    if (rc != NO_ERROR)
        return Fail(L"registering the Event Log source", rc);

    const std::wstring logDir = DefaultLogDirectory();
    rc = PrepareLogDirectory(logDir);
    if (rc != NO_ERROR)
        return rc;

    rollback.Dismiss();
    std::fwprintf(stdout,
                  L"Installed service '%ls'.\n"
                  L"  Binary:      %ls\n"
                  L"  Account:     %ls\n"
                  L"  Start type:  Automatic (Delayed Start)\n"
                  L"  Preshutdown: %u ms\n"
                  L"  Recovery:    restart after 5 s / 10 s / 30 s\n"
                  L"  Logs:        %ls\n"
                  L"Start it with: winsvc start\n",
                  kServiceName, commandLine.c_str(), kServiceAccount, config.preshutdownTimeoutMs, logDir.c_str());
    return NO_ERROR;
}

DWORD UninstallService()
{
    UniqueServiceHandle scm, svc;
    DWORD rc = OpenOurService(SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE, scm, svc);
    if (rc != NO_ERROR)
        return rc;

    SERVICE_STATUS_PROCESS status{};
    if (QueryStatus(svc.get(), status) == NO_ERROR && status.dwCurrentState != SERVICE_STOPPED)
    {
        std::fwprintf(stdout, L"Stopping the service first...\n");
        SERVICE_STATUS ss{};
        if (!::ControlService(svc.get(), SERVICE_CONTROL_STOP, &ss) && ::GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
            Fail(L"ControlService(STOP)", ::GetLastError());
        else
            WaitForState(svc.get(), SERVICE_STOP_PENDING, SERVICE_STOPPED, status);
    }

    // DeleteService only *marks* the service for deletion. The SCM removes it
    // once it is stopped and every handle to it is closed - an open
    // services.msc window can keep it alive ("marked for deletion").
    if (!::DeleteService(svc.get()))
    {
        rc = ::GetLastError();
        if (rc == ERROR_SERVICE_MARKED_FOR_DELETE)
            std::fwprintf(stderr, L"error: service is already marked for deletion; close services.msc and "
                                  L"any tool that has it open (1072)\n");
        else
            Fail(L"DeleteService", rc);
        return rc;
    }

    rc = RemoveEventSource(kEventSourceName);
    if (rc != NO_ERROR)
        Fail(L"removing the Event Log source", rc); // not fatal: the service itself is gone

    std::fwprintf(stdout, L"Uninstalled service '%ls'. Log files were kept in %ls\n", kServiceName,
                  DefaultLogDirectory().c_str());
    return NO_ERROR;
}

DWORD StartServiceAndWait(const std::vector<std::wstring>& args)
{
    UniqueServiceHandle scm, svc;
    DWORD rc = OpenOurService(SERVICE_START | SERVICE_QUERY_STATUS, scm, svc);
    if (rc != NO_ERROR)
        return rc;

    // These strings arrive in ServiceMain(argc, argv). The SCM prepends the
    // service name as argv[0], so we pass only our own arguments (observed on
    // Windows 11: StartServiceW(2, {"--slow-stop", "2500"}) -> argc 3).
    // A recovery restart passes no arguments, so test hooks never repeat.
    std::vector<LPCWSTR> argv;
    for (const auto& a : args)
        argv.push_back(a.c_str());

    if (!::StartServiceW(svc.get(), static_cast<DWORD>(argv.size()), argv.empty() ? nullptr : argv.data()))
    {
        rc = ::GetLastError();
        if (rc == ERROR_SERVICE_ALREADY_RUNNING)
            std::fwprintf(stderr, L"error: service is already running (1056)\n");
        else
            Fail(L"StartServiceW", rc);
        if (rc == ERROR_ACCESS_DENIED)
            std::fwprintf(stderr, L"hint: if this prompt is elevated, the service account %ls probably cannot read\n"
                                  L"      the executable. Install from a folder such as C:\\Program Files\\%ls\n"
                                  L"      (not from a user profile), then run install again.\n",
                          kServiceAccount, kProductDirName);
        return rc;
    }

    SERVICE_STATUS_PROCESS status{};
    rc = WaitForState(svc.get(), SERVICE_START_PENDING, SERVICE_RUNNING, status);
    if (rc != NO_ERROR)
        return rc;
    if (status.dwCurrentState != SERVICE_RUNNING)
    {
        const DWORD exitCode = ExitCodeOf(status);
        std::fwprintf(stderr, L"error: service did not start; state %ls, exit code: %ls\n",
                      ServiceStateName(status.dwCurrentState).c_str(), FormatWin32Error(exitCode).c_str());
        return exitCode != NO_ERROR ? exitCode : ERROR_SERVICE_NOT_ACTIVE;
    }
    std::fwprintf(stdout, L"Service is RUNNING (pid %lu).\n", status.dwProcessId);
    return NO_ERROR;
}

DWORD StopServiceAndWait()
{
    return ControlAndWait(SERVICE_STOP, SERVICE_CONTROL_STOP, SERVICE_STOP_PENDING, SERVICE_STOPPED);
}

DWORD PauseServiceAndWait()
{
    return ControlAndWait(SERVICE_PAUSE_CONTINUE, SERVICE_CONTROL_PAUSE, SERVICE_PAUSE_PENDING, SERVICE_PAUSED);
}

DWORD ContinueServiceAndWait()
{
    return ControlAndWait(SERVICE_PAUSE_CONTINUE, SERVICE_CONTROL_CONTINUE, SERVICE_CONTINUE_PENDING,
                          SERVICE_RUNNING);
}

DWORD QueryPreshutdownTimeout(DWORD& timeoutMs)
{
    UniqueServiceHandle scm(OpenScm(SC_MANAGER_CONNECT));
    if (!scm)
        return ::GetLastError();
    UniqueServiceHandle svc(::OpenServiceW(scm.get(), kServiceName, SERVICE_QUERY_CONFIG));
    if (!svc)
        return ::GetLastError();
    std::vector<BYTE> buf;
    const DWORD rc = QueryConfig2(svc.get(), SERVICE_CONFIG_PRESHUTDOWN_INFO, buf);
    if (rc != NO_ERROR)
        return rc;
    timeoutMs = reinterpret_cast<const SERVICE_PRESHUTDOWN_INFO*>(buf.data())->dwPreshutdownTimeout;
    return NO_ERROR;
}

DWORD PrintServiceStatus()
{
    // Query rights only: works from a non-elevated prompt.
    UniqueServiceHandle scm, svc;
    DWORD rc = OpenOurService(SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG, scm, svc);
    if (rc != NO_ERROR)
        return rc;

    SERVICE_STATUS_PROCESS status{};
    rc = QueryStatus(svc.get(), status);
    if (rc != NO_ERROR)
        return Fail(L"QueryServiceStatusEx", rc);

    std::vector<BYTE> cfgBuf;
    rc = QueryVariableSize(
        [&](BYTE* p, DWORD size, DWORD* needed) {
            return ::QueryServiceConfigW(svc.get(), reinterpret_cast<QUERY_SERVICE_CONFIGW*>(p), size, needed);
        },
        cfgBuf);
    if (rc != NO_ERROR)
        return Fail(L"QueryServiceConfigW", rc);
    const auto* cfg = reinterpret_cast<const QUERY_SERVICE_CONFIGW*>(cfgBuf.data());

    bool delayed = false;
    DWORD preshutdownMs = 0;
    std::vector<BYTE> buf;
    if (QueryConfig2(svc.get(), SERVICE_CONFIG_DELAYED_AUTO_START_INFO, buf) == NO_ERROR)
        delayed = reinterpret_cast<const SERVICE_DELAYED_AUTO_START_INFO*>(buf.data())->fDelayedAutostart != FALSE;
    if (QueryConfig2(svc.get(), SERVICE_CONFIG_PRESHUTDOWN_INFO, buf) == NO_ERROR)
        preshutdownMs = reinterpret_cast<const SERVICE_PRESHUTDOWN_INFO*>(buf.data())->dwPreshutdownTimeout;

    std::wstring recovery = L"(none)";
    if (QueryConfig2(svc.get(), SERVICE_CONFIG_FAILURE_ACTIONS, buf) == NO_ERROR)
    {
        const auto* fa = reinterpret_cast<const SERVICE_FAILURE_ACTIONSW*>(buf.data());
        if (fa->cActions > 0)
        {
            recovery.clear();
            for (DWORD i = 0; i < fa->cActions; ++i)
            {
                if (i)
                    recovery += L", ";
                recovery += fa->lpsaActions[i].Type == SC_ACTION_RESTART
                                ? L"restart after " + std::to_wstring(fa->lpsaActions[i].Delay) + L" ms"
                                : L"action " + std::to_wstring(fa->lpsaActions[i].Type);
            }
            recovery += L"; reset after " + std::to_wstring(fa->dwResetPeriod) + L" s";
        }
    }

    std::fwprintf(stdout,
                  L"Service:      %ls (%ls)\n"
                  L"State:        %ls\n"
                  L"Process ID:   %lu\n"
                  L"Accepts:      %ls\n"
                  L"Exit code:    %lu\n"
                  L"Start type:   %ls\n"
                  L"Account:      %ls\n"
                  L"Binary:       %ls\n"
                  L"Preshutdown:  %lu ms\n"
                  L"Recovery:     %ls\n"
                  L"Log folder:   %ls\n",
                  kServiceName, cfg->lpDisplayName, ServiceStateName(status.dwCurrentState).c_str(),
                  status.dwProcessId, AcceptedControlsText(status.dwControlsAccepted).c_str(), ExitCodeOf(status),
                  StartTypeName(cfg->dwStartType, delayed).c_str(),
                  cfg->lpServiceStartName ? cfg->lpServiceStartName : L"", cfg->lpBinaryPathName, preshutdownMs,
                  recovery.c_str(), DefaultLogDirectory().c_str());
    return NO_ERROR;
}

} // namespace winsvc
