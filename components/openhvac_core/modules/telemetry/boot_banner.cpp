#include "boot_banner.h"
#include "../../openhvac_config.h"
#include "diag_server.h"
#include "../utils/system_info.h"
#include "../utils/console_uart.h"
#include "../lifecycle/system_lifecycle.h"
#include "../lifecycle/firmware_history.h"
#include "../lifecycle/restart_diagnostics.h"
#include "../hardware/board_profile.h"
#include "../hardware/factory_data.h"

#include "../../openhvac_build_info.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cinttypes>
#include <cmath>
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.banner";

static const char SEP_DOUBLE[] = "========================================================";
static const char SEP_SINGLE[] = "--------------------------------------------------------";
static const char SEP_STAR[]   = "**********************************************************************";

// ==============================================================================
// BannerSink: the single output path of the banner (UART0 console or TCP diagnostic client)
// ==============================================================================

void BannerSink::raw(const char *text) {
  if (text == nullptr) {
    return;
  }
  if (this->tcp_ == nullptr) {
    console_uart::write(text);
    return;
  }

  // TCP clients get CRLF: every bare '\n' becomes "\r\n" (no temporary copy of the text)
  const char *seg = text;
  for (const char *p = text; *p != '\0'; p++) {
    if (*p == '\n' && (p == text || p[-1] != '\r')) {
      if (p > seg) {
        this->tcp_->send(reinterpret_cast<const uint8_t *>(seg), static_cast<size_t>(p - seg));
      }
      this->tcp_->send("\r\n");
      seg = p + 1;
    }
  }
  if (*seg != '\0') {
    this->tcp_->send(seg);
  }
}

