// winsvc - entry point.
//
// wmain (not main) so command-line arguments arrive as UTF-16, the native
// string type of every Win32 "W" API we call.

#include "version.h"

#include <cwchar>

int wmain(int /*argc*/, wchar_t* /*argv*/[])
{
    std::fwprintf(stdout, L"winsvc %ls - Windows service template\n", WINSVC_VERSION_WSTRING);
    return 0;
}
