#include <iostream>
#include <vector>

#include "execution/OpenOrderGuard.h"

namespace {
constexpr int kOwnSession = 1794248954;

CThostFtdcOrderField row(int sessionId, char status) {
  CThostFtdcOrderField order{};
  order.SessionID = sessionId;
  order.OrderStatus = status;
  return order;
}
}  // namespace

int main() {
  // Finished rows never count, whoever sent them.
  if (::ors::hasLiveOrders({row(kOwnSession, THOST_FTDC_OST_AllTraded),
                            row(0, THOST_FTDC_OST_Canceled)},
                           0)) {
    std::cerr << "terminal rows treated as live\n";
    return 1;
  }

  // A resting row from an earlier session is exactly what startup must catch.
  if (!::ors::hasLiveOrders({row(kOwnSession - 1, THOST_FTDC_OST_NoTradeQueueing)}, 0)) {
    std::cerr << "leftover live row missed\n";
    return 1;
  }

  // An order this session just sent is not a leftover: the query result can
  // include it because the query was issued before the order existed.
  if (::ors::hasLiveOrders({row(kOwnSession, THOST_FTDC_OST_NoTradeQueueing)},
                           kOwnSession)) {
    std::cerr << "own-session order treated as a leftover\n";
    return 1;
  }
  if (::ors::hasLiveOrders({row(kOwnSession, THOST_FTDC_OST_PartTradedQueueing),
                            row(kOwnSession, THOST_FTDC_OST_NoTradeQueueing)},
                           kOwnSession)) {
    std::cerr << "own-session orders treated as leftovers\n";
    return 1;
  }
  // …but a real leftover next to our own order still blocks startup.
  if (!::ors::hasLiveOrders({row(kOwnSession, THOST_FTDC_OST_NoTradeQueueing),
                             row(kOwnSession - 1, THOST_FTDC_OST_NoTradeQueueing)},
                            kOwnSession)) {
    std::cerr << "leftover next to an own order missed\n";
    return 1;
  }
  return 0;
}
