#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include "config/OrsConfig.h"

namespace {

std::string writeConfig(const std::string& name, const std::string& extra) {
  const std::string path = "/tmp/ors_config_test_" + name + ".cfg";
  std::ofstream out(path);
  out << "BROKER_ID=9999\n"
      << "INVESTOR_ID=test\n"
      << "PASSWORD=test\n"
      << "TRADE_FRONT=tcp://127.0.0.1:1\n"
      << "MD_FRONT=tcp://127.0.0.1:2\n"
      << "FLOW_DIR=/tmp/ors_config_test_flow\n"
      << "ACCOUNT_ID=test\n"
      << extra;
  return path;
}

bool loadThrows(const std::string& path) {
  try {
    (void)::ors::OrsConfig::load(path);
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

}  // namespace

int main() {
  const std::string one = writeConfig("one", "INSTRUMENTS=au2612\n");
  const std::string two = writeConfig("two", "INSTRUMENTS=au2612, ag2706\n");
  const std::string empty = writeConfig("empty", "INSTRUMENTS=\n");
  const std::string missing = writeConfig("missing", "");
  const std::string oldKey = writeConfig("old_key", "INSTRUMENT=au2612\n");
  const std::string spaces = writeConfig("spaces", "INSTRUMENTS=   \n");
  const std::string trailing = writeConfig("trailing", "INSTRUMENTS=au2612,\n");
  const std::string leading = writeConfig("leading", "INSTRUMENTS=,au2612\n");
  const std::string doubleComma =
      writeConfig("double_comma", "INSTRUMENTS=au2612,,ag2706\n");
  const std::string duplicate =
      writeConfig("duplicate", "INSTRUMENTS=au2612,au2612\n");
  const std::string star = writeConfig("star", "INSTRUMENTS=*\n");
  const std::string tooLong =
      writeConfig("too_long", "INSTRUMENTS=au2612au2612au2612au2612au2612a\n");
  const std::string mixedCase =
      writeConfig("mixed_case", "INSTRUMENTS=au2612,AG2706\n");

  const ::ors::OrsConfig oneConfig = ::ors::OrsConfig::load(one);
  if (oneConfig.instruments.size() != 1 ||
      oneConfig.instruments[0] != "au2612" || oneConfig.instruments.empty()) {
    std::cerr << "single INSTRUMENTS entry parsing failed\n";
    return 1;
  }

  const ::ors::OrsConfig twoConfig = ::ors::OrsConfig::load(two);
  if (twoConfig.instruments.size() != 2 ||
      twoConfig.instruments[0] != "au2612" ||
      twoConfig.instruments[1] != "ag2706" || twoConfig.instruments.empty()) {
    std::cerr << "comma-separated INSTRUMENTS parsing failed\n";
    return 1;
  }

  const ::ors::OrsConfig mixedCaseConfig =
      ::ors::OrsConfig::load(mixedCase);
  if (mixedCaseConfig.instruments.size() != 2 ||
      mixedCaseConfig.instruments[1] != "AG2706") {
    std::cerr << "INSTRUMENTS should preserve case\n";
    return 1;
  }

  const ::ors::OrsConfig emptyConfig = ::ors::OrsConfig::load(empty);
  if (!emptyConfig.instruments.empty()) {
    std::cerr << "empty INSTRUMENTS should select all mode\n";
    return 1;
  }

  const ::ors::OrsConfig spacesConfig = ::ors::OrsConfig::load(spaces);
  if (!spacesConfig.instruments.empty()) {
    std::cerr << "whitespace-only INSTRUMENTS should select all mode\n";
    return 1;
  }

  const ::ors::OrsConfig missingConfig = ::ors::OrsConfig::load(missing);
  if (!missingConfig.instruments.empty()) {
    std::cerr << "missing INSTRUMENTS should select all mode\n";
    return 1;
  }

  const ::ors::OrsConfig oldKeyConfig = ::ors::OrsConfig::load(oldKey);
  if (!oldKeyConfig.instruments.empty()) {
    std::cerr << "old INSTRUMENT key must not be read\n";
    return 1;
  }

  if (!loadThrows(trailing)) {
    std::cerr << "trailing empty INSTRUMENTS entry should be rejected\n";
    return 1;
  }
  if (!loadThrows(leading)) {
    std::cerr << "leading empty INSTRUMENTS entry should be rejected\n";
    return 1;
  }
  if (!loadThrows(doubleComma)) {
    std::cerr << "double comma in INSTRUMENTS should be rejected\n";
    return 1;
  }
  if (!loadThrows(duplicate)) {
    std::cerr << "duplicate INSTRUMENTS entry should be rejected\n";
    return 1;
  }
  if (!loadThrows(star)) {
    std::cerr << "INSTRUMENTS=* should be rejected\n";
    return 1;
  }
  if (!loadThrows(tooLong)) {
    std::cerr << "over-long INSTRUMENTS entry should be rejected\n";
    return 1;
  }

  for (const std::string& path :
       {one, two, empty, spaces, missing, oldKey, trailing, leading,
        doubleComma, duplicate, star, tooLong, mixedCase}) {
    std::remove(path.c_str());
  }
  return 0;
}
