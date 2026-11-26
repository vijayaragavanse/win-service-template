// Hand-off from the SCM's control handler to the thread that runs the service.
//
// HandlerEx runs on the dispatcher thread and must return quickly (the SCM
// waits for it). So it only Push()es a request; the runner thread blocks in
// WaitPop() and does the actual work. One owner thread for all lifecycle
// decisions = no races between "stop" and "pause" arriving together.
#pragma once

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace winsvc {

enum class ControlRequest
{
    Stop,          // SERVICE_CONTROL_STOP, or Ctrl+C in console mode
    Shutdown,      // SERVICE_CONTROL_SHUTDOWN
    Preshutdown,   // SERVICE_CONTROL_PRESHUTDOWN
    Pause,         // SERVICE_CONTROL_PAUSE
    Continue,      // SERVICE_CONTROL_CONTINUE
    PowerEvent,    // SERVICE_CONTROL_POWEREVENT (eventType = PBT_*)
    SessionChange, // SERVICE_CONTROL_SESSIONCHANGE (eventType = WTS_*, sessionId)
    WorkerFailed,  // the worker thread exited on its own (eventType = exit code)
};

struct ControlEvent
{
    ControlRequest request;
    DWORD eventType = 0;
    DWORD sessionId = 0;
};

class ControlQueue
{
public:
    void Push(const ControlEvent& event);

    // Blocks until an event is available.
    ControlEvent WaitPop();

    // Blocks up to `timeout`; std::nullopt if nothing arrived.
    std::optional<ControlEvent> WaitPop(std::chrono::milliseconds timeout);

    bool Empty() const;

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<ControlEvent> events_;
};

} // namespace winsvc
