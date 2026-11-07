#include "openhvac_core.h"
#include <cinttypes>
#include <cstdlib>
#include "esphome/core/log.h"

namespace esphome {
namespace openhvac_core {

using namespace std;

static const char *const TAG = "openhvac.core";

void OpenHVACCore::init_hardware_identity() {
#ifdef USE_ESP32
  esp_err_t err = nvs_flash_init_partition("factory_cal");
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Dedicated 'factory_cal' partition not mounted (err=0x%x). Operating on compiled fallback.", err);
    this->identity_source_ = "Compiled Default (Fallback)";
    return;
  }

  nvs_handle_t handle;
  err = nvs_open_from_partition("factory_cal", "openhvac", NVS_READONLY, &handle);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Factory NVS namespace 'openhvac' not provisioned. Operating on compiled fallback.");
    this->identity_source_ = "Compiled Default (Fallback)";
    return;
  }

  char buf[32] = {0};
  size_t len = sizeof(buf);

  // 1. Read Board Model Identity
  if (nvs_get_str(handle, "board_name", buf, &len) == ESP_OK) {
    this->board_name_ = string(buf);
  }

  // 2. Read PCB Hardware Revision (u8 major, u8 minor)
  if (nvs_get_u8(handle, "board_rev_major", &this->board_rev_major_) != ESP_OK) {
    uint16_t hw_rev_raw = 0;
    if (nvs_get_u16(handle, "hw_rev", &hw_rev_raw) == ESP_OK) {
      this->board_rev_major_ = static_cast<uint8_t>(hw_rev_raw >> 8);
      this->board_rev_minor_ = static_cast<uint8_t>(hw_rev_raw & 0xFF);
    }
  } else {
    nvs_get_u8(handle, "board_rev_minor", &this->board_rev_minor_);
  }

  // 3. Read Manufacturing Batch
  len = sizeof(buf);
  if (nvs_get_str(handle, "mfg_batch", buf, &len) == ESP_OK) {
    this->mfg_batch_ = string(buf);
  }

  // 4. Read Factory Calibrated Vref (sanity check: 900mV - 1300mV)
  uint16_t vref = 0;
  if (nvs_get_u16(handle, "cal_vref", &vref) == ESP_OK) {
    if (vref >= 900 && vref <= 1300) {
      this->cal_vref_mv_ = vref;
    }
  }

  // 5. Read Precision Voltage Divider Ratio (u16 milliratio: 2000 = 2.000x)
  uint16_t div_milli = 0;
  if (nvs_get_u16(handle, "cal_divider", &div_milli) == ESP_OK) {
    if (div_milli >= 500 && div_milli <= 10000) {
      this->cal_divider_ = static_cast<float>(div_milli) / 1000.0f;
    }
  } else {
    len = sizeof(buf);
    if (nvs_get_str(handle, "cal_divider", buf, &len) == ESP_OK) {
      float ratio = strtof(buf, nullptr);
      if (ratio > 0.5f && ratio < 10.0f) {
        this->cal_divider_ = ratio;
      }
    }
  }

  // 6. Read Schema Version
  uint8_t schema = 0;
  if (nvs_get_u8(handle, "schema_version", &schema) == ESP_OK) {
    this->schema_version_ = schema;
  }

  nvs_close(handle);

  // 7. Resolve immutable hardware variant from Rainbow Table & CRC-verified Identity
  this->hw_ = &BoardResolver::get();
  this->board_rev_major_ = this->hw_->rev_major;
  this->board_rev_minor_ = this->hw_->rev_minor;
  this->identity_source_ = BoardResolver::get_source();

  const auto &id = BoardResolver::get_identity();
  char bbuf[16];
  snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  this->mfg_batch_ = string(bbuf);

  // Check for OTA firmware / major hardware profile mismatch
  if (this->board_name_ != this->compiled_board_name_ ||
      this->board_rev_major_ != this->compiled_rev_major_) {
    this->profile_mismatch_ = true;
    ESP_LOGE(TAG, "CRITICAL: Firmware target (%s Rev %u.x) does NOT match physical board (%s Rev %u.x)!",
             this->compiled_board_name_.c_str(), this->compiled_rev_major_,
             this->board_name_.c_str(), this->board_rev_major_);
  }
#endif
}

