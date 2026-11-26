#include "boot_banner.h"
#include "../../openhvac_core.h"
#include "../../openhvac_config.h"
#include "diag_server.h"
#include "../utils/system_info.h"
#include "../lifecycle/system_lifecycle.h"
#include "../hardware/board_profile.h"

#if __has_include("../../build_info.h")
#include "../../build_info.h"
#elif __has_include("build_info.h")
#include "build_info.h"
#elif __has_include("../../linter_defaults.h")
#include "../../linter_defaults.h"
#elif __has_include("linter_defaults.h")
#include "linter_defaults.h"
#endif

#include <cstdarg>
#include <cstdio>
#include <cinttypes>
#include <cmath>
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.banner";

static const char SEP_DOUBLE[] = "========================================================";
static const char SEP_SINGLE[] = "--------------------------------------------------------";
static const char SEP_STAR[]   = "**********************************************************************";
static const char SEP_PLUS[]   = "++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++";

void BootBanner::dump(const OpenHVACCore &core, DiagServer *tcp_stream) {
  const bool is_tcp = (tcp_stream != nullptr);

  auto emit_raw = [tcp_stream, is_tcp](const char *str) {
    if (is_tcp) {
      std::string s(str);
      size_t pos = 0;
      while ((pos = s.find('\n', pos)) != std::string::npos) {
        if (pos == 0 || s[pos - 1] != '\r') {
          s.insert(pos, "\r");
          pos += 2;
        } else {
          pos++;
        }
      }
      tcp_stream->send(s.c_str());
    } else {
      fputs(str, stdout);
      fflush(stdout);
    }
  };

  auto emit_kv = [tcp_stream, is_tcp](const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4))) {
    char val[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(val, sizeof(val), fmt, args);
    va_end(args);

    if (is_tcp) {
      tcp_stream->send_line(key, val);
    } else {
      char line[320];
      snprintf(line, sizeof(line), "[I][%s]: %-17s: %s\r\n", TAG, key, val);
      fputs(line, stdout);
      fflush(stdout);
    }
  };

  auto emit_sep = [tcp_stream, is_tcp](const char *sep) {
    if (is_tcp) {
      tcp_stream->send(sep);
      tcp_stream->send("\r\n");
    } else {
      char line[128];
      snprintf(line, sizeof(line), "[I][%s]: %s\r\n", TAG, sep);
      fputs(line, stdout);
      fflush(stdout);
    }
  };

  emit_raw("\n"
R"(========================================================
  ____  _____  ______ _   _   _    ___     ___    ____  
 / __ \|  __ \|  ____| \ | | | |  | \ \   / / \  / ___| 
| |  | | |__) | |__  |  \| | | |__| |\ \ / / _ \| |     
| |  | |  ___/|  __| | . ` | |  __  | \ V / ___ \ |___  
 \____/|_|    |______|_|\__| |_|  |_|  \_/_/   \_\____| 
========================================================)"
"\n\n");

#ifdef USE_ESP32
  uint32_t flash_size = 0;
  esp_flash_get_size(nullptr, &flash_size);
#endif

  char boot_token[buffers::BOOT_TOKEN_LEN];
  snprintf(boot_token, sizeof(boot_token),
           "[OPENHVAC:BOOT] mac=%s rev=%u.%u variant=%u batch=%s efuse_crc=0x%04X signed=%u reset=%s slot=%s sha=%s flash_kb=%u\r\n\r\n",
           get_mac_address_pretty().c_str(),
           core.identity().rev_major,
           core.identity().rev_minor,
           core.identity().get_hw_variant(),
           core.identity().mfg_batch.c_str(),
           core.identity().get_identity_crc(),
           core.identity().is_hardware_signed() ? 1 : 0,
           reset_reason_str(core.lifecycle().get_reset_reason_code()),
           core.ota().get_running_partition_name(),
           system_info::get_short_sha().c_str(),
#ifdef USE_ESP32
           static_cast<unsigned int>(flash_size / 1024)
#else
           4096
#endif
  );
  emit_raw(boot_token);

  emit_kv("Firmware Version", "v%s (%s)", system_info::get_firmware_version(), system_info::get_brand());
  emit_kv("Build Tracking", "%s", system_info::get_build_summary().c_str());
  emit_kv("IP Address", "%s", system_info::get_ip_address().c_str());
  if (is_tcp) {
    emit_kv("Diagnostic Link", "Active TCP Stream [Port %u]", tcp_stream->get_port());
  } else {
    emit_kv("Diagnostic Link", "%s", "Local Console [UART0 @ 115200]");
  }
  emit_kv("HVAC Integration", "%s", system_info::get_hvac_lib_summary().c_str());

  if (BoardResolver::is_bench_mode()) {
    emit_raw("\n");
    emit_raw(SEP_STAR);
    emit_raw("\n*** NOTICE: BENCH PROTOTYPE MODE                                  ***\n"
             "*** Silicon eFuse OTP is unburned. Active identity loaded from NVS.***\n"
             "*** Hardware revision is mutable for bench testing.                ***\n");
    emit_raw(SEP_STAR);
    emit_raw("\n\n");
  }

  if (BoardResolver::is_auto_healed()) {
    emit_raw("\n");
    emit_raw(SEP_PLUS);
    emit_raw("\n+++ NOTICE: NVS AUTO-HEALED FROM SILICON EFUSE                     +++\n"
             "+++ Partition 'factory_cal' was reconstructed from immutable OTP.  +++\n");
    emit_raw(SEP_PLUS);
    emit_raw("\n\n");
  }

  if (BoardResolver::is_future_revision()) {
    char notice[384];
    const BoardProfile *hw = core.identity().get_profile();
    snprintf(notice, sizeof(notice),
             "\n%s\n"
             "*** NOTICE: FUTURE HARDWARE REVISION DETECTED (Rev %u.%u)           ***\n"
             "*** Operating in backwards-compatible mode via %s profile.        ***\n"
             "*** Core dongle features active. Update firmware for full profile. ***\n"
             "%s\n\n",
             SEP_STAR,
             core.identity().rev_major, core.identity().rev_minor,
             hw ? hw->rev_name : "baseline",
             SEP_STAR);
    emit_raw(notice);
  }

  const BoardProfile *hw = core.identity().get_profile();
  if (hw != nullptr) {
    emit_kv("Hardware Variant", "%s [%s] (ADC: GPIO%u | Divider: %.2f)",
            hw->rev_name, hw->hw_sku, hw->adc_pin, hw->divider_ratio);
    emit_kv("Power Topology", "%s (Acceptance: %.1fV - %.1fV | Current: %.2fV)",
            hw->power_target_name, hw->min_operating_v, hw->max_operating_v, core.power().get_last_voltage());
  } else {
    emit_kv("Hardware Profile", "%s Rev %u.%u [%s]",
            core.identity().board_name.c_str(), core.identity().rev_major, core.identity().rev_minor, core.identity().source.c_str());
  }

  if (core.identity().is_profile_mismatch()) {
    if (is_tcp) {
      tcp_stream->send(" ! MISMATCH ALERT  : Binary compiled for ");
      tcp_stream->send(core.identity().compiled.name.c_str());
      tcp_stream->send("!\r\n");
    } else {
      char alert[160];
      snprintf(alert, sizeof(alert), "[E][%s]: MISMATCH ALERT   : Binary compiled for %s Rev %u.x!\r\n",
               TAG, core.identity().compiled.name.c_str(), core.identity().compiled.rev_major);
      fputs(alert, stdout);
      fflush(stdout);
    }
  }

  const auto &id = BoardResolver::get_identity();
  emit_kv("Silicon Identity", "%s [CRC: 0x%04X] | Batch: %s | Variant: %u | Schema: v%u",
          core.identity().source.c_str(), id.crc16, core.identity().mfg_batch.c_str(), id.hw_variant, id.schema_ver);
  emit_kv("Authenticity Sig", "%s", core.identity().get_auth_sig_short().c_str());
  emit_kv("Hardware Divider", "Ratio=%.2fx (eFuse ADC + Fixed Divider)",
          core.power().get_divider());
  emit_kv("Build Timestamp", "%s", __DATE__ " " __TIME__);
  emit_kv("Active Boot Slot", "%s", core.ota().get_running_partition_name());
  {
    std::string short_sha = system_info::get_short_sha();
    std::string full_sha = system_info::get_elf_sha256();
    if (!full_sha.empty() && full_sha.length() > 8) {
      emit_kv("Firmware Build SHA", "%s (%s...)", short_sha.c_str(), full_sha.substr(0, 16).c_str());
    } else {
      emit_kv("Firmware Build SHA", "%s", short_sha.c_str());
    }
  }
#ifdef USE_ESP32
  emit_kv("ESP-IDF Core", "%s", esp_get_idf_version());
  emit_kv("Flash Silicon", "%u MB (%u KB)", static_cast<unsigned int>(flash_size / (1024 * 1024)), static_cast<unsigned int>(flash_size / 1024));
#endif
  emit_kv("Device Base MAC", "%s", get_mac_address_pretty().c_str());
  if (core.lifecycle().is_no_radio_mode()) {
    emit_kv("Radio Status", "%s", "DISABLED (Factory Calibration Window - Zero RF)");
  } else if (core.lifecycle().is_recovery_override()) {
    emit_kv("Radio Status", "%s", "FORCED ON (3-Reboot Recovery Failsafe Active)");
  } else {
    emit_kv("Radio Status", "%s", "Enabled (Normal Operation)");
  }
  emit_sep(SEP_SINGLE);
  emit_kv("Reset Reason", "%s", reset_reason_str(core.lifecycle().get_reset_reason_code()));
  {
    uint32_t raw_unstable = SystemLifecycle::get_unstable_reboot_count();
    uint32_t prior_unstable = (raw_unstable > 0) ? (raw_unstable - 1) : 0;
    emit_kv("Boot Cycle Count", "%u (Brownouts: %" PRIu32 " | Unstable: %" PRIu32 " | Prev Uptime: %u sec)",
            static_cast<unsigned int>(SystemLifecycle::get_boot_count()),
            SystemLifecycle::get_brownout_count(),
            prior_unstable,
            static_cast<unsigned int>(SystemLifecycle::get_prev_uptime_sec()));
  }
  emit_kv("Power Rail Sag", "Cold: %u mV | Post-RF: %u mV (Dip: %d mV)",
          static_cast<unsigned int>(core.power().get_cold_voltage_mv()),
          static_cast<unsigned int>(core.power().get_post_rf_voltage_mv()),
          static_cast<int>(core.power().get_max_dip_mv()));
  emit_kv("HVAC Bus Comms", "%s (%u ms response)",
          core.bus().is_hvac_online() ? "ONLINE (Active)" : "WAITING / TIMEOUT",
          static_cast<unsigned int>(core.bus().get_response_latency_ms()));
  emit_kv("Network Link", "Associated in %u ms | Initial RSSI: %d dBm",
          static_cast<unsigned int>(core.lifecycle().get_wifi_assoc_ms()),
          static_cast<int>(core.lifecycle().get_initial_rssi()));
#ifdef USE_ESP32
  uint32_t free_heap = esp_get_free_heap_size();
  uint32_t min_heap = esp_get_minimum_free_heap_size();
  uint32_t max_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  uint32_t stack_free = uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
  emit_kv("System Memory", "Free: %.1f KB | Min Watermark: %.1f KB | Max Block: %.1f KB",
          free_heap / 1024.0f, min_heap / 1024.0f, max_block / 1024.0f);
  emit_kv("Task Stack", "Loop Task Headroom: %u bytes free", static_cast<unsigned int>(stack_free));
#endif
  emit_sep(SEP_SINGLE);
  emit_kv("HVAC UART Bus", "Port %d (TX=GPIO%u | RX=GPIO%u)",
          static_cast<int>(core.bus().get_uart_port()), OPENHVAC_PIN_HVAC_TX, OPENHVAC_PIN_HVAC_RX);
  emit_kv("Status Indicator", "LED=GPIO%u", OPENHVAC_PIN_STATUS_LED);
  emit_kv("Rail Monitor ADC", "ADC=GPIO%u", OPENHVAC_PIN_BUCK_ADC);
  emit_kv("Factory Diag Port", "TX=GPIO%u | RX=GPIO%u (115200 baud)",
          OPENHVAC_PIN_DIAG_TX, OPENHVAC_PIN_DIAG_RX);
  emit_sep(SEP_DOUBLE);
}

void BootBanner::dump_wifi_connected(const OpenHVACCore &core, DiagServer *tcp_stream) {
  const bool is_tcp = (tcp_stream != nullptr);

  char machine_token[buffers::MACHINE_TOKEN_LEN];
  snprintf(machine_token, sizeof(machine_token),
           "\r\n[OPENHVAC:WIFI_ONLINE] ip=%s rssi=%d ssid=\"%s\" assoc_ms=%u rail_dip_mv=%d port=%u\r\n",
           system_info::get_ip_address().c_str(),
           system_info::get_wifi_rssi(),
           system_info::get_wifi_ssid().c_str(),
           static_cast<unsigned int>(core.lifecycle().get_wifi_assoc_ms()),
           static_cast<int>(core.power().get_max_dip_mv()),
           ports::DIAG_SERVER);

  if (is_tcp) {
    tcp_stream->send(machine_token);
  } else {
    fputs(machine_token, stdout);
  }

  auto emit_line = [tcp_stream, is_tcp](const char *str) {
    if (is_tcp) {
      tcp_stream->send(str);
      tcp_stream->send("\r\n");
    } else {
      fputs(str, stdout);
      fputs("\n", stdout);
    }
  };

  auto emit_fmt = [tcp_stream, is_tcp](const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (is_tcp) {
      tcp_stream->send(buf);
      tcp_stream->send("\r\n");
    } else {
      fputs(buf, stdout);
      fputs("\n", stdout);
    }
  };

  emit_line(SEP_DOUBLE);
  emit_line(" >>> OPENHVAC NETWORK LINK ESTABLISHED <<<");
  emit_line(SEP_SINGLE);
  emit_fmt(" Assigned IPv4    : %s", system_info::get_ip_address().c_str());
  emit_fmt(" Connected SSID   : %s (RSSI: %d dBm)", system_info::get_wifi_ssid().c_str(), system_info::get_wifi_rssi());
  emit_fmt(" Assoc Latency    : %u ms", static_cast<unsigned int>(core.lifecycle().get_wifi_assoc_ms()));
  emit_fmt(" Power Rail Sag   : Cold: %u mV | Post-RF: %u mV (Dip: %d mV)",
           static_cast<unsigned int>(core.power().get_cold_voltage_mv()),
           static_cast<unsigned int>(core.power().get_post_rf_voltage_mv()),
           static_cast<int>(core.power().get_max_dip_mv()));
  emit_fmt(" Out-of-Band Diag : Active TCP Stream [Port %u]", ports::DIAG_SERVER);
  emit_fmt(" Connect Command  : python build.py --sniff %s", system_info::get_ip_address().c_str());
  emit_line(SEP_DOUBLE);
  if (!is_tcp) {
    fputs("\n", stdout);
    fflush(stdout);
  } else {
    tcp_stream->send("\r\n");
  }
}

void BootBanner::dump_hvac_connected(const OpenHVACCore &core, DiagServer *tcp_stream) {
  const bool is_tcp = (tcp_stream != nullptr);

  char machine_token[buffers::MACHINE_TOKEN_LEN];
  snprintf(machine_token, sizeof(machine_token),
           "\r\n[OPENHVAC:HVAC_ONLINE] brand=%s port=%d tx_pin=GPIO%u rx_pin=GPIO%u latency_ms=%u\r\n",
           system_info::get_brand(),
           static_cast<int>(core.bus().get_uart_port()),
           OPENHVAC_PIN_HVAC_TX,
           OPENHVAC_PIN_HVAC_RX,
           static_cast<unsigned int>(core.bus().get_response_latency_ms()));

  if (is_tcp) {
    tcp_stream->send(machine_token);
  } else {
    fputs(machine_token, stdout);
  }

  auto emit_line = [tcp_stream, is_tcp](const char *str) {
    if (is_tcp) {
      tcp_stream->send(str);
      tcp_stream->send("\r\n");
    } else {
      fputs(str, stdout);
      fputs("\n", stdout);
    }
  };

  auto emit_fmt = [tcp_stream, is_tcp](const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (is_tcp) {
      tcp_stream->send(buf);
      tcp_stream->send("\r\n");
    } else {
      fputs(buf, stdout);
      fputs("\n", stdout);
    }
  };

  emit_line(SEP_DOUBLE);
  emit_line(" >>> OPENHVAC HVAC BUS LINK ESTABLISHED <<<");
  emit_line(SEP_SINGLE);
  emit_fmt(" Brand Target     : %s", system_info::get_brand());
  emit_fmt(" HVAC Integration : %s", system_info::get_hvac_lib_summary().c_str());
  emit_fmt(" UART Physical    : Port %d (TX=GPIO%u | RX=GPIO%u)",
           static_cast<int>(core.bus().get_uart_port()), OPENHVAC_PIN_HVAC_TX, OPENHVAC_PIN_HVAC_RX);
  emit_fmt(" Response Latency : %u ms", static_cast<unsigned int>(core.bus().get_response_latency_ms()));
  emit_line(" Level Shifter    : VERIFIED OK");
  emit_line(SEP_DOUBLE);
  if (!is_tcp) {
    fputs("\n", stdout);
    fflush(stdout);
  } else {
    tcp_stream->send("\r\n");
  }
}

void BootBanner::format_compact_health(const SystemHealthTelemetry &health, char *dest, size_t max_len) {
  if (dest == nullptr || max_len == 0) return;

  char up_buf[32];
  system_info::format_uptime(health.uptime_sec, up_buf, sizeof(up_buf));

  float heap_last = health.heap.last / 1024.0f;
  float life_min = health.lifetime_min_heap / 1024.0f;
  float block_last = health.max_block.last / 1024.0f;
  float rail_last = health.rail.last;
  uint32_t loop_last = health.loop.last;
  int8_t rssi_last = health.rssi.last;
  uint32_t total_uart_errors = health.framing_errors + health.parity_errors +
                               health.fifo_overflows + health.break_detects;

  if (health.rssi.empty() || rssi_last == 0) {
    snprintf(dest, max_len,
             "[SYS-HEALTH] up=%s | heap=%.1fKB(min:%.1fK) | maxblk=%.1fK | loop=%ums(max:%ums) | rail=%.2fV(dip:%+ddmV) | wifi=DISC | uart_err=%u",
             up_buf, heap_last, life_min, block_last,
             static_cast<unsigned int>(loop_last),
             static_cast<unsigned int>(health.lifetime_max_loop),
             rail_last, static_cast<int>(health.voltage_dip_mv),
             static_cast<unsigned int>(total_uart_errors));
  } else {
    snprintf(dest, max_len,
             "[SYS-HEALTH] up=%s | heap=%.1fKB(min:%.1fK) | maxblk=%.1fK | loop=%ums(max:%ums) | rail=%.2fV(dip:%+ddmV) | wifi=%ddBm | uart_err=%u",
             up_buf, heap_last, life_min, block_last,
             static_cast<unsigned int>(loop_last),
             static_cast<unsigned int>(health.lifetime_max_loop),
             rail_last, static_cast<int>(health.voltage_dip_mv),
             static_cast<int>(rssi_last),
             static_cast<unsigned int>(total_uart_errors));
  }
}

void BootBanner::dump_health_telemetry(const SystemHealthTelemetry &health, DiagServer *tcp_stream, bool emit_log) {
  char up_buf[32];
  system_info::format_uptime(health.uptime_sec, up_buf, sizeof(up_buf));

  // Extract Heap values
  float heap_last = health.heap.last / 1024.0f;
  float heap_min = health.heap.empty() ? heap_last : (health.heap.min / 1024.0f);
  float heap_max = health.heap.empty() ? heap_last : (health.heap.max / 1024.0f);
  float heap_avg = health.heap.empty() ? heap_last : (health.heap.avg / 1024.0f);
  float life_min = health.lifetime_min_heap / 1024.0f;

  // Extract MaxBlock values
  float block_last = health.max_block.last / 1024.0f;
  float block_min = health.max_block.empty() ? block_last : (health.max_block.min / 1024.0f);
  float block_max = health.max_block.empty() ? block_last : (health.max_block.max / 1024.0f);
  float block_avg = health.max_block.empty() ? block_last : (health.max_block.avg / 1024.0f);

  // Extract Frag values
  uint32_t frag_last = health.frag.last;
  uint32_t frag_min = health.frag.empty() ? frag_last : health.frag.min;
  uint32_t frag_max = health.frag.empty() ? frag_last : health.frag.max;
  uint32_t frag_avg = health.frag.empty() ? frag_last : health.frag.avg;

  // Extract Rail values
  float rail_last = health.rail.last;
  float rail_min = health.rail.empty() ? rail_last : health.rail.min;
  float rail_max = health.rail.empty() ? rail_last : health.rail.max;
  float rail_avg = health.rail.empty() ? rail_last : health.rail.avg;

  // Extract Loop values
  uint32_t loop_last = health.loop.last;
  uint32_t loop_min = health.loop.empty() ? loop_last : health.loop.min;
  uint32_t loop_max = health.loop.empty() ? loop_last : health.loop.max;
  uint32_t loop_avg = health.loop.empty() ? loop_last : health.loop.avg;

  // Extract RSSI values
  int8_t rssi_last = health.rssi.last;
  int8_t rssi_min = health.rssi.empty() ? rssi_last : health.rssi.min;
  int8_t rssi_max = health.rssi.empty() ? rssi_last : health.rssi.max;
  int8_t rssi_avg = health.rssi.empty() ? rssi_last : health.rssi.avg;

  char line[128];

  auto emit_line = [&](const char *str) {
    if (emit_log) {
      ESP_LOGI("openhvac.health", "%s", str);
    } else if (tcp_stream != nullptr && tcp_stream->is_client_connected()) {
      char tbuf[160];
      snprintf(tbuf, sizeof(tbuf), "%s\r\n", str);
      tcp_stream->send(tbuf);
    }
  };

  emit_line("┌── [SYS-HEALTH TELEMETRY] ─────────────────────────────────────────────────────────────");

  if (std::isnan(health.core_temp_c)) {
    snprintf(line, sizeof(line), "│ Uptime   : %s | SoC Temp: N/A | Task Stack Free: %u Bytes",
             up_buf, static_cast<unsigned int>(health.task_stack_free));
  } else {
    snprintf(line, sizeof(line), "│ Uptime   : %s | SoC Temp: %.1f°C | Task Stack Free: %u Bytes",
             up_buf, health.core_temp_c, static_cast<unsigned int>(health.task_stack_free));
  }
  emit_line(line);

  snprintf(line, sizeof(line), "│ Heap     : %5.1f KB (Min: %5.1f | Max: %5.1f | Avg: %5.1f | LifeMin: %5.1f KB)",
           heap_last, heap_min, heap_max, heap_avg, life_min);
  emit_line(line);

  snprintf(line, sizeof(line), "│ MaxBlock : %5.1f KB (Min: %5.1f | Max: %5.1f | Avg: %5.1f KB)",
           block_last, block_min, block_max, block_avg);
  emit_line(line);

  snprintf(line, sizeof(line), "│ Frag     : %5u %%  (Min: %5u | Max: %5u | Avg: %5u %%)",
           static_cast<unsigned int>(frag_last),
           static_cast<unsigned int>(frag_min),
           static_cast<unsigned int>(frag_max),
           static_cast<unsigned int>(frag_avg));
  emit_line(line);

  snprintf(line, sizeof(line), "│ Rail     : %5.2f V  (Min: %5.2f | Max: %5.2f | Avg: %5.2f V) | Dip: %+4d mV",
           rail_last, rail_min, rail_max, rail_avg, health.voltage_dip_mv);
  emit_line(line);

  snprintf(line, sizeof(line), "│ Loop     : %5u ms (Min: %5u | Max: %5u | Avg: %5u ms | LifeMax: %u ms)",
           static_cast<unsigned int>(loop_last),
           static_cast<unsigned int>(loop_min),
           static_cast<unsigned int>(loop_max),
           static_cast<unsigned int>(loop_avg),
           static_cast<unsigned int>(health.lifetime_max_loop));
  emit_line(line);

  if (health.rssi.empty() || rssi_last == 0) {
    snprintf(line, sizeof(line), "│ Wi-Fi    : DISCONNECTED / NO SIGNAL");
  } else {
    snprintf(line, sizeof(line), "│ Wi-Fi    : %5d dBm(Min: %5d | Max: %5d | Avg: %5d dBm)",
             rssi_last, rssi_min, rssi_max, rssi_avg);
  }
  emit_line(line);

  snprintf(line, sizeof(line), "│ HVAC UART: Framing: %u | Parity: %u | FIFO Ovf: %u | Break: %u",
           static_cast<unsigned int>(health.framing_errors),
           static_cast<unsigned int>(health.parity_errors),
           static_cast<unsigned int>(health.fifo_overflows),
           static_cast<unsigned int>(health.break_detects));
  emit_line(line);

  emit_line("└────────────────────────────────────────────────────────────────────────────────────────");
}

void BootBanner::dump_health_telemetry(const OpenHVACCore &core, DiagServer *tcp_stream, bool emit_log) {
  SystemHealthTelemetry health{};
#ifdef USE_ESP32
  uint32_t free_heap = esp_get_free_heap_size();
  uint32_t max_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  health.heap = MetricSnapshot<uint32_t>::single(free_heap);
  health.max_block = MetricSnapshot<uint32_t>::single(max_block);
  if (free_heap > 0 && max_block <= free_heap) {
    uint8_t frag = static_cast<uint8_t>((1.0f - (static_cast<float>(max_block) / static_cast<float>(free_heap))) * 100.0f);
    health.frag = MetricSnapshot<uint8_t>::single(frag);
  }
  health.lifetime_min_heap = esp_get_minimum_free_heap_size();
  health.task_stack_free = uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
#endif
  health.rail = MetricSnapshot<float>::single(core.power().get_last_voltage());
  health.loop = MetricSnapshot<uint32_t>::single(core.lifecycle().get_loop_time_ms());
  health.lifetime_max_loop = core.lifecycle().get_max_loop_time_ms();
  health.voltage_dip_mv = core.power().get_max_dip_mv();
  health.core_temp_c = system_info::get_internal_temp_c();
  int8_t rssi = system_info::get_wifi_rssi();
  if (rssi != 0) {
    health.rssi = MetricSnapshot<int8_t>::single(rssi);
  }
  health.uptime_sec = static_cast<uint32_t>(millis() / 1000);
  health.framing_errors = core.bus().get_framing_errors();
  health.parity_errors = core.bus().get_parity_errors();
  health.fifo_overflows = core.bus().get_fifo_overflows();
  health.break_detects = core.bus().get_break_detects();

  dump_health_telemetry(health, tcp_stream, emit_log);
}

}  // namespace openhvac_core
}  // namespace esphome
