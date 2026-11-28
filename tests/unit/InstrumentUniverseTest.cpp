#include <iostream>
#include <string>
#include <vector>

#include "config/InstrumentUniverse.h"

int main() {
  using ::ors::InstrumentUniverse;

  InstrumentUniverse all;
  if (!all.all() || !all.accepts("au2612") || !all.complete() ||
      !all.missing().empty()) {
    std::cerr << "all mode universe should accept every instrument\n";
    return 1;
  }

  InstrumentUniverse whitelist({"au2612", "ag2706"});
  if (whitelist.all() || !whitelist.accepts("au2612") ||
      whitelist.accepts("TS") || whitelist.complete()) {
    std::cerr << "whitelist mode universe is wrong\n";
    return 1;
  }

  whitelist.markFound("au2612");
  const std::vector<std::string> missing = whitelist.missing();
  if (missing.size() != 1 || missing[0] != "ag2706" ||
      whitelist.complete()) {
    std::cerr << "whitelist mode missing set is wrong\n";
    return 1;
  }

  whitelist.markFound("ag2706");
  if (!whitelist.complete() || !whitelist.missing().empty()) {
    std::cerr << "whitelist mode should be complete\n";
    return 1;
  }

  whitelist.markFound("au2612");
  if (!whitelist.complete()) {
    std::cerr << "marking a found instrument twice should be idempotent\n";
    return 1;
  }

  return 0;
}
