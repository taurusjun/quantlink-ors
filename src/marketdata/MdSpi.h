#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

#include "ThostFtdcMdApi.h"

class ORSServer;
class MDHandler;
namespace ors::md { struct MarketUpdateNew; }

class CMdSpi : public CThostFtdcMdSpi
{
public:
    CMdSpi(CThostFtdcMdApi *pUserApi, ORSServer& server,
           MDHandler& mdHandler, ors::md::MarketUpdateNew& marketUpdate)
        : m_pUserApi(pUserApi),
          server_(server),
          mdHandler_(mdHandler),
          marketUpdate_(marketUpdate) {}
    ~CMdSpi();
    virtual void OnRspError(CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast);
    virtual void OnFrontDisconnected(int nReason);
    virtual void OnHeartBeatWarning(int nTimeLapse);
    virtual void OnFrontConnected();
    virtual void OnRspUserLogin(CThostFtdcRspUserLoginField *pRspUserLogin, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast);
    virtual void OnRspSubMarketData(CThostFtdcSpecificInstrumentField *pSpecificInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast);
    virtual void OnRspUnSubMarketData(CThostFtdcSpecificInstrumentField *pSpecificInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast);
    virtual void OnRtnDepthMarketData(CThostFtdcDepthMarketDataField *pDepthMarketData);
    // virtual void OnRspQryInstrument(CThostFtdcInstrumentField *pInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast);
    void ReqUserLogin(TThostFtdcBrokerIDType BROKER_ID, TThostFtdcInvestorIDType INVESTOR_ID, TThostFtdcPasswordType PASSWORD);
    void SubscribeMarketData();
    std::atomic<int> m_iLoginMD{0};
    bool waitForLogin(std::chrono::milliseconds timeout);
    void markLogin(int value);

private:
    // void ReqUserLogin();
    bool IsErrorRspInfo(CThostFtdcRspInfoField *pRspInfo);
    void startSubscriptionWatchdog();
    void finishSubscriptionBatchIfComplete(bool timeout);
    std::uint64_t tempTimeStamp{0};
    int requestId_{0};
    std::mutex loginMutex_;
    std::condition_variable loginCv_;
    std::mutex subMutex_;
    std::unordered_set<std::string> subExpected_;
    std::unordered_set<std::string> subAcked_;
    std::unordered_set<std::string> subFailed_;
    std::chrono::steady_clock::time_point subBatchStarted_{};
    bool subBatchComplete_{true};
    std::thread subAckWatchdog_;
    std::atomic_bool subAckWatchdogStop_{false};
    CThostFtdcMdApi *m_pUserApi;
    ORSServer& server_;
    MDHandler& mdHandler_;
    ors::md::MarketUpdateNew& marketUpdate_;
};
