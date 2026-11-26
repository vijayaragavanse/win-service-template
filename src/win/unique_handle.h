// Move-only RAII owner for Win32 handles.
//
// Win32 is inconsistent about the "invalid" value: CreateFileW fails with
// INVALID_HANDLE_VALUE (-1) while CreateEventW/OpenProcess fail with NULL.
// Each Traits type states its invalid value and how to close the handle, so
// the wrapper can never call the wrong close function or test the wrong value.
#pragma once

#include <windows.h>

#include <utility>

namespace winsvc {

template <typename Traits>
class UniqueHandle
{
public:
    using pointer = typename Traits::pointer;

    UniqueHandle() noexcept = default;
    explicit UniqueHandle(pointer h) noexcept : handle_(h) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept
    {
        if (this != &other)
            reset(other.release());
        return *this;
    }

    pointer get() const noexcept { return handle_; }
    bool valid() const noexcept { return handle_ != Traits::invalid(); }
    explicit operator bool() const noexcept { return valid(); }

    // Gives up ownership without closing.
    pointer release() noexcept { return std::exchange(handle_, Traits::invalid()); }

    // Closes the current handle (if any) and takes ownership of `h`.
    void reset(pointer h = Traits::invalid()) noexcept
    {
        pointer old = std::exchange(handle_, h);
        if (old != Traits::invalid())
            Traits::close(old);
    }

private:
    pointer handle_ = Traits::invalid();
};

// Kernel objects that use NULL as "invalid": events, threads, processes, mutexes.
struct KernelHandleTraits
{
    using pointer = HANDLE;
    static pointer invalid() noexcept { return nullptr; }
    static void close(pointer h) noexcept { ::CloseHandle(h); }
};

// File handles from CreateFileW use INVALID_HANDLE_VALUE as "invalid".
struct FileHandleTraits
{
    using pointer = HANDLE;
    static pointer invalid() noexcept { return INVALID_HANDLE_VALUE; }
    static void close(pointer h) noexcept { ::CloseHandle(h); }
};

// SCM and service handles (OpenSCManagerW / OpenServiceW / CreateServiceW).
struct ServiceHandleTraits
{
    using pointer = SC_HANDLE;
    static pointer invalid() noexcept { return nullptr; }
    static void close(pointer h) noexcept { ::CloseServiceHandle(h); }
};

// Event Log source handles (RegisterEventSourceW).
struct EventSourceHandleTraits
{
    using pointer = HANDLE;
    static pointer invalid() noexcept { return nullptr; }
    static void close(pointer h) noexcept { ::DeregisterEventSource(h); }
};

using UniqueKernelHandle = UniqueHandle<KernelHandleTraits>;
using UniqueFileHandle = UniqueHandle<FileHandleTraits>;
using UniqueServiceHandle = UniqueHandle<ServiceHandleTraits>;
using UniqueEventSourceHandle = UniqueHandle<EventSourceHandleTraits>;

} // namespace winsvc
