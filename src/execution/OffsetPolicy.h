#pragma once

#include <cstdint>

#include "domain/PositionTable.h"

namespace ors {

struct OffsetDecision {
  char flag{0};
  int orderType{0};
};

/// Maps a position reservation to CTP CombOffsetFlag without mutating state.
/// This is the pure part of the company ORS SetCombOffsetFlag logic.
OffsetDecision chooseOffset(const OffsetReservation& reservation,
                            std::int16_t exchangeType);

/// True for the exchange codes the request layer can act on.
bool knownExchangeCode(unsigned char code);

/// CTP ExchangeID ("SHFE", "CZCE", ...) to the RMS exchange code. Returns 0
/// when the name is not one of the supported exchanges.
unsigned char exchangeCodeFromCtpName(const char* name);

/// RMS exchange code to the CTP ExchangeID; "UNKNOWN" when unset.
const char* exchangeCodeName(unsigned char code);

}  // namespace ors
