// Hosts the ServiceRunner either under the SCM or in a console window.
#pragma once

#include "core/cli.h"

namespace winsvc {

// Called for `winsvc --service` (the ImagePath registered at install).
// Blocks inside StartServiceCtrlDispatcherW until the service has stopped.
int RunAsService();

// Called for `winsvc --console`: same lifecycle, driven by Ctrl+C / Ctrl+Break.
int RunAsConsole(const RuntimeOptions& options);

} // namespace winsvc
