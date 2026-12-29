#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace rex::cvar {

struct Entry {
  std::string name;
  std::string value;
};

inline std::vector<Entry>& MutableRegistry() {
  static std::vector<Entry> reg;
  return reg;
}

inline const std::vector<Entry>& GetRegistry() {
  return MutableRegistry();
}

inline void RegisterTestCvar(std::string name, std::string value) {
  auto& reg = MutableRegistry();
  for (auto& e : reg) {
    if (e.name == name) {
      e.value = std::move(value);
      return;
    }
  }
  reg.push_back(Entry{std::move(name), std::move(value)});
}

inline bool SetFlagByName(std::string_view name, std::string_view value) {
  for (auto& e : MutableRegistry()) {
    if (e.name == name) {
      e.value = std::string(value);
      return true;
    }
  }
  return false;
}

inline std::string GetFlagByName(std::string_view name) {
  for (const auto& e : MutableRegistry()) {
    if (e.name == name) return e.value;
  }
  return {};
}

}  // namespace rex::cvar
