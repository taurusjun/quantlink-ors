#include <cstring>
#include <iostream>
#include <string>

#include "marketdata/MDHandler.h"
#include "session/ORSServer.h"
#include "transport/InMemoryOrsTransport.h"

namespace {

int fail(const std::string& message) {
  std::cerr << "ResponseAccountTest: " << message << "\n";
  return 1;
}

}  // namespace

// Every response carries the ORS account, whatever the caller left behind. The
// client filters on it — the authority connector does the same in
// TICKERS_ON_ONE_ACCOUNT_FILTER (hftbase/Connector/src/connector.cpp:844) — so a
// blank field makes the strategy drop the frame. A new-order confirm is the path
// that exposed it: it never wrote AccountID itself.
int main() {
  ::ors::OrsConfig config;
  config.accountId = "142266";
  config.venueId = "SIMNOW";
  config.orsId = "ors-test";
  ::ors::InMemoryOrsTransport transport;
  MDHandler mdHandler(transport);
  ::ors::md::MarketUpdateNew marketUpdate{};
  ORSServer server(config, transport, mdHandler, marketUpdate);

  ::ors::OrderInfo order{};
  order.localID = 42;
  order.requestType = ::ors::infra::NEWORDER;
  order.orderSent = 1;
  std::strcpy(order.exchID, "000000000001");
  std::strcpy(order.ClientID, "142266");
  std::strcpy(order.ScripCode, "ag2612");
  order.Transaction_Type = 'B';
  order.Price = 778.5;
  order.Qty = 2;
  order.openQty = 2;
  order.frontId = 1;
  order.sessionId = 2;
  order.strategyId = 1;
  order.exchange = 57;
  order.qtyType = 3;
  server.orderStore().local()[42] = order;
  server.orderStore().exchange()["000000000001"] = 42;

  CThostFtdcOrderField report{};
  std::strcpy(report.OrderRef, "000000000001");
  std::strcpy(report.OrderSysID, "EX-42");
  report.FrontID = 1;
  report.SessionID = 2;
  report.OrderSubmitStatus = THOST_FTDC_OSS_InsertSubmitted;
  report.OrderStatus = THOST_FTDC_OST_Unknown;
  report.VolumeTotalOriginal = 2;
  report.LimitPrice = 778.5;
  server.OnRtnOrder(&report);
  report.OrderSubmitStatus = THOST_FTDC_OSS_Accepted;
  report.OrderStatus = THOST_FTDC_OST_NoTradeQueueing;
  server.OnRtnOrder(&report);

  if (transport.responseCount() == 0) {
    return fail("expected at least one published response");
  }
  for (const auto& published : transport.responses()) {
    const std::string account(
        published.AccountID, ::strnlen(published.AccountID, sizeof(published.AccountID)));
    if (account != config.accountId) {
      return fail("response account '" + account + "' is not the ORS account '"
                  + config.accountId + "'");
    }
  }

  std::cout << "ResponseAccountTest: ok\n";
  return 0;
}
