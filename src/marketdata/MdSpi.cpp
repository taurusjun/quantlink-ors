#include <algorithm>
#include <iostream>
#include <vector>
#include "string.h"

#include "marketdata/MdSpi.h"
#include "marketdata/MDHandler.h"
#include "infra/LogFacade.h"
#include "infra/Metrics.h"
#include "session/ORSServer.h"
#include "infra/Time.h"

using namespace std;

#include "ThostFtdcTraderApi.h"
// extern CThostFtdcMdApi* g_pUserApi;

extern char ppInstrumentID[200][30];
extern int iInstrumentID;

struct tm tepoch = {0};

namespace {

std::string joinInstruments(std::vector<std::string> instruments) {
    std::sort(instruments.begin(), instruments.end());
    std::string result;
    for (const std::string &instrument : instruments) {
        if (!result.empty()) {
            result += ",";
        }
        result += instrument;
    }
    return result;
}

}  // namespace

CMdSpi::~CMdSpi() {
    subAckWatchdogStop_.store(true);
    if (subAckWatchdog_.joinable()) {
        subAckWatchdog_.join();
    }
}

bool CMdSpi::waitForLogin(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(loginMutex_);
    return loginCv_.wait_for(lock, timeout,
                             [this] { return m_iLoginMD.load() > 0; }) &&
           m_iLoginMD.load() > 0;
}

void CMdSpi::markLogin(int value) {
    {
        std::lock_guard<std::mutex> lock(loginMutex_);
        m_iLoginMD.store(value);
    }
    loginCv_.notify_all();
}

void CMdSpi::OnRspError(CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    IsErrorRspInfo(pRspInfo);
}

void CMdSpi::OnFrontDisconnected(int nReason)
{
    ::ors::log::warn("ors.md.disconnected",
                     {{"type", "market_data"},
                      {"error_code", std::to_string(nReason)},
                      {"message", "market data front disconnected"}});
}

void CMdSpi::OnHeartBeatWarning(int nTimeLapse)
{
    ::ors::log::warn("ors.md.heartbeat_warning",
                     {{"type", "market_data"},
                      {"duration_us", static_cast<double>(nTimeLapse) * 1000000.0},
                      {"message", "market data heartbeat warning"}});
}

void CMdSpi::OnFrontConnected()
{
    ::ors::log::info("ors.md.connected",
                     {{"type", "market_data"},
                      {"message", "market data front connected"}});
    ReqUserLogin((char *)server_.m_BROKER_ID.c_str(), (char *)server_.m_INVESTOR_ID.c_str(), (char *)server_.m_PASSWORD.c_str());
}

void CMdSpi::ReqUserLogin(TThostFtdcBrokerIDType BROKER_ID, TThostFtdcInvestorIDType INVESTOR_ID, TThostFtdcPasswordType PASSWORD)
{
    CThostFtdcReqUserLoginField req;
    memset(&req, 0, sizeof(req));
    strcpy(req.BrokerID, BROKER_ID);
    strcpy(req.UserID, BROKER_ID);
    strcpy(req.Password, PASSWORD);
    int iResult = m_pUserApi->ReqUserLogin(&req, ++requestId_);
    if (iResult)
    {
        ::ors::log::error("ors.md.login_failed",
                          {{"type", "market_data"},
                           {"error_code", std::to_string(iResult)},
                           {"message", "market data login request failed"}});
        return;
    }
    ::ors::log::info("ors.md.login",
                     {{"type", "market_data"},
                      {"result", iResult},
                      {"message", "market data login requested"}});
}

void CMdSpi::OnRspUserLogin(CThostFtdcRspUserLoginField *pRspUserLogin, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    (void)pRspUserLogin;
    const char *szLocalDate;
    long lDate;
    if (!bIsLast) {
        return;
    }
    if (IsErrorRspInfo(pRspInfo)) {
        markLogin(-1);
        ::ors::log::error("ors.md.login_failed",
                          {{"type", "market_data"},
                           {"request_id", std::to_string(nRequestID)},
                           {"message", "market data login failed"}});
        return;
    }
    markLogin(1);
    {
        ::ors::log::info("ors.md.login",
                         {{"type", "market_data"},
                          {"request_id", std::to_string(nRequestID)},
                          {"message", "market data login accepted"}});
        // szLocalDate = m_pUserApi->GetTradingDay();
        std::string cur_day = std::string{};

        lDate = atol(cur_day.c_str());

        tepoch = {0};
        tepoch.tm_year = (lDate / 10000) - 1900;
        tepoch.tm_mon = (lDate / 100) % 100 - 1;
        tepoch.tm_mday = (lDate) % 100;
    }

    if (server_.m_connected.load() && !server_.m_symbolMap.empty()) {
        SubscribeMarketData();
    }
}

