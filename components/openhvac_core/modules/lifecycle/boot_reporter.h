#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "../events/event_dispatcher.h"
#include "../hardware/hardware_identity.h"
#include "../hvac/bus_monitor.h"
#include "../platform_snapshot.h"
#include "../telemetry/device_boot.h"
#include "firmware_history.h"
#include "ota_slot_manager.h"
#include "system_lifecycle.h"

namespace esphome {
namespace openhvac_core {

/**
 * What this boot is and what Home Assistant and the console are told about it: the firmware history (what ran before, written
 * only once Home Assistant has the change), the boot verdicts and their lifecycle tokens, device_boot, [OPENHVAC:SLOTS], and
 * the recipe clean-up of a committed brand switch.
 *
 * Host tested (tests/cpp/test_boot_reporter.cpp): everything it needs from the platform comes through Ports.
 */
class BootReporter {
 public:
  struct Ports {
    EventDispatcher *events{nullptr};
    SystemLifecycle *lifecycle{nullptr};
    OtaSlotManager *ota{nullptr};
    BusMonitor *bus{nullptr};
    const HardwareIdentity *identity{nullptr};
    std::function<PlatformSnapshot()> snapshot;
    std::function<void(const char *, size_t)> emit_token;  // one machine-readable lifecycle line
    std::function<FirmwareIdentity()> running_image;
    std::function<uint32_t()> random32;
  };

  // Call first in setup(): every other method uses the ports.
  void bind(Ports ports) { this->ports_ = std::move(ports); }
  FirmwareHistory &history() { return this->history_; }

  // Setup phases, in this order: load (before the lifecycle's own setup, which needs image_is_new()), detect (after the other
  // slot was inspected), dispatch (after the subsystems are wired).
  void load_firmware_history();
  void detect_firmware_change();
  void dispatch_boot_verdicts();

  // [OPENHVAC:SLOTS]: first line at the end of setup() (settled), again whenever the kept inspection is overwritten.
  void tick_slots_token();
  void emit_slots_token();

  // device_boot: the provider writes the payload (a sequence of write_* groups, see telemetry/device_boot.h); the delivered
  // callback stamps the firmware history and clears the hand-over notes once Home Assistant has the change.
  void fill_device_boot(EventPayload &payload);
  void on_device_boot_delivered();

  void on_image_committed();

  bool image_is_new() const { return this->image_is_new_; }
  const FirmwareChange &boot_change() const { return this->boot_change_; }
  bool recipe_cleared() const { return this->recipe_cleared_; }

 private:
  void ensure_boot_id();

  Ports ports_{};
  FirmwareHistory history_{};
  FirmwareIdentity running_image_{};
  uint64_t stored_stamp_{0};         // NVS fw_history/last_sha; meaningful only when has_stored_stamp_
  bool has_stored_stamp_{false};
  bool image_is_new_{true};          // the history has not handled this image yet (see is_new_image_since_last_boot)
  FirmwareChange boot_change_{};
  bool recipe_cleared_{false};       // this boot's image commit erased a saved recipe of another brand
  BootId boot_id_{};                 // 16 hex chars, random per boot, RAM only (never NVS / RTC); empty until the first connect
  bool change_acknowledged_{false};  // device_boot was delivered at least once this boot: stamp written, notes cleared
  uint32_t slots_token_gen_{0};      // OtaSlotManager::other_slot_generation() last announced (0 = none yet)
};

}  // namespace openhvac_core
}  // namespace esphome
