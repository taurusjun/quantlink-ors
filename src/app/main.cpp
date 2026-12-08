#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <chrono>
#include <thread>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "marketdata/MDHandler.h"
#include "session/ORSServer.h"
#include "infra/LogFacade.h"
#include "ors/base/CrashHandler.h"
#include "ors/base/Log.h"
#include "marketupdateNew.h"
#include "transport/AeronClient.h"
#include "transport/AeronOrsTransport.h"

namespace {

std::string hostName() {
  char host[256]{};
  if (gethostname(host, sizeof(host)) != 0) {
    return "unknown";
  }
  return host;
}

std::string instanceName(const ::ors::OrsConfig& config) {
  const std::filesystem::path logPath(config.logPath);
  const std::string directory = logPath.parent_path().filename().string();
  return directory.empty() ? config.orsId : directory;
}

class CtpSessionLock {
 public:
  ~CtpSessionLock() {
    if (fd_ >= 0) {
      ::flock(fd_, LOCK_UN);
      ::close(fd_);
    }
  }

  bool acquire(const std::string& path, std::string* error) {
    const std::filesystem::path lockPath(path);
    if (!lockPath.parent_path().empty()) {
      std::error_code ec;
      std::filesystem::create_directories(lockPath.parent_path(), ec);
      if (ec) {
        *error = ec.message();
        return false;
      }
    }
    fd_ = ::open(path.c_str(), O_CREAT | O_RDWR, 0640);
    if (fd_ < 0) {
      *error = std::strerror(errno);
      return false;
    }
    if (::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
      *error = std::strerror(errno);
      ::close(fd_);
      fd_ = -1;
      return false;
    }
    return true;
  }

 private:
  int fd_ = -1;
};

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 && !(argc == 3 && std::string(argv[1]) == "--config")) {
    std::cerr << "usage: ors_ctp --config PATH\n";
    return 2;
  }
  const std::string configPath = argc == 2 ? argv[1] : argv[2];

  try {
    const ::ors::OrsConfig config = ::ors::OrsConfig::load(configPath);
    ::ors::base::LogContext logContext;
    logContext.service = "ors";
    logContext.instance = instanceName(config);
    logContext.host = hostName();
    logContext.pid = static_cast<std::uint32_t>(getpid());
    ::ors::log::init(::ors::base::createLogger("ors", config.logPath),
                     logContext);
    // crash diagnostics: a segfault leaves a stack next to the log
    ::ors::base::installCrashHandler(config.logPath + ".crash");

    const char* configuredLock = std::getenv("CTP_SESSION_LOCK");
    const std::string lockPath =
        configuredLock == nullptr || *configuredLock == '\0'
            ? "/var/run/quantlink/ctp-session.lock"
            : configuredLock;
    CtpSessionLock ctpSessionLock;
    std::string lockError;
    if (!ctpSessionLock.acquire(lockPath, &lockError)) {
      ::ors::log::error("ors.session.ctp_lock_failed",
                        {{"path", lockPath}, {"message", lockError}});
      std::cerr << "ORS CTP session lock unavailable: " << lockPath << ": "
                << lockError << '\n';
      return 78;
    }

    ::ors::AeronClient aeron(config);
    ::ors::AeronOrsTransport transport(config, aeron, aeron);
    MDHandler mdHandler(transport);
    MarketUpdateNew marketUpdate{};
    ORSServer server(config, transport, mdHandler, marketUpdate);

    transport.start(
        [&server](::ors::infra::RequestMsg* request) {
          server.ProcessRequest(request);
        },
        [&server](const ::ors::AccountQueryRequest& request) {
          server.QueryAccount(request);
        },
        [&server](const ::ors::ClientRegisterRequest& request) {
          server.RegisterClient(request);
        });

    std::atomic<bool> running{true};
    std::thread pollThread([&] {
      while (running.load(std::memory_order_relaxed)) {
        const int work = transport.poll(10);
        // Only back off when the poll queue is empty. Under load the loop
        // continues immediately, so it does not cap message throughput.
        if (work <= 0) {
          std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
      }
    });

    server.Login();
    server.Start();
    running.store(false, std::memory_order_relaxed);
    if (pollThread.joinable()) {
      pollThread.join();
    }
    if (server.startupBlocked()) {
      // EX_CONFIG: startup is unsafe; do not auto-restart.
      return 78;
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "ORS failed: " << error.what() << '\n';
    return 1;
  }
}
