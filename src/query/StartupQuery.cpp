#include "query/StartupQuery.h"

#include <cstring>
#include <string>

#include "execution/OpenOrderGuard.h"
#include "infra/LogFacade.h"

namespace ors {
namespace {

const char* positionDateName(char date) {
  if (date == THOST_FTDC_PSD_History) {
    return "history";
  }
  if (date == THOST_FTDC_PSD_Today) {
    return "today";
  }
  return "unknown";
}

}  // namespace

StartupQuery::StartupQuery(PositionTable& positions, OrsConfig config,
                           PositionRequest positionRequest,
                           OrderRequest orderRequest, ReadyCallback ready,
                           BlockedCallback blocked, SessionIdCallback sessionId,
                           bool allowLiveOrders)
    : positions_(positions), config_(std::move(config)),
      positionRequest_(std::move(positionRequest)),
      orderRequest_(std::move(orderRequest)), ready_(std::move(ready)),
      blocked_(std::move(blocked)), sessionId_(std::move(sessionId)),
      allowLiveOrders_(allowLiveOrders) {}

void StartupQuery::block(std::string_view reason) {
  if (blocked_) {
    blocked_(reason);
  }
}

void StartupQuery::requestPosition() {
  CThostFtdcQryInvestorPositionField request;
  std::memset(&request, 0, sizeof(request));
  std::strcpy(request.BrokerID, config_.brokerId.c_str());
  std::strcpy(request.InvestorID, config_.investorId.c_str());
  const int result = positionRequest_(request);
  if (result != 0) {
    log::error("ors.startup.position_query_failed",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"error_code", std::to_string(result)},
                {"message", "position query request failed"}});
    block("position query request failed");
  }
}

void StartupQuery::onPosition(CThostFtdcInvestorPositionField* position,
                              CThostFtdcRspInfoField* info, bool isLast) {
  if (info != nullptr && info->ErrorID != 0) {
    pendingPositions_.clear();
    log::error("ors.startup.position_query_failed",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"error_code", std::to_string(info->ErrorID)},
                {"error_message", info->ErrorMsg},
                {"message", "position query failed"}});
    block("position query failed");
    return;
  }
  if (position != nullptr) {
    const bool shortSide = position->PosiDirection == THOST_FTDC_PD_Short;
    const std::string hedgeFlag =
        position->HedgeFlag == '\0' ? std::string{}
                                    : std::string(1, position->HedgeFlag);
    log::info("ors.startup.position_row",
              {{"type", "position"},
               {"account_id", config_.accountId},
               {"instrument", position->InstrumentID},
               {"side", shortSide ? "short" : "long"},
               {"position_date", positionDateName(position->PositionDate)},
               {"position_date_code", std::string(1, position->PositionDate)},
               {"position", position->Position},
               {"today_position", position->TodayPosition},
               {"yd_position", position->YdPosition},
               {"hedge_flag", hedgeFlag},
               {"exchange", position->ExchangeID},
               {"trading_day", position->TradingDay},
               {"message", "CTP position row"}});

    PositionRow row;
    row.instrumentId = position->InstrumentID;
    row.side = shortSide ? PositionSide::Short : PositionSide::Long;
    row.position = position->Position;
    row.todayPosition = position->TodayPosition;
    pendingPositions_.push_back(std::move(row));
  }
  if (!isLast) {
    return;
  }

  const int rows = static_cast<int>(pendingPositions_.size());
  positions_.replaceFromQuery(std::move(pendingPositions_));
  pendingPositions_.clear();
  log::info("ors.startup.position_ready",
            {{"type", "system"},
             {"account_id", config_.accountId},
             {"rows", rows},
             {"message", "position snapshot ready"}});
  requestOrders();
}

void StartupQuery::requestOrders() {
  if (orderQueryIssued_) {
    return;
  }
  orderQueryIssued_ = true;
  CThostFtdcQryOrderField request;
  std::memset(&request, 0, sizeof(request));
  std::strcpy(request.BrokerID, config_.brokerId.c_str());
  std::strcpy(request.InvestorID, config_.investorId.c_str());
  const int result = orderRequest_(request);
  if (result != 0) {
    log::error("ors.startup.order_query_failed",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"error_code", std::to_string(result)},
                {"message", "order query request failed"}});
    block("order query request failed");
  }
}

void StartupQuery::onOrders(CThostFtdcOrderField* order,
                            CThostFtdcRspInfoField* info, bool isLast) {
  if (info != nullptr && info->ErrorID != 0) {
    pendingOrders_.clear();
    log::error("ors.startup.order_query_failed",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"error_code", std::to_string(info->ErrorID)},
                {"error_message", info->ErrorMsg},
                {"message", "order query failed"}});
    block("order query failed");
    return;
  }
  if (order != nullptr) {
    pendingOrders_.push_back(*order);
  }
  if (!isLast) {
    return;
  }

  const TThostFtdcSessionIDType ownSession = sessionId_ ? sessionId_() : 0;
  const std::vector<CThostFtdcOrderField> live =
      liveOrders(pendingOrders_, ownSession);
  if (!live.empty()) {
    std::string refs;
    for (const auto& row : live) {
      if (!refs.empty()) refs += ',';
      refs += row.OrderRef;
      if (refs.size() >= 512) break;
    }
    log::error("ors.startup.live_orders",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"message", "CTP has live orders at startup"},
                {"count", static_cast<int>(live.size())},
                {"order_refs", refs},
                {"action", "manual_intervention_required"},
                {"restart_blocked", true}});
    if (allowLiveOrders_) {
      log::error("ors.startup.live_orders_override",
                {{"type", "system"},
                 {"account_id", config_.accountId},
                 {"severity", "P1"},
                 {"count", static_cast<int>(live.size())},
                 {"message", "starting with live orders: operator override"}});
      if (ready_) {
        ready_();
      }
    } else {
      block("live orders at startup");
    }
  } else {
    log::info("ors.startup.orders_flat",
              {{"type", "system"},
               {"account_id", config_.accountId},
               {"message", "no live CTP orders at startup"}});
    if (ready_) {
      ready_();
    }
  }
  pendingOrders_.clear();
}

}  // namespace ors
