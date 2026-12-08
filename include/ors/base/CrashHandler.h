#pragma once

#include <string>

namespace ors::base {

/// Installs SIGSEGV/SIGABRT/SIGBUS/SIGILL handlers that append a stack trace to
/// `path` before re-raising the signal (so a core dump is still produced).
void installCrashHandler(const std::string& path);

}  // namespace ors::base
