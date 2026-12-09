#pragma once

#include <vector>

#include <ThostFtdcUserApiStruct.h>

namespace ors {

/// A live order is any order CTP has not finished or canceled.
///
/// <p>Rows belonging to {@code ownSessionId} are excluded: the startup order
/// query is issued before the session trades, so its result can contain orders
/// this process sent a moment ago. Counting those as leftovers would block a
/// healthy start. Pass 0 when the session id is not known.</p>
bool hasLiveOrders(const std::vector<CThostFtdcOrderField>& orders,
                   TThostFtdcSessionIDType ownSessionId = 0);

/// The live rows only: what the startup log reports and what blocks startup.
std::vector<CThostFtdcOrderField> liveOrders(
    const std::vector<CThostFtdcOrderField>& orders,
    TThostFtdcSessionIDType ownSessionId = 0);

}  // namespace ors
