#include <errno.h>
#include <string.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <random>
#include <thread>
#include <utility>
#include <assert.h>
#include "session/ORSServer.h"
#include "infra/EventId.h"
#include "infra/LogFacade.h"
#include "infra/Metrics.h"
#include "infra/Time.h"
#include "sstream"
#include "rmsimpl.hpp"
#include "query/QueryMapping.h"
#include "execution/OpenOrderGuard.h"
#include "execution/OffsetPolicy.h"
#include "execution/OrderLog.h"

using namespace std;
using namespace ors::infra;
using namespace ors;
using namespace ors::md;

#define BUY 'B'
#define SELL 'S'

#define ERROR_CODE_CROSS_REJECT 1000101

#define OPEN_ORDER 3
#define CLOSE_TODAY 1
#define CLOSE_YESTERDAY 2

namespace {

void ensureEventId(::ors::infra::ResponseMsg& response) {
    ::ors::infra::ensureEventIdString(response.EventId);
}

std::string ctpOrderStatusName(char status) {
    switch (status) {
    case THOST_FTDC_OST_AllTraded:
        return "AllTraded";
    case THOST_FTDC_OST_PartTradedQueueing:
        return "PartTradedQueueing";
    case THOST_FTDC_OST_PartTradedNotQueueing:
        return "PartTradedNotQueueing";
    case THOST_FTDC_OST_NoTradeQueueing:
        return "NoTradeQueueing";
    case THOST_FTDC_OST_NoTradeNotQueueing:
        return "NoTradeNotQueueing";
    case THOST_FTDC_OST_Canceled:
        return "Canceled";
    case THOST_FTDC_OST_Unknown:
        return "Unknown";
    case THOST_FTDC_OST_NotTouched:
        return "NotTouched";
    case THOST_FTDC_OST_Touched:
        return "Touched";
    default:
        return "Unrecognized";
    }
}

std::string normalizedOrderStatus(char status) {
    switch (status) {
    case THOST_FTDC_OST_AllTraded:
        return "filled";
    case THOST_FTDC_OST_PartTradedQueueing:
    case THOST_FTDC_OST_PartTradedNotQueueing:
        return "partially_filled";
    case THOST_FTDC_OST_NoTradeQueueing:
    case THOST_FTDC_OST_NoTradeNotQueueing:
        return "accepted";
    case THOST_FTDC_OST_Canceled:
        return "canceled";
    case THOST_FTDC_OST_Unknown:
        return "waiting";
    default:
        return "unknown";
    }
}

// CTP fixed-size char arrays are space padded and not always terminated.
std::string trimCtpText(const char *text, std::size_t size = 81) {
    if (text == nullptr) {
        return "";
    }
    std::string value(text, strnlen(text, size));
    const auto first = value.find_first_not_of(" \t\r\n");
    const auto last = value.find_last_not_of(" \t\r\n");
    return first == std::string::npos ? "" : value.substr(first, last - first + 1);
}

void copyText(char *dest, std::size_t size, const char *src) {    if (size == 0) {
        return;
    }
    strncpy(dest, src, size - 1);
    dest[size - 1] = '\0';
}

}  // namespace

// int shmread ;
int mdupdate;
int rmscheck;

int newConfirmSHFE;
int newConfirmDCE;
int newConfirmZCE;
int newConfirmCFFEX;
int cancelConfirmSHFE;
int cancelConfirmDCE;
int cancelConfirmZCE;
int cancelConfirmCFFEX;

int orsLatency;
int crosscheck;
int orsdecode;
int apiLatency;
int respEnqueue;

uint64_t sendTime = 0;
uint64_t lastRecordTime = 0;

extern char ppInstrumentID[200][30];
extern int iInstrumentID;

/******************* ADMIN STUFF ****************************/

void ORSServer::registerStats()
{
    ::ors::metrics().init(
        config_.logPath + std::string{});
    // shmread = ::ors::metrics().registerStat( "ShmRead", 50, 200 ) ;
    orsLatency = ::ors::metrics().registerStat("MsgCreation", 2000, 5000);

    newConfirmSHFE = ::ors::metrics().registerStat("New SHFE", 2500000,
                                                       6000000);
    cancelConfirmSHFE = ::ors::metrics().registerStat("Cancel SHFE",
                                                          2500000, 6000000);
    newConfirmDCE = ::ors::metrics().registerStat("New DCE", 25000000,
                                                      30000000);
    cancelConfirmDCE = ::ors::metrics().registerStat("Cancel DCE", 25000000,
                                                         30000000);
    newConfirmZCE = ::ors::metrics().registerStat("New ZCE", 200000000,
                                                      400000000);
    cancelConfirmZCE = ::ors::metrics().registerStat("Cancel ZCE",
                                                         200000000, 400000000);
    newConfirmCFFEX = ::ors::metrics().registerStat("New CFFEX", 3000000,
                                                        6000000);
    cancelConfirmCFFEX = ::ors::metrics().registerStat("Cancel CFFEX",
                                                           3000000, 6000000);

    rmscheck = ::ors::metrics().registerStat("RMS", 2000, 5000);
    crosscheck = ::ors::metrics().registerStat("checkCross", 300, 500);
    orsdecode = ::ors::metrics().registerStat("MsgDecode", 2000, 10000);
    apiLatency = ::ors::metrics().registerStat("ApiLatency", 2000, 20000);
    respEnqueue = ::ors::metrics().registerStat("ResponseEnqueue", 1000,
                                                    20000);
}

ORSServer::ORSServer(::ors::OrsConfig config, ::ors::OrsTransport& transport,
                     MDHandler& mdHandler,
                     ::ors::md::MarketUpdateNew& marketUpdate)
    : config_(std::move(config)),
      instrumentUniverse_(config_.instruments),
      transport_(transport),
      mdHandler_(mdHandler),
      marketUpdate_(marketUpdate),
      orderService_(orders_, [this](::ors::infra::ResponseMsg* response) {
          PushUpdate(response);
      }),
      accountQueryService_(config_, transport_, [this](CThostFtdcQryTradingAccountField& query) {
          const int requestId = ++m_iRequestID;
          return m_pUserTradeApi != nullptr &&
                         m_pUserTradeApi->ReqQryTradingAccount(&query, requestId) == 0
                     ? requestId
                     : -1;
      }) {
    m_iRequestID = 0;
    m_connected = false;

    m_rmsConfigFile = config_.rmsConfigFile;
    m_rmsFirmwideConfigFile = config_.rmsFirmwideConfigFile;

    if (!clientRegistry_.configureHighWater(config_.clientIdHighWaterFile)) {
      startupBlocked_.store(true);
      log::error("ors.startup.client_id_highwater_failed",
                 {{"type", "system"},
                  {"account_id", config_.accountId},
                  {"severity", "P1"},
                  {"path", config_.clientIdHighWaterFile},
                  {"message", "client id highwater is invalid"}});
    }

    startupQuery_ = std::make_unique<::ors::StartupQuery>(
        positionTable_, config_,
        [this](CThostFtdcQryInvestorPositionField& request) {
          if (m_pUserTradeApi == nullptr) {
            return -1;
          }
          return m_pUserTradeApi->ReqQryInvestorPosition(&request,
                                                          ++m_iRequestID);
        },
        [this](CThostFtdcQryOrderField& request) {
          if (m_pUserTradeApi == nullptr) {
            return -1;
          }
          return m_pUserTradeApi->ReqQryOrder(&request, ++m_iRequestID);
        },
        [this] {
          m_connected.store(true);
          readyCv_.notify_all();
        },
        [this](std::string_view reason) {
          startupBlocked_.store(true);
          m_connected.store(false);
          readyCv_.notify_all();
          log::error("ors.startup.blocked",
                     {{"type", "system"},
                      {"account_id", config_.accountId},
                      {"severity", "P1"},
                      {"reason", std::string(reason)},
                      {"message", "ORS startup blocked; manual intervention required"}});
        });

    registerStats();

    lastRecordTime = ::ors::nowNanos();
}

ORSServer::~ORSServer()
{
    instrumentQueryWatchdogStop_.store(true);
    if (instrumentQueryWatchdog_.joinable()) {
        instrumentQueryWatchdog_.join();
    }
    if (m_connected)
    {
        Stop();
    }

    // Stop CTP callbacks before members they use (RMS, MDHandler) are destroyed.
    if (m_pUserMDApi != nullptr) {
        m_pUserMDApi->RegisterSpi(nullptr);
        m_pUserMDApi.reset();
    }
    m_pUserMDSpi.reset();
    if (m_pUserTradeApi != nullptr) {
        m_pUserTradeApi->RegisterSpi(nullptr);
        m_pUserTradeApi.reset();
    }
}