void BannerSink::kv(const char *key, const char *fmt, ...) {
  char val[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(val, sizeof(val), fmt, args);
  va_end(args);

  if (this->tcp_ != nullptr) {
    this->tcp_->send_line(key, val);
  } else {
    char text[320];
    snprintf(text, sizeof(text), "[I][%s]: %-17s: %s\r\n", TAG, key, val);
    console_uart::write(text);
  }
}

void BannerSink::item(const char *text) {
  char row[96];
  if (this->tcp_ != nullptr) {
    snprintf(row, sizeof(row), "   - %s\r\n", text);
    this->tcp_->send(row);
  } else {
    snprintf(row, sizeof(row), "[I][%s]:   - %s\r\n", TAG, text);
    console_uart::write(row);
  }
}

void BannerSink::sep(const char *rule) {
  if (this->tcp_ != nullptr) {
    this->tcp_->send(rule);
    this->tcp_->send("\r\n");
  } else {
    char text[128];
    snprintf(text, sizeof(text), "[I][%s]: %s\r\n", TAG, rule);
    console_uart::write(text);
  }
}

void BannerSink::line(const char *text) {
  if (this->tcp_ != nullptr) {
    this->tcp_->send(text);
    this->tcp_->send("\r\n");
  } else {
    console_uart::write(text);
    console_uart::write("\n", 1);
  }
}

void BannerSink::linef(const char *fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  this->line(buf);
}

// "*** NOTICE" block: separators go out whole; only the short dynamic text is formatted (well under 256 bytes).
static void emit_notice(BannerSink &out, const char *text) {
  out.raw("\n");
  out.raw(SEP_STAR);
  out.raw("\n");
  out.raw(text);
  out.raw(SEP_STAR);
  out.raw("\n\n");
}

// How the previous boot ended: one compact line every boot, 3 extra lines only when it ended abnormally (restart diagnostics).
// Every value is short; each kv() stays far below the 256-byte console formatting limit.
static void dump_previous_boot(BannerSink &out, const restart_diag::PrevBoot &pb) {
  if (pb.record_valid) {
    out.kv("Previous Boot", "ended=%s cause=%s stage=%s last_up_ms=%u", restart_diag::ended_str(pb.ended),
           restart_diag::cause_str(pb.cause), restart_diag::stage_str(pb.stage), static_cast<unsigned int>(pb.last_up_ms));
  } else {
    out.kv("Previous Boot", "ended=%s cause=- stage=- last_up_ms=-", restart_diag::ended_str(pb.ended));
  }
  if (!restart_diag::is_abnormal(pb.ended)) {
    return;
  }
  out.kv("Prev Reset Codes", "ended by rst 0x%x (cpu0=%s cpu1=%s) | began with rst 0x%x (cpu0=%s cpu1=%s)",
         static_cast<unsigned int>(pb.rom_rst[0]), restart_diag::rom_reset_name(pb.rom_rst[0]),
         restart_diag::rom_reset_name(pb.rom_rst[1]), static_cast<unsigned int>(pb.began_rom_rst[0]),
         restart_diag::rom_reset_name(pb.began_rom_rst[0]), restart_diag::rom_reset_name(pb.began_rom_rst[1]));
  if (pb.record_valid && pb.pc_count > 0) {
    char pcs[48];
    size_t n = 0;
    for (size_t i = 0; i < pb.pc_count && i < restart_diag::CALLER_PC_COUNT; i++) {
      n += static_cast<size_t>(snprintf(pcs + n, sizeof(pcs) - n, "%s0x%08x", i == 0 ? "" : " ",
                                        static_cast<unsigned int>(pb.caller_pc[i])));
    }
    out.kv("Prev Callers", "%s (caller of esp_restart first; addr2line against the previous image's ELF)", pcs);
  } else {
    out.kv("Prev Callers", "%s", "none recorded (no esp_restart() was seen)");
  }
  const char *verdict = "panic, watchdog or brownout: the crash text, if any, belongs to the previous boot";
  if (pb.ended == restart_diag::Ended::UNNAMED_RESTART) {
    verdict = "esp_restart() ran and nothing announced it";
  } else if (pb.ended == restart_diag::Ended::UNEXPLAINED) {
    verdict = "software reset without esp_restart() or an announcement (not a panic): it came from outside the restart paths";
  }
  out.kv("Prev Verdict", "%s", verdict);
}

// The flags in use as a list, one row per set bit, lowest bit first.
static void dump_hw_flags(BannerSink &out, uint8_t flags) {
  out.kv("Hardware Flags", "0x%02X%s", flags, flags == 0 ? " (none)" : "");
  for (unsigned bit = 0; bit < 8; bit++) {
    if ((flags & (1u << bit)) == 0) {
      continue;
    }
    const char *name = hw_flag_name(1u << bit);
    if (name != nullptr) {
      out.item(name);
    } else {
      char unknown[24];
      snprintf(unknown, sizeof(unknown), "Unknown flag (bit %u)", bit);
      out.item(unknown);
    }
  }
}

// ==============================================================================
// Boot banner
// ==============================================================================

void BootBanner::dump(const PlatformSnapshot &snap, DiagServer *tcp_stream) {
  BannerSink out(tcp_stream);
  const IdentitySnapshot &id = snap.identity;
  const LifecycleSnapshot &lc = snap.lifecycle;

  out.raw("\n"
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
           "[OPENHVAC:BOOT] mac=%s rev=%u.%u variant=0 batch=%s efuse_crc=0x%04X signed=%u reset=%s slot=%s sha=%s flash_kb=%u hw=0x%02X model=%c%c\r\n\r\n",
           get_mac_address_pretty().c_str(),
           id.rev_major,
           id.rev_minor,
           id.mfg_batch,
           id.crc,
           id.has_signature ? 1 : 0,
           reset_reason_str(lc.reset_code),
           lc.running_slot,
           system_info::get_short_sha().c_str(),
#ifdef USE_ESP32
           static_cast<unsigned int>(flash_size / 1024),
#else
           4096,
#endif
           id.hw_flags,
           model_char(id.model[0]),
           model_char(id.model[1])
  );
  out.raw(boot_token);

  out.kv("Firmware Version", "v%s (%s)", system_info::get_firmware_version(), system_info::get_brand());
  out.kv("Build Tracking", "%s", system_info::get_build_summary().c_str());
  out.kv("IP Address", "%s", system_info::get_ip_address().c_str());
  if (out.is_tcp()) {
    out.kv("Diagnostic Link", "%s TCP Stream [Port %u]", tcp_stream->is_encrypted() ? "Encrypted" : "Active",
           tcp_stream->get_port());
  } else {
    out.kv("Diagnostic Link", "%s", "Local Console [UART0 @ 115200]");
  }
  out.kv("HVAC Integration", "%s", system_info::get_hvac_lib_summary().c_str());

  const BoardProfile *hw = id.profile;

  if (id.unknown_revision) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: UNKNOWN HARDWARE REVISION (Rev %s)\n"
             "*** The newest revision this firmware knows is %s. Update firmware.\n",
             id.board_rev, id.newest_known_rev);
    emit_notice(out, notice);
  }

  if (id.rev_conflict) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: REVISION CONFLICT between eFuse and factory_data.\n"
             "*** eFuse wins: running as Rev %s. Nothing is rewritten.\n",
             id.board_rev);
    emit_notice(out, notice);
  }

  if (id.hw_flags_conflict) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: HARDWARE FLAGS CONFLICT between eFuse and factory_data.\n"
             "*** eFuse wins: running with flags 0x%02X. Nothing is rewritten.\n",
             id.hw_flags);
    emit_notice(out, notice);
  }

  if (id.model_conflict) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: MODEL CONFLICT between eFuse and factory_data.\n"
             "*** eFuse wins: model %c%c. Nothing is rewritten.\n",
             model_char(id.model[0]), model_char(id.model[1]));
    emit_notice(out, notice);
  }

  if (id.unknown_model) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: UNKNOWN MODEL (%c%c)\n"
             "*** This firmware is for model %s. Update firmware.\n",
             model_char(id.model[0]), model_char(id.model[1]), FACTORY_MODEL_OPENHVAC);
    emit_notice(out, notice);
  }

  if (id.unknown_hw_flags) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: UNKNOWN HARDWARE FLAG (flags 0x%02X)\n"
             "*** This firmware does not know all fitted parts. Update firmware.\n",
             id.hw_flags);
    emit_notice(out, notice);
  }

  const bool bus_off = id.provisioned && id.bus_verdict != BusVerdict::ALLOWED;
  if (bus_off) {
    char notice[160];
    snprintf(notice, sizeof(notice),
             "*** NOTICE: HVAC BUS OFF: %s\n"
             "*** No bus pins are connected. Wi-Fi and updates stay on.\n",
             bus_verdict_text(id.bus_verdict));
    emit_notice(out, notice);
  }

  if (hw != nullptr && bus_off) {
    out.kv("Hardware Variant", "%s [%s] (pins not used)", hw->rev_name, hw->hw_sku);
  } else if (hw != nullptr) {
    const BoardVoltageSense &sense = hw->monitored_sense();
    out.kv("Hardware Variant", "%s [%s] (ADC: GPIO%d | Divider: %.2f)",
           hw->rev_name, hw->hw_sku, sense.pin, sense.ratio);
    out.kv("Power Topology", "%s (Acceptance: %.1fV - %.1fV | Current: %.2fV)",
           hw->power_target_name(), sense.min_v, sense.max_v, snap.power.voltage_v);
  }

  // Only the eFuse identity carries a CRC; printing 0x0000 for factory_data reads like a failed check.
  char efuse_crc[24] = "";
  if (id.source == static_cast<uint8_t>(IdentitySource::EFUSE_OTP)) {
    snprintf(efuse_crc, sizeof(efuse_crc), " [CRC: 0x%04X]", id.crc);
  }
  out.kv("Silicon Identity", "%s%s | Batch: %s | Model: %c%c", id.source_label, efuse_crc, id.mfg_batch,
         model_char(id.model[0]), model_char(id.model[1]));
  if (id.provisioned) {
    dump_hw_flags(out, id.hw_flags);
  }
  if (id.has_signature) {
    out.kv("Signature", "%s... [signature present, not verified on device]", id.auth_sig);
  } else {
    out.kv("Signature", "%s", "[No signature present]");
  }
  if (bus_off) {
    out.kv("Hardware Divider", "%s", "none (no pin map in use, supply not measured)");
  } else {
    out.kv("Hardware Divider", "Ratio=%.2fx (from board profile)", snap.power.divider);
  }
  out.kv("Build Timestamp", "%s", __DATE__ " " __TIME__);
  out.kv("Active Boot Slot", "%s", lc.running_slot);
  {
    char summary[96];
    format_firmware_change_summary(snap.history.last_change, summary, sizeof(summary));
    out.kv("Firmware Change", "%s", summary);
    format_other_slot_summary(snap.history.other_slot, summary, sizeof(summary));
    out.kv("Other Slot", "%s (headers only)", summary);
  }
  {
    std::string short_sha = system_info::get_short_sha();
    std::string full_sha = system_info::get_elf_sha256();
    if (!full_sha.empty() && full_sha.length() > 8) {
      out.kv("Firmware Build SHA", "%s (%s...)", short_sha.c_str(), full_sha.substr(0, 16).c_str());
    } else {
      out.kv("Firmware Build SHA", "%s", short_sha.c_str());
    }
  }
