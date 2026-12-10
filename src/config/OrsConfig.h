#pragma once

#include <string>
#include <vector>

namespace ors {

struct OrsConfig {
  std::string brokerId;
  std::string investorId;
  std::string password;
  std::string authCode;
  std::string appId;
  std::string tradeFront;
  std::string mdFront;
  std::string flowDir;
  std::string traderFlowDir;
  std::string mdFlowDir;
  std::string logPath;
  std::string aeronDir;
  std::string aeronChannel{"aeron:ipc"};
  std::string accountId;
  std::vector<std::string> instruments;
  std::string clientIdHighWaterFile;
  std::string venueId;
  std::string orsId;
  int requestStream{1};
  int responseStream{2};
  int accountStream{3};
  int marketDataStream{4};
  int sessionStream{5};
  int controlStream{6};
  int accountQueryTimeoutMs{5000};
  // CTP ReqQryInstrument can take minutes on SimNow; the authority allows 300s.
  int instrumentQueryTimeoutMs{300000};
  std::string rmsConfigFile;
  std::string rmsFirmwideConfigFile;
  /// Operator override: start even though CTP still reports live orders. The
  /// leftovers stay with the venue and the alarm stays in the log (P1).
  bool startupLiveOrderOverride{false};

  static OrsConfig load(const std::string& path);
};

}  // namespace ors
