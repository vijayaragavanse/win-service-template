// Runs a callable when the scope ends, unless dismissed. Used for rollback:
//   auto undo = ScopeExit([&] { DeleteService(svc); });
//   ...every later step succeeded...
//   undo.Dismiss();
#pragma once

#include <utility>

namespace winsvc {

template <typename F>
class ScopeExit
{
public:
    explicit ScopeExit(F f) noexcept : f_(std::move(f)) {}
    ~ScopeExit()
    {
        if (active_)
            f_();
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;

    void Dismiss() noexcept { active_ = false; }

private:
    F f_;
    bool active_ = true;
};

} // namespace winsvc
