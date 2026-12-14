#include "marketdata/MDHandler.h"
#include "session/ORSServer.h"
#include "transport/InMemoryOrsTransport.h"

#include <cstring>
#include <iostream>
#include <string>

namespace {

int fail(const std::string& message) {
  std::cerr << "ResponseAccountTest: " << message << "\n";
  return 1;
}

}  // namespace

// Every response carries the ORS account, whatever the caller left behind. The
// client filters on it (the authority's connector does too, in
// TICKERS_ON_ONE_ACCOUNT_FILTER), so a blank field drops the frame.
int main() {
  ::ors::OrsConfig config{};
  config.accountId = "142266";
  config.venueId = "SIMNOW";
  config.orsId = "ors-test";
  ::ors::InMemoryOrsTransport transport;
  ::ors::MDHandler mdHandler(transport);
  ::ors::md::MarketUpdateNew marketUpdate{};
  ::ors::ORSServer server(config, transport, mdHandler, marketUpdate);

  // A response as several call sites build it: stack-local, never stamped.
  ::ors::infra::ResponseMsg response{};
  response.Response_Type = ::ors::infra::NEW_ORDER_CONFIRM;
  response.OrderID = 42;
  server.PushUpdate(&response);

  if (transport.responseCount() != 1) {
    return fail("expected one published response, got "
                + std::to_string(transport.responseCount()));
  }
  const ::ors::infra::ResponseMsg& published = transport.responses().front();
  const std::string account(published.AccountID);
  if (account != config.accountId) {
    return fail("response account '" + account + "' is not the ORS account '"
                + config.accountId + "'");
  }

  // A stale, over-long account left by a caller must be replaced, not concatenated.
  ::ors::infra::ResponseMsg stale{};
  stale.Response_Type = ::ors::infra::TRADE_CONFIRM;
  stale.OrderID = 43;
  std::memset(stale.AccountID, 'X', sizeof(stale.AccountID));
  server.PushUpdate(&stale);
  const std::string replaced(transport.responses().back().AccountID);
  if (replaced != config.accountId) {
    return fail("stale account was not overwritten: '" + replaced + "'");
  }

  std::cout << "ResponseAccountTest: ok\n";
  return 0;
}
