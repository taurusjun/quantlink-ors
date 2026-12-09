#include <iostream>
#include <string>

#include <ThostFtdcUserApiDataType.h>

#include "domain/PositionTable.h"
#include "execution/OffsetPolicy.h"
#include "marketupdateNew.h"

int main() {
  constexpr std::int16_t shfe = ::ors::md::CHINA_SHFE;

  ::ors::OffsetReservation open;
  auto d = ::ors::chooseOffset(open, shfe);
  if (d.flag != THOST_FTDC_OF_Open || d.orderType != 3) {
    std::cerr << "open mapping wrong\n";
    return 1;
  }

  ::ors::OffsetReservation today;
  today.valid = true;
  today.action = ::ors::PositionAction::CloseToday;
  d = ::ors::chooseOffset(today, shfe);
  if (d.flag != THOST_FTDC_OF_CloseToday || d.orderType != 1) {
    std::cerr << "SHFE close-today mapping wrong\n";
    return 1;
  }
  d = ::ors::chooseOffset(today, ::ors::md::CHINA_CFFEX);
  if (d.flag != THOST_FTDC_OF_Close || d.orderType != 1) {
    std::cerr << "non-SHFE close-today mapping wrong\n";
    return 1;
  }
  // 49 is '1', not an exchange code. Guard the mapping against the literal
  // that used to sit here: it silently disabled the SHFE branch.
  d = ::ors::chooseOffset(today, 49);
  if (d.flag != THOST_FTDC_OF_Close) {
    std::cerr << "49 must not be treated as SHFE\n";
    return 1;
  }

  ::ors::OffsetReservation yesterday;
  yesterday.valid = true;
  yesterday.action = ::ors::PositionAction::CloseYesterday;
  d = ::ors::chooseOffset(yesterday, shfe);
  if (d.flag != THOST_FTDC_OF_Close || d.orderType != 2) {
    std::cerr << "close-yesterday mapping wrong\n";
    return 1;
  }
  // CTP names to codes: the table ORS falls back to when a client sends 0.
  if (::ors::exchangeCodeFromCtpName("SHFE") != shfe) {
    std::cerr << "SHFE name mapping wrong\n";
    return 1;
  }
  if (::ors::exchangeCodeFromCtpName(" DCE ") != ::ors::md::CHINA_DCE) {
    std::cerr << "DCE name mapping must tolerate padding\n";
    return 1;
  }
  if (::ors::exchangeCodeFromCtpName("SGX") != 0) {
    std::cerr << "unsupported exchange must map to 0\n";
    return 1;
  }
  if (::ors::exchangeCodeFromCtpName(nullptr) != 0) {
    std::cerr << "null name must map to 0\n";
    return 1;
  }
  if (!::ors::knownExchangeCode(shfe) || ::ors::knownExchangeCode(0) ||
      ::ors::knownExchangeCode(49)) {
    std::cerr << "knownExchangeCode wrong\n";
    return 1;
  }
  if (std::string(::ors::exchangeCodeName(shfe)) != "SHFE") {
    std::cerr << "exchange name wrong\n";
    return 1;
  }
  return 0;
}
