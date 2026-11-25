#include "bus_monitor.h"
#include "../telemetry/diag_server.h"
#include "hvac_config.h"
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

  if (HvacConfigManager::load(this->hvac_cfg_)) {
    HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  }
#endif
}

void BusMonitor::set_baud(uint32_t baud) {
  this->hvac_cfg_.baud = baud;
#ifdef USE_ESP32
  HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
#endif
}

void BusMonitor::set_polarity(bool inv_rx, bool inv_tx) {
  this->hvac_cfg_.inv_rx = inv_rx ? 1 : 0;
  this->hvac_cfg_.inv_tx = inv_tx ? 1 : 0;
#ifdef USE_ESP32
  HvacConfigManager::apply_inversion(static_cast<int>(this->uart_port_), inv_rx, inv_tx);
  HvacConfigManager::save(this->hvac_cfg_);
#endif
}

void BusMonitor::set_parity(uint8_t parity) {
  this->hvac_cfg_.parity = parity;
#ifdef USE_ESP32
  HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
#endif
}

bool BusMonitor::reconfigure(const HvacProtocolConfig &cfg) {
  this->hvac_cfg_ = cfg;
#ifdef USE_ESP32
  bool ok = HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
  return ok;
#else
  return true;
#endif
}

bool BusMonitor::reconfigure(const std::string &recipe, uint8_t recipe_ver,
                             uint32_t baud, uint8_t parity, uint8_t stop_bits, uint8_t inv_rx,
                             uint8_t inv_tx, uint16_t poll_ms) {
  HvacProtocolConfig cfg = this->hvac_cfg_;
  cfg.set_recipe_name(recipe);
  cfg.recipe_ver = (recipe_ver != 0) ? recipe_ver : CURRENT_RECIPE_VER;
  cfg.baud = baud;
  cfg.parity = parity;
  cfg.stop_bits = stop_bits;
  cfg.inv_rx = inv_rx;
  cfg.inv_tx = inv_tx;
  cfg.poll_ms = poll_ms;
  return this->reconfigure(cfg);
}

bool BusMonitor::reconfigure(const std::string &driver, uint32_t baud,
                             uint8_t parity, uint8_t stop_bits, uint8_t inv_rx, uint8_t inv_tx,
                             uint16_t poll_ms, const std::string &slug, uint32_t cfg_crc) {
  (void) cfg_crc;
  std::string target_recipe = !slug.empty() ? slug : driver;
  return this->reconfigure(target_recipe, CURRENT_RECIPE_VER, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms);
}

void BusMonitor::reset_config() {
  HvacConfigManager::reset_defaults();
  this->hvac_cfg_ = HvacProtocolConfig{};
#ifdef USE_ESP32
  HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
#endif
}

void BusMonitor::poll() {
#ifdef USE_ESP32
  uint32_t now = millis();
  if (now - this->stats_.last_poll_ms < 250) {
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

BusLinkEvent BusMonitor::get_link_event() const {
  bool is_conn = (this->state_ == BusState::SYNCED_ACTIVE);
  bool pol_inv = (this->state_ == BusState::POLARITY_INVERTED || this->is_polarity_inverted());
  const char *status_str = bus_state_to_key(this->state_);
  const char *reason = status_str;

  if (this->state_ == BusState::CABLE_DISCONNECTED) {
    reason = this->disconnect_reason_;
    if (std::strcmp(this->disconnect_reason_, "timeout") == 0) {
      status_str = "timeout";
    }
  } else if (this->state_ == BusState::NOISY_OR_BAUD_FAULT) {
    reason = "framing_fault";
  } else if (this->state_ == BusState::SYNCED_ACTIVE) {
    reason = "active";
  }
  return {is_conn, pol_inv, reason, status_str};
}

void BusMonitor::notify_link_state_change() {
  if (this->state_ == BusState::BOOT_GRACE || !this->link_callback_) {
    return;
  }
  this->link_callback_(this->get_link_event());
}

void BusMonitor::loop(uint32_t boot_time_ms) {
  this->poll();

  uint32_t now = millis();
  uint32_t ref_boot = (this->init_time_ms_ > 0) ? this->init_time_ms_ : boot_time_ms;
  uint32_t uptime = (now >= ref_boot) ? (now - ref_boot) : now;
  BusState prev_state = this->state_;

  // Track pending transaction timeout
  if (this->tx_in_flight_ && (now - this->last_tx_ms_ >= timeouts::TRANSACTION_TIMEOUT_MS)) {
    this->tx_in_flight_ = false;
    this->consecutive_dropped_polls_++;
  }

  BusState candidate = BusState::BOOT_GRACE;

  // 1. Cold boot grace window: waiting for initial HVAC handshake
  if (uptime < timeouts::BOOT_HANDSHAKE_GRACE_MS && this->stats_.activity_count == 0) {
    if (this->errors_.break_detect > 0) {
      candidate = BusState::POLARITY_INVERTED;
    } else if (this->errors_.framing > BOOT_FRAMING_ERROR_LIMIT) {
      candidate = BusState::NOISY_OR_BAUD_FAULT;
    } else if (this->errors_.parity > PARITY_ERROR_LIMIT) {
      candidate = BusState::PARITY_ERROR;
    } else {
      candidate = BusState::BOOT_GRACE;
    }
  } else if (this->stats_.activity_count == 0) {
    // Grace period expired without any communication
    if (this->errors_.break_detect > 0) {
      candidate = BusState::POLARITY_INVERTED;
    } else if (this->errors_.framing > BOOT_FRAMING_ERROR_LIMIT) {
      candidate = BusState::NOISY_OR_BAUD_FAULT;
    } else if (this->errors_.parity > PARITY_ERROR_LIMIT) {
      candidate = BusState::PARITY_ERROR;
    } else {
      candidate = BusState::CABLE_DISCONNECTED;
      this->disconnect_reason_ = "bus_silent";
    }
  } else {
    // Activity was previously seen (activity_count > 0)
    bool silent = (now - this->stats_.last_activity_ms > timeouts::BUS_SILENT_THRESHOLD_MS);
    bool timeout = (this->consecutive_dropped_polls_ >= timeouts::CONSECUTIVE_DROPPED_POLLS_THRESHOLD);

    if (this->errors_.break_detect > 0 || this->is_polarity_inverted()) {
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
    } else if (silent) {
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
      } else if (now - this->fault_start_ms_ >= timeouts::FAULT_DEBOUNCE_MS) {
        this->state_ = candidate;
      }
    } else {
      this->state_ = candidate;
      this->pending_fault_state_ = candidate;
      this->fault_start_ms_ = now;
    }
  }

  if (this->state_ != prev_state) {
    this->notify_link_state_change();
  }
}

void BusMonitor::mark_activity() {
  this->stats_.last_activity_ms = millis();
  this->stats_.activity_count++;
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
    this->stats_.response_latency_ms = (now >= this->last_tx_ms_)
                                           ? static_cast<uint16_t>(now - this->last_tx_ms_)
                                           : 0;
  }
  this->consecutive_dropped_polls_ = 0;
  this->disconnect_reason_ = "active";

  if (!this->stats_.hvac_online) {
    this->stats_.hvac_online = true;
    uint16_t boot_latency = (now >= this->init_time_ms_)
                                ? static_cast<uint16_t>(now - this->init_time_ms_)
                                : 0;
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
    this->notify_link_state_change();
  }
}

