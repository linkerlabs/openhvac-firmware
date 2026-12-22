#include "bus_monitor.h"
#include "hvac_config.h"
#include "../utils/timer_math.h"
#include "esphome/core/log.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

#ifdef USE_ESP32
#include <esp_attr.h>
#include <soc/uart_struct.h>
#include <hal/uart_ll.h>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac_bus";

#ifdef USE_ESP32
void BusMonitor::init(uart_port_t port) {
  this->uart_port_ = port;
  this->stats_.last_activity_ms = millis();

  // Ensure IDF driver does not swallow framing, parity, or break errors
  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw != nullptr) {
    hw->int_ena.val &= ~(UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET);
  }
}
#endif

void BusMonitor::setup() {
  this->init_time_ms_ = millis();
#ifdef USE_ESP32
  this->init(this->uart_port_);
#endif
  this->load_recipe();
}

void BusMonitor::set_compiled_base(uint32_t baud, uint8_t parity, uint8_t stop_bits) {
  this->base_.baud = baud;
  this->base_.parity = parity;
  this->base_.stop_bits = stop_bits;
  this->base_.inv_rx = 0;
  this->base_.inv_tx = 0;
  this->effective_ = merge_recipe(this->base_, this->active_);
}

void BusMonitor::apply_live() {
#ifdef USE_ESP32
  HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->effective_);
#endif
}

bool BusMonitor::load_recipe() {
  HvacRecipeRecord rec{};
  size_t len = 0;
  if (!this->store().read(rec, len)) {
    return false;
  }
  HvacRecipeOverride ovr;
  if (!deserialize_recipe_record(rec, len, this->brand_tag_, ovr)) {
    ESP_LOGW(TAG, "Ignoring stored HVAC recipe (ver=%u, size=%u): not valid for this brand",
             (unsigned) rec.recipe_ver, (unsigned) len);
    return false;
  }
  this->active_ = ovr;
  this->effective_ = merge_recipe(this->base_, this->active_);
  this->apply_live();
  ESP_LOGI(TAG, "Loaded HVAC recipe '%s' (ovr=0x%02X)", this->active_.recipe.c_str(), (unsigned) this->active_.mask);
  return true;
}

bool BusMonitor::apply_recipe(const std::string &recipe, uint8_t overrides_ha_mask, uint32_t baud, uint8_t parity,
                              uint8_t stop_bits, bool inv_rx, bool inv_tx) {
  const char *reason = validate_recipe_request(recipe, overrides_ha_mask);
  if (reason != nullptr) {
    ESP_LOGW(TAG, "Rejected HVAC recipe request: %s", reason);
    return false;
  }

  HvacRecipeOverride ovr;
  ovr.recipe = recipe;
  ovr.mask = overrides_ha_mask;
  ovr.values.baud = baud;
  ovr.values.parity = parity;
  ovr.values.stop_bits = stop_bits;
  ovr.values.inv_rx = inv_rx ? 1 : 0;
  ovr.values.inv_tx = inv_tx ? 1 : 0;

  this->active_ = ovr;
  this->effective_ = merge_recipe(this->base_, this->active_);
  this->apply_live();
  const bool persisted = this->store().write(serialize_recipe_record(this->active_, this->base_, this->brand_tag_));
  if (this->recipe_changed_callback_) {
    this->recipe_changed_callback_(RecipeChangeSource::SERVICE, persisted);
  }
  return persisted;
}

bool BusMonitor::reset_config() {
  const bool persisted = this->store().erase();
  this->active_ = HvacRecipeOverride{};
  this->effective_ = this->base_;
  this->apply_live();
  if (this->recipe_changed_callback_) {
    this->recipe_changed_callback_(RecipeChangeSource::RESET, persisted);
  }
  return persisted;
}

