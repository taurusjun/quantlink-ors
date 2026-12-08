// Crash-time diagnostics: a segfault must leave a stack behind.
//
// The handler is async-signal-safe (open/write/backtrace_symbols_fd only), so it
// works even when the async logger's queue is corrupted by the crash.
#include <csignal>
#include <cstring>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>

#include <string>

namespace ors::base {
namespace {

std::string g_crashPath = "ors.crash";

void append(const char* text) {
  const int fd = ::open(g_crashPath.c_str(), O_CREAT | O_WRONLY | O_APPEND, 0644);
  if (fd < 0) {
    return;
  }
  ::write(fd, text, std::strlen(text));
  ::close(fd);
}

void appendNumber(const char* label, long value) {
  char buffer[64];
  int length = 0;
  const char* prefix = label;
  while (*prefix != '\0' && length < 32) {
    buffer[length++] = *prefix++;
  }
  char digits[24];
  int count = 0;
  if (value == 0) {
    digits[count++] = '0';
  } else {
    const bool negative = value < 0;
    unsigned long magnitude = negative ? static_cast<unsigned long>(-value)
                                       : static_cast<unsigned long>(value);
    while (magnitude > 0 && count < 23) {
      digits[count++] = static_cast<char>('0' + (magnitude % 10));
      magnitude /= 10;
    }
    if (negative) {
      digits[count++] = '-';
    }
    for (int i = 0; i < count / 2; ++i) {
      const char tmp = digits[i];
      digits[i] = digits[count - 1 - i];
      digits[count - 1 - i] = tmp;
    }
  }
  buffer[length++] = '=';
  for (int i = 0; i < count; ++i) {
    buffer[length++] = digits[i];
  }
  buffer[length++] = '\n';
  buffer[length] = '\0';
  append(buffer);
}

void handler(int sig, siginfo_t* info, void* /*context*/) {
  append("\n=== ORS crash ===\n");
  appendNumber("signal", sig);
  if (info != nullptr) {
    appendNumber("fault_addr", reinterpret_cast<long>(info->si_addr));
    appendNumber("si_code", info->si_code);
  }
  appendNumber("pid", static_cast<long>(::getpid()));

  void* frames[64];
  const int count = ::backtrace(frames, 64);
  append("--- backtrace ---\n");
  ::backtrace_symbols_fd(frames, count, ::open(g_crashPath.c_str(),
                                               O_CREAT | O_WRONLY | O_APPEND, 0644));
  append("=== end ===\n");

  // restore the default action so the core dump (if enabled) is still produced
  ::signal(sig, SIG_DFL);
  ::raise(sig);
}

}  // namespace

void installCrashHandler(const std::string& path) {
  if (!path.empty()) {
    g_crashPath = path;
  }
  struct sigaction action;
  std::memset(&action, 0, sizeof(action));
  action.sa_sigaction = handler;
  action.sa_flags = SA_SIGINFO | SA_RESETHAND;
  sigemptyset(&action.sa_mask);
  ::sigaction(SIGSEGV, &action, nullptr);
  ::sigaction(SIGABRT, &action, nullptr);
  ::sigaction(SIGBUS, &action, nullptr);
  ::sigaction(SIGILL, &action, nullptr);
}

}  // namespace ors::base
