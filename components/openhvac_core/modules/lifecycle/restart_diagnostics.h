#pragma once

// Restart diagnostics ("Tier 1"): after an unexplained reset the NEXT boot says how the previous one ended, how far it got and,
// for an esp_restart() nobody announced, who called it. Nothing here changes behaviour; it only records and reports.
//
// Data lives in its OWN small RTC_NOINIT record (32 bytes, own magic and version, see Record). It is NOT part of SystemRtcStore
// (that layout is a contract across OTAs). Storage is a neighbour of SystemRtcStore in one block (RtcStateStore::restart_diag_record);
// every other line here is pure and host-testable. RTC fast memory only: no flash and no NVS write, ever.
//
// Life of the record: begin_boot() (first thing in setup()) snapshots the previous record into an immutable PrevBoot and re-arms the
// record for this boot. During the boot: set_stage() (monotonic), note_requested() before every firmware-requested restart, a
// shutdown handler that names an esp_restart() nobody announced (cause esp_restart_unnamed, caller PCs), tick() for the last-uptime
// stamp. The banner and the [OPENHVAC:PREV] token read previous() only.
//
// What a shutdown handler can see (ESP-IDF 5.5, components/esp_system/esp_system.c, panic_handler.c): esp_restart() runs them,
// the panic handler and every watchdog reset do NOT (they call esp_restart_noos() directly). So "no cause, SW reset" means the reset
// did not come through esp_restart() at all; "crash" is told by esp_reset_reason().

#include <cstddef>
#include <cstdint>
#include <esp_system.h>