bool BusMonitor::erase_recipe_of_other_brand() {
  HvacRecipeRecord rec{};
  size_t len = 0;
  if (!this->store().read(rec, len) || !recipe_record_is_foreign(rec, len, this->brand_tag_)) {
    return false;  // nothing saved, or the saved recipe belongs to this brand (e.g. applied from HA during the trial)
  }
  // Mismatched records were never applied (load_recipe), so the running profile is already the compiled base.
  return this->store().erase();
}

void BusMonitor::poll() {
#ifdef USE_ESP32
  uint32_t now = millis();
  if (!has_elapsed(now, this->stats_.last_poll_ms, 250)) {
    return;
  }
  this->stats_.last_poll_ms = now;

  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw == nullptr) {
    return;
  }

  uint32_t raw_flags = uart_ll_get_intraw_mask(hw);

  if (raw_flags & UART_INTR_FRAM_ERR) {
    this->errors_.framing++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_FRAM_ERR);
  }
  if (raw_flags & UART_INTR_PARITY_ERR) {
    this->errors_.parity++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_PARITY_ERR);
  }
  if (raw_flags & UART_INTR_BRK_DET) {
    this->errors_.break_detect++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_BRK_DET);
  }
  if (raw_flags & UART_INTR_RXFIFO_OVF) {
    this->errors_.fifo_overflow++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_RXFIFO_OVF);
  }
#endif
}

namespace {
constexpr uint32_t BOOT_FRAMING_ERROR_LIMIT = 5;
constexpr uint32_t ACTIVE_FRAMING_ERROR_LIMIT = 10;
constexpr uint32_t PARITY_ERROR_LIMIT = 5;
}  // namespace

const char *bus_state_to_string(BusState state) {
  switch (state) {
    case BusState::BOOT_GRACE:          return "Boot Grace";
    case BusState::SYNCED_ACTIVE:       return "Synchronized Active";
    case BusState::CABLE_DISCONNECTED:  return "Cable Disconnected";
    case BusState::POLARITY_INVERTED:   return "Polarity Inverted";
    case BusState::NOISY_OR_BAUD_FAULT: return "Baud or Noise Fault";
    case BusState::PARITY_ERROR:        return "Parity Error";
    case BusState::PROTOCOL_MISMATCH:   return "Protocol Mismatch";
    default:                            return "Unknown";
  }
}

const char *bus_state_to_key(BusState state) {
  switch (state) {
    case BusState::BOOT_GRACE:          return "boot_grace";
    case BusState::SYNCED_ACTIVE:       return "synced";
    case BusState::CABLE_DISCONNECTED:  return "cable_disconnected";
    case BusState::POLARITY_INVERTED:   return "polarity_inverted";
    case BusState::NOISY_OR_BAUD_FAULT: return "noisy";
    case BusState::PARITY_ERROR:        return "parity_error";
    case BusState::PROTOCOL_MISMATCH:   return "protocol_mismatch";
    default:                            return "unknown";
  }
}

BusSnapshot BusMonitor::snapshot() const {
  BusSnapshot s;
  s.state = this->state_;
  s.hvac_online = this->is_hvac_online();
  s.polarity_fault = this->is_polarity_fault();
  s.latency_ms = this->get_response_latency_ms();
  s.framing_errors = this->get_framing_errors();
  s.parity_errors = this->get_parity_errors();
  s.fifo_overflows = this->get_fifo_overflows();
  s.break_detects = this->get_break_detects();
  s.recipe_id = this->get_recipe_id().c_str();
  s.recipe_src = this->get_recipe_source();
  s.recipe_ovr = this->get_recipe_override_mask();
  s.uart_cfg = this->get_uart_cfg_flags();
  s.baud = this->get_effective_baud();
  s.uart_port = static_cast<int8_t>(this->get_uart_port());
  return s;
}

