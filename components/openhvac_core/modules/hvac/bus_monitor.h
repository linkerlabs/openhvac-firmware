#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <functional>
#include "esphome/core/hal.h"
#include "../../openhvac_config.h"
#include "hvac_config.h"
#include "bus_snapshot.h"
#include "../events/openhvac_events.h"

#ifdef USE_ESP32
#include <driver/uart.h>
#endif

namespace esphome {

namespace openhvac_core {

enum class BusState : uint8_t {
  BOOT_GRACE = 0,
  SYNCED_ACTIVE,
  CABLE_DISCONNECTED,
  POLARITY_INVERTED,
  NOISY_OR_BAUD_FAULT,
  PARITY_ERROR,
  PROTOCOL_MISMATCH
};

const char *bus_state_to_string(BusState state);
const char *bus_state_to_key(BusState state);

// Cohesive physical bus activity, sync, and timing telemetry
struct BusActivityStats {
  uint32_t last_activity_ms{0};
  uint32_t activity_count{0};
  uint32_t last_poll_ms{0};
  uint16_t response_latency_ms{0};
  bool hvac_online{false};
  uint8_t sync_byte{0};
};

// Hardware error counters
struct UartErrorCounters {
  uint32_t framing{0};
  uint32_t parity{0};
  uint32_t fifo_overflow{0};
  uint32_t break_detect{0};

  bool has_errors() const {
    return (framing | parity | fifo_overflow | break_detect) != 0;
  }
  void reset() { *this = {}; }
};

// Why the effective recipe changed (RecipeChangedEvent::source "service" / "reset"; "brand_switch" comes from the core).
enum class RecipeChangeSource : uint8_t { SERVICE, RESET };
using RecipeChangedCallback = std::function<void(RecipeChangeSource source, bool persisted)>;

class BusMonitor {
 public:
  BusMonitor() = default;

#ifdef USE_ESP32
  void init(uart_port_t port);
  uart_port_t get_uart_port() const { return this->uart_port_; }
#else
  int get_uart_port() const { return this->uart_port_; }
#endif
  void setup();
  void poll();
  // Cooperative main loop tick: collects hardware flags and evaluates bus health
  void loop(uint32_t boot_time_ms);

  // Event & Observation Subscriptions
  void set_frame_callback(BusFrameCallback cb) { this->frame_callback_ = std::move(cb); }
  // The single source of bus verdict / AC link changes (one call per state transition, never in boot grace).
  void set_status_callback(BusStatusCallback cb) { this->status_callback_ = std::move(cb); }
  // Called after apply_recipe() / reset_config() changed the effective recipe (UART already reconfigured).
  void set_recipe_changed_callback(RecipeChangedCallback cb) { this->recipe_changed_callback_ = std::move(cb); }
  void set_hvac_online_callback(HvacOnlineCallback cb) { this->hvac_online_callback_ = std::move(cb); }

  BusStatusEvent get_status_event() const;

  // Layered recipe configuration. The compiled brand profile is the immutable base.
  // Compiled base from the brand YAML (codegen). parity: 0 None, 1 Even, 2 Odd.
  void set_compiled_base(uint32_t baud, uint8_t parity, uint8_t stop_bits);
  // Brand slug the NVS record is tagged with (codegen; injected for testability).
  void set_brand(const std::string &brand) { this->brand_tag_ = hvac_brand_tag(brand); }
  // Storage seam (defaults to NVS).
  void set_recipe_store(HvacRecipeStore *store) { this->store_ = store; }

  // Loads the persisted record (if valid for this brand) and applies it. Called from setup().
  bool load_recipe();
  // Applies a model-specific override on top of the compiled base and persists one record.
  // overrides_ha_mask: bit0 baud, bit1 parity, bit2 stop_bits, bit3 inv_rx, bit4 inv_tx.
  // Rejects the whole call (returns false, changes nothing) on any invalid input; UART format
  // overrides (bits 0-2) are not supported yet.
  bool apply_recipe(const std::string &recipe, uint8_t overrides_ha_mask, uint32_t baud, uint8_t parity,
                    uint8_t stop_bits, bool inv_rx, bool inv_tx);
  // Erases the record and applies the compiled base live. Returns whether the erase of the record succeeded (the live
  // profile is the compiled base either way; the same value is `persisted` of the recipe_changed event).
  bool reset_config();
  // Erases a saved recipe that belongs to another brand (its brand tag differs from this brand's). A recipe saved for
  // this brand is kept. Returns true if a record was erased. The running profile is not touched: a foreign record is
  // never applied. Called once, when the image is committed (see BootReporter::on_image_committed).
  bool erase_recipe_of_other_brand();

