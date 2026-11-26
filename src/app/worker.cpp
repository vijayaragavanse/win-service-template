#include "app/worker.h"

#include "core/service_names.h"
#include "win/logger.h"

#include <algorithm>
#include <exception>
#include <iterator>

namespace winsvc {
namespace {

// Exception code raised by --crash-after. Bit 29 (0x20000000) marks it as an
// application-defined code, so it can never collide with a system code.
constexpr DWORD kTestCrashExceptionCode = 0xE0575643; // 'WVC'

std::wstring Widen(const char* text)
{
    std::wstring out;
    for (const char* p = text; p && *p; ++p)
        out += static_cast<wchar_t>(static_cast<unsigned char>(*p));
    return out;
}

} // namespace

Worker::Worker(WorkerConfig config, ExitCallback onUnexpectedExit)
    : config_(std::move(config)), onUnexpectedExit_(std::move(onUnexpectedExit))
{
    if (!config_.onTick)
        config_.onTick = [](std::uint64_t tick) { LogInfo(L"heartbeat #" + std::to_wstring(tick)); };
}

Worker::~Worker()
{
    // RAII: never leave a running thread behind (a joinable std::thread in a
    // destructor would call std::terminate).
    if (thread_.joinable())
    {
        RequestStop();
        thread_.join();
    }
}

DWORD Worker::Start()
{
    if (thread_.joinable() || stopEvent_)
        return ERROR_ALREADY_INITIALIZED;

    // Manual-reset stop event: once set, it stays set, so every wait sees it.
    stopEvent_.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    // Auto-reset wake event: one SetEvent wakes the worker once.
    wakeEvent_.reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    // Manual-reset "exited" event: lets other threads wait with a timeout,
    // which std::thread::join cannot do.
    exitedEvent_.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopEvent_ || !wakeEvent_ || !exitedEvent_)
        return ::GetLastError();

    try
    {
        thread_ = std::thread(&Worker::ThreadMain, this);
    }
    catch (const std::system_error&)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    return NO_ERROR;
}

void Worker::RequestStop()
{
    stopRequested_ = true;
    if (stopEvent_)
        ::SetEvent(stopEvent_.get());
}

bool Worker::WaitForExit(DWORD timeoutMs) const
{
    if (!exitedEvent_)
        return true; // never started
    return ::WaitForSingleObject(exitedEvent_.get(), timeoutMs) == WAIT_OBJECT_0;
}

bool Worker::Pause(DWORD timeoutMs)
{
    return SetPausedAndWait(true, timeoutMs);
}

bool Worker::Resume(DWORD timeoutMs)
{
    return SetPausedAndWait(false, timeoutMs);
}

bool Worker::SetPausedAndWait(bool paused, DWORD timeoutMs)
{
    std::unique_lock lock(mutex_);
    if (exited_ || !wakeEvent_)
        return false;
    desiredPaused_ = paused;
    ::SetEvent(wakeEvent_.get());
    return stateChanged_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                  [&] { return paused_ == paused || exited_; }) &&
           !exited_;
}

void Worker::NotifyPowerEvent(DWORD eventType)
{
    std::lock_guard lock(mutex_);
    if (exited_ || !wakeEvent_)
        return;
    notifications_queue_.push_back({true, eventType, 0});
    ::SetEvent(wakeEvent_.get());
}

void Worker::NotifySessionChange(DWORD eventType, DWORD sessionId)
{
    std::lock_guard lock(mutex_);
    if (exited_ || !wakeEvent_)
        return;
    notifications_queue_.push_back({false, eventType, sessionId});
    ::SetEvent(wakeEvent_.get());
}

void Worker::Abandon()
{
    if (thread_.joinable())
        thread_.detach();
}

bool Worker::IsPaused() const
{
    std::lock_guard lock(mutex_);
    return paused_;
}

void Worker::ThreadMain()
{
    DWORD rc = NO_ERROR;
    // An exception escaping a std::thread calls std::terminate, so catch here
    // and turn it into an exit code. (SEH exceptions such as access violations
    // are not C++ exceptions and still crash the process, by design.)
    try
    {
        rc = RunLoop();
    }
    catch (const std::exception& e)
    {
        LogError(L"worker: unhandled exception: " + Widen(e.what()));
        rc = ERROR_UNHANDLED_EXCEPTION;
    }
    catch (...)
    {
        LogError(L"worker: unknown unhandled exception");
        rc = ERROR_UNHANDLED_EXCEPTION;
    }

    exitCode_ = rc;
    {
        std::lock_guard lock(mutex_);
        exited_ = true;
    }
    stateChanged_.notify_all(); // release anyone waiting in Pause/Resume
    LogInfo(L"worker: exited with code " + std::to_wstring(rc));
    ::SetEvent(exitedEvent_.get());

    if (!stopRequested_ && onUnexpectedExit_)
        onUnexpectedExit_(rc != NO_ERROR ? rc : ERROR_PROCESS_ABORTED);
}