void OpenHVACCore::setup() {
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

  // 3. Resolve hardware identity from isolated factory partition (or fallback)
  this->init_hardware_identity();
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 3a. Configure dynamic peripherals from Rainbow Table
  pinMode(this->hw_->adc_pin, INPUT);
  if (this->hw_->shifter_en_pin >= 0) {
    pinMode(this->hw_->shifter_en_pin, OUTPUT);
    digitalWrite(this->hw_->shifter_en_pin, HIGH);
  }
  this->get_supply_voltage();

  // 4. Resolve hardware UART port dynamically from the ESPHome UART component
  if (this->uart_ != nullptr) {
    auto *idf_uart = static_cast<uart::IDFUARTComponent *>(this->uart_);
    this->uart_port_ = static_cast<uart_port_t>(idf_uart->get_hw_serial_number());
  }

  // 5. Ensure IDF driver ISR does not swallow framing, parity, or break errors
  uart_dev_t *hw = UART_LL_GET_HW(this->uart_port_);
  if (hw != nullptr) {
    hw->int_ena.val &= ~(UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET);
  }
#endif

  // 6. Hook climate state callback for passive bus activity detection
  if (this->climate_ != nullptr) {
    this->climate_->add_on_state_callback([this](climate::Climate &) {
      this->mark_activity();
    });
  }

  // 7. Print unified OpenHVAC Diagnostic & Identity Banner
  this->dump_boot_banner();
}

void OpenHVACCore::dump_boot_banner() {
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
  ESP_LOGI(TAG, "Build Tracking   : %s", this->get_build_summary().c_str());
  ESP_LOGI(TAG, "HVAC Integration : %s", this->get_hvac_lib_summary().c_str());
  if (this->hw_ != nullptr) {
    ESP_LOGI(TAG, "Hardware Variant : %s [%s] (ADC: GPIO%u | Divider: %.2f)",
             this->hw_->rev_name, this->hw_->hw_sku, this->hw_->adc_pin, this->hw_->divider_ratio);
    ESP_LOGI(TAG, "Power Topology   : %s (Acceptance: %.1fV - %.1fV | Current: %.2fV)",
             this->hw_->power_target_name, this->hw_->min_operating_v, this->hw_->max_operating_v, this->last_voltage_);
  } else {
    ESP_LOGI(TAG, "Hardware Profile : %s Rev %u.%u [%s]",
             this->board_name_.c_str(), this->board_rev_major_, this->board_rev_minor_, this->identity_source_.c_str());
  }
  if (this->profile_mismatch_) {
    ESP_LOGE(TAG, "MISMATCH ALERT   : Binary compiled for %s Rev %u.x!",
             this->compiled_board_name_.c_str(), this->compiled_rev_major_);
  }
  const auto &id = BoardResolver::get_identity();
  ESP_LOGI(TAG, "Silicon Identity : %s [CRC: 0x%04X] | Batch: %s | Variant: %u | Schema: v%u",
           this->identity_source_.c_str(), id.crc16, this->mfg_batch_.c_str(), id.hw_variant, id.schema_ver);
  ESP_LOGI(TAG, "Factory Calib    : Vref=%u mV | Divider=%.2f",
           this->cal_vref_mv_, this->cal_divider_);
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

void OpenHVACCore::loop() {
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

void OpenHVACCore::mark_activity() {
  this->last_bus_activity_ = millis();
  this->activity_count_++;
}

uint32_t OpenHVACCore::get_boot_count() const {
#ifdef USE_ESP32
  return rtc_store.boot_count;
#else
  return 1;
#endif
}

uint32_t OpenHVACCore::get_brownout_count() const {
#ifdef USE_ESP32
  return rtc_store.brownout_count;
#else
  return 0;
#endif
}

bool OpenHVACCore::is_polarity_inverted() const {
  return (millis() - this->boot_time_ > 10000) &&
         (this->activity_count_ == 0) &&
         (this->break_detects_ > 0 || this->framing_errors_ > 5);
}

float OpenHVACCore::get_supply_voltage() {
#ifdef USE_ESP32
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }
  uint32_t mv = analogReadMilliVolts(this->hw_->adc_pin);
  // Divider ratio is enforced by the BoardProfile in the Rainbow Table
  this->last_voltage_ = (static_cast<float>(mv) * this->hw_->divider_ratio) / 1000.0f;
  return this->last_voltage_;
#else
  return 3.3f;
#endif
}

const char *OpenHVACCore::get_power_health_summary() const {
  if (this->hw_ == nullptr) {
    return "Unknown";
  }
  float v = this->last_voltage_;
  if (v < 0.5f) {
    return "Disconnected / Unpowered";
  }
  if (v < this->hw_->min_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Brownout Risk (3.3V rail below 3.0V)"
        : "Undervoltage (HVAC line below 4.2V buck dropout)";
  }
  if (v > this->hw_->max_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Overvoltage (3.3V rail exceeds 3.6V limit)"
        : "Overvoltage (HVAC line exceeds 24.0V ceiling)";
  }
  return "Healthy";
}

bool OpenHVACCore::is_power_fault() const {
  if (this->hw_ == nullptr) {
    return false;
  }
  float v = this->last_voltage_;
  return (v > 0.5f) && (v < this->hw_->min_operating_v || v > this->hw_->max_operating_v);
}

}  // namespace openhvac_core
}  // namespace esphome
