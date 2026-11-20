#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <functional>
#include "openhvac_events.h"
#include "egress_debouncer.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

class EventDispatcher {
 public:
  EventDispatcher() = default;

  void setup(OpenHVACCore *core) { this->core_ = core; }
  void loop(uint32_t now);

  // Hook called when Home Assistant Native API client finishes TCP handshake
  void on_client_connected();

  // Typed Domain Event Dispatchers
  void dispatch_rollback(const OtaRollbackEvent &evt);
  void dispatch_stability_sealed(const char *slot, uint32_t uptime_s);
  void dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now = 0);
  void dispatch_bus_link(const BusLinkEvent &evt);
  void dispatch_profile_mismatch(const char *expected, const char *detected);

  // Status & Latch Accessors
  bool has_pending_rollback() const { return this->has_pending_rollback_; }
  bool has_pending_stability() const { return this->has_pending_stability_; }
  bool has_pending_power_fault() const { return this->power_fault_debouncer_.is_pending(); }
  void set_power_fault_cooldown(uint32_t ms) { this->power_fault_debouncer_.set_cooldown(ms); }
  OtaRollbackEvent get_pending_rollback() const {
    return {
        this->pending_failed_slot_.c_str(),
        this->pending_failed_ver_.c_str(),
        this->pending_reverted_slot_.c_str(),
        this->pending_reason_.c_str(),
        this->pending_rollback_count_,
    };
  }

#ifndef USE_ESP32
  // Host SIL Testing Hook
  using MockEventSink = std::function<void(const std::string &event, const std::map<std::string, std::string> &data)>;
  void set_mock_event_sink(MockEventSink sink) { this->mock_sink_ = std::move(sink); }
  void reset_state_for_test();
  void emit_event_for_test(const std::string &name, const std::map<std::string, std::string> &data = {}) {
    this->emit_event(name, data);
  }
#endif

 private:
  void emit_domain_event(OpenHvacEventType type, std::map<std::string, std::string> data = {});
  void emit_power_fault_domain_event(const PowerFaultEvent &evt);
  void emit_event(const std::string &event_name, const std::map<std::string, std::string> &data);
  bool is_api_connected() const;

  OpenHVACCore *core_{nullptr};

  // Latch for events that occur before Home Assistant completes TCP connection (e.g. boot rollback)
  bool has_pending_rollback_{false};
  std::string pending_failed_slot_{"ota_1"};
  std::string pending_failed_ver_{"unknown"};
  std::string pending_reverted_slot_{"ota_0"};
  std::string pending_reason_{"bootloop_detected"};
  uint32_t pending_rollback_count_{0};

  bool has_pending_stability_{false};
  std::string pending_stability_slot_{"ota_0"};
  uint32_t pending_stability_uptime_{30};

  // Modular egress rate-limiter & debouncer for power fault events (2.0s cooldown)
  EgressDebouncer<PowerFaultEvent> power_fault_debouncer_{2000};

  // Edge-trigger state filters (prevent duplicate spam)
  bool last_bus_connected_{false};
  bool last_polarity_inverted_{false};
  std::string last_bus_reason_{""};

#ifndef USE_ESP32
  MockEventSink mock_sink_{nullptr};
#endif
};

}  // namespace openhvac_core
}  // namespace esphome
