#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace openhvac_test {

struct LogEntry {
  std::string level;
  std::string tag;
  std::string message;
};

inline std::vector<LogEntry> g_captured_logs;
inline bool g_log_to_stdout = false;

inline void clear_captured_logs() {
  g_captured_logs.clear();
}

inline void log_capture(const char *level, const char *tag, const char *format, ...) {
  char buf[512];
  va_list args;
  va_start(args, format);
  vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);

  g_captured_logs.push_back({level ? level : "", tag ? tag : "", buf});

  if (g_log_to_stdout) {
    std::printf("[%s][%s]: %s\n", level ? level : "LOG", tag ? tag : "", buf);
  }
}

}  // namespace openhvac_test

#define ESP_LOGE(tag, ...) ::openhvac_test::log_capture("E", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) ::openhvac_test::log_capture("W", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) ::openhvac_test::log_capture("I", tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) ::openhvac_test::log_capture("D", tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) ::openhvac_test::log_capture("V", tag, __VA_ARGS__)
#define ESP_LOGCONFIG(tag, ...) ::openhvac_test::log_capture("C", tag, __VA_ARGS__)
