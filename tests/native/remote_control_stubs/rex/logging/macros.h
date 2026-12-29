#pragma once

#include <format>
#include <mutex>
#include <string>
#include <vector>

namespace fable2::testlog {

inline std::mutex& LogMutex() {
  static std::mutex mu;
  return mu;
}

inline std::vector<std::string>& CapturedLogs() {
  static std::vector<std::string> logs;
  return logs;
}

inline void ClearLogs() {
  std::lock_guard<std::mutex> lock(LogMutex());
  CapturedLogs().clear();
}

inline std::vector<std::string> SnapshotLogs() {
  std::lock_guard<std::mutex> lock(LogMutex());
  return CapturedLogs();
}

template <typename... Args>
inline void Record(const char* level, std::format_string<Args...> fmt,
                   Args&&... args) {
  std::string msg = std::string(level) + ": " +
                    std::format(fmt, std::forward<Args>(args)...);
  std::lock_guard<std::mutex> lock(LogMutex());
  CapturedLogs().push_back(std::move(msg));
}

}  // namespace fable2::testlog

#define REXSYS_INFO(...) ::fable2::testlog::Record("INFO", __VA_ARGS__)
#define REXSYS_WARN(...) ::fable2::testlog::Record("WARN", __VA_ARGS__)
#define REXSYS_ERROR(...) ::fable2::testlog::Record("ERROR", __VA_ARGS__)
