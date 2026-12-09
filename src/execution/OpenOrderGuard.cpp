#include "execution/OpenOrderGuard.h"

namespace ors {

namespace {
bool isLive(const CThostFtdcOrderField& order,
            TThostFtdcSessionIDType ownSessionId) {
  if (order.OrderStatus == THOST_FTDC_OST_AllTraded ||
      order.OrderStatus == THOST_FTDC_OST_Canceled) {
    return false;
  }
  return ownSessionId == 0 || order.SessionID != ownSessionId;
}
}  // namespace

std::vector<CThostFtdcOrderField> liveOrders(
    const std::vector<CThostFtdcOrderField>& orders,
    TThostFtdcSessionIDType ownSessionId) {
  std::vector<CThostFtdcOrderField> live;
  for (const auto& order : orders) {
    if (isLive(order, ownSessionId)) {
      live.push_back(order);
    }
  }
  return live;
}

bool hasLiveOrders(const std::vector<CThostFtdcOrderField>& orders,
                   TThostFtdcSessionIDType ownSessionId) {
  for (const auto& order : orders) {
    if (isLive(order, ownSessionId)) {
      return true;
    }
  }
  return false;
}

}  // namespace ors