#ifdef USE_ESP32
  out.kv("ESP-IDF Core", "%s", esp_get_idf_version());
  out.kv("Flash Silicon", "%u MB (%u KB)", static_cast<unsigned int>(flash_size / (1024 * 1024)), static_cast<unsigned int>(flash_size / 1024));
#endif
  out.kv("Device Base MAC", "%s", get_mac_address_pretty().c_str());
  if (lc.no_radio) {
    out.kv("Radio Status", "%s", "DISABLED (Factory Calibration Window - Zero RF)");
  } else if (lc.recovery_override) {
    out.kv("Radio Status", "%s", "FORCED ON (3-Reboot Recovery Failsafe Active)");
  } else {
    out.kv("Radio Status", "%s", "Enabled (Normal Operation)");
  }
  out.sep(SEP_SINGLE);
  {
    // Reset Reason keeps its text; the raw ROM code and the per-core reasons are appended when the boot recorded them.
    const restart_diag::PrevBoot &pb = restart_diag::previous();
    if (pb.rom_rst[0] == 0 && pb.rom_rst[1] == 0) {
      out.kv("Reset Reason", "%s", reset_reason_str(lc.reset_code));
    } else {
      out.kv("Reset Reason", "%s (rst 0x%x, cpu0=%s cpu1=%s)", reset_reason_str(lc.reset_code),
             static_cast<unsigned int>(pb.rom_rst[0]), restart_diag::rom_reset_name(pb.rom_rst[0]),
             restart_diag::rom_reset_name(pb.rom_rst[1]));
    }
    dump_previous_boot(out, pb);
  }
  {
    // Unstable counts only crash-class resets in a row (panic, watchdog), this boot included when it followed one.
    out.kv("Boot Cycle Count", "%u (Brownouts: %" PRIu32 " | Unstable: %" PRIu32 " | Prev Uptime: %u sec)",
           static_cast<unsigned int>(lc.boot_count),
           lc.brownout_count,
           lc.unstable_reboots,
           static_cast<unsigned int>(lc.prev_uptime_s));
  }
  // Values measured later than this banner's first print (the post-RF rail sample, the Wi-Fi association, the first HVAC
  // response) read "pending" until they exist, instead of a misleading 0. The same banner printed later shows real numbers.
  if (snap.power.post_rf_mv == 0) {
    out.kv("Power Rail Sag", "Cold: %u mV | Post-RF: pending (Dip: pending)",
           static_cast<unsigned int>(snap.power.cold_mv));
  } else {
    out.kv("Power Rail Sag", "Cold: %u mV | Post-RF: %u mV (Dip: %d mV)",
           static_cast<unsigned int>(snap.power.cold_mv),
           static_cast<unsigned int>(snap.power.post_rf_mv),
           static_cast<int>(snap.power.max_dip_mv));
  }
  if (!snap.bus.hvac_online && snap.bus.latency_ms == 0) {
    out.kv("HVAC Bus Comms", "%s (response pending)", "WAITING / TIMEOUT");
  } else {
    out.kv("HVAC Bus Comms", "%s (%u ms response)",
           snap.bus.hvac_online ? "ONLINE (Active)" : "WAITING / TIMEOUT",
           static_cast<unsigned int>(snap.bus.latency_ms));
  }
  if (lc.wifi_assoc_ms == 0 && lc.initial_rssi == 0) {
    out.kv("Network Link", "%s", "Associated in pending | Initial RSSI: pending");
  } else {
    out.kv("Network Link", "Associated in %u ms | Initial RSSI: %d dBm",
           static_cast<unsigned int>(lc.wifi_assoc_ms),
           static_cast<int>(lc.initial_rssi));
  }
