#include "bus_monitor.h"
#include "diag_server.h"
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
#ifdef USE_ESP32
  this->hvac_cfg_.baud = baud;
  HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
#endif
}

void BusMonitor::set_polarity(bool inv_rx, bool inv_tx) {
#ifdef USE_ESP32
  this->hvac_cfg_.inv_rx = inv_rx ? 1 : 0;
  this->hvac_cfg_.inv_tx = inv_tx ? 1 : 0;
  HvacConfigManager::apply_inversion(static_cast<int>(this->uart_port_), inv_rx, inv_tx);
  HvacConfigManager::save(this->hvac_cfg_);
#endif
}

void BusMonitor::set_parity(uint8_t parity) {
#ifdef USE_ESP32
  this->hvac_cfg_.parity = parity;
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

const char *bus_state_to_string(BusState state) {
  switch (state) {
    case BusState::BOOT_GRACE:             return "Boot Grace";
    case BusState::SYNCED_ACTIVE:          return "Synchronized Active";
    case BusState::AUTO_HEALING_POLARITY:  return "Auto-Healing Polarity";
    case BusState::CABLE_DISCONNECTED:     return "Cable Disconnected";
    default:                               return "Unknown";
  }
}

void BusMonitor::loop(uint32_t boot_time_ms) {
  this->poll();

#ifdef USE_ESP32
  // Dynamic polarity self-healing watchdog (autonomously solves inverted HVAC lines e.g. Hisense)
  if (!this->auto_invert_tested_ && this->is_polarity_inverted(boot_time_ms)) {
    this->auto_invert_tested_ = true;
    this->state_ = BusState::AUTO_HEALING_POLARITY;
    ESP_LOGW("openhvac.bus", "AUTONOMOUS PROBE: Excessive framing errors detected on bus. Toggling UART polarity...");
    HvacConfigManager::apply_inversion(static_cast<int>(this->uart_port_), true, true);
    this->hvac_cfg_.inv_rx = 1;
    this->hvac_cfg_.inv_tx = 1;
    HvacConfigManager::save(this->hvac_cfg_);
    return;
  }
#endif

  if (this->stats_.activity_count > 0 && !this->is_bus_silent()) {
    this->state_ = BusState::SYNCED_ACTIVE;
  } else if (this->is_bus_silent()) {
    this->state_ = BusState::CABLE_DISCONNECTED;
  } else {
    this->state_ = BusState::BOOT_GRACE;
  }
}

void BusMonitor::mark_activity() {
  this->stats_.last_activity_ms = millis();
  this->stats_.activity_count++;
}

void BusMonitor::mark_rx_activity() {
  if (!this->stats_.hvac_online) {
    this->stats_.hvac_online = true;
    uint32_t now = millis();
    this->stats_.response_latency_ms = (now >= this->init_time_ms_)
                                           ? static_cast<uint16_t>(now - this->init_time_ms_)
                                           : 0;
    if (this->hvac_online_callback_) {
      HvacOnlineEvent ev{
          .boot_latency_ms = this->stats_.response_latency_ms,
          .uart_port = static_cast<int>(this->uart_port_),
          .sync_byte = this->stats_.sync_byte,
      };
      this->hvac_online_callback_(ev);
    }
  }
  this->mark_activity();
}

void BusMonitor::snoop_tx(const uint8_t *data, size_t len) {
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
  // Grace period for initial HVAC handshake bootstrap after cold boot (first 30s)
  if (millis() < timeouts::BOOT_HANDSHAKE_GRACE_MS && this->stats_.activity_count == 0) {
    return false;
  }
  return (millis() - this->stats_.last_activity_ms > timeout_ms);
}

bool evaluate_polarity_inversion(uint32_t now_ms, uint32_t boot_time_ms, uint32_t grace_period_ms,
                                 uint32_t activity_count, const UartErrorCounters &errors) {
  return (now_ms - boot_time_ms > grace_period_ms) &&
         (activity_count == 0) &&
         (errors.break_detect > 0 || errors.framing > 5);
}

bool BusMonitor::is_polarity_inverted(uint32_t boot_time_ms, uint32_t grace_period_ms) const {
  return evaluate_polarity_inversion(millis(), boot_time_ms, grace_period_ms,
                                     this->stats_.activity_count, this->errors_);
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