void ORSServer::Start()
{
    {
        std::unique_lock<std::mutex> lock(readyMutex_);
        readyCv_.wait(lock, [this] {
            return m_connected.load() || stopRequested_.load() ||
                   startupBlocked_.load();
        });
    }
    if (stopRequested_.load() || startupBlocked_.load() ||
        !m_connected.load()) {
        return;
    }

    startupComplete_.store(true);
    accountQueryTimer_ = std::thread([this] {
        while (!stopRequested_.load() && m_connected.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            accountQueryService_.expire();
        }
    });

    installSignals();
    HandleSignals();
}

void ORSServer::Stop()
{
    if (stopRequested_.exchange(true)) {
        return;
    }
    const bool wasConnected = m_connected.exchange(false);
    readyCv_.notify_all();
    if (accountQueryTimer_.joinable()) {
        accountQueryTimer_.join();
    }
    if (wasConnected) {
        log::info("ors.session.logout", {{"type", "session"},
                  {"account_id", config_.accountId},
                  {"message", "logging off"}});
        DoLoggOff();
    }
    log::info("ors.session.stop", {{"type", "session"},
              {"account_id", config_.accountId},
              {"message", "ORS exiting"}});
}

void ORSServer::RegisterClient(const ::ors::ClientRegisterRequest& request)
{
    ::ors::ClientRegisterResult result;
    result.requestId = request.requestId;
    result.timestamp = ::ors::nowNanos();

    if (request.accountId != config_.accountId) {
        result.errorCode = 1;
        result.errorMsg = "account mismatch";
        log::warn("ors.client.register_rejected",
                  {{"type", "session"},
                   {"client_id", static_cast<int>(result.clientId)},
                   {"instance_id", request.instanceId},
                   {"account_id", request.accountId},
                   {"environment", request.environment},
                   {"error_code", static_cast<int>(result.errorCode)},
                   {"error_message", result.errorMsg},
                   {"message", "TB client registration rejected"}});
        transport_.sendClientRegisterResponse(result);
        return;
    }

    const ::ors::ClientRegistration registration =
        clientRegistry_.registerClient(request.instanceId);
    result.clientId = registration.clientId;
    result.errorCode = registration.errorCode;
    result.errorMsg = registration.errorMessage;
    if (registration.ok) {
        log::info("ors.client.register",
                  {{"type", "session"},
                   {"client_id", static_cast<int>(result.clientId)},
                   {"instance_id", request.instanceId},
                   {"account_id", request.accountId},
                   {"environment", request.environment},
                   {"message", "TB client registered"}});
    } else {
        log::warn("ors.client.register_rejected",
                  {{"type", "session"},
                   {"client_id", static_cast<int>(result.clientId)},
                   {"instance_id", request.instanceId},
                   {"account_id", request.accountId},
                   {"environment", request.environment},
                   {"error_code", static_cast<int>(result.errorCode)},
                   {"error_message", result.errorMsg},
                   {"message", "TB client registration rejected"}});
    }
    transport_.sendClientRegisterResponse(result);
}

void ORSServer::QueryAccount(const ::ors::AccountQueryRequest& request)
{
    if (!m_connected) {
        ::ors::AccountSnapshot snapshot;
        snapshot.requestId = request.requestId;
        snapshot.accountId = config_.accountId;
        snapshot.errorCode = 1;
        snapshot.errorMsg = "ORS not ready";
        snapshot.timestamp = ::ors::nowNanos();
        transport_.sendAccount(snapshot);
        return;
    }
    accountQueryService_.query(request);
}

void ORSServer::OnRspQryTradingAccount(
    CThostFtdcTradingAccountField *pAccount,
    CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    accountQueryService_.onResponse(pAccount, pRspInfo, nRequestID, bIsLast);
}

namespace {
// RMS 只把错误码交给我们（signal 参数里没有文本），这里补一张码表，
// 避免排障时还要去别处反查 100107 是什么。
const char *rmsErrorText(std::uint32_t code)
{
  switch (code)
  {
  case 100100: return "invalid account used for trading";
  case 100101: return "invalid symbol used for trading";
  case 100102: return "order qty limit breached";
  case 100103: return "order value limit breached";
  case 100104: return "unexpected order id (cache invalidation or strategy error)";
  case 100105: return "open order limit breached on the ticker";
  case 100106: return "exposure value breached on the ticker";
  case 100107: return "total orders per second limit breached";
  case 100108: return "modify order id not found in ORS cache";
  case 100109: return "cancel order id not found in ORS cache";
  case 100110: return "total orders per day limit breached";
  case 100111: return "total orders per day limit warning";
  default: return "unknown RMS error";
  }
}
}  // namespace

void ORSServer::RmsError(ResponseType resptype, uint32_t orderid,
                         uint32_t errorNo)
{
    ResponseMsg *resp = new ResponseMsg();
    resp->Response_Type = resptype;
    resp->OrderID = orderid;
    resp->ErrorCode = errorNo;
    ensureEventId(*resp);
    resp->TimeStamp = ::ors::nowNanos();
    publishResponse(*resp, "rms-reject");
    log::error("ors.rms.error",
               {{"type", "rms"},
                {"order_id", std::to_string(orderid)},
                {"error_code", std::to_string(errorNo)},
                {"error_message", rmsErrorText(errorNo)},
                {"message", "RMS rejected the request"}});
    delete resp;
}

void ORSServer::RmsWarning(ResponseType resptype, uint32_t orderid,
                           uint32_t errorNo)
{
    ResponseMsg *resp = new ResponseMsg();
    resp->Response_Type = resptype;
    resp->OrderID = orderid;
    resp->ErrorCode = errorNo;
    ensureEventId(*resp);
    resp->TimeStamp = ::ors::nowNanos();
    publishResponse(*resp, "rms-warning");
    log::warn("ors.rms.warning",
              {{"type", "rms"},
               {"order_id", std::to_string(orderid)},
               {"error_code", std::to_string(errorNo)},
               {"message", "RMS warning"}});
    delete resp;
}

void ORSServer::DoLoggOff()
{
    if (m_pUserTradeApi == nullptr) {
        return;
    }
    int iResult;
    CThostFtdcUserLogoutField pUserLogout;
    strcpy(pUserLogout.BrokerID, m_BROKER_ID.c_str());
    strcpy(pUserLogout.UserID, m_INVESTOR_ID.c_str());
    m_logoffResp = false;
    iResult = m_pUserTradeApi->ReqUserLogout(&pUserLogout, ++m_iRequestID);
    if (!iResult)
    {
        log::info("ors.session.logout", {{"type", "session"},
                  {"account_id", config_.accountId},
                  {"message", "logout sent"}});
    }
    else
    {
        log::error("ors.session.logout", {{"type", "session"},
                   {"account_id", config_.accountId},
                   {"error_code", std::to_string(iResult)},
                   {"message", "logout send failed"}});
    }
}

