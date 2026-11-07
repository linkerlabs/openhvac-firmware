#include "openhvac_diag.h"
#include <cinttypes>
#include "esphome/core/log.h"

namespace esphome {
namespace openhvac_diag {

using namespace std;

static const char *const TAG = "openhvac.diag";

void OpenHVACDiag::setup() {
  this->boot_time_ = millis();
  this->last_bus_activity_ = millis();

#ifdef USE_ESP32
  // 1. Initialize or validate RTC memory
  if (rtc_store.magic != OPENHVAC_RTC_MAGIC) {
    rtc_store.magic = OPENHVAC_RTC_MAGIC;
    rtc_store.brownout_count = 0;
    rtc_store.boot_count = 0;
  }
  rtc_store.boot_count++;

  // 2. Decode the silicon reset reason
  esp_reset_reason_t reason = esp_reset_reason();
  switch (reason) {
    case ESP_RST_POWERON:   this->reset_reason_str_ = "Power On"; break;
    case ESP_RST_BROWNOUT:  
      this->reset_reason_str_ = "Supply Brownout"; 
      rtc_store.brownout_count++;
      break;
    case ESP_RST_TASK_WDT:  this->reset_reason_str_ = "Task Watchdog"; break;
    case ESP_RST_INT_WDT:   this->reset_reason_str_ = "Interrupt Watchdog"; break;
    case ESP_RST_PANIC:     this->reset_reason_str_ = "Software Crash (Panic)"; break;
    case ESP_RST_SW:        this->reset_reason_str_ = "Software Reboot"; break;
    default:                this->reset_reason_str_ = "Other (" + to_string(reason) + ")"; break;
  }

  // 3. Resolve hardware UART port dynamically from the ESPHome UART component
  if (this->uart_ != nullptr) {
    auto *idf_uart = static_cast<uart::IDFUARTComponent *>(this->uart_);
    this->uart_port_ = static_cast<uart_port_t>(idf_uart->get_hw_serial_number());
  }

  // 4. Ensure IDF driver ISR does not swallow framing, parity, or break errors
  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw != nullptr) {
    hw->int_ena.val &= ~(UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET);
  }
#endif

  // 5. Hook climate state callback for passive bus activity detection
  if (this->climate_ != nullptr) {
    this->climate_->add_on_state_callback([this](climate::Climate &) {
      this->mark_activity();
    });
  }

  // 6. Print unified OpenHVAC Diagnostic & Identity Banner
  this->dump_boot_banner();
}

void OpenHVACDiag::dump_boot_banner() {
  printf("\n"
R"(========================================================
  ____  _____  ______ _   _   _    ___     ___    ____  
 / __ \|  __ \|  ____| \ | | | |  | \ \   / / \  / ___| 
| |  | | |__) | |__  |  \| | | |__| |\ \ / / _ \| |     
| |  | |  ___/|  __| | . ` | |  __  | \ V / ___ \ |___  
 \____/|_|    |______|_|\__| |_|  |_|  \_/_/   \_\____| 
========================================================)"
"\n\n");

  ESP_LOGI(TAG, "Firmware Version : v%s (%s)", this->firmware_version_.c_str(), this->brand_.c_str());
  ESP_LOGI(TAG, "HVAC Integration : %s", this->get_hvac_lib_summary().c_str());
  ESP_LOGI(TAG, "Hardware Profile : %s (rev %s)", this->board_name_.c_str(), this->board_version_.c_str());
  ESP_LOGI(TAG, "Build Timestamp  : %s", __DATE__ " " __TIME__);
  ESP_LOGI(TAG, "ESP-IDF Core     : %s", esp_get_idf_version());
  ESP_LOGI(TAG, "Device Base MAC  : %s", get_mac_address_pretty().c_str());
  ESP_LOGI(TAG, "--------------------------------------------------------");
  ESP_LOGI(TAG, "Reset Reason     : %s", this->reset_reason_str_.c_str());
  ESP_LOGI(TAG, "Boot Cycle Count : %" PRIu32 " (Brownouts: %" PRIu32 ")",
           this->get_boot_count(), this->get_brownout_count());
  ESP_LOGI(TAG, "HVAC UART Bus    : Port %d (TX=%s | RX=%s)",
           (int)this->uart_port_, this->hvac_tx_pin_.c_str(), this->hvac_rx_pin_.c_str());
  ESP_LOGI(TAG, "Status Indicator : LED=%s", this->status_led_pin_.c_str());
  ESP_LOGI(TAG, "Rail Monitor ADC : ADC=%s", this->rail_adc_pin_.c_str());
  ESP_LOGI(TAG, "Factory Diag Port: TX=%s | RX=%s (115200 baud)",
           this->diag_tx_pin_.c_str(), this->diag_rx_pin_.c_str());
  ESP_LOGI(TAG, "========================================================");
}

void OpenHVACDiag::loop() {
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

void OpenHVACDiag::mark_activity() {
  this->last_bus_activity_ = millis();
  this->activity_count_++;
}

uint32_t OpenHVACDiag::get_boot_count() const {
#ifdef USE_ESP32
  return rtc_store.boot_count;
#else
  return 1;
#endif
}

uint32_t OpenHVACDiag::get_brownout_count() const {
#ifdef USE_ESP32
  return rtc_store.brownout_count;
#else
  return 0;
#endif
}

bool OpenHVACDiag::is_polarity_inverted() const {
  return (millis() - this->boot_time_ > 10000) &&
         (this->activity_count_ == 0) &&
         (this->break_detects_ > 0 || this->framing_errors_ > 5);
}

}  // namespace openhvac_diag
}  // namespace esphome
