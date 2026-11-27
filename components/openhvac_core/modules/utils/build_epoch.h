#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

/// Converts compiler __DATE__ ("Mmm dd yyyy") and __TIME__ ("hh:mm:ss")
/// into a Unix epoch timestamp at compile time with zero runtime or cache overhead.
constexpr uint32_t parse_build_epoch(const char *date, const char *time) {
  if (!date || !time) return 0;
  uint32_t month = 1;
  if (date[0] == 'J' && date[1] == 'a' && date[2] == 'n') month = 1;
  else if (date[0] == 'F' && date[1] == 'e' && date[2] == 'b') month = 2;
  else if (date[0] == 'M' && date[1] == 'a' && date[2] == 'r') month = 3;
  else if (date[0] == 'A' && date[1] == 'p' && date[2] == 'r') month = 4;
  else if (date[0] == 'M' && date[1] == 'a' && date[2] == 'y') month = 5;
  else if (date[0] == 'J' && date[1] == 'u' && date[2] == 'n') month = 6;
  else if (date[0] == 'J' && date[1] == 'u' && date[2] == 'l') month = 7;
  else if (date[0] == 'A' && date[1] == 'u' && date[2] == 'g') month = 8;
  else if (date[0] == 'S' && date[1] == 'e' && date[2] == 'p') month = 9;
  else if (date[0] == 'O' && date[1] == 'c' && date[2] == 't') month = 10;
  else if (date[0] == 'N' && date[1] == 'o' && date[2] == 'v') month = 11;
  else if (date[0] == 'D' && date[1] == 'e' && date[2] == 'c') month = 12;

  uint32_t day = (date[4] == ' ' ? 0 : static_cast<uint32_t>(date[4] - '0') * 10) +
                 static_cast<uint32_t>(date[5] - '0');
  uint32_t year = static_cast<uint32_t>(date[7] - '0') * 1000 +
                  static_cast<uint32_t>(date[8] - '0') * 100 +
                  static_cast<uint32_t>(date[9] - '0') * 10 +
                  static_cast<uint32_t>(date[10] - '0');

  uint32_t hour = static_cast<uint32_t>(time[0] - '0') * 10 + static_cast<uint32_t>(time[1] - '0');
  uint32_t min = static_cast<uint32_t>(time[3] - '0') * 10 + static_cast<uint32_t>(time[4] - '0');
  uint32_t sec = static_cast<uint32_t>(time[6] - '0') * 10 + static_cast<uint32_t>(time[7] - '0');

  int32_t y = static_cast<int32_t>(year) - (month <= 2 ? 1 : 0);
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  uint32_t yoe = static_cast<uint32_t>(y - era * 400);
  uint32_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int32_t days = era * 146097 + static_cast<int32_t>(doe) - 719468;

  return static_cast<uint32_t>(days) * 86400U + hour * 3600U + min * 60U + sec;
}

}  // namespace openhvac_core
}  // namespace esphome