DWORD Worker::RunLoop()
{
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    const auto tick = std::max(config_.tickInterval, std::chrono::milliseconds(1));
    auto nextTick = started + tick;

#if defined(WINSVC_ENABLE_TEST_HOOKS)
    const bool crashEnabled = config_.hooks.crashAfterSeconds != 0;
    const auto crashAt = started + std::chrono::seconds(config_.hooks.crashAfterSeconds);
#endif

    LogInfo(L"worker: started (tick " + std::to_wstring(tick.count()) + L" ms)");
    const HANDLE handles[] = {stopEvent_.get(), wakeEvent_.get()};

    for (;;)
    {
        DWORD timeoutMs = INFINITE; // while paused: sleep until stop or a request
        if (!IsPaused())
        {
            auto deadline = nextTick;
#if defined(WINSVC_ENABLE_TEST_HOOKS)
            if (crashEnabled)
                deadline = std::min(deadline, crashAt);
#endif
            const auto now = Clock::now();
            timeoutMs = deadline <= now ? 0
                                        : static_cast<DWORD>(
                                              std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count());
        }

        // bWaitAll = FALSE: return when ANY handle is signalled. If several are,
        // the lowest index is reported - so the stop event (index 0) always wins.
        const DWORD wait = ::WaitForMultipleObjects(static_cast<DWORD>(std::size(handles)), handles, FALSE, timeoutMs);
        if (wait == WAIT_OBJECT_0)
            break; // stop requested
        if (wait == WAIT_OBJECT_0 + 1)
        {
            ProcessRequests();
            continue;
        }
        if (wait != WAIT_TIMEOUT)
        {
            const DWORD err = ::GetLastError();
            LogError(L"worker: WaitForMultipleObjects failed: " + std::to_wstring(err));
            return err != NO_ERROR ? err : ERROR_INVALID_HANDLE;
        }

        const auto now = Clock::now();
#if defined(WINSVC_ENABLE_TEST_HOOKS)
        if (crashEnabled && now >= crashAt)
        {
            LogWarning(L"worker: --crash-after reached, raising unhandled exception 0xE0575643 (test hook)");
            Logger::Instance().Flush();
            ::RaiseException(kTestCrashExceptionCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
        }
#endif
        if (now >= nextTick)
        {
            config_.onTick(++ticks_);
            // Schedule from the previous deadline (no drift), but never in the
            // past: after a long pause or sleep we do one tick, not a burst.
            nextTick = std::max(nextTick + tick, now);
        }
    }

    // Cleanup runs on the worker thread after stop was requested. Release
    // resources, flush buffers, finish in-flight work here.
#if defined(WINSVC_ENABLE_TEST_HOOKS)
    if (config_.hooks.slowStopMs != 0)
    {
        LogInfo(L"worker: simulating " + std::to_wstring(config_.hooks.slowStopMs) + L" ms of cleanup (test hook)");
        ::Sleep(config_.hooks.slowStopMs);
    }
#endif
    LogInfo(L"worker: cleanup done");
    return NO_ERROR;
}

void Worker::ProcessRequests()
{
    std::deque<Notification> pending;
    bool changed = false;
    bool nowPaused = false;
    {
        std::lock_guard lock(mutex_);
        pending.swap(notifications_queue_);
        if (paused_ != desiredPaused_)
        {
            paused_ = desiredPaused_;
            changed = true;
            nowPaused = paused_;
        }
    }
    if (changed)
    {
        // This is the safe point: no work is in progress right now.
        LogInfo(nowPaused ? L"worker: paused" : L"worker: resumed");
        stateChanged_.notify_all();
    }
    for (const auto& n : pending)
        HandleNotification(n);
}

void Worker::HandleNotification(const Notification& n)
{
    ++notifications_;
    if (n.isPower)
    {
        switch (n.eventType)
        {
        case PBT_APMSUSPEND:
            // The machine is about to sleep. Persist state now; network and
            // devices may be gone until resume.
            LogInfo(L"worker: system suspending - flushing state");
            Logger::Instance().Flush();
            break;
        case PBT_APMRESUMEAUTOMATIC:
            // Sent on every resume. Re-validate anything time- or network-dependent.
            LogInfo(L"worker: system resumed - revalidating resources");
            break;
        default:
            LogDebug(L"worker: power event " + PowerEventName(n.eventType));
            break;
        }
    }
    else
    {
        LogInfo(L"worker: session " + std::to_wstring(n.sessionId) + L" " + SessionEventName(n.eventType));
    }
}

} // namespace winsvc
