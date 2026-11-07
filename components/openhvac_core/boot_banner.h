#pragma once

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class DiagStream;

class BootBanner {
 public:
  static void dump(const OpenHVACCore &core, DiagStream *tcp_stream = nullptr);
};

}  // namespace openhvac_core
}  // namespace esphome