  // Telemetry accessors
  const HvacProtocolConfig &get_config() const { return this->effective_; }  // effective profile
  const HvacProtocolConfig &get_base_config() const { return this->base_; }
  const std::string &get_recipe_id() const { return this->active_.recipe; }  // "" on base
  const char *get_recipe_source() const { return this->active_.mask != 0 ? "nvs" : "compiled"; }
  uint8_t get_recipe_override_mask() const { return this->active_.mask; }    // HA layout
  uint8_t get_uart_cfg_flags() const { return static_cast<uint8_t>(this->effective_.pack_flags() & 0x1Fu); }
  uint32_t get_effective_baud() const { return this->effective_.baud; }

  // Activity & Health
  void mark_activity();
  void mark_rx_activity();
  void mark_tx_activity();
  bool is_bus_silent(uint32_t timeout_ms = timeouts::BUS_SILENT_THRESHOLD_MS) const;
  uint8_t get_consecutive_dropped_polls() const { return this->consecutive_dropped_polls_; }
  const char *get_disconnect_reason() const { return this->disconnect_reason_; }

  // Sniffer & Snoop API
  void snoop_tx(const uint8_t *data, size_t len);
  void snoop_rx(const uint8_t *data, size_t len);

  // Hardware counters & Activity stats
  const UartErrorCounters &get_error_counters() const { return this->errors_; }
  // Host-test seam: lets SIL tests simulate hardware break/framing/parity errors.
  void set_error_counters_for_test(const UartErrorCounters &e) { this->errors_ = e; }
  const BusActivityStats &get_stats() const { return this->stats_; }
  uint32_t get_framing_errors() const { return this->errors_.framing; }
  uint32_t get_parity_errors() const { return this->errors_.parity; }
  uint32_t get_fifo_overflows() const { return this->errors_.fifo_overflow; }
  uint32_t get_break_detects() const { return this->errors_.break_detect; }
  uint32_t get_activity_count() const { return this->stats_.activity_count; }
  uint32_t get_last_bus_activity() const { return this->stats_.last_activity_ms; }
  bool is_hvac_online() const { return this->stats_.hvac_online; }
  uint16_t get_response_latency_ms() const { return this->stats_.response_latency_ms; }
  uint8_t get_sync_byte() const { return this->stats_.sync_byte; }
  void set_sync_byte(uint8_t byte) { this->stats_.sync_byte = byte; }

  // Plain value copy for telemetry / banner consumers
  BusSnapshot snapshot() const;

  BusState get_state() const { return this->state_; }
  const char *get_state_name() const { return bus_state_to_string(this->state_); }
  // True only when break-detect errors indicate swapped/inverted lines; a configured
  // inversion (recipe) is intended and never a fault.
  bool is_polarity_fault() const { return this->state_ == BusState::POLARITY_INVERTED; }
  bool is_bus_fault() const {
    return this->state_ == BusState::POLARITY_INVERTED ||
           this->state_ == BusState::NOISY_OR_BAUD_FAULT ||
           this->state_ == BusState::PROTOCOL_MISMATCH ||
           this->state_ == BusState::CABLE_DISCONNECTED;
  }
  void set_protocol_mismatch(bool mismatch) { this->protocol_mismatch_ = mismatch; }
  bool is_protocol_mismatch() const { return this->protocol_mismatch_; }

 private:
  HvacProtocolConfig base_{};
  HvacProtocolConfig effective_{};
  HvacRecipeOverride active_{};
  uint8_t brand_tag_{0};
  HvacRecipeStore *store_{nullptr};
  void apply_live();
  HvacRecipeStore &store() { return this->store_ != nullptr ? *this->store_ : HvacConfigManager::nvs_store(); }
  BusFrameCallback frame_callback_{nullptr};
  BusStatusCallback status_callback_{nullptr};
  RecipeChangedCallback recipe_changed_callback_{nullptr};
  HvacOnlineCallback hvac_online_callback_{nullptr};
  uint32_t init_time_ms_{0};

  void notify_status_change();
  BusState classify_pre_activity_fault() const;

#ifdef USE_ESP32
  uart_port_t uart_port_{UART_NUM_1};
#else
  int uart_port_{1};
#endif

  BusActivityStats stats_{};
  UartErrorCounters errors_{};
  BusState state_{BusState::BOOT_GRACE};
  bool protocol_mismatch_{false};
  uint32_t fault_start_ms_{0};
  // Latches against the millis() wrap (49.7 days): the boot grace never comes back, silence ends only with activity.
  bool boot_grace_over_{false};
  bool bus_silent_{false};
  BusState pending_fault_state_{BusState::BOOT_GRACE};
  bool tx_in_flight_{false};
  uint32_t last_tx_ms_{0};
  uint8_t consecutive_dropped_polls_{0};
  const char *disconnect_reason_{"active"};
};

}  // namespace openhvac_core
}  // namespace esphome
