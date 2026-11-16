#include "bus_monitor.h"
#include "diag_server.h"
#include "boot_banner.h"
#include "boot_diagnostics.h"
#include "hvac_config.h"
#include "../openhvac_core.h"
#include "esphome/core/log.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

#ifdef USE_ESP32
#include <esp_attr.h>
#include <soc/uart_struct.h>
#include <hal/uart_ll.h>
#include "esphome/components/uart/uart_component_esp_idf.h"
#endif

namespace esphome {
namespace openhvac_core {

#ifdef USE_ESP32
void BusMonitor::init(uart_port_t port) {
  this->uart_port_ = port;
  this->last_bus_activity_ = millis();

  // Ensure IDF driver does not swallow framing, parity, or break errors
  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw != nullptr) {
    hw->int_ena.val &= ~(UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET);
  }
}
#endif

void BusMonitor::setup(uart::UARTComponent *uart, OpenHVACCore *core) {
  this->core_ = core;
#ifdef USE_ESP32
  if (uart != nullptr) {
    auto *idf_uart = static_cast<uart::IDFUARTComponent *>(uart);
    this->init(static_cast<uart_port_t>(idf_uart->get_hw_serial_number()));

    if (HvacConfigManager::load(this->hvac_cfg_)) {
      HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
    }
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

bool BusMonitor::reconfigure(const std::string &recipe, uint8_t recipe_ver,
                             uint32_t baud, uint8_t parity, uint8_t stop_bits, uint8_t inv_rx,
                             uint8_t inv_tx, uint16_t poll_ms) {
  this->hvac_cfg_.set_recipe_name(recipe);
  this->hvac_cfg_.recipe_ver = (recipe_ver != 0) ? recipe_ver : CURRENT_RECIPE_VER;
  this->hvac_cfg_.baud = baud;
  this->hvac_cfg_.parity = parity;
  this->hvac_cfg_.stop_bits = stop_bits;
  this->hvac_cfg_.inv_rx = inv_rx;
  this->hvac_cfg_.inv_tx = inv_tx;
  this->hvac_cfg_.poll_ms = poll_ms;

#ifdef USE_ESP32
  bool ok = HvacConfigManager::apply_uart_hardware(static_cast<int>(this->uart_port_), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
  return ok;
#else
  return true;
#endif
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
  if (now - this->last_poll_ms_ < 250) {
    return;
  }
  this->last_poll_ms_ = now;

  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw == nullptr) {
    return;
  }

  uint32_t raw_flags = uart_ll_get_intraw_mask(hw);

  if (raw_flags & UART_INTR_FRAM_ERR) {
    this->framing_errors_++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_FRAM_ERR);
  }
  if (raw_flags & UART_INTR_PARITY_ERR) {
    this->parity_errors_++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_PARITY_ERR);
  }
  if (raw_flags & UART_INTR_BRK_DET) {
    this->break_detects_++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_BRK_DET);
  }
  if (raw_flags & UART_INTR_RXFIFO_OVF) {
    this->fifo_overflows_++;
    uart_ll_clr_intsts_mask(hw, UART_INTR_RXFIFO_OVF);
  }
#endif
}

