#include "win/win_util.h"

#include <knownfolders.h>
#include <shlobj.h>

#include <filesystem>
#include <memory>
#include <system_error>

namespace winsvc {

std::wstring FormatWin32Error(DWORD error)
{
    wchar_t* buffer = nullptr;
    // FORMAT_MESSAGE_ALLOCATE_BUFFER: the system LocalAlloc()s the buffer; we LocalFree() it.
    // FORMAT_MESSAGE_IGNORE_INSERTS: some messages contain %1 placeholders we cannot fill.
    const DWORD len = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                           FORMAT_MESSAGE_IGNORE_INSERTS,
                                       nullptr, error, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text;
    if (len != 0 && buffer != nullptr)
    {
        text.assign(buffer, len);
        ::LocalFree(buffer);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
            text.pop_back();
    }
    else
    {
        text = L"Unknown error";
    }
    return text + L" (" + std::to_wstring(error) + L")";
}

std::string ToUtf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    // First call measures, second call converts. No WC_ERR_INVALID_CHARS:
    // a lone surrogate becomes U+FFFD instead of failing the whole log line.
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr,
                                           0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                          nullptr);
    return out;
}

std::wstring GetExecutablePath()
{
    // GetModuleFileNameW truncates silently when the buffer is too small, so
    // grow until the result fits (paths can exceed MAX_PATH).
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD len = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0)
            return {};
        if (len < path.size())
        {
            path.resize(len);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring GetProgramDataPath()
{
    PWSTR raw = nullptr;
    // The returned string must always be freed with CoTaskMemFree, even on failure.
    const HRESULT hr = ::SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw);
    std::unique_ptr<wchar_t, decltype(&::CoTaskMemFree)> guard(raw, &::CoTaskMemFree);
    if (FAILED(hr) || raw == nullptr)
        return {};
    return raw;
}

bool CreateDirectories(const std::wstring& path)
{
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return std::filesystem::is_directory(path, ec);
}

} // namespace winsvc
