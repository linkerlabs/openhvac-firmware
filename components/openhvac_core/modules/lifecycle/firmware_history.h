#pragma once

#include <cstddef>
#include <cstdint>
#include "partition_inspector.h"

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Firmware history: "what ran on this device before the image that is running now?"
//
// Three small, separately testable pieces live here:
//   1. FirmwareIdentity + SemVer compare        (pure value types and functions)
//   2. classify_firmware_change()               (pure decision table, one rule per line)
//   3. FirmwareHistory                          (one NVS u64: which image did this device already handle?)
//
// Design: the OTHER OTA slot always holds the previous firmware, so every "from" detail is read from that slot's headers.
// NVS only remembers the SHA stamp of the last image whose change Home Assistant RECEIVED (WP-ID-1b: the stamp is written
// when `device_boot` is delivered, not at boot), so a change is reported at least once (an undelivered one is reported
// again on the next boot) and never repeated after delivery. There is no record, no version byte, no CRC: never add
// record versioning.
// ==============================================================================

constexpr size_t FW_BRAND_LEN = 16;
constexpr size_t FW_VERSION_LEN = 24;
constexpr size_t FW_COMMIT_LEN = 16;
constexpr size_t FW_SHA_LEN = 17;  // 16 lowercase hex chars (first 8 bytes of app_elf_sha256) + NUL

// Who a firmware image is. Fixed char arrays only: no heap, safe to copy into snapshots and NVS.
struct FirmwareIdentity {
  char brand[FW_BRAND_LEN]{};
  char version[FW_VERSION_LEN]{};
  char commit[FW_COMMIT_LEN]{};
  char sha[FW_SHA_LEN]{};  // image build SHA (first 8 bytes of app_elf_sha256), always set for a real image
  uint32_t build_time{0};  // unix seconds, 0 when unknown

  bool is_empty() const { return this->brand[0] == '\0'; }
  bool has_sha() const { return this->sha[0] != '\0'; }
};

// Truncating, always NUL-terminated copy into a fixed char array (null source gives an empty string).
void copy_text(char *dst, size_t capacity, const char *src);

FirmwareIdentity make_firmware_identity(const char *brand, const char *version, const char *commit,
                                        uint32_t build_time, const char *sha = nullptr);

// The SHA stamp: the first 8 bytes of the image's app_elf_sha256 as one number (the 16 hex chars of FirmwareIdentity::sha).
// False (out untouched) unless `sha_hex` is exactly 16 hex digits.
bool sha_hex_to_stamp(const char *sha_hex, uint64_t &out);

// ------------------------------------------------------------------------------
// 1. Semantic versioning (SemVer 2.0 precedence, no heap)
// ------------------------------------------------------------------------------

struct SemVer {
  uint32_t major{0};
  uint32_t minor{0};
  uint32_t patch{0};
  const char *pre{nullptr};  // pre-release text (after '-', before '+'), points into the parsed string
  size_t pre_len{0};         // 0 = a release version
};

// Parses "[v]MAJOR.MINOR.PATCH[-pre.release][+build]". Returns false for anything else. `out.pre` points into `text`.
bool parse_semver(const char *text, SemVer &out);

// <0, 0, >0. Build metadata is ignored; pre-release identifiers follow SemVer 2.0 rules:
// 0.1.0-alpha.6 < 0.1.0-alpha.10 < 0.1.0-beta < 0.1.0
int compare_semver(const SemVer &a, const SemVer &b);

// ------------------------------------------------------------------------------
// 2. Change classification
// ------------------------------------------------------------------------------

enum class FirmwareChangeKind : uint8_t {
  NONE,
  FIRST_INSTALL,
  UPDATE,
  DOWNGRADE,
  REBUILD,
  BRAND_SWITCH,
  ROLLBACK,
  REVERT,
};

const char *firmware_change_kind_str(FirmwareChangeKind kind);

struct FirmwareChange {
  FirmwareChangeKind kind{FirmwareChangeKind::NONE};
  FirmwareIdentity from{};   // the firmware that ran before; meaningful only when has_from
  bool has_from{false};      // false for NONE and FIRST_INSTALL
};

// Is the running image one this device has not handled yet? (no stored stamp, or a different one)
// The one question both the lifecycle (rollback dedupe) and the classifier ask.
bool is_new_image_since_last_boot(const uint64_t *stored_stamp, const FirmwareIdentity &running);

// `stored_stamp` is the NVS value (nullptr = the key does not exist). `other_slot` is the OpenHVAC image in the other OTA
// slot (nullptr = empty or foreign). Read the other slot only when is_new_image_since_last_boot() is true.
// `rolled_back` is "an UNREPORTED rollback" (SystemLifecycle::is_rollback_unreported(): the rollback was detected and
// `device_boot` has not delivered it yet), `manual_revert` "an unreported user swap" (RTC note, cleared at delivery).
// Both stay true on every boot until `device_boot` is delivered, so an undelivered rollback / revert is classified the
// same way again on the next boot instead of turning into update / downgrade / rebuild. After delivery they are false.
// Rule order, first match wins:
//   1. rolled_back                    -> ROLLBACK      (from = the failed image in the other slot; also when the stored
//                                                       stamp already equals the running one: the failed trial image never
//                                                       delivered its own device_boot, so it never moved the stamp)
//   2. stored stamp == running stamp  -> NONE          (already handled; `none` stays `none`)
//   3. manual_revert                  -> REVERT        (from = the image the user left, in the other slot)
//   4. no other-slot image            -> FIRST_INSTALL (nothing known that ran before)
//   5. brand differs                  -> BRAND_SWITCH  (wins even if the version differs too)
//   6. SemVer greater / lower         -> UPDATE / DOWNGRADE
//   7. same version, and (other commit OR other SHA) -> REBUILD
//   8. identical                      -> NONE
FirmwareChange classify_firmware_change(const uint64_t *stored_stamp, const FirmwareIdentity &running,
                                        const FirmwareIdentity *other_slot, bool rolled_back, bool manual_revert);