const char *BusMonitor::get_state_name() const {
  switch (this->state_) {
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

  if (this->activity_count_ > 0 && !this->is_bus_silent()) {
    this->state_ = BusState::SYNCED_ACTIVE;
  } else if (this->is_bus_silent()) {
    this->state_ = BusState::CABLE_DISCONNECTED;
  } else {
    this->state_ = BusState::BOOT_GRACE;
  }
}

void BusMonitor::mark_activity() {
  this->last_bus_activity_ = millis();
  this->activity_count_++;
}

void BusMonitor::mark_rx_activity() {
  if (!g_boot_diag.ac_bus_detected) {
    if (record_ac_bus_detected(SystemLifecycle::get_boot_time())) {
      DiagServer *diag = (this->core_ != nullptr && this->core_->diag().is_client_connected())
                             ? &this->core_->diag()
                             : nullptr;
      if (this->core_ != nullptr) {
        BootBanner::dump_hvac_connected(*this->core_, diag);
      }
    }
  }
  this->mark_activity();
}

void BusMonitor::snoop_tx(const uint8_t *data, size_t len) {
  this->record_frame(BusDirection::TX, data, len);
  if (this->core_ != nullptr && this->core_->telemetry().is_verbose_debug()) {
    this->core_->telemetry().log_uart_frame("TX ->", data, len);
  }
}

void BusMonitor::snoop_rx(const uint8_t *data, size_t len) {
  this->mark_rx_activity();
  this->record_frame(BusDirection::RX, data, len);
  if (this->core_ != nullptr && this->core_->telemetry().is_verbose_debug()) {
    this->core_->telemetry().log_uart_frame("RX <-", data, len);
  }
}

bool BusMonitor::is_bus_silent(uint32_t timeout_ms) const {
  // Grace period for initial HVAC handshake bootstrap after cold boot (first 30s)
  if (millis() < timeouts::BOOT_HANDSHAKE_GRACE_MS && this->activity_count_ == 0) {
    return false;
  }
  return (millis() - this->last_bus_activity_ > timeout_ms);
}

bool BusMonitor::is_polarity_inverted(uint32_t boot_time_ms, uint32_t grace_period_ms) const {
  return (millis() - boot_time_ms > grace_period_ms) &&
         (this->activity_count_ == 0) &&
         (this->break_detects_ > 0 || this->framing_errors_ > 5);
}

void BusMonitor::record_frame(BusDirection dir, const uint8_t *data, size_t len) {
  if (dir == BusDirection::RX) {
    this->mark_activity();
  }
  if (data == nullptr || len == 0) {
    return;
  }

  BusFrame frame{};
  frame.timestamp_ms = millis();
  frame.dir = dir;
  frame.len = static_cast<uint8_t>(std::min(len, sizeof(frame.data)));
  std::memcpy(frame.data, data, frame.len);

  // 1. Add to rolling flight recorder history
  this->history_[this->history_head_] = frame;
  this->history_head_ = (this->history_head_ + 1) % MAX_SNIFFER_FRAMES;
  if (this->history_count_ < MAX_SNIFFER_FRAMES) {
    this->history_count_++;
  }

  // 2. Add to pending queue for live streaming (ring buffer overwrite policy)
  if (this->pending_count_ >= MAX_SNIFFER_FRAMES) {
    this->pending_read_ = (this->pending_read_ + 1) % MAX_SNIFFER_FRAMES;
    this->pending_count_--;
  }
  this->pending_[this->pending_write_] = frame;
  this->pending_write_ = (this->pending_write_ + 1) % MAX_SNIFFER_FRAMES;
  this->pending_count_++;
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
  if (!stream.is_client_connected() || this->pending_count_ == 0) {
    return;
  }

  // Refresh watchdog as long as HVAC bus frames are actively streaming
  stream.kick_watchdog(10000);

  char buf[160];
  while (this->pending_count_ > 0) {
    const BusFrame &f = this->pending_[this->pending_read_];
    format_frame(f, buf, sizeof(buf));
    stream.send(buf);

    this->pending_read_ = (this->pending_read_ + 1) % MAX_SNIFFER_FRAMES;
    this->pending_count_--;
  }
}

void BusMonitor::dump_history_to(DiagServer &stream) {
  if (!stream.is_client_connected() || this->history_count_ == 0) {
    return;
  }

  stream.send("--- [3/3] RECENT BUS ACTIVITY & FLIGHT RECORDER (Recent Frames) ---\r\n");
  char buf[160];
  size_t start = (this->history_head_ + MAX_SNIFFER_FRAMES - this->history_count_) % MAX_SNIFFER_FRAMES;
  for (size_t i = 0; i < this->history_count_; i++) {
    size_t idx = (start + i) % MAX_SNIFFER_FRAMES;
    format_frame(this->history_[idx], buf, sizeof(buf));
    stream.send(buf);
  }
  stream.send("-------------------------------------------------------------------\r\n\r\n");
}

}  // namespace openhvac_core
}  // namespace esphome