BusStatusEvent BusMonitor::get_status_event() const {
  const char *status_str = bus_state_to_key(this->state_);
  const char *reason = status_str;

  if (this->state_ == BusState::CABLE_DISCONNECTED) {
    reason = this->disconnect_reason_;  // "bus_silent" or "timeout": the status stays cable_disconnected
  } else if (this->state_ == BusState::NOISY_OR_BAUD_FAULT) {
    reason = "framing_fault";
  } else if (this->state_ == BusState::SYNCED_ACTIVE) {
    reason = "active";
  }
  BusStatusEvent e;
  e.status = status_str;
  e.hvac_online = this->is_hvac_online();
  e.latency_ms = this->get_response_latency_ms();
  e.reason = reason;
  return e;
}

void BusMonitor::notify_status_change() {
  if (this->state_ == BusState::BOOT_GRACE || !this->status_callback_) {
    return;
  }
  this->status_callback_(this->get_status_event());
}

// Error checks shared by both pre-activity windows. Returns BOOT_GRACE when no error limit is exceeded.
BusState BusMonitor::classify_pre_activity_fault() const {
  if (this->errors_.break_detect > 0) {
    return BusState::POLARITY_INVERTED;
  }
  if (this->errors_.framing > BOOT_FRAMING_ERROR_LIMIT) {
    return BusState::NOISY_OR_BAUD_FAULT;
  }
  if (this->errors_.parity > PARITY_ERROR_LIMIT) {
    return BusState::PARITY_ERROR;
  }
  return BusState::BOOT_GRACE;
}

void BusMonitor::loop(uint32_t boot_time_ms) {
  this->poll();

  uint32_t now = millis();
  uint32_t ref_boot = (this->init_time_ms_ > 0) ? this->init_time_ms_ : boot_time_ms;
  uint32_t uptime = elapsed_ms(now, ref_boot);
  if (uptime >= timeouts::BOOT_HANDSHAKE_GRACE_MS) {
    this->boot_grace_over_ = true;
  }
  BusState prev_state = this->state_;

  // Track pending transaction timeout
  if (this->tx_in_flight_ && has_elapsed(now, this->last_tx_ms_, timeouts::TRANSACTION_TIMEOUT_MS)) {
    this->tx_in_flight_ = false;
    this->consecutive_dropped_polls_++;
  }

  BusState candidate = BusState::BOOT_GRACE;

  // 1. No activity yet: shared error checks; only the fallback differs
  //    (cold boot grace window vs. grace expired without any communication)
  if (this->stats_.activity_count == 0) {
    const bool in_grace = !this->boot_grace_over_;
    candidate = this->classify_pre_activity_fault();
    if (candidate == BusState::BOOT_GRACE && !in_grace) {
      candidate = BusState::CABLE_DISCONNECTED;
      this->disconnect_reason_ = "bus_silent";
    }
  } else {
    // Activity was previously seen (activity_count > 0)
    this->bus_silent_ |= elapsed_ms(now, this->stats_.last_activity_ms) > timeouts::BUS_SILENT_THRESHOLD_MS;
    bool timeout = (this->consecutive_dropped_polls_ >= timeouts::CONSECUTIVE_DROPPED_POLLS_THRESHOLD);

    if (this->errors_.break_detect > 0) {
      candidate = BusState::POLARITY_INVERTED;
    } else if (this->errors_.framing > ACTIVE_FRAMING_ERROR_LIMIT) {
      candidate = BusState::NOISY_OR_BAUD_FAULT;
    } else if (this->errors_.parity > PARITY_ERROR_LIMIT) {
      candidate = BusState::PARITY_ERROR;
    } else if (this->protocol_mismatch_) {
      candidate = BusState::PROTOCOL_MISMATCH;
    } else if (timeout) {
      candidate = BusState::CABLE_DISCONNECTED;
      this->disconnect_reason_ = "timeout";
    } else if (this->bus_silent_) {
      candidate = BusState::CABLE_DISCONNECTED;
      this->disconnect_reason_ = "bus_silent";
    } else {
      candidate = BusState::SYNCED_ACTIVE;
      this->disconnect_reason_ = "active";
    }
  }

  // 2. Debounce transitions from SYNCED_ACTIVE into fault states
  if (candidate == BusState::SYNCED_ACTIVE || candidate == BusState::BOOT_GRACE) {
    this->state_ = candidate;
    this->fault_start_ms_ = 0;
    this->pending_fault_state_ = candidate;
  } else {
    if (this->state_ == BusState::SYNCED_ACTIVE) {
      if (this->pending_fault_state_ != candidate) {
        this->pending_fault_state_ = candidate;
        this->fault_start_ms_ = now;
      } else if (has_elapsed(now, this->fault_start_ms_, timeouts::FAULT_DEBOUNCE_MS)) {
        this->state_ = candidate;
      }
    } else {
      this->state_ = candidate;
      this->pending_fault_state_ = candidate;
      this->fault_start_ms_ = now;
    }
  }

  if (this->state_ != prev_state) {
    this->notify_status_change();
  }
}