namespace esphome {
namespace openhvac_core {
namespace restart_diag {

static constexpr uint32_t RECORD_MAGIC = 0x4F524447;  // "ORDG"
static constexpr uint8_t RECORD_VERSION = 1;
static constexpr size_t CALLER_PC_COUNT = 3;
static constexpr uint32_t LAST_UP_WRITE_INTERVAL_MS = 1000;  // tick() writes last_up_ms at most once per second
static constexpr uint32_t STABLE_AFTER_MS = 30000;           // Stage::STABLE_30S

// How far this boot got. Monotonic within a boot (set_stage never goes back); the numbers are stored in RTC, so only APPEND values.
enum class Stage : uint8_t {
  BOOT_ROM = 0,     // claimed / re-armed at the start of setup(): the boot ROM and bootloader ran, the app did not get further
  SETUP_BEGIN,      // OpenHVACCore::setup() running
  RTC_READY,        // SystemLifecycle::setup done (RTC state migrated, reset reason evaluated)
  SLOTS_INSPECTED,  // headers of the other OTA slot read
  BANNER_STARTED,   // the boot banner started printing
  BANNER_DONE,      // the banner finished
  TOKENS_DONE,      // [OPENHVAC:CHANGE|PREV|TRIAL|...|SLOTS] written, setup() about to end
  FIRST_LOOP,       // first OpenHVACCore::loop() tick
  WIFI_ONLINE,      // Wi-Fi association handled ([OPENHVAC:WIFI_ONLINE])
  API_CONNECTED,    // a Home Assistant API client connected (device_boot built)
  STABLE_30S,       // 30 s of uptime
  COUNT_,
};

// Why the firmware restarted the chip, noted BEFORE the restart. First note wins. Values are stored in RTC: only APPEND.
enum class Cause : uint8_t {
  NONE = 0,
  SLOT_SWAP,           // user-requested boot slot swap (rollback_boot_slot)
  FACTORY_RESET,       // factory_reset scope=full
  PROBATION_ROLLBACK,  // a trial image failed its qualification and asked the bootloader for a rollback
  SAFE_REBOOT,         // ESPHome App.safe_reboot() (OTA, API / button restart)
  REBOOT,              // ESPHome App.reboot() (forced reboot, e.g. a Wi-Fi or API timeout)
  ESP_RESTART_UNNAMED, // set by the shutdown handler: esp_restart() ran and nobody announced it (caller PCs recorded)
  COUNT_,
};

// How the previous boot ended (this boot's view).
enum class Ended : uint8_t {
  POWER,            // cold power-on (nothing survived)
  NO_RECORD,        // no usable record (older image, another version, garbage) and not a power-on
  REQUESTED,        // the firmware announced the restart (cause says which)
  UNNAMED_RESTART,  // esp_restart() ran but nobody announced it (the caller PCs say who)
  UNEXPLAINED,      // valid record, software reset, no esp_restart() and no announcement: it came from somewhere else
  CRASH,            // panic, watchdog, CPU lock-up or brownout (esp_reset_reason)
  OTHER,            // deep sleep, external pin, other silicon causes
};

/// The RTC record. 32 bytes: the layout is stored across OTAs, so only append (reserved fields) and bump RECORD_VERSION on a change.
struct Record {
  uint32_t magic;
  uint8_t version;
  uint8_t stage;      // Stage
  uint8_t cause;      // Cause
  uint8_t rom_rst0;   // esp_rom_get_reset_reason(0) of THE BOOT THAT OWNS THIS RECORD (how it began)
  uint8_t rom_rst1;   // same for core 1
  uint8_t pc_count;   // valid entries in caller_pc
  uint8_t reserved[2];
  uint32_t last_up_ms;                  // board uptime of the last stage change or tick
  uint32_t caller_pc[CALLER_PC_COUNT];  // caller of esp_restart() first (only with cause ESP_RESTART_UNNAMED)
  uint32_t reserved2;
};
static_assert(sizeof(Record) == 32, "restart_diag::Record changed size: the RTC survives an OTA");
static_assert(offsetof(Record, last_up_ms) == 12, "restart_diag::Record layout");
static_assert(offsetof(Record, caller_pc) == 16, "restart_diag::Record layout");

/// Immutable view of the previous boot, filled once by begin_boot().
struct PrevBoot {
  bool record_valid{false};
  Ended ended{Ended::POWER};
  Stage stage{Stage::BOOT_ROM};
  Cause cause{Cause::NONE};
  uint32_t last_up_ms{0};
  uint8_t began_rom_rst[2]{0, 0};  // how the PREVIOUS boot began (ROM codes)
  uint8_t pc_count{0};
  uint32_t caller_pc[CALLER_PC_COUNT]{0, 0, 0};
  // This boot (what ended the previous one). 0 = not available (host build).
  uint8_t rom_rst[2]{0, 0};
  uint8_t esp_reason{0};  // esp_reset_reason_t
};

// ---- pure core (host-tested) ------------------------------------------------------------------------------------------------
const char *stage_str(Stage s);
const char *cause_str(Cause c);
const char *ended_str(Ended e);
/// Short name of an ESP32 ROM reset code (soc/reset_reasons.h): "SW_CPU" for 0xc; "?" for an unknown code.
const char *rom_reset_name(uint8_t code);

bool record_valid(const Record &r);
/// A cause the firmware announced itself (not none, not the handler's esp_restart_unnamed).
bool is_named_cause(Cause c);
/// Panic, interrupt / task / other watchdog, CPU lock-up, brownout.
bool is_crash_reason(esp_reset_reason_t reason);
/// True for the classes the banner explains in detail and a bench should flag.
bool is_abnormal(Ended e);
Ended classify_previous(bool valid, Cause cause, esp_reset_reason_t reason);

/// Zero the record and claim it for a new boot: stage BOOT_ROM, cause NONE.
void arm(Record &r, uint8_t rom0, uint8_t rom1);
/// Snapshot of the record as the previous boot left it, classified against THIS boot's reset reason; then re-arms the record.
PrevBoot begin_boot_on(Record &r, esp_reset_reason_t reason, uint8_t rom0, uint8_t rom1);
/// Each returns true when the record was written (false: nothing changed, nothing written).
bool advance_stage(Record &r, Stage s, uint32_t now_ms);
bool note_cause(Record &r, Cause c, uint32_t now_ms);
bool note_unnamed_restart(Record &r, const uint32_t *pcs, size_t n);
bool tick_uptime(Record &r, uint32_t now_ms);

// ---- process-wide facade (the record lives in RTC; ESP glue in restart_diagnostics.cpp) ---------------------------------------
/// First call of setup(): reads esp_reset_reason() and the ROM codes, snapshots + re-arms.
void begin_boot();
/// Same with explicit inputs (tests, and begin_boot()).
void begin_boot_with(esp_reset_reason_t reason, uint8_t rom0, uint8_t rom1);
const PrevBoot &previous();
void set_stage(Stage s);
/// Call BEFORE every firmware-requested restart (one line). First note wins.
void note_requested(Cause c);
/// From the main loop: first-loop stage, 30 s stage and the once-per-second last-uptime stamp. Cheap when nothing changes.
void tick(uint32_t now_ms);
/// esp_register_shutdown_handler (ESP only; false when the IDF table is full or on the host).
bool install_shutdown_handler();
/// Tests: back to a cold power-on view (record wiped, no previous boot).
void testing_reset();
/// Tests: what the shutdown handler does, with explicit PCs.
void testing_handler_with(const uint32_t *pcs, size_t n);

}  // namespace restart_diag
}  // namespace openhvac_core
}  // namespace esphome
