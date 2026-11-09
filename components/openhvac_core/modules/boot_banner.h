#pragma once

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class DiagStream;

class BootBanner {
 public:
  static void dump(const OpenHVACCore &core, DiagStream *tcp_stream = nullptr);
  static void dump_wifi_connected(const OpenHVACCore &core, DiagStream *tcp_stream = nullptr);
  static void dump_hvac_connected(const OpenHVACCore &core, DiagStream *tcp_stream = nullptr);
  static void dump_health_telemetry(const OpenHVACCore &core, DiagStream *tcp_stream = nullptr, bool emit_log = true);
};

}  // namespace openhvac_core
}  // namespace esphome