// ------------------------------------------------------------------------------
// 2b. The other OTA slot, as shown to Home Assistant (a plain value, built from one inspection)
// ------------------------------------------------------------------------------

enum class OtherSlotStatus : uint8_t {
  PENDING,    // not inspected yet (only before setup() has run the headers-only inspection, i.e. never on the device afterwards)
  BOOTABLE,   // OpenHVAC headers valid and otadata not ABORTED / INVALID (headers only, not a full image verification)
  EMPTY,      // nothing written
  INVALID,    // something is there but it is not safe to boot
  CONDEMNED,  // failed a trial earlier and was marked unbootable
};

const char *other_slot_status_str(OtherSlotStatus status);

struct OtherSlotInfo {
  char slot[8]{"?"};  // "ota_0" / "ota_1"
  OtherSlotStatus status{OtherSlotStatus::PENDING};
  bool has_image{false};  // an OpenHVAC descriptor was read: `image` is meaningful
  bool official{false};
  FirmwareIdentity image{};
};

// "ota_0" -> "ota_1", "ota_1" -> "ota_0", anything else -> "?"
const char *other_slot_label(const char *running_label);

// Pure: one inspection result becomes the info shown in telemetry and the boot banner.
OtherSlotInfo other_slot_info_from_inspection(const SlotInspectionResult &inspection, const char *running_label);

// Same shape for "not inspected yet".
OtherSlotInfo other_slot_info_pending(const char *running_label);

// What this boot knows about firmware history. A plain value copied into PlatformSnapshot; nothing points elsewhere.
struct FirmwareHistorySnapshot {
  OtherSlotInfo other_slot{};
  FirmwareChange last_change{};  // the change detected at this boot (kind NONE when nothing changed)
  bool recipe_cleared{false};    // this boot's commit erased a saved recipe of another brand
};

// The firmware that is running now: brand, version, commit and build time from the build's own macros.
FirmwareIdentity running_firmware_identity();

// One-line texts for the boot banner, e.g. "update from hisense 0.1.0-alpha.5 (abc1234)" / "first install" / "none" and
// "ota_0 bootable mitsubishi 0.1.0-alpha.6 (c71e371)" / "ota_0 inspection pending". Always NUL-terminated within `cap`.
// Only the first 8 hex chars of the SHA are shown (the short form the banner prints as "Firmware Build SHA").
void format_firmware_change_summary(const FirmwareChange &change, char *buf, size_t cap);
void format_other_slot_summary(const OtherSlotInfo &info, char *buf, size_t cap);
// The OpenHVAC identity of a slot's image for the slot-swap banner: "ota_1 mitsubishi 0.1.0-alpha.6 (f54435f-dirty) [31c83aa3]",
// or "ota_1 unknown image" when no OpenHVAC descriptor was read. Never the ESPHome/IDF version of esp_app_desc.
void format_slot_image_identity(const OtherSlotInfo &info, char *buf, size_t cap);

// ------------------------------------------------------------------------------
// 3. The one NVS value: the SHA stamp of the image that last ran
// ------------------------------------------------------------------------------

// Storage seam so the flow is testable on the host.
class FirmwareHistoryStore {
 public:
  virtual ~FirmwareHistoryStore() = default;
  virtual bool read(uint64_t &stamp) = 0;  // false when the key does not exist
  virtual bool write(uint64_t stamp) = 0;
};

class FirmwareHistory {
 public:
  static constexpr const char *NAMESPACE = "fw_history";
  static constexpr const char *KEY_LAST_SHA = "last_sha";  // nvs_set_u64 / nvs_get_u64

  // NVS-backed store (namespace "fw_history", key "last_sha"); no-op on host builds.
  static FirmwareHistoryStore &nvs_store();

  void set_store(FirmwareHistoryStore *store) { this->store_ = store; }

  // The stamp stored by the last handled image. False when the key does not exist (fresh device).
  bool load_last_stamp(uint64_t &out);

  // Stores the running image's stamp. Writes only when it differs from `stored` (nullptr = no key), so a normal reboot
  // never touches flash. Returns true if it wrote. Called when Home Assistant has received `device_boot` (WP-ID-1b), once
  // per delivered change, never per connect.
  bool remember_running(const FirmwareIdentity &running, const uint64_t *stored);

 private:
  FirmwareHistoryStore &store() { return this->store_ != nullptr ? *this->store_ : nvs_store(); }

  FirmwareHistoryStore *store_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
