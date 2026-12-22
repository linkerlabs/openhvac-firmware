#include "restart_diagnostics.h"
#include "../utils/timer_math.h"
#include "system_rtc_store.h"

#include <cstring>
#include "esphome/core/hal.h"

#ifdef USE_ESP32
#include <esp_debug_helpers.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#endif

namespace esphome {
namespace openhvac_core {
namespace restart_diag {

// ---- names ------------------------------------------------------------------------------------------------------------------------
const char *stage_str(Stage s) {
  switch (s) {
    case Stage::BOOT_ROM:        return "boot_rom";
    case Stage::SETUP_BEGIN:     return "setup_begin";
    case Stage::RTC_READY:       return "rtc_ready";
    case Stage::SLOTS_INSPECTED: return "slots_inspected";
    case Stage::BANNER_STARTED:  return "banner_started";
    case Stage::BANNER_DONE:     return "banner_done";
    case Stage::TOKENS_DONE:     return "tokens_done";
    case Stage::FIRST_LOOP:      return "first_loop";
    case Stage::WIFI_ONLINE:     return "wifi_online";
    case Stage::API_CONNECTED:   return "api_connected";
    case Stage::STABLE_30S:      return "stable_30s";
    default:                     return "unknown";
  }
}

const char *cause_str(Cause c) {
  switch (c) {
    case Cause::NONE:                return "none";
    case Cause::SLOT_SWAP:           return "slot_swap";
    case Cause::FACTORY_RESET:       return "factory_reset";
    case Cause::PROBATION_ROLLBACK:  return "probation_rollback";
    case Cause::SAFE_REBOOT:         return "safe_reboot";
    case Cause::REBOOT:              return "reboot";
    case Cause::ESP_RESTART_UNNAMED: return "esp_restart_unnamed";
    default:                         return "unknown";
  }
}

const char *ended_str(Ended e) {
  switch (e) {
    case Ended::POWER:           return "power";
    case Ended::NO_RECORD:       return "no_record";
    case Ended::REQUESTED:       return "requested";
    case Ended::UNNAMED_RESTART: return "unnamed_restart";
    case Ended::UNEXPLAINED:     return "unexplained";
    case Ended::CRASH:           return "crash";
    case Ended::OTHER:           return "other";
    default:                     return "unknown";
  }
}

// ESP32 ROM reset codes (soc/reset_reasons.h of ESP-IDF 5.5, RESET_REASON_*). rst:0xc in the ROM banner is SW_CPU.
const char *rom_reset_name(uint8_t code) {
  switch (code) {
    case 0x01: return "POWERON";
    case 0x03: return "CORE_SW";
    case 0x05: return "DEEPSLEEP";
    case 0x06: return "SDIO";
    case 0x07: return "CORE_MWDT0";
    case 0x08: return "CORE_MWDT1";
    case 0x09: return "CORE_RTC_WDT";
    case 0x0B: return "CPU_MWDT";
    case 0x0C: return "SW_CPU";
    case 0x0D: return "CPU_RTC_WDT";
    case 0x0E: return "CPU1_BY_CPU0";
    case 0x0F: return "BROWNOUT";
    case 0x10: return "SYS_RTC_WDT";
    default:   return "?";
  }
}

// ---- classification ----------------------------------------------------------------------------------------------------------------
bool record_valid(const Record &r) {
  return r.magic == RECORD_MAGIC && r.version == RECORD_VERSION && r.stage < static_cast<uint8_t>(Stage::COUNT_) &&
         r.cause < static_cast<uint8_t>(Cause::COUNT_) && r.pc_count <= CALLER_PC_COUNT;
}

bool is_named_cause(Cause c) { return c != Cause::NONE && c != Cause::ESP_RESTART_UNNAMED && c < Cause::COUNT_; }

bool is_crash_reason(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_CPU_LOCKUP:
    case ESP_RST_BROWNOUT:
      return true;
    default:
      return false;
  }
}

bool is_abnormal(Ended e) { return e == Ended::UNNAMED_RESTART || e == Ended::UNEXPLAINED || e == Ended::CRASH; }

Ended classify_previous(bool valid, Cause cause, esp_reset_reason_t reason) {
  if (reason == ESP_RST_POWERON) {
    return Ended::POWER;  // the RTC is cleared by a real power-on; a record that survived by chance says nothing
  }
  if (is_crash_reason(reason)) {
    return Ended::CRASH;  // also without a record: the reset reason alone tells
  }
  if (!valid) {
    return Ended::NO_RECORD;
  }
  if (reason != ESP_RST_SW) {
    return Ended::OTHER;
  }
  if (cause == Cause::NONE) {
    return Ended::UNEXPLAINED;
  }
  return cause == Cause::ESP_RESTART_UNNAMED ? Ended::UNNAMED_RESTART : Ended::REQUESTED;
}

// ---- record operations ---------------------------------------------------------------------------------------------------------------
void arm(Record &r, uint8_t rom0, uint8_t rom1) {
  std::memset(&r, 0, sizeof(r));
  r.magic = RECORD_MAGIC;
  r.version = RECORD_VERSION;
  r.stage = static_cast<uint8_t>(Stage::BOOT_ROM);
  r.cause = static_cast<uint8_t>(Cause::NONE);
  r.rom_rst0 = rom0;
  r.rom_rst1 = rom1;
}

PrevBoot begin_boot_on(Record &r, esp_reset_reason_t reason, uint8_t rom0, uint8_t rom1) {
  PrevBoot p;
  p.rom_rst[0] = rom0;
  p.rom_rst[1] = rom1;
  p.esp_reason = static_cast<uint8_t>(reason);
  p.record_valid = record_valid(r);
  if (p.record_valid) {
    p.stage = static_cast<Stage>(r.stage);
    p.cause = static_cast<Cause>(r.cause);
    p.last_up_ms = r.last_up_ms;
    p.began_rom_rst[0] = r.rom_rst0;
    p.began_rom_rst[1] = r.rom_rst1;
    p.pc_count = r.pc_count;
    for (size_t i = 0; i < CALLER_PC_COUNT; i++) {
      p.caller_pc[i] = (i < r.pc_count) ? r.caller_pc[i] : 0;
    }
  }
  p.ended = classify_previous(p.record_valid, p.cause, reason);
  arm(r, rom0, rom1);
  return p;
}

bool advance_stage(Record &r, Stage s, uint32_t now_ms) {
  if (!record_valid(r) || static_cast<uint8_t>(s) <= r.stage || s >= Stage::COUNT_) {
    return false;
  }
  r.stage = static_cast<uint8_t>(s);
  r.last_up_ms = now_ms;
  return true;
}

bool note_cause(Record &r, Cause c, uint32_t now_ms) {
  if (!record_valid(r) || c == Cause::NONE || c >= Cause::COUNT_ || r.cause != static_cast<uint8_t>(Cause::NONE)) {
    return false;  // first note wins: an ESPHome reboot hook after a named slot swap must not rename it
  }
  r.cause = static_cast<uint8_t>(c);
  r.last_up_ms = now_ms;
  return true;
}

bool note_unnamed_restart(Record &r, const uint32_t *pcs, size_t n) {
  if (!record_valid(r) || r.cause != static_cast<uint8_t>(Cause::NONE)) {
    return false;
  }
  if (n > CALLER_PC_COUNT) {
    n = CALLER_PC_COUNT;
  }
  for (size_t i = 0; i < n && pcs != nullptr; i++) {
    r.caller_pc[i] = pcs[i];
  }
  r.pc_count = static_cast<uint8_t>(pcs != nullptr ? n : 0);
  r.cause = static_cast<uint8_t>(Cause::ESP_RESTART_UNNAMED);
  return true;
}

bool tick_uptime(Record &r, uint32_t now_ms) {
  if (!record_valid(r)) {
    return false;
  }
  if (!has_elapsed(now_ms, r.last_up_ms, LAST_UP_WRITE_INTERVAL_MS)) {
    return false;
  }
  r.last_up_ms = now_ms;
  return true;
}

// ---- facade --------------------------------------------------------------------------------------------------------------------------
namespace {
PrevBoot s_prev;  // plain RAM: immutable after begin_boot(), re-derived every boot (about 40 bytes of DRAM)
Record &rec() { return RtcStateStore::restart_diag_record(); }
}  // namespace

void begin_boot_with(esp_reset_reason_t reason, uint8_t rom0, uint8_t rom1) {
  s_prev = begin_boot_on(rec(), reason, rom0, rom1);
}

void begin_boot() {
#ifdef USE_ESP32
  // ROM reset codes of the boot ROM (soc_reset_reason_t, 8-bit values on the ESP32): 0xc = SW_CPU_RESET on both cores after esp_restart().
  begin_boot_with(esp_reset_reason(), static_cast<uint8_t>(esp_rom_get_reset_reason(0)),
                  static_cast<uint8_t>(esp_rom_get_reset_reason(1)));
#else
  begin_boot_with(esp_reset_reason(), 0, 0);
#endif
}

const PrevBoot &previous() { return s_prev; }

void set_stage(Stage s) { advance_stage(rec(), s, millis()); }

void note_requested(Cause c) { note_cause(rec(), c, millis()); }

void tick(uint32_t now_ms) {
  Record &r = rec();
  advance_stage(r, Stage::FIRST_LOOP, now_ms);
  if (now_ms >= STABLE_AFTER_MS) {  // stages only advance, so the millis() wrap cannot undo this one
    advance_stage(r, Stage::STABLE_30S, now_ms);
  }
  tick_uptime(r, now_ms);
}

void testing_reset() {
  std::memset(&rec(), 0, sizeof(Record));
  s_prev = PrevBoot{};
}

void testing_handler_with(const uint32_t *pcs, size_t n) { note_unnamed_restart(rec(), pcs, n); }

#ifdef USE_ESP32
namespace {
// Xtensa call8/call12 return addresses carry the window increment in bits 31..30; the code address has 0x40000000 as base.
inline uint32_t strip_window_bits(uint32_t pc) {
  return (pc & 0x80000000u) ? ((pc & 0x3FFFFFFFu) | 0x40000000u) : pc;
}

// Registered with esp_register_shutdown_handler(): esp_restart() calls it FIRST (the table runs newest-first), on the CALLER's stack.
// Stack budget: a 16-byte esp_backtrace_frame_t, a 12-byte PC array and two small frames (about 80 bytes); it must run from any
// task that calls esp_restart(), so no printf, no heap, no logging, no flash access, no NVS. The IRAM-resident walkers it calls are
// the ones the panic handler uses. get_start() returns the frame of esp_restart() (the function that called this handler) and, in
// next_pc, the return address into the caller of esp_restart(): that is the first PC we want.
void shutdown_hook() {
  Record &r = RtcStateStore::restart_diag_record();
  if (!record_valid(r) || r.cause != static_cast<uint8_t>(Cause::NONE)) {
    return;  // already announced (or no record): nothing to add
  }
  uint32_t pcs[CALLER_PC_COUNT] = {0, 0, 0};
  size_t n = 0;
  esp_backtrace_frame_t f = {};
  esp_backtrace_get_start(&f.pc, &f.sp, &f.next_pc);
  while (n < CALLER_PC_COUNT && f.next_pc != 0) {
    pcs[n++] = strip_window_bits(f.next_pc);
    if (n >= CALLER_PC_COUNT || !esp_backtrace_get_next_frame(&f)) {
      break;
    }
  }
  note_unnamed_restart(r, pcs, n);
}
}  // namespace

bool install_shutdown_handler() {
  // The IDF table holds 5 handlers (wifi, esp_timer and this one use 3 of them); ESP_ERR_NO_MEM when full.
  return esp_register_shutdown_handler(shutdown_hook) == ESP_OK;
}
#else
bool install_shutdown_handler() { return false; }
#endif

}  // namespace restart_diag
}  // namespace openhvac_core
}  // namespace esphome