void ORSServer::Login()
{
    std::string FRONT_ADDR_ORS = config_.tradeFront;
    std::string FRONT_ADDR_MD = config_.mdFront;
    std::string MULTICAST_ADDR;

    m_BROKER_ID = config_.brokerId;
    m_INVESTOR_ID = config_.investorId;
    m_INVESTOR_ID_SHFE = config_.investorId;
    m_INVESTOR_ID_CFFEX = config_.investorId;
    m_INVESTOR_ID_DCE = config_.investorId;
    m_INVESTOR_ID_ZCE = config_.investorId;
    m_PASSWORD = config_.password;
    m_NEWPASSWORD.clear();
    m_AUTHCODE = config_.authCode;
    m_APPID = config_.appId;

    if (m_pUserTradeApi == nullptr) {
        m_pUserTradeApi.reset(CThostFtdcTraderApi::CreateFtdcTraderApi(
            config_.traderFlowDir.c_str()));
    }
    if (m_pUserMDApi == nullptr) {
        m_pUserMDApi.reset(CThostFtdcMdApi::CreateFtdcMdApi(
            config_.mdFlowDir.c_str()));
    }

    log::info("ors.session.login", {{"type", "session"},
              {"venue_id", config_.venueId},
              {"account_id", config_.accountId},
              {"ors_id", config_.orsId},
              {"front_address", FRONT_ADDR_MD},
              {"message", "logging in to market data front"}});
    // create MD classes
    m_pUserMDSpi = std::make_unique<CMdSpi>(
        m_pUserMDApi.get(), *this, mdHandler_, marketUpdate_);
    m_pUserMDApi->RegisterSpi(m_pUserMDSpi.get());
    m_pUserMDApi->RegisterFront((char *)FRONT_ADDR_MD.c_str());
    // m_pUserMDSpi->ReqUserLogin((char*)m_BROKER_ID.c_str(), (char*)m_INVESTOR_ID.c_str(), (char*)m_PASSWORD.c_str());
    m_pUserMDApi->Init();

    log::info("ors.session.login", {{"type", "session"},
              {"venue_id", config_.venueId},
              {"account_id", config_.accountId},
              {"ors_id", config_.orsId},
              {"front_address", FRONT_ADDR_ORS},
              {"message", "logging in to trading front"}});
    // create trade classes
    m_pUserTradeApi->RegisterSpi((CThostFtdcTraderSpi *)this);
    // we will log trades and re-consile orders
    // m_pUserTradeApi->SubscribePrivateTopic(THOST_TERT_RESTART);
    m_pUserTradeApi->SubscribePrivateTopic(THOST_TERT_QUICK);
    // m_pUserTradeApi->SubscribePublicTopic(THOST_TERT_QUICK);
    m_pUserTradeApi->RegisterFront((char *)FRONT_ADDR_ORS.c_str());
    m_pUserTradeApi->Init();

}

void ORSServer::OnRspUserLogout(CThostFtdcUserLogoutField *pUserLogout, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    if (bIsLast && !IsErrorRspInfo(pRspInfo)) {
        log::info("ors.session.logout", {{"type", "session"},
                  {"account_id", config_.accountId},
                  {"message", "user logged out"}});
    } else {
        log::error("ors.session.logout", {{"type", "session"},
                  {"account_id", config_.accountId},
                  {"error_code", pRspInfo == nullptr ? "" : std::to_string(pRspInfo->ErrorID)},
                  {"error_message", pRspInfo == nullptr ? "" : pRspInfo->ErrorMsg},
                  {"message", "user logout failed"}});
    }
    m_logoffResp = true;
}

/******************************* SENDING ORDERS ***************************/
void ORSServer::resolveExchangeType(RequestMsg &request)
{
    if (::ors::knownExchangeCode(request.Exchange_Type)) {
        return;
    }
    const unsigned char requested = request.Exchange_Type;
    const std::string symbol =
        trimCtpText(request.Contract_Description.Symbol, md::MAX_SYMBOL_SIZE - 1);
    unsigned char resolved = 0;
    const auto iter = m_symbolMap.find(symbol);
    if (iter != m_symbolMap.end()) {
        resolved = ::ors::exchangeCodeFromCtpName(iter->second.ExchangeID);
    }
    if (resolved == 0) {
        // Never guess: an unknown exchange would silently pick the non-SHFE
        // offset flags and an empty cancel ExchangeID.
        log::warn("ors.order.exchange_unknown",
                  {{"type", "order"},
                   {"order_id", std::to_string(request.OrderID)},
                   {"instrument", symbol},
                   {"requested_exchange_type", std::to_string(static_cast<int>(requested))},
                   {"message", "exchange type unresolved"}});
        return;
    }
    request.Exchange_Type = resolved;
    log::info("ors.order.exchange_resolved",
              {{"type", "order"},
               {"order_id", std::to_string(request.OrderID)},
               {"instrument", symbol},
               {"requested_exchange_type", std::to_string(static_cast<int>(requested))},
               {"exchange_type", std::to_string(static_cast<int>(resolved))},
               {"exchange_id", ::ors::exchangeCodeName(resolved)},
               {"exchange_source", "contract"},
               {"message", "exchange type resolved from contract table"}});
}

void ORSServer::checkTimestampUnit(const RequestMsg &request)
{
    // RMS sizes the order-frequency window in nanoseconds (rmschecks.cpp scales
    // the configured seconds by NANO_SECONDS). A client that sends milliseconds
    // or a monotonic clock makes every request look like it arrived inside the
    // window, so everything past the limit is rejected with 100107 while the
    // real rate is low. Warn once instead of silently trading on a wrong clock.
    constexpr std::uint64_t kPlausibleEpochNanos = 100'000'000'000'000'000ULL;
    if (request.TimeStamp == 0 || request.TimeStamp >= kPlausibleEpochNanos) {
        return;
    }
    if (timestampUnitWarned_.exchange(true)) {
        return;
    }
    log::warn("ors.order.timestamp_unit",
              {{"type", "order"},
               {"order_id", std::to_string(request.OrderID)},
               {"timestamp", std::to_string(request.TimeStamp)},
               {"message", "request timestamp is not epoch nanoseconds; RMS order frequency will misfire"}});
}

void ORSServer::ProcessRequest(RequestMsg *req)
{
    RequestMsgSerializer rs(*req);
    (void)rs;
    if (startupBlocked_.load()) {
        RejectOrder(req, "startup blocked: manual intervention required");
        return;
    }
    if (!clientRegistry_.ownsOrder(req->OrderID)) {
        RejectOrder(req, "unknown client id");
        return;
    }
    if (!rmsReady_) {
        RejectOrder(req, "RMS not ready");
        return;
    }
    resolveExchangeType(*req);
    checkTimestampUnit(*req);
    switch (req->Request_Type)
    {
    case NEWORDER:
        SendNewOrder(req);
        break;
    case MODIFYORDER:
        SendModifyOrder(req);
        break;
    case CANCELORDER:
        SendCancelOrder(req);
        break;
    }
}

void ORSServer::SetCombOffsetFlag(CThostFtdcInputOrderField &req, RequestMsg *request, char &flag, int &orderType)
{
    const ::ors::OffsetReservation reservation = positionTable_.reserveForOrder(
        req.InstrumentID, request->Transaction_Type, request->Quantity,
        request->Exchange_Type == CHINA_SHFE);

    if (!reservation.valid) {
        flag = THOST_FTDC_OF_Open;
        orderType = OPEN_ORDER;
        return;
    }

    const ::ors::OffsetDecision decision =
        ::ors::chooseOffset(reservation, request->Exchange_Type);
    flag = decision.flag;
    orderType = decision.orderType;
}

void ORSServer::SendNewOrder(RequestMsg *request)
{
    orderService_.sendNewOrder(*this, *request);
}

void ORSServer::SendModifyOrder(RequestMsg *request)
{
    RejectOrder(request, "Modify orders not allowed");
    return;
}

void ORSServer::SendCancelOrder(RequestMsg *request)
{
    orderService_.sendCancelOrder(*this, *request);
}


/**
 * A response nobody subscribed to is dropped by Aeron without an error, and the
 * client then trades blind: no fill, no reject, no cancel confirmation reaches the
 * strategy ledger. Report it instead of losing it silently.
 */
bool ORSServer::publishResponse(ResponseMsg &response, const char *source)
{
    // One account per ORS: every response belongs to it. Several call sites build a
    // ResponseMsg on the stack without clearing it (new-order confirms, exchange
    // rejects, cancel rejects, RMS errors), so AccountID can hold leftover bytes or
    // nothing at all. The client filters responses by account — the authority's
    // connector does the same in TICKERS_ON_ONE_ACCOUNT_FILTER
    // (hftbase/Connector/src/connector.cpp:844) — so stamp it here, at the single
    // sending point, instead of trusting each caller.
    std::memset(response.AccountID, 0, sizeof(response.AccountID));
    std::strncpy(response.AccountID, config_.accountId.c_str(),
                 sizeof(response.AccountID) - 1);
    const bool published = transport_.sendResponse(response);
    if (!published) {
        log::error("ors.response.dropped",
                   {{"type", "system"},
                    {"account_id", config_.accountId},
                    {"severity", "P1"},
                    {"source", std::string(source)},
                    {"response_type", static_cast<int>(response.Response_Type)},
                    {"order_id", std::to_string(response.OrderID)},
                    {"message", "response stream has no subscriber; response dropped"}});
    }
    return published;
}