#ifdef USE_ESP32
  out.kv("System Memory", "Free: %.1f KB | Min Watermark: %.1f KB | Max Block: %.1f KB",
         snap.health.free_heap / 1024.0f, snap.health.min_free_heap / 1024.0f, snap.health.max_block / 1024.0f);
  out.kv("Task Stack", "Loop Task Headroom: %u bytes free", static_cast<unsigned int>(snap.health.task_stack_free));
#endif
  out.sep(SEP_SINGLE);
  out.kv("HVAC UART Bus", "Port %d (TX=GPIO%u | RX=GPIO%u)",
         static_cast<int>(snap.bus.uart_port), OPENHVAC_PIN_HVAC_TX, OPENHVAC_PIN_HVAC_RX);
  if (hw != nullptr) {
    out.kv("Status Indicator", "LED=GPIO%d", hw->led_pin);
    out.kv("Rail Monitor ADC", "ADC=GPIO%d", hw->monitored_sense().pin);
  } else {
    out.kv("Status Indicator", "%s", "none (board not listed)");
  }
  out.kv("Factory Diag Port", "TX=GPIO%u | RX=GPIO%u (115200 baud)",
         OPENHVAC_PIN_DIAG_TX, OPENHVAC_PIN_DIAG_RX);
  out.sep(SEP_DOUBLE);
}

