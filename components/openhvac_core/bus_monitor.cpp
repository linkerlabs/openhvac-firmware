#include "bus_monitor.h"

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
  this->last_bus_activity_ = millis();

  // Ensure IDF driver ISR does not swallow framing, parity, or break errors
  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw != nullptr) {
    hw->int_ena.val &= ~(UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET);
  }
}
#endif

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

void BusMonitor::mark_activity() {
  this->last_bus_activity_ = millis();
  this->activity_count_++;
}

bool BusMonitor::is_bus_silent(uint32_t timeout_ms) const {
  return (millis() - this->last_bus_activity_ > timeout_ms);
}

bool BusMonitor::is_polarity_inverted(uint32_t boot_time_ms) const {
  return (millis() - boot_time_ms > 10000) &&
         (this->activity_count_ == 0) &&
         (this->break_detects_ > 0 || this->framing_errors_ > 5);
}

}  // namespace openhvac_core
}  // namespace esphome