void ORSServer::PushUpdate(ResponseMsg *resp)
{
    ensureEventId(*resp);
    resp->TimeStamp = ::ors::nowNanos();
    // m_responseInterface->lock();
    publishResponse(*resp, "update");
    ::ors::metrics().record(respEnqueue,
                             ::ors::nowNanos() - resp->TimeStamp);
    // m_responseInterface->unlock();

    ::ors::OrderInfo ordinfo;
    // if(orders_.local().find(resp->OrderID) != orders_.local().end())
    orders_.localMutex().lock();
    ordinfo = orders_.local()[resp->OrderID];
    orders_.localMutex().unlock();
    if (ordinfo.sendTime && resp->Response_Type != TRADE_CONFIRM)
    {
        switch (resp->Response_Type)
        {
            tempTimeStamp = ::ors::nowNanos();
        case NEW_ORDER_CONFIRM:
        case ORDER_ERROR:
            switch (ordinfo.exchange)
            {
            case CHINA_SHFE:
                ::ors::metrics().record(newConfirmSHFE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_CFFEX:
                ::ors::metrics().record(newConfirmCFFEX,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_ZCE:
                ::ors::metrics().record(newConfirmZCE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_DCE:
                ::ors::metrics().record(newConfirmDCE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            }
            break;
        case CANCEL_ORDER_CONFIRM:
        case CANCEL_ORDER_REJECT:
            switch (ordinfo.exchange)
            {
            case CHINA_SHFE:
                ::ors::metrics().record(cancelConfirmSHFE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_CFFEX:
                ::ors::metrics().record(cancelConfirmCFFEX,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_ZCE:
                ::ors::metrics().record(cancelConfirmZCE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            case CHINA_DCE:
                ::ors::metrics().record(cancelConfirmDCE,
                                         resp->TimeStamp - ordinfo.sendTime);
                break;
            }
            break;
        }
    }

    // update RMS here
    if (rmsReady_) {
        rms_.impl().handleORSResponse(resp);
    }

    // to update Position map
    //
    updatePosition(ordinfo, resp);
}

void ORSServer::updatePosition(::ors::OrderInfo &ordinfo, ResponseMsg *resp)
{
    ::ors::PositionAction action = ::ors::PositionAction::Open;
    if (ordinfo.qtyType == CLOSE_TODAY) {
        action = ::ors::PositionAction::CloseToday;
    } else if (ordinfo.qtyType == CLOSE_YESTERDAY) {
        action = ::ors::PositionAction::CloseYesterday;
    }

    switch (resp->Response_Type) {
    case ORDER_ERROR:
        positionTable_.restoreOnFailure(ordinfo.ScripCode,
                                        ordinfo.Transaction_Type, action,
                                        static_cast<int>(ordinfo.Qty));
        break;
    case CANCEL_ORDER_CONFIRM:
        positionTable_.restoreOnFailure(ordinfo.ScripCode,
                                        ordinfo.Transaction_Type, action,
                                        resp->Quantity);
        break;
    case TRADE_CONFIRM:
        positionTable_.applyTrade(ordinfo.ScripCode, ordinfo.Transaction_Type,
                                  action, resp->Quantity);
        break;
    default:
        break;
    }
}

void ORSServer::RejectOrder(::ors::infra::RequestMsg *req, const char *reason)
{
    orderService_.reject(*req, reason);
}

void ORSServer::OnRtnInstrumentStatus(CThostFtdcInstrumentStatusField *pInstrumentStatus)
{
    (void)pInstrumentStatus;
}

void ORSServer::ReqQryInstrument()
{
    if (instrumentUniverse_.all()) {
        queryInstrument("");
        return;
    }
    queryNextWhitelistInstrument();
}

void ORSServer::queryInstrument(const std::string &instrumentId)
{
    if (startupBlocked_.load()) {
        return;
    }
    paceInstrumentQuery();
    log::info("ors.instrument.query",
              {{"instrument", instrumentId},
               {"message", "instrument query requested"}});
    CThostFtdcQryInstrumentField req;
    memset(&req, 0, sizeof(req));
    if (!instrumentId.empty()) {
        strncpy(req.InstrumentID, instrumentId.c_str(),
                sizeof(req.InstrumentID) - 1);
    }
    const int requestId = ++m_iRequestID;
    instrumentQueryRequestId_.store(requestId);
    lastInstrumentQueryNanos_.store(
        static_cast<std::int64_t>(::ors::nowNanos()));
    instrumentQueryInFlight_.store(true);
    const int iResult = m_pUserTradeApi->ReqQryInstrument(&req, requestId);
    tempTimeStamp = ::ors::nowNanos();
    if (!iResult) {
        startInstrumentQueryWatchdog();
        log::info("ors.instrument.query",
                  {{"instrument", instrumentId},
                   {"result", iResult},
                   {"message", "instrument query accepted"}});
        return;
    }
    instrumentQueryRequestId_.store(0);
    instrumentQueryInFlight_.store(false);
    log::error("ors.instrument.query",
               {{"instrument", instrumentId},
                {"result", iResult},
                {"message", "instrument query rejected"}});
    blockStartup("instrument query rejected", std::to_string(iResult));
}

void ORSServer::queryNextWhitelistInstrument()
{
    if (startupBlocked_.load()) {
        return;
    }
    const std::vector<std::string> &whitelist = instrumentUniverse_.whitelist();
    if (nextWhitelistIndex_ >= whitelist.size()) {
        finalizeInstrumentQuery();
        return;
    }
    const std::string instrument = whitelist[nextWhitelistIndex_++];
    queryInstrument(instrument);
}

void ORSServer::finalizeInstrumentQuery()
{
    if (startupBlocked_.load() || instrumentQueryFinalized_) {
        return;
    }
    instrumentQueryFinalized_ = true;

    if (instrumentUniverse_.all()) {
        if (m_symbolMap.empty()) {
            blockStartup("instrument query returned no real futures", "");
            return;
        }
    } else if (!instrumentUniverse_.complete()) {
        std::string missing;
        for (const std::string &instrument : instrumentUniverse_.missing()) {
            if (!missing.empty()) {
                missing += ",";
            }
            missing += instrument;
        }
        blockStartup("instrument whitelist missing", missing);
        return;
    }

    log::info("ors.instrument.universe",
              {{"mode", instrumentUniverse_.all() ? "all" : "whitelist"},
               {"count", m_symbolMap.size()},
               {"message", "instrument universe ready"}});
    m_pUserMDSpi->SubscribeMarketData();
    rms_.impl().setExchangeInstrDefinitionMap(m_symbolMap, true, true, false);
    if (!instrumentUniverse_.all()) {
        paceInstrumentQuery();
    }
    if (startupBlocked_.load()) {
        return;
    }
    ReqQryPosition();
}

void ORSServer::paceInstrumentQuery()
{
    constexpr std::int64_t kMinGapNanos = 1'100'000'000LL;
    const std::int64_t last = lastInstrumentQueryNanos_.load();
    if (last == 0) {
        return;
    }
    const std::int64_t now = static_cast<std::int64_t>(::ors::nowNanos());
    if (now > last && now - last < kMinGapNanos) {
        std::this_thread::sleep_for(
            std::chrono::nanoseconds(kMinGapNanos - (now - last)));
    }
}

void ORSServer::startInstrumentQueryWatchdog()
{
    if (instrumentQueryWatchdog_.joinable()) {
        return;
    }
    instrumentQueryWatchdog_ = std::thread([this] {
        const std::int64_t kTimeoutNanos =
            static_cast<std::int64_t>(config_.instrumentQueryTimeoutMs) * 1'000'000LL;
        while (!instrumentQueryWatchdogStop_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (instrumentQueryWatchdogStop_.load()) {
                break;
            }
            if (!instrumentQueryInFlight_.load()) {
                continue;
            }
            const std::int64_t last = lastInstrumentQueryNanos_.load();
            const std::int64_t now =
                static_cast<std::int64_t>(::ors::nowNanos());
            if (last != 0 && now > last && now - last > kTimeoutNanos) {
                instrumentQueryInFlight_.store(false);
                blockStartup(
                    "instrument query timeout",
                    "no response within " +
                        std::to_string(config_.instrumentQueryTimeoutMs) + "ms");
            }
        }
    });
}

void ORSServer::blockStartup(const std::string &reason, const std::string &detail)
{
    startupBlocked_.store(true);
    m_connected.store(false);
    readyCv_.notify_all();
    log::error("ors.startup.blocked",
               {{"type", "system"},
                {"account_id", config_.accountId},
                {"severity", "P1"},
                {"reason", reason},
                {"detail", detail},
                {"message", "ORS startup blocked; manual intervention required"}});
}

void ORSServer::ReqQryPosition()
{
    startupQuery_->requestPosition();
}

void ORSServer::OnRspQryInstrument(CThostFtdcInstrumentField *pInstrument, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    if (IsErrorRspInfo(pRspInfo)) {
        instrumentQueryInFlight_.store(false);
        blockStartup("instrument query error", "");
        return;
    }
    const int expectedRequestId = instrumentQueryRequestId_.load();
    if (expectedRequestId != 0 && nRequestID != 0 &&
        nRequestID != expectedRequestId) {
        log::warn("ors.instrument.query_response",
                  {{"request_id", nRequestID},
                   {"expected_request_id", expectedRequestId},
                   {"message", "ignoring stale instrument response"}});
        return;
    }

    if (pInstrument != nullptr && pInstrument->ProductClass == '1') {
        const std::string instrumentId(pInstrument->InstrumentID);
        if (!instrumentId.empty() && instrumentUniverse_.accepts(instrumentId)) {
            if (instrumentId.size() >= sizeof(MasterData::ScripCode)) {
                log::error("ors.instrument.invalid",
                           {{"instrument", instrumentId},
                            {"message", "instrument id too long"}});
            } else if (m_symbolMap.find(instrumentId) == m_symbolMap.end()) {
                MasterData data{};
                copyText(data.ScripCode, sizeof(data.ScripCode),
                         pInstrument->InstrumentID);
                data.RoundLot = pInstrument->VolumeMultiple;
                data.DecimalLocator = 1;
                data.Factor = 1;
                data.DPRHigh = 0;
                data.DPRLow = 0;
                data.Price = 0;
                copyText(data.ExpiryDate, sizeof(data.ExpiryDate),
                         pInstrument->ExpireDate);
                copyText(data.InstrumentCode, sizeof(data.InstrumentCode),
                         pInstrument->InstrumentName);
                copyText(data.OptionType, sizeof(data.OptionType), "XX");
                data.StrikePrice = -1;
                copyText(data.ExchangeID, sizeof(data.ExchangeID),
                         pInstrument->ExchangeID);
                data.MaxMarketOrderVolume = pInstrument->MaxMarketOrderVolume;
                data.MinMarketOrderVolume = pInstrument->MinMarketOrderVolume;
                data.MaxLimitOrderVolume = pInstrument->MaxLimitOrderVolume;
                data.MinLimitOrderVolume = pInstrument->MinLimitOrderVolume;
                data.PriceTick = pInstrument->PriceTick;
                data.IsTrading = pInstrument->IsTrading;
                data.NetPositon = 0;
                log::info("ors.instrument.definition",
                          {{"instrument", data.ScripCode},
                           {"round_lot_for_value_calc", static_cast<std::uint64_t>(data.RoundLot)},
                           {"price_factor", data.Factor},
                           {"exchange_id", data.ExchangeID},
                           {"message", "instrument definition loaded"}});
                m_symbolMap[instrumentId] = data;
            }
            instrumentUniverse_.markFound(instrumentId);
        }
    }

    if (!bIsLast) {
        return;
    }
    instrumentQueryInFlight_.store(false);
    if (startupBlocked_.load()) {
        return;
    }

    if (!instrumentUniverse_.all() &&
        nextWhitelistIndex_ < instrumentUniverse_.whitelist().size()) {
        queryNextWhitelistInstrument();
        return;
    }
    finalizeInstrumentQuery();
}


void ORSServer::OnRspQryInvestorPosition(
    CThostFtdcInvestorPositionField *pPosition,
    CThostFtdcRspInfoField *pRspInfo, int, bool bIsLast)
{
    startupQuery_->onPosition(pPosition, pRspInfo, bIsLast);
}

void ORSServer::ReqQryOrder()
{
    // StartupQuery issues the order query after position READY.
}

void ORSServer::OnRspQryOrder(CThostFtdcOrderField *pOrder,
                              CThostFtdcRspInfoField *pRspInfo,
                              int, bool bIsLast)
{
    startupQuery_->onOrders(pOrder, pRspInfo, bIsLast);
}

void ORSServer::ReqSettlementInfoConfirm()
{
    CThostFtdcSettlementInfoConfirmField req;
    memset(&req, 0, sizeof(req));
    strcpy(req.BrokerID, m_BROKER_ID.c_str());
    strcpy(req.InvestorID, m_INVESTOR_ID.c_str());
    const int iResult =
        m_pUserTradeApi->ReqSettlementInfoConfirm(&req, ++m_iRequestID);
    if (iResult != 0) {
        log::error("ors.session.settlement_failed",
                   {{"type", "session"},
                    {"account_id", config_.accountId},
                    {"error_code", std::to_string(iResult)},
                    {"message", "settlement confirm request failed"}});
        blockStartup("settlement confirm request failed",
                     std::to_string(iResult));
    }
}

void ORSServer::Authenticate()
{
    CThostFtdcReqAuthenticateField authReq = {0};
    strncpy(authReq.BrokerID, m_BROKER_ID.c_str(), sizeof(TThostFtdcBrokerIDType));
    strncpy(authReq.UserID, m_INVESTOR_ID.c_str(), sizeof(TThostFtdcInvestorIDType));
    // strncpy(authReq.UserProductInfo, _userProductInfo.c_str(), sizeof(TThostFtdcProductInfoType));
    strncpy(authReq.AuthCode, m_AUTHCODE.c_str(), sizeof(TThostFtdcAuthCodeType));
    strncpy(authReq.AppID, m_APPID.c_str(), sizeof(TThostFtdcAppIDType));
    auto ret = m_pUserTradeApi->ReqAuthenticate(&authReq, m_iRequestID++);

    log::info("ors.session.authenticate", {{"type", "session"},
              {"account_id", config_.accountId},
              {"result", ret},
              {"message", "CTP authenticate requested"}});
}

void ORSServer::ReqUserLogin()
{
    CThostFtdcReqUserLoginField req;
    memset(&req, 0, sizeof(req));
    strcpy(req.BrokerID, m_BROKER_ID.c_str());
    strcpy(req.UserID, m_INVESTOR_ID.c_str());
    strcpy(req.Password, m_PASSWORD.c_str());
    m_logonResp = false;
    int iResult = m_pUserTradeApi->ReqUserLogin(&req, ++m_iRequestID);
    if (!iResult)
    {
        log::info("ors.session.login", {{"type", "session"},
                  {"account_id", config_.accountId},
                  {"result", iResult},
                  {"message", "login request sent"}});
    }
    else
    {
        log::error("ors.session.login_failed", {{"type", "session"},
                   {"account_id", config_.accountId},
                   {"error_code", std::to_string(iResult)},
                   {"message", "login request failed"}});
        return;
    }
    // ReqUserLogin(req.BrokerID, req.UserID, req.Password);
}

void ORSServer::OnFrontConnected()
{
    log::info("ors.session.connected", {{"type", "session"},
              {"venue_id", config_.venueId},
              {"account_id", config_.accountId},
              {"message", "trading front connected"}});
    Authenticate();
    // ReqUserLogin();
}

void ORSServer::OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField *pSettlementInfoConfirm, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    (void)pSettlementInfoConfirm;
    (void)nRequestID;
    if (!bIsLast) {
        return;
    }
    if (IsErrorRspInfo(pRspInfo)) {
        blockStartup("settlement confirm failed", "");
        return;
    }
    log::info("ors.session.settlement_confirmed", {{"type", "session"},
              {"account_id", config_.accountId},
              {"message", "settlement info confirmed"}});
    ReqQryInstrument();
}

bool ORSServer::OrderCrossCheck(::ors::infra::RequestMsg *request)
{
    return orderService_.crossCheck(*request);
}

/*
 {
 std::cout << __FUNCTION__ << std::endl;
 CSgitFtdcInputOrderActionField req;

 ::ors::OrderInfo ordinfo;
 int iResult;
 uint64_t rmstime, apisend;
 uint64_t curtime = ::ors::nowNanos() ;
 /*
 if (!rms_.impl().executeCancelOrderChecks(*request))
 {
 return;
 }
 *
 rmstime = ::ors::nowNanos();
 CSgitFtdcInputOrderActionField reqOrderAction = { 0 };

 if(orders_.local().find(request->OrderID) == orders_.local().end())
 {
 RejectOrder( request, "New not found for Cancel request\n") ;
 return;
 }
 ordinfo = orders_.local()[request->OrderID];
 sprintf(reqOrderAction.ExchangeID,"%s","S");
 sprintf(reqOrderAction.InstrumentID,"%s",request->Contract_Description.Symbol);
 sprintf(reqOrderAction.UserID,"%s", m_BROKER_ID.c_str());
 sprintf(reqOrderAction.InvestorID,"%s", m_INVESTOR_ID.c_str());
 sprintf(reqOrderAction.OrderSysID,"%s", ordinfo.OrderSysID);
 reqOrderAction.ActionFlag = Sgit_FTDC_AF_Delete;
 /*

 std::cout << "API values : UserID " << req.UserID << " InvestorID  " << req.InvestorID << " InstrumentID  " << req.InstrumentID
 << " OrderRef  " << req.OrderRef << " FrontID " << req.FrontID << " SessionID " << req.SessionID << " ActionFlag " << req.ActionFlag
 << " RequestID " << req.RequestID << " LimitPrice " << req.LimitPrice << " VolumeChange " << req.VolumeChange
 << " ExchangeID " << req.ExchangeID << " OrderSysID " << req.OrderSysID << std::endl;
 *

 apisend = ::ors::nowNanos() ;
 iResult = m_pUserTradeApi->ReqOrderAction(&reqOrderAction, ++m_iRequestID);
 if (iResult != 0)
 {
 RejectOrder( request, "Cancel order send error\n") ;
 return ;
 }
 uint64_t endtime = ::ors::nowNanos() ;

 ordinfo.ModQtySent = 0;
 ordinfo.requestType = request->Request_Type;
 ordinfo.sendTime = endtime;
 //ordinfo.orderSent = 1;
 orders_.local()[request->OrderID] = ordinfo;
 orders_.exchange()[std::string(req.OrderRef)] = ordinfo;

 std::cout << "Cancel order sent | " << ordinfo.localID << " | " << ordinfo.exchID << '|' << request->Price << '|' << request->Quantity << std::endl ;

 //::ors::metrics().record( shmread, ((int64_t)curtime - (int64_t)request->TimeStamp)) ;
 ::ors::metrics().record( orsLatency, ((int64_t)apisend - (int64_t)rmstime)) ;
 ::ors::metrics().record( apiLatency, ((int64_t)endtime - (int64_t)apisend)) ;
 ::ors::metrics().record( rmscheck, ((int64_t)rmstime - (int64_t)curtime)) ;
 }
 */

bool ORSServer::GetOrderInfo(const char *orderref, ::ors::OrderInfo &orderinfo)
{
    // TODO : temporary solution.. can do better
    uint32_t oid;
    orders_.exchangeMutex().lock();
    auto localID = orders_.exchange().find(std::string(orderref));
    if (localID == orders_.exchange().end())
    {
        ORS_LOG(FATAL) << "OrderRef: " << orderref << " not found in map\n";
        orders_.exchangeMutex().unlock();
        return false;
    }
    else
    {
        oid = localID->second;
    }
    orders_.exchangeMutex().unlock();

    orders_.localMutex().lock();

    auto oinfo_it = orders_.local().find(oid);
    if (oinfo_it == orders_.local().end())
    {
        ORS_LOG(FATAL) << "OrderID: " << oid << " not found in map\n";
        orders_.localMutex().unlock();
        return false;
    }
    else
    {
        orderinfo = oinfo_it->second;
    }

    orders_.localMutex().unlock();
    return true;
}

void ORSServer::RemoveFromMap(const char *exchid, int32_t localid)
{
    orders_.localMutex().lock();
    OrderAccountMapIter iter = orders_.local().find(localid);
    if (iter != orders_.local().end())
    {
        orders_.local().erase(iter);
    }
    orders_.localMutex().unlock();

    orders_.exchangeMutex().lock();
    OrderAccountMapIter2 iter2 = orders_.exchange().find(std::string(exchid));
    if (iter2 != orders_.exchange().end())
    {
        tempTimeStamp = ::ors::nowNanos();
        //   ORS_LOG(INFO) << "--->>> "<< tempTimeStamp << "|" << "Erased order from map " << localid << " | " << exchid << std::endl;
        orders_.exchange().erase(iter2);
    }
    orders_.exchangeMutex().unlock();
}


void ORSServer::OnRspOrderAction(CThostFtdcOrderActionField *pOrderAction, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    // Match company ORS: cancel rejection is emitted from
    // OnErrRtnOrderAction only. Emitting it here can duplicate the response
    // when CTP delivers both callbacks for one cancel attempt.
    (void)pOrderAction;
    (void)pRspInfo;
    (void)nRequestID;
    (void)bIsLast;
}

void ORSServer::OnRspOrderInsert(CThostFtdcInputOrderField *pInputOrder, CThostFtdcRspInfoField *pRspInfo, int nRequestID, bool bIsLast)
{
    bool bRemoveOrder = false;
    // Changed since error code 0 is also valid in this case
    // if(pRspInfo->ErrorID != 0)
    {
        ResponseMsg response;
        ::ors::OrderInfo ordinfo;
        if (!GetOrderInfo(pInputOrder->OrderRef, ordinfo))
            return;

        response.OrderID = ordinfo.localID;
        response.Price = pInputOrder->LimitPrice;
        response.Quantity = pInputOrder->VolumeTotalOriginal;
        response.ErrorCode = pRspInfo->ErrorID;
        ordinfo.Price = pInputOrder->LimitPrice;
        // ordinfo.Qty = pInputOrder->VolumeTotalOriginal;

        strcpy(ordinfo.OrderSysID, pInputOrder->OrderRef);
        // CTP carries the exchange reject reason on the response info; without
        // these fields the reject is unexplainable after the fact.
        const std::int64_t errorCode = pRspInfo != nullptr ? pRspInfo->ErrorID : 0;
        const std::string errorText =
            pRspInfo != nullptr ? trimCtpText(pRspInfo->ErrorMsg) : std::string();
        // switch(rms_.impl().getLastRequestOutgoingState (response))
        switch (ordinfo.requestType)
        {
        case NEWORDER:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.rejected", "order rejected by exchange",
                          ordinfo, "rejected", OrderLogLevel::Error, errorCode,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty,
                          errorText.c_str(), "ctp_rsp_order_insert");
            bRemoveOrder = true;
            break;
        case CANCELORDER:
            response.Response_Type = CANCEL_ORDER_REJECT;
            logOrderEvent("ors.order.cancel_rejected", "order cancel rejected",
                          ordinfo, "rejected", OrderLogLevel::Error, errorCode,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty,
                          errorText.c_str(), "ctp_rsp_order_action");
            bRemoveOrder = false;
            break;
        default:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.unknown_status", "unknown order reject",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            bRemoveOrder = true;
            break;
        }

        PushUpdate(&response);
        if (bRemoveOrder)
        {
            RemoveFromMap(ordinfo.exchID, response.OrderID);
        }
        else
        {
            orders_.localMutex().lock();
            orders_.local()[response.OrderID] = ordinfo;
            orders_.localMutex().unlock();
        }
    }
}

void ORSServer::OnErrRtnOrderAction(CThostFtdcOrderActionField *pOrderAction, CThostFtdcRspInfoField *pRspInfo)
{
    bool bRemoveOrder = false;
    // Changed since error code 0 is also valid in this case
    // if(pRspInfo->ErrorID != 0)
    {
        ResponseMsg response;
        ::ors::OrderInfo ordinfo;
        if (!GetOrderInfo(pOrderAction->OrderRef, ordinfo))
            return;

        response.OrderID = ordinfo.localID;
        response.Price = pOrderAction->LimitPrice;
        response.Quantity = 0;
        response.ErrorCode = pRspInfo->ErrorID;
        ordinfo.Price = pOrderAction->LimitPrice;

        strcpy(ordinfo.OrderSysID, pOrderAction->OrderRef);
        // switch(rms_.impl().getLastRequestOutgoingState (response))
        switch (ordinfo.requestType)
        {
        case NEWORDER:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.rejected", "order rejected by exchange",
                          ordinfo, "rejected", OrderLogLevel::Error, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            bRemoveOrder = true;
            break;
        case CANCELORDER:
            response.Response_Type = CANCEL_ORDER_REJECT;
            logOrderEvent("ors.order.cancel_rejected", "order cancel rejected",
                          ordinfo, "rejected", OrderLogLevel::Error, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            bRemoveOrder = false;
            break;
        default:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.unknown_status", "unknown order reject",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            bRemoveOrder = true;
            break;
        }

        PushUpdate(&response);
        if (bRemoveOrder)
        {
            RemoveFromMap(ordinfo.exchID, response.OrderID);
        }
        else
        {
            orders_.localMutex().lock();
            orders_.local()[response.OrderID] = ordinfo;
            orders_.localMutex().unlock();
        }
    }
}

void ORSServer::OnErrRtnOrderInsert(CThostFtdcInputOrderField *pInputOrder, CThostFtdcRspInfoField *pRspInfo)
{
    bool bRemoveOrder = false;
    // Changed since error code 0 is also valid in this case
    // if(pRspInfo->ErrorID != 0)
    {
        ResponseMsg response;
        ::ors::OrderInfo ordinfo;

        if (!GetOrderInfo(pInputOrder->OrderRef, ordinfo))
            return;

        response.OrderID = ordinfo.localID;
        response.Price = pInputOrder->LimitPrice;
        response.Quantity = pInputOrder->VolumeTotalOriginal;
        response.ErrorCode = pRspInfo->ErrorID;
        ordinfo.Price = pInputOrder->LimitPrice;
        // ordinfo.Qty = pInputOrder->VolumeTotalOriginal;

        strcpy(ordinfo.OrderSysID, pInputOrder->OrderRef);
        // switch(rms_.impl().getLastRequestOutgoingState (response))
        tempTimeStamp = ::ors::nowNanos();
        switch (ordinfo.requestType)
        {
        case NEWORDER:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.rejected", "order rejected by exchange",
                          ordinfo, "rejected", OrderLogLevel::Error,
                          pRspInfo->ErrorID, ordinfo.Price, ordinfo.Qty, 0,
                          ordinfo.Qty, trimCtpText(pRspInfo->ErrorMsg).c_str(),
                          "ctp_errtn_order");
            bRemoveOrder = true;
            break;
        case CANCELORDER:
            response.Response_Type = CANCEL_ORDER_REJECT;
            logOrderEvent("ors.order.cancel_rejected", "order cancel rejected",
                          ordinfo, "rejected", OrderLogLevel::Error,
                          pRspInfo->ErrorID, ordinfo.Price, ordinfo.Qty, 0,
                          ordinfo.Qty, trimCtpText(pRspInfo->ErrorMsg).c_str(),
                          "ctp_errtn_order");
            break;
        default:
            response.Response_Type = ORDER_ERROR;
            logOrderEvent("ors.order.unknown_status", "unknown order reject",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            bRemoveOrder = true;
            break;
        }

        PushUpdate(&response);
        if (bRemoveOrder)
        {
            RemoveFromMap(ordinfo.exchID, response.OrderID);
        }
        else
        {
            orders_.localMutex().lock();
            orders_.local()[response.OrderID] = ordinfo;
            orders_.localMutex().unlock();
        }
    }
}

void ORSServer::OnRtnOrder(CThostFtdcOrderField *pOrder, CThostFtdcRspInfoField *pRspInfo)
{
    if (pRspInfo->ErrorID != 0 || pOrder->OrderSysID == NULL)
    {
        pOrder->OrderSubmitStatus = THOST_FTDC_OSS_InsertRejected - '0';
    }
    OnRtnOrder(pOrder);
}

void ORSServer::OnRtnOrder(CThostFtdcOrderField *pOrder)
{
    ::ors::OrderInfo ordinfo;
    ResponseMsg response;
    bool bRemoveOrder = false;

    if (!(GetOrderInfo(pOrder->OrderRef, ordinfo)))
    {
        return;
    }
    if (pOrder->FrontID != ordinfo.frontId ||
        pOrder->SessionID != ordinfo.sessionId) {
        return;
    }

    response.OrderID = ordinfo.localID;
    response.Price = pOrder->LimitPrice;
    response.Quantity = pOrder->VolumeTotalOriginal;
    ordinfo.Price = pOrder->LimitPrice;

    strcpy(ordinfo.OrderSysID, pOrder->OrderSysID);

    const char ctpStatus = pOrder->OrderStatus;
    if (static_cast<int>(ctpStatus) != ordinfo.lastCtpOrderStatus) {
        const std::string rawStatus(1, ctpStatus);
        const std::string rawStatusName = ctpOrderStatusName(ctpStatus);
        const std::string status = normalizedOrderStatus(ctpStatus);
        const std::uint64_t filled =
            static_cast<std::uint64_t>(std::max(0, pOrder->VolumeTraded));
        const std::uint64_t total =
            static_cast<std::uint64_t>(std::max(0, pOrder->VolumeTotalOriginal));
        const std::uint64_t remaining =
            ctpStatus == THOST_FTDC_OST_Canceled
                ? 0
                : (total > filled ? total - filled : 0);
        const char* statusMessage =
            status == "waiting"
                ? "order submitted; waiting for exchange status"
                : "CTP order status changed";
        logOrderEvent("ors.order.status", statusMessage, ordinfo,
                      status.c_str(),
                      status == "unknown" ? OrderLogLevel::Warn
                                          : OrderLogLevel::Info,
                      0, pOrder->LimitPrice, total, filled, remaining,
                      nullptr, "ctp_order_report", rawStatus.c_str(),
                      rawStatusName.c_str());
        ordinfo.lastCtpOrderStatus = static_cast<int>(ctpStatus);
    }

    switch (pOrder->OrderSubmitStatus)
    {
    case THOST_FTDC_OSS_InsertSubmitted:
        switch (pOrder->OrderStatus)
        {
        case THOST_FTDC_OST_AllTraded:
            // Trade confirmation logs the fill with full order fields.
            break;
        /*
         case THOST_FTDC_OST_PartTradedQueueing:
         break;
         case THOST_FTDC_OST_PartTradedNotQueueing:
         break;
         case THOST_FTDC_OST_NoTradeQueueing:
         break;
         case THOST_FTDC_OST_NoTradeNotQueueing:
         break;
         */
        case THOST_FTDC_OST_Canceled:
            response.Response_Type = CANCEL_ORDER_CONFIRM;
            response.Quantity = pOrder->VolumeTotal;
            PushUpdate(&response);
            ordinfo.Qty = ordinfo.Qty - pOrder->VolumeTotal;
            logOrderEvent("ors.order.canceled", "order canceled", ordinfo,
                          "canceled", OrderLogLevel::Info, 0, ordinfo.Price,
                          ordinfo.Qty, 0, ordinfo.Qty);
            if (ordinfo.Qty == 0)
            {
                bRemoveOrder = true;
            }
            else
            {
            }
            break;
        case THOST_FTDC_OST_Unknown:
            ordinfo.Qty = pOrder->VolumeTotalOriginal;
            // OrderService already emits the submitted event.
            break;
        /*
         case THOST_FTDC_OST_NotTouched:
         break;
         case THOST_FTDC_OST_Touched:
         break;
         */
        default:
            logOrderEvent("ors.order.unknown_status", "unhandled order status",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            break;
        }
        break;
    case THOST_FTDC_OSS_Accepted:
        switch (pOrder->OrderStatus)
        {
        case THOST_FTDC_OST_AllTraded:
            // Trade confirmation logs the fill.
            break;
        case THOST_FTDC_OST_PartTradedQueueing:
        case THOST_FTDC_OST_NoTradeQueueing:
            if (ordinfo.orderSent)
            {
                // ordinfo.Qty = pOrder->VolumeTotalOriginal;
                response.Response_Type = NEW_ORDER_CONFIRM;
                PushUpdate(&response);
                logOrderEvent("ors.order.accepted", "order accepted by exchange",
                              ordinfo, "accepted", OrderLogLevel::Info, 0,
                              ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
                ordinfo.orderSent = 0;
            }
            break;
        /*
         case THOST_FTDC_OST_PartTradedNotQueueing:
         break;
         case THOST_FTDC_OST_NoTradeNotQueueing:
         break;
         */
        case THOST_FTDC_OST_Canceled:
            response.Response_Type = CANCEL_ORDER_CONFIRM;
            response.Quantity = pOrder->VolumeTotal;
            PushUpdate(&response);
            ordinfo.Qty = ordinfo.Qty - pOrder->VolumeTotal;
            logOrderEvent("ors.order.canceled", "order canceled", ordinfo,
                          "canceled", OrderLogLevel::Info, 0, ordinfo.Price,
                          ordinfo.Qty, 0, ordinfo.Qty);
            if (ordinfo.Qty == 0)
            {
                bRemoveOrder = true;
            }
            else
            {
            }
            break;
        /*
         case THOST_FTDC_OST_Unknown:
         break;
         case THOST_FTDC_OST_NotTouched:
         break;
         case THOST_FTDC_OST_Touched:
         break;
         */
        default:
            logOrderEvent("ors.order.unknown_status", "unhandled order status",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
            break;
        }
        break;
    case THOST_FTDC_OSS_InsertRejected:
    {
        // StatusMsg is where the exchange writes the human readable reject
        // reason; OrderSubmitStatus alone says only "rejected".
        const std::string rejectText = trimCtpText(pOrder->StatusMsg);
        const std::string rejectRawStatus(1, pOrder->OrderStatus);
        const std::string rejectRawStatusName = ctpOrderStatusName(pOrder->OrderStatus);
        switch (ordinfo.requestType)
        {
        case NEWORDER:
            response.Response_Type = ORDER_ERROR;
            PushUpdate(&response);
            logOrderEvent("ors.order.rejected", "order rejected by exchange",
                          ordinfo, "rejected", OrderLogLevel::Error, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty,
                          rejectText.c_str(), "ctp_order_report",
                          rejectRawStatus.c_str(), rejectRawStatusName.c_str());
            bRemoveOrder = true;
            break;
        case CANCELORDER:
            response.Response_Type = CANCEL_ORDER_REJECT;
            PushUpdate(&response);
            logOrderEvent("ors.order.cancel_rejected", "order cancel rejected",
                          ordinfo, "rejected", OrderLogLevel::Error, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty,
                          rejectText.c_str(), "ctp_order_report",
                          rejectRawStatus.c_str(), rejectRawStatusName.c_str());
            break;
        default:
            // ordinfo.Qty = pOrder->VolumeTotalOriginal;
            response.Response_Type = ORDER_ERROR;
            PushUpdate(&response);
            logOrderEvent("ors.order.unknown_status", "unknown order reject",
                          ordinfo, "unknown", OrderLogLevel::Warn, 0,
                          ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty,
                          rejectText.c_str(), "ctp_order_report");
            bRemoveOrder = true;
            break;
        }
        break;
    }
    default:
        /*
         * cases covered here
         * THOST_FTDC_OSS_CancelSubmitted
         * THOST_FTDC_OSS_ModifySubmitted
         * THOST_FTDC_OSS_CancelRejected
         * THOST_FTDC_OSS_ModifyRejected
         */
        // ordinfo.Qty = pOrder->VolumeTotalOriginal;
        logOrderEvent("ors.order.unknown_status", "unhandled order status",
                      ordinfo, "unknown", OrderLogLevel::Warn, 0,
                      ordinfo.Price, ordinfo.Qty, 0, ordinfo.Qty);
        break;
    }

    // PushUpdate(&response) ;
    // std::cout << "OrderSysID " << pOrder->OrderSysID << " OrderSubmitStatus " << pOrder->OrderSubmitStatus << " OrderStatus " << pOrder->OrderStatus << std::endl;

    if (bRemoveOrder)
    {
        RemoveFromMap(ordinfo.exchID, response.OrderID);
    }
    else
    {
        orders_.localMutex().lock();
        orders_.local()[response.OrderID] = ordinfo;
        orders_.localMutex().unlock();
    }
    // UpdateRMS(res, ordinfo.ScripCode, ordinfo.ClientID, ordinfo.Transaction_Type);
}


void ORSServer::OnRtnTrade(CThostFtdcTradeField *pTrade)
{
    tempTimeStamp = ::ors::nowNanos();
//	ORS_LOG(INFO) << "------> "<< tempTimeStamp << "|" << __FUNCTION__ << " start OrderRef " << pTrade->OrderRef << std::endl;
    ::ors::OrderInfo ordinfo;
    ResponseMsg response;

    /*
     if (!GetOrderInfo(pTrade->OrderRef, ordinfo))
     return;

     ordinfo.Qty = ordinfo.Qty - pTrade->Volume;
     ordinfo.openQty = ordinfo.Qty;

     if (ordinfo.openQty > 0) {
     orders_.localMutex().lock();
     } else {
     RemoveFromMap(ordinfo.exchID, ordinfo.localID);
     }
     */
    // TODO: Didn't use Get::ors::OrderInfo directly because there was some unusal locking in this function
    uint32_t oid;
    orders_.exchangeMutex().lock();
    auto localID_it = orders_.exchange().find(std::string(pTrade->OrderRef));
    if (localID_it == orders_.exchange().end())
    {
        ORS_LOG(FATAL) << "OrderRef: " << pTrade->OrderRef << " not found in map\n";
        orders_.exchangeMutex().unlock();
        return;
    }
    else
    {
        oid = localID_it->second;
    }
    orders_.exchangeMutex().unlock();

    orders_.localMutex().lock();
    ordinfo = orders_.local()[oid];
    orders_.localMutex().unlock();
    orders_.localMutex().lock();
    ordinfo.Qty = ordinfo.Qty - pTrade->Volume;
    ordinfo.openQty = ordinfo.Qty;
    orders_.local()[oid] = ordinfo;
    orders_.localMutex().unlock();

    response.Response_Type = TRADE_CONFIRM;
    response.OrderID = ordinfo.localID;
    response.Price = pTrade->Price;
    response.Quantity = pTrade->Volume;
    strcpy(response.AccountID, ordinfo.ClientID);
    strcpy(response.Symbol, ordinfo.ScripCode);
    response.Side = ordinfo.Transaction_Type;

    PushUpdate(&response);

    ordinfo.orderSent = 0;

    const bool filled = ordinfo.openQty == 0;
    logOrderEvent("ors.order.trade", filled ? "order filled" : "order partially filled",
                  ordinfo, filled ? "filled" : "partially_filled",
                  OrderLogLevel::Info, 0, pTrade->Price,
                  static_cast<std::uint64_t>(pTrade->Volume),
                  static_cast<std::uint64_t>(pTrade->Volume),
                  static_cast<std::uint64_t>(ordinfo.openQty), nullptr,
                  "ctp_trade", nullptr, nullptr, pTrade->TradeID);

    // UpdateRMS(res, ordinfo.ScripCode, ordinfo.ClientID, ordinfo.Transaction_Type);
    if (!filled) {
        // orders_.local()[response.OrderID] = ordinfo;
        // orders_.exchange()[std::string(ordinfo.exchID)] = ordinfo;
    } else {
        RemoveFromMap(ordinfo.exchID, response.OrderID);
    }
}

void ORSServer::installSignals()
{
    log::info("ors.session.signal", {{"type", "session"},
              {"message", "installing signal handlers"}});
    sigfillset(&m_signalSet);
    sigaddset(&m_signalSet, SIGUSR1);
    sigaddset(&m_signalSet, SIGUSR2);
    sigaddset(&m_signalSet, SIGTSTP);
    sigaddset(&m_signalSet, SIGINT);
    sigaddset(&m_signalSet, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &m_signalSet, NULL) != 0)
    {
        log::error("ors.session.signal", {{"type", "session"},
                   {"error_code", std::to_string(errno)},
                   {"error_message", strerror(errno)},
                   {"message", "signal mask failed"}});
        throw("sigmask error");
    }
}

void ORSServer::HandleSignals()
{

    int32_t sig = 0;
    while (!stopRequested_.load())
    {
        log::info("ors.session.signal", {{"type", "session"},
                  {"message", "signal handler waiting"}});
        if (sigwait(&m_signalSet, &sig) != 0)
        {
            log::error("ors.session.signal", {{"type", "session"},
                       {"message", "sigwait failed"}});
        }

        switch (sig)
        {
        case SIGTSTP: // ctrl+z
        {
            log::info("ors.session.signal", {{"type", "session"},
                      {"message", "ORS normal exit requested"}});
            Stop();
            break;
        }
        case SIGTERM: // default by kill command
        {
            log::info("ors.session.signal", {{"type", "session"},
                      {"message", "ORS normal exit requested"}});
            Stop();
            break;
        }
        case SIGINT: // ctrl+c
        {
            log::info("ors.session.signal", {{"type", "session"},
                      {"message", "ORS interrupt exit"}});
            Stop();
            break;
        }
        case SIGUSR1:
        {
            log::info("ors.session.signal", {{"type", "session"},
                      {"message", "reset RMS state"}});
            rms_.impl().reset();
            break;
        }
        case SIGUSR2:
        {
            // Runtime position refresh can drop close reservations and race
            // with in-flight fills; only the startup query may populate the table.
            log::warn("ors.session.signal", {{"type", "session"},
                      {"message", "position refresh disabled while running"}});
            break;
        }

        default:
        {

            log::warn("ors.session.signal", {{"type", "session"},
                      {"signal", sig},
                      {"message", "unhandled signal"}});
        }
        }
    }
}
