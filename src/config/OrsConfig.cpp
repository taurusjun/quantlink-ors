#include "config/OrsConfig.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#include "ors/base/ConfigFile.h"

namespace ors {
namespace {

int readInt(const base::ConfigFile& file, const char* key, int fallback) {
  if (!file.contains(key)) {
    return fallback;
  }
  return std::stoi(file.get(key));
}

std::string read(const base::ConfigFile& file, const char* key,
                 const char* fallback = "") {
  return file.contains(key) ? file.get(key) : fallback;
}

std::string trim(std::string value) {
  const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(), notSpace));
  value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(),
              value.end());
  return value;
}

std::vector<std::string> parseInstruments(const std::string& raw) {
  constexpr std::size_t kMaxInstrumentIdLength = 30;
  std::vector<std::string> instruments;
  const std::string value = trim(raw);
  if (value.empty()) {
    return instruments;
  }

  std::size_t start = 0;
  while (start <= value.size()) {
    const std::size_t comma = value.find(',', start);
    const std::string item = trim(value.substr(
        start, comma == std::string::npos ? std::string::npos : comma - start));
    if (item.empty()) {
      throw std::runtime_error("ors: empty INSTRUMENTS entry");
    }
    if (item == "*") {
      throw std::runtime_error("ors: INSTRUMENTS does not support *");
    }
    if (item.size() > kMaxInstrumentIdLength) {
      throw std::runtime_error("ors: INSTRUMENTS entry too long: " + item);
    }
    if (std::find(instruments.begin(), instruments.end(), item) !=
        instruments.end()) {
      throw std::runtime_error("ors: duplicate INSTRUMENTS entry: " + item);
    }
    instruments.push_back(item);
    if (comma == std::string::npos) {
      break;
    }
    start = comma + 1;
  }
  return instruments;
}

}  // namespace

OrsConfig OrsConfig::load(const std::string& path) {
  const base::ConfigFile file = base::ConfigFile::load(path, "ors");

  OrsConfig config;
  config.brokerId = file.require("BROKER_ID");
  config.investorId = file.require("INVESTOR_ID");
  config.password = file.require("PASSWORD");
  config.tradeFront = file.require("TRADE_FRONT");
  config.mdFront = file.require("MD_FRONT");
  config.flowDir = file.require("FLOW_DIR");
  config.traderFlowDir = read(file, "TRADER_FLOW_DIR", config.flowDir.c_str());
  config.mdFlowDir = read(file, "MD_FLOW_DIR", config.flowDir.c_str());
  config.accountId = file.require("ACCOUNT_ID");
  if (file.contains("INSTRUMENTS")) {
    config.instruments = parseInstruments(file.get("INSTRUMENTS"));
  }
  const std::string defaultHighWater =
      (std::filesystem::path(config.flowDir).parent_path() /
       "client-id.highwater")
          .string();
  config.clientIdHighWaterFile =
      read(file, "CLIENT_ID_HIGHWATER", defaultHighWater.c_str());

  config.authCode = read(file, "AUTH_CODE");
  config.appId = read(file, "APP_ID");
  config.logPath = read(file, "LOG_FILE", "ors.log");
  config.aeronDir = read(file, "AERON_DIR");
  config.aeronChannel = read(file, "AERON_CHANNEL", "aeron:ipc");
  config.venueId = read(file, "VENUE_ID", "CTP");
  config.orsId = read(file, "ORS_ID", config.accountId.c_str());

  config.requestStream = readInt(file, "REQUEST_STREAM", 1);
  config.responseStream = readInt(file, "RESPONSE_STREAM", 2);
  config.accountStream = readInt(file, "ACCOUNT_STREAM", 3);
  config.marketDataStream = readInt(file, "MARKET_DATA_STREAM", 4);
  config.sessionStream = readInt(file, "SESSION_STREAM", 5);
  config.controlStream = readInt(file, "CONTROL_STREAM", 6);
  config.accountQueryTimeoutMs = readInt(file, "ACCOUNT_QUERY_TIMEOUT_MS", 5000);
  config.instrumentQueryTimeoutMs =
      readInt(file, "INSTRUMENT_QUERY_TIMEOUT_MS", 300000);
  config.rmsConfigFile = read(file, "RMS_CONFIG_FILE");
  // RMS_PROFILE selects a limit profile published by quantlink-data:
  //   RMS_PROFILE = strategy -> <DATA_ROOT>/current/config/rms/strategy.china.rms.xml
  // It wins over RMS_CONFIG_FILE so instances never point at a machine-local copy.
  const std::string rmsProfile = read(file, "RMS_PROFILE");
  if (!rmsProfile.empty())
  {
    const char *dataRootEnv = std::getenv("QUANTLINK_DATA_ROOT");
    const std::string dataRoot =
        read(file, "DATA_ROOT",
             dataRootEnv != nullptr && *dataRootEnv != '\0'
                 ? dataRootEnv
                 : "/var/lib/quantlink/data");
    config.rmsConfigFile =
        (std::filesystem::path(dataRoot) / "config" / "rms" /
         (rmsProfile + ".china.rms.xml"))
            .string();
  }
  config.rmsFirmwideConfigFile = read(file, "RMS_FIRMWIDE_CONFIG_FILE");
  const std::string liveOrderOverride =
      read(file, "STARTUP_LIVE_ORDER_OVERRIDE", "0");
  config.startupLiveOrderOverride =
      liveOrderOverride == "1" || liveOrderOverride == "true";
  return config;
}

}  // namespace ors
