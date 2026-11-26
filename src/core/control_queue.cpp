#include "core/control_queue.h"

namespace winsvc {

void ControlQueue::Push(const ControlEvent& event)
{
    {
        std::lock_guard lock(mutex_);
        events_.push_back(event);
    }
    cv_.notify_one(); // notify after unlocking so the waiter does not wake into a held lock
}

ControlEvent ControlQueue::WaitPop()
{
    std::unique_lock lock(mutex_);
    // The predicate form handles spurious wake-ups.
    cv_.wait(lock, [this] { return !events_.empty(); });
    ControlEvent e = events_.front();
    events_.pop_front();
    return e;
}

std::optional<ControlEvent> ControlQueue::WaitPop(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(mutex_);
    if (!cv_.wait_for(lock, timeout, [this] { return !events_.empty(); }))
        return std::nullopt;
    ControlEvent e = events_.front();
    events_.pop_front();
    return e;
}

bool ControlQueue::Empty() const
{
    std::lock_guard lock(mutex_);
    return events_.empty();
}

} // namespace winsvc