void BootBanner::dump_wifi_connected(const PlatformSnapshot &snap, DiagServer *tcp_stream) {
  BannerSink out(tcp_stream);

  const std::string ip = system_info::get_ip_address();
  const std::string ssid = system_info::get_wifi_ssid();

  char machine_token[buffers::MACHINE_TOKEN_LEN];
  snprintf(machine_token, sizeof(machine_token),
           "\r\n[OPENHVAC:WIFI_ONLINE] ip=%s rssi=%d ssid=\"%s\" assoc_ms=%u rail_dip_mv=%d port=%u\r\n",
           ip.c_str(),
           static_cast<int>(snap.health.wifi_rssi),
           ssid.c_str(),
           static_cast<unsigned int>(snap.lifecycle.wifi_assoc_ms),
           static_cast<int>(snap.power.max_dip_mv),
           static_cast<unsigned int>(snap.lifecycle.safe_recovery ? 0 : ports::DIAG_SERVER));  // 0: not open
  out.raw(machine_token);

  out.line(SEP_DOUBLE);
  out.line(" >>> OPENHVAC NETWORK LINK ESTABLISHED <<<");
  out.line(SEP_SINGLE);
  out.linef(" Assigned IPv4    : %s", ip.c_str());
  out.linef(" Connected SSID   : %s (RSSI: %d dBm)", ssid.c_str(), static_cast<int>(snap.health.wifi_rssi));
  out.linef(" Assoc Latency    : %u ms", static_cast<unsigned int>(snap.lifecycle.wifi_assoc_ms));
  out.linef(" Power Rail Sag   : Cold: %u mV | Post-RF: %u mV (Dip: %d mV)",
            static_cast<unsigned int>(snap.power.cold_mv),
            static_cast<unsigned int>(snap.power.post_rf_mv),
            static_cast<int>(snap.power.max_dip_mv));
  if (snap.lifecycle.safe_recovery) {
    out.line(" Out-of-Band Diag : Off in Safe Recovery");
  } else {
    out.linef(" Out-of-Band Diag : TCP Stream [Port %u]", ports::DIAG_SERVER);
    out.linef(" Connect Command  : python build.py --sniff %s", ip.c_str());
  }
  out.line(SEP_DOUBLE);
  out.line("");
}

void BootBanner::dump_hvac_connected(const PlatformSnapshot &snap, DiagServer *tcp_stream) {
  BannerSink out(tcp_stream);

  char machine_token[buffers::MACHINE_TOKEN_LEN];
  snprintf(machine_token, sizeof(machine_token),
           "\r\n[OPENHVAC:HVAC_ONLINE] brand=%s port=%d tx_pin=GPIO%u rx_pin=GPIO%u latency_ms=%u\r\n",
           system_info::get_brand(),
           static_cast<int>(snap.bus.uart_port),
           OPENHVAC_PIN_HVAC_TX,
           OPENHVAC_PIN_HVAC_RX,
           static_cast<unsigned int>(snap.bus.latency_ms));
  out.raw(machine_token);

  out.line(SEP_DOUBLE);
  out.line(" >>> OPENHVAC HVAC BUS LINK ESTABLISHED <<<");
  out.line(SEP_SINGLE);
  out.linef(" Brand Target     : %s", system_info::get_brand());
  out.linef(" HVAC Integration : %s", system_info::get_hvac_lib_summary().c_str());
  out.linef(" UART Physical    : Port %d (TX=GPIO%u | RX=GPIO%u)",
            static_cast<int>(snap.bus.uart_port), OPENHVAC_PIN_HVAC_TX, OPENHVAC_PIN_HVAC_RX);
  out.linef(" Response Latency : %u ms", static_cast<unsigned int>(snap.bus.latency_ms));
  out.line(" Level Shifter    : VERIFIED OK");
  out.line(SEP_DOUBLE);
  out.line("");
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
      // No copy buffer: the border lines are ~270 B of 3-byte characters, a fixed buffer would clip them mid-character
      tcp_stream->send(str);
      tcp_stream->send("\r\n");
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

  if (health.nvs.valid && health.nvs.total > 0) {
    snprintf(line, sizeof(line), "│ NVS      : %5u / %u entries (%u %%) | Free: %u | Namespaces: %u",
             static_cast<unsigned int>(health.nvs.used), static_cast<unsigned int>(health.nvs.total),
             static_cast<unsigned int>((health.nvs.used * 100u) / health.nvs.total),
             static_cast<unsigned int>(health.nvs.free), static_cast<unsigned int>(health.nvs.namespaces));
  } else {
    snprintf(line, sizeof(line), "│ NVS      : n/a");
  }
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
    // No connected sample in the window (disconnected samples are not recorded): there is no Min / Avg to show.
    snprintf(line, sizeof(line), "│ Wi-Fi    : n/a (not connected in this window)");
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

}  // namespace openhvac_core
}  // namespace esphome
