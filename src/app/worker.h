// The background worker: where a real service does its job.
//
// Design:
//  * One std::thread, owned RAII-style: the destructor requests stop and joins.
//    (std::jthread would do this for us, but it is C++20; this project is C++17.)
//  * The thread never polls. It blocks in WaitForMultipleObjects on
//      [0] stop event (manual-reset)  - highest priority: lowest index wins
//      [1] wake event (auto-reset)    - "a request is waiting" (pause, power...)
//    with a timeout that is exactly the time until the next tick.
//  * Pause/Resume are a handshake: the caller waits until the worker has
//    actually reached a safe point and changed state.
//  * Put your own work in WorkerConfig::onTick. Exceptions thrown from it end
//    the worker and are reported through the exit callback.
#pragma once

#include "core/cli.h"
#include "win/unique_handle.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace winsvc {

struct WorkerConfig
{
    std::chrono::milliseconds tickInterval{5'000};
    RuntimeOptions hooks;                      // test hooks: crash-after, slow-stop
    std::function<void(std::uint64_t)> onTick; // your work; default: log a heartbeat
};

class Worker
{
public:
    // Called on the worker thread when it exits WITHOUT RequestStop()
    // (unhandled exception or wait failure). Argument: Win32 exit code.
    using ExitCallback = std::function<void(DWORD)>;

    explicit Worker(WorkerConfig config, ExitCallback onUnexpectedExit = {});
    ~Worker();

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    // Creates the events and starts the thread. NO_ERROR or a Win32 error.
    DWORD Start();

    // Signals the stop event. Returns immediately; use WaitForExit to wait.
    void RequestStop();

    // True once the thread function has finished (including cleanup).
    bool WaitForExit(DWORD timeoutMs) const;

    // Handshakes; false if the worker did not confirm within the timeout or has exited.
    bool Pause(DWORD timeoutMs);
    bool Resume(DWORD timeoutMs);

    void NotifyPowerEvent(DWORD eventType);
    void NotifySessionChange(DWORD eventType, DWORD sessionId);

    // Detaches a worker that did not stop in time. Only for the moment right
    // before the process exits (the OS then ends the thread).
    void Abandon();

    bool IsPaused() const;
    std::uint64_t Ticks() const { return ticks_.load(); }
    std::uint64_t NotificationsHandled() const { return notifications_.load(); }
    DWORD ExitCode() const { return exitCode_.load(); }

private:
    struct Notification
    {
        bool isPower;
        DWORD eventType;
        DWORD sessionId;
    };

    void ThreadMain();
    DWORD RunLoop();
    void ProcessRequests();
    void HandleNotification(const Notification& n);
    bool SetPausedAndWait(bool paused, DWORD timeoutMs);

    WorkerConfig config_;
    ExitCallback onUnexpectedExit_;

    UniqueKernelHandle stopEvent_;
    UniqueKernelHandle wakeEvent_;
    UniqueKernelHandle exitedEvent_;
    std::thread thread_;

    mutable std::mutex mutex_; // guards the fields below
    std::condition_variable stateChanged_;
    bool desiredPaused_ = false;
    bool paused_ = false;
    bool exited_ = false;
    std::deque<Notification> notifications_queue_;

    std::atomic<bool> stopRequested_{false};
    std::atomic<std::uint64_t> ticks_{0};
    std::atomic<std::uint64_t> notifications_{0};
    std::atomic<DWORD> exitCode_{NO_ERROR};
};

} // namespace winsvc
