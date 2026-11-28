#pragma once

#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ors {

/// Tracks the configured instrument universe. Empty whitelist means all real
/// futures returned by the CTP instrument query are accepted.
class InstrumentUniverse {
 public:
  InstrumentUniverse() = default;

  explicit InstrumentUniverse(std::vector<std::string> whitelist)
      : all_(whitelist.empty()), whitelist_(std::move(whitelist)) {
    for (const std::string& instrument : whitelist_) {
      whitelistSet_.insert(instrument);
    }
  }

  bool all() const { return all_; }

  bool accepts(std::string_view instrumentId) const {
    if (all_) {
      return true;
    }
    return whitelistSet_.find(std::string(instrumentId)) != whitelistSet_.end();
  }

  void markFound(std::string_view instrumentId) {
    if (!all_) {
      found_.insert(std::string(instrumentId));
    }
  }

  bool complete() const {
    if (all_) {
      return true;
    }
    for (const std::string& instrument : whitelist_) {
      if (found_.find(instrument) == found_.end()) {
        return false;
      }
    }
    return true;
  }

  std::vector<std::string> missing() const {
    std::vector<std::string> result;
    if (all_) {
      return result;
    }
    for (const std::string& instrument : whitelist_) {
      if (found_.find(instrument) == found_.end()) {
        result.push_back(instrument);
      }
    }
    return result;
  }

  const std::vector<std::string>& whitelist() const { return whitelist_; }

 private:
  bool all_{true};
  std::vector<std::string> whitelist_;
  std::unordered_set<std::string> whitelistSet_;
  std::unordered_set<std::string> found_;
};

}  // namespace ors
