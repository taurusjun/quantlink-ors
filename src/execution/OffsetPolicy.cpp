#include "execution/OffsetPolicy.h"

#include <string>

#include <ThostFtdcUserApiDataType.h>

#include "marketupdateNew.h"

namespace ors {

OffsetDecision chooseOffset(const OffsetReservation& reservation,
                            std::int16_t exchangeType) {
  if (!reservation.valid) {
    return {THOST_FTDC_OF_Open, static_cast<int>(PositionAction::Open)};
  }
  switch (reservation.action) {
    case PositionAction::CloseToday:
      // The company ORS closes today's position with CombOffsetFlag '3' on
      // SHFE only; the other exchanges reject a today/yesterday split.
      return {exchangeType == ::ors::md::CHINA_SHFE
                  ? THOST_FTDC_OF_CloseToday
                  : THOST_FTDC_OF_Close,
              static_cast<int>(PositionAction::CloseToday)};
    case PositionAction::CloseYesterday:
      return {THOST_FTDC_OF_Close,
              static_cast<int>(PositionAction::CloseYesterday)};
    case PositionAction::Open:
    default:
      return {THOST_FTDC_OF_Open, static_cast<int>(PositionAction::Open)};
  }
}

bool knownExchangeCode(unsigned char code) {
  switch (code) {
    case ::ors::md::CHINA_SHFE:
    case ::ors::md::CHINA_CFFEX:
    case ::ors::md::CHINA_ZCE:
    case ::ors::md::CHINA_DCE:
    case ::ors::md::CHINA_GFEX:
    case ::ors::md::CHINA_INE:
      return true;
    default:
      return false;
  }
}

unsigned char exchangeCodeFromCtpName(const char* name) {
  if (name == nullptr) {
    return 0;
  }
  std::string text(name);
  const auto first = text.find_first_not_of(" \t\r\n");
  const auto last = text.find_last_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return 0;
  }
  text = text.substr(first, last - first + 1);
  if (text == "SHFE") return ::ors::md::CHINA_SHFE;
  if (text == "CFFEX") return ::ors::md::CHINA_CFFEX;
  if (text == "CZCE") return ::ors::md::CHINA_ZCE;
  if (text == "DCE") return ::ors::md::CHINA_DCE;
  if (text == "GFEX") return ::ors::md::CHINA_GFEX;
  if (text == "INE") return ::ors::md::CHINA_INE;
  return 0;
}

const char* exchangeCodeName(unsigned char code) {
  switch (code) {
    case ::ors::md::CHINA_SHFE: return "SHFE";
    case ::ors::md::CHINA_CFFEX: return "CFFEX";
    case ::ors::md::CHINA_ZCE: return "CZCE";
    case ::ors::md::CHINA_DCE: return "DCE";
    case ::ors::md::CHINA_GFEX: return "GFEX";
    case ::ors::md::CHINA_INE: return "INE";
    default: return "UNKNOWN";
  }
}

}  // namespace ors