void BusMonitor::mark_activity() {
  this->stats_.last_activity_ms = millis();
  this->stats_.activity_count++;
  this->bus_silent_ = false;
}

void BusMonitor::mark_tx_activity() {
  uint32_t now = millis();
  if (this->tx_in_flight_) {
    this->consecutive_dropped_polls_++;
  }
  this->tx_in_flight_ = true;
  this->last_tx_ms_ = now;
}

void BusMonitor::mark_rx_activity() {
  uint32_t now = millis();
  if (this->tx_in_flight_) {
    this->tx_in_flight_ = false;
    this->stats_.response_latency_ms = static_cast<uint16_t>(elapsed_ms(now, this->last_tx_ms_));
  }
  this->consecutive_dropped_polls_ = 0;
  this->disconnect_reason_ = "active";

  if (!this->stats_.hvac_online) {
    this->stats_.hvac_online = true;
    uint16_t boot_latency = static_cast<uint16_t>(elapsed_ms(now, this->init_time_ms_));
    if (this->stats_.response_latency_ms == 0) {
      this->stats_.response_latency_ms = boot_latency;
    }
    if (this->hvac_online_callback_) {
      HvacOnlineEvent ev{
          .boot_latency_ms = boot_latency,
          .uart_port = static_cast<int>(this->uart_port_),
          .sync_byte = this->stats_.sync_byte,
      };
      this->hvac_online_callback_(ev);
    }
  }
  this->mark_activity();
  BusState prev = this->state_;
  this->state_ = BusState::SYNCED_ACTIVE;
  this->pending_fault_state_ = BusState::SYNCED_ACTIVE;
  this->fault_start_ms_ = 0;
  if (this->state_ != prev) {
    this->notify_status_change();
  }
}

void BusMonitor::snoop_tx(const uint8_t *data, size_t len) {
  this->mark_tx_activity();
  if (this->frame_callback_) {
    BusFrameEvent ev{
        .timestamp_ms = millis(),
        .dir = BusDirection::TX,
        .data = data,
        .len = len,
    };
    this->frame_callback_(ev);
  }
}

void BusMonitor::snoop_rx(const uint8_t *data, size_t len) {
  this->mark_rx_activity();
  if (this->frame_callback_) {
    BusFrameEvent ev{
        .timestamp_ms = millis(),
        .dir = BusDirection::RX,
        .data = data,
        .len = len,
    };
    this->frame_callback_(ev);
  }
}

bool BusMonitor::is_bus_silent(uint32_t timeout_ms) const {
  if (!this->boot_grace_over_ && millis() < timeouts::BOOT_HANDSHAKE_GRACE_MS && this->stats_.activity_count == 0) {
    return false;
  }
  if (this->stats_.activity_count == 0) {
    return true;
  }
  if (this->state_ == BusState::CABLE_DISCONNECTED) {
    return true;
  }
  return elapsed_ms(millis(), this->stats_.last_activity_ms) > timeout_ms;
}

}  // namespace openhvac_core
}  // namespace esphome