void CMdSpi::SubscribeMarketData()
{
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        subExpected_.clear();
        subAcked_.clear();
        subFailed_.clear();
        for (const auto &entry : server_.m_symbolMap) {
            subExpected_.insert(entry.first);
        }
        subBatchStarted_ = std::chrono::steady_clock::now();
        subBatchComplete_ = subExpected_.empty();
    }
    startSubscriptionWatchdog();

    int count = 0;
    int failures = 0;

    // iResult = m_pUserApi->SubscribeMarketData((char**)&ppInstrumentID[0], iInstrumentID);
    for (SymbolMapIter iter = server_.m_symbolMap.begin(); iter != server_.m_symbolMap.end(); iter++)
    {
        const std::string instrument = iter->first;
        char *temp = (char *)iter->first.c_str();
        if (m_pUserApi->SubscribeMarketData(&temp, 1) != 0) {
            ++failures;
            std::lock_guard<std::mutex> lock(subMutex_);
            subFailed_.insert(instrument);
        }
        ++count;
    }
    ::ors::log::info("ors.md.subscribe",
              {{"type", "market_data"},
               {"count", count},
               {"failures", failures},
               {"message", failures == 0 ? "market data subscription requested"
                                          : "market data subscription failed"}});
    finishSubscriptionBatchIfComplete(false);
}

void CMdSpi::startSubscriptionWatchdog()
{
    std::lock_guard<std::mutex> lock(subMutex_);
    if (subAckWatchdog_.joinable()) {
        return;
    }
    subAckWatchdog_ = std::thread([this] {
        while (!subAckWatchdogStop_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (subAckWatchdogStop_.load()) {
                break;
            }
            std::unique_lock<std::mutex> lock(subMutex_);
            if (subBatchComplete_) {
                continue;
            }
            if (std::chrono::steady_clock::now() - subBatchStarted_ <
                std::chrono::seconds(10)) {
                continue;
            }
            lock.unlock();
            finishSubscriptionBatchIfComplete(true);
        }
    });
}

void CMdSpi::finishSubscriptionBatchIfComplete(bool timeout)
{
    std::vector<std::string> failed;
    std::vector<std::string> missing;
    std::size_t expected = 0;
    std::size_t acked = 0;
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        if (subBatchComplete_) {
            return;
        }
        if (!timeout &&
            subAcked_.size() + subFailed_.size() < subExpected_.size()) {
            return;
        }
        subBatchComplete_ = true;
        expected = subExpected_.size();
        acked = subAcked_.size();
        failed.assign(subFailed_.begin(), subFailed_.end());
        for (const std::string &instrument : subExpected_) {
            if (subAcked_.find(instrument) == subAcked_.end() &&
                subFailed_.find(instrument) == subFailed_.end()) {
                missing.push_back(instrument);
            }
        }
    }

    if (!failed.empty() || !missing.empty()) {
        ::ors::log::error("ors.md.subscribe_ack_failed",
                          {{"type", "market_data"},
                           {"severity", "P1"},
                           {"expected", static_cast<std::uint64_t>(expected)},
                           {"acked", static_cast<std::uint64_t>(acked)},
                           {"failed", joinInstruments(failed)},
                           {"missing", joinInstruments(missing)},
                           {"timeout", timeout},
                           {"message", "market data subscription ACK incomplete"}});
        return;
    }

    ::ors::log::info("ors.md.subscribe_ack_ready",
                     {{"type", "market_data"},
                      {"count", static_cast<std::uint64_t>(expected)},
                      {"message", "all market data subscriptions acknowledged"}});
}

void CMdSpi::OnRspSubMarketData(CThostFtdcSpecificInstrumentField *pSpecificInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    (void)nRequestID;
    (void)bIsLast;
    if (pSpecificInstrument == NULL)
    {
        ::ors::log::error("ors.md.subscribe_ack_failed",
                          {{"type", "market_data"},
                           {"severity", "P1"},
                           {"message", "subscription response missing instrument"}});
        return;
    }

    const std::string instrument = pSpecificInstrument->InstrumentID;
    const bool failed = pRspInfo != nullptr && pRspInfo->ErrorID != 0;
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        if (subExpected_.find(instrument) != subExpected_.end()) {
            if (failed) {
                subFailed_.insert(instrument);
            } else {
                subAcked_.insert(instrument);
            }
        }
    }

    ::ors::log::info("ors.md.subscribe_response",
              {{"type", "market_data"},
               {"instrument", instrument},
               {"status", failed ? "failed" : "ok"},
               {"message", "market data subscription response"}});

    if (failed) {
        ::ors::log::error("ors.md.subscribe_ack_failed",
                          {{"type", "market_data"},
                           {"severity", "P1"},
                           {"instrument", instrument},
                           {"error_code", std::to_string(pRspInfo->ErrorID)},
                           {"error_message", pRspInfo->ErrorMsg},
                           {"message", "market data subscription rejected"}});
    }
    finishSubscriptionBatchIfComplete(false);
}

void CMdSpi::OnRspUnSubMarketData(CThostFtdcSpecificInstrumentField *pSpecificInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    ::ors::log::info("ors.md.unsubscribe",
                     {{"type", "market_data"},
                      {"instrument", pSpecificInstrument == nullptr ? "" : pSpecificInstrument->InstrumentID},
                      {"message", "market data unsubscribed"}});
}