void BusMonitor::snoop_tx(const uint8_t *data, size_t len) {
  this->mark_tx_activity();
  this->record_frame(BusDirection::TX, data, len);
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
  this->record_frame(BusDirection::RX, data, len);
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
  if (millis() < timeouts::BOOT_HANDSHAKE_GRACE_MS && this->stats_.activity_count == 0) {
    return false;
  }
  if (this->stats_.activity_count == 0) {
    return true;
  }
  if (this->state_ == BusState::CABLE_DISCONNECTED) {
    return true;
  }
  return (millis() - this->stats_.last_activity_ms > timeout_ms);
}

void BusMonitor::record_frame(BusDirection dir, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) {
    return;
  }

  BusFrame frame{};
  frame.timestamp_ms = millis();
  frame.dir = dir;
  frame.len = static_cast<uint8_t>(std::min(len, sizeof(frame.data)));
  std::memcpy(frame.data, data, frame.len);

  // 1. Add to rolling flight recorder history
  this->history_.push(frame);

  // 2. Add to pending queue for live streaming (ring buffer overwrite policy)
  this->pending_.push(frame);
}

static void format_frame(const BusFrame &f, char *dest, size_t max_len) {
  if (dest == nullptr || max_len < 16) {
    return;
  }
  const char *arrow = (f.dir == BusDirection::TX) ? "TX ->" : "RX <-";
  int offset = snprintf(dest, max_len, "[+%06.3fs] %s [%02uB] ",
                        f.timestamp_ms / 1000.0f, arrow, f.len);
  if (offset < 0 || (size_t)offset >= max_len) {
    dest[max_len - 1] = '\0';
    return;
  }

  for (size_t i = 0; i < f.len; i++) {
    if ((size_t)offset + 4 >= max_len) {
      break;
    }
    int written = snprintf(dest + offset, max_len - offset, "%02X ", f.data[i]);
    if (written < 0 || (size_t)(offset + written) >= max_len) {
      break;
    }
    offset += written;
  }

  if ((size_t)offset + 3 <= max_len) {
    dest[offset++] = '\r';
    dest[offset++] = '\n';
    dest[offset] = '\0';
  } else if (max_len > 0) {
    dest[max_len - 1] = '\0';
  }
}

void BusMonitor::drain_to(DiagServer &stream) {
  if (!stream.is_client_connected() || this->pending_.empty()) {
    return;
  }

  // Refresh watchdog as long as HVAC bus frames are actively streaming
  stream.kick_watchdog(10000);

  char buf[160];
  BusFrame f;
  while (this->pending_.pop(f)) {
    format_frame(f, buf, sizeof(buf));
    stream.send(buf);
  }
}

void BusMonitor::dump_history_to(DiagServer &stream) {
  if (!stream.is_client_connected() || this->history_.empty()) {
    return;
  }

  stream.send("--- [3/3] RECENT BUS ACTIVITY & FLIGHT RECORDER (Recent Frames) ---\r\n");
  char buf[160];
  for (size_t i = 0; i < this->history_.size(); i++) {
    format_frame(this->history_[i], buf, sizeof(buf));
    stream.send(buf);
  }
  stream.send("-------------------------------------------------------------------\r\n\r\n");
}

}  // namespace openhvac_core
}  // namespace esphome