time_t parseTime(char szTimeInfo[], int iMillisecs)
{
    // day has been initialized at login
    sscanf(szTimeInfo, "%d:%d:%d", &tepoch.tm_hour, &tepoch.tm_min, &tepoch.tm_sec);
    time_t timeSinceEpoch = mktime(&tepoch);
    timeSinceEpoch = timeSinceEpoch * 1000 + iMillisecs;
    return timeSinceEpoch;
}

void CMdSpi::OnRtnDepthMarketData(CThostFtdcDepthMarketDataField *pDepthMarketData)
{
    // std::cout << __FUNCTION__ << endl;
    ::ors::log::info("ors.md.tick",
              {{"instrument", pDepthMarketData->InstrumentID},
               {"update_time", pDepthMarketData->UpdateTime},
               {"update_millisec", pDepthMarketData->UpdateMillisec},
               {"message", "market data tick"}});
    strcpy(marketUpdate_.m_symbol, pDepthMarketData->InstrumentID);
    marketUpdate_.m_lastTradedPrice = pDepthMarketData->LastPrice;
    marketUpdate_.m_totalTradedQuantity = pDepthMarketData->Volume;
    marketUpdate_.m_exchTS = parseTime(pDepthMarketData->UpdateTime, pDepthMarketData->UpdateMillisec);
    marketUpdate_.m_lastTradedTime = marketUpdate_.m_exchTS;
    marketUpdate_.m_lastTradedQuantity = 0;
    marketUpdate_.m_totalTradedValue = pDepthMarketData->Turnover;
    marketUpdate_.m_validBids = 0;
    marketUpdate_.m_validAsks = 0;
    if (pDepthMarketData->BidVolume1 != 0)
    {
        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].price = pDepthMarketData->BidPrice1;
        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].quantity = pDepthMarketData->BidVolume1;
        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].orderCount = 1;
        marketUpdate_.m_validBids++;
        if (pDepthMarketData->BidVolume2 != 0)
        {
            marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].price = pDepthMarketData->BidPrice2;
            marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].quantity = pDepthMarketData->BidVolume2;
            marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].orderCount = 1;
            marketUpdate_.m_validBids++;

            if (pDepthMarketData->BidVolume3 != 0)
            {
                marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].price = pDepthMarketData->BidPrice3;
                marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].quantity = pDepthMarketData->BidVolume3;
                marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].orderCount = 1;
                marketUpdate_.m_validBids++;

                if (pDepthMarketData->BidVolume4 != 0)
                {
                    marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].price = pDepthMarketData->BidPrice4;
                    marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].quantity = pDepthMarketData->BidVolume4;
                    marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].orderCount = 1;
                    marketUpdate_.m_validBids++;

                    if (pDepthMarketData->BidVolume5 != 0)
                    {
                        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].price = pDepthMarketData->BidPrice5;
                        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].quantity = pDepthMarketData->BidVolume5;
                        marketUpdate_.m_bidUpdates[marketUpdate_.m_validBids].orderCount = 1;
                        marketUpdate_.m_validBids++;
                    }
                }
            }
        }
    }

    if (pDepthMarketData->AskVolume1 != 0)
    {
        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].price = pDepthMarketData->AskPrice1;
        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].quantity = pDepthMarketData->AskVolume1;
        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].orderCount = 1;
        marketUpdate_.m_validAsks++;
        if (pDepthMarketData->AskVolume2 != 0)
        {
            marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].price = pDepthMarketData->AskPrice2;
            marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].quantity = pDepthMarketData->AskVolume2;
            marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].orderCount = 1;
            marketUpdate_.m_validAsks++;
            if (pDepthMarketData->AskVolume3 != 0)
            {
                marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].price = pDepthMarketData->AskPrice3;
                marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].quantity = pDepthMarketData->AskVolume3;
                marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].orderCount = 1;
                marketUpdate_.m_validAsks++;
                if (pDepthMarketData->AskVolume4 != 0)
                {
                    marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].price = pDepthMarketData->AskPrice4;
                    marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].quantity = pDepthMarketData->AskVolume4;
                    marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].orderCount = 1;
                    marketUpdate_.m_validAsks++;
                    if (pDepthMarketData->AskVolume5 != 0)
                    {
                        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].price = pDepthMarketData->AskPrice5;
                        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].quantity = pDepthMarketData->AskVolume5;
                        marketUpdate_.m_askUpdates[marketUpdate_.m_validAsks].orderCount = 1;
                        marketUpdate_.m_validAsks++;
                    }
                }
            }
        }
    }
    // marketUpdate_.printLine();
    mdHandler_.ProcessMDUpdate(reinterpret_cast<char*>(&marketUpdate_));
    server_.getRms().updateLTPFromMD(&marketUpdate_);
}

bool CMdSpi::IsErrorRspInfo(CThostFtdcRspInfoField *pRspInfo)
{
    bool bResult = ((pRspInfo) && (pRspInfo->ErrorID != 0));
    if (bResult)
    {
        ::ors::log::error("ors.md.error",
                          {{"type", "market_data"},
                           {"error_code", std::to_string(pRspInfo->ErrorID)},
                           {"error_message", pRspInfo->ErrorMsg},
                           {"message", "market data callback error"}});
    }
    return bResult;
}
