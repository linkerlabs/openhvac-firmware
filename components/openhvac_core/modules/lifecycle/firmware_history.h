#pragma once

#include <cstddef>
#include <cstdint>
#include "partition_inspector.h"

namespace esphome {
namespace openhvac_core {

struct FirmwareChangedEvent;

// ==============================================================================
// Firmware history: "what ran on this device before the image that is running now?"
//
// Three small, separately testable pieces live here:
//   1. FirmwareIdentity + SemVer compare        (pure value types and functions)
//   2. classify_firmware_change()               (pure decision table, one rule per line)
//   3. FirmwareHistoryRecord + FirmwareHistory  (the NVS record of the last booted firmware)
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
  char sha[FW_SHA_LEN]{};  // image build SHA, empty when unknown (e.g. a version-1 NVS record)
  uint32_t build_time{0};  // unix seconds, 0 when unknown

  bool is_empty() const { return this->brand[0] == '\0'; }
  bool has_sha() const { return this->sha[0] != '\0'; }
};

// Truncating, always NUL-terminated copy into a fixed char array (null source gives an empty string).
void copy_text(char *dst, size_t capacity, const char *src);

FirmwareIdentity make_firmware_identity(const char *brand, const char *version, const char *commit,
                                        uint32_t build_time, const char *sha = nullptr);

// Same brand (normalized), version and commit. build_time and sha are deliberately ignored (see is_same_image).
bool is_same_firmware(const FirmwareIdentity &a, const FirmwareIdentity &b);

// is_same_firmware() and, when both build SHAs are known, an equal SHA. An unknown SHA never makes images differ.
bool is_same_image(const FirmwareIdentity &a, const FirmwareIdentity &b);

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
  bool recipe_cleared{false};  // BRAND_SWITCH only: the old brand's saved recipe was erased
};

// Rule order, first match wins:
//   1. rolled_back                 -> ROLLBACK     (from = the image that failed its trial)
//   2. manual_revert               -> REVERT       (from = the image the user left)
//   3. no previous record          -> compare with the other slot (rules 4-7) if it holds an image, else FIRST_INSTALL
//   4. brand differs               -> BRAND_SWITCH (wins even if the version differs too)
//   5. SemVer greater / lower      -> UPDATE / DOWNGRADE
//   6. same version, and (other commit OR both build SHAs known and different) -> REBUILD
//   7. identical (equal SHA whenever both SHAs are known)                       -> NONE
FirmwareChange classify_firmware_change(const FirmwareIdentity *previous, const FirmwareIdentity &running,
                                        const FirmwareIdentity *other_slot, bool rolled_back, bool manual_revert);

// ------------------------------------------------------------------------------
// 2b. The other OTA slot, as shown to Home Assistant (a plain value, built from one inspection)
// ------------------------------------------------------------------------------

enum class OtherSlotStatus : uint8_t {
  PENDING,    // not inspected yet (the inspection runs ~30 s after Wi-Fi, or when a swap needs it)
  BOOTABLE,   // a valid OpenHVAC image that is safe to boot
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
};

// The firmware that is running now: brand, version, commit and build time from the build's own macros.
FirmwareIdentity running_firmware_identity();

// Event for Home Assistant. `slot` is the slot that is running now.
FirmwareChangedEvent build_firmware_changed_event(const FirmwareChange &change, const char *running_slot);

// One-line texts for the boot banner, e.g. "update from hisense 0.1.0-alpha.5 (abc1234)" / "first install" / "none" and
// "ota_0 bootable mitsubishi 0.1.0-alpha.6 (c71e371)" / "ota_0 pending". Always NUL-terminated within `cap`.
// Only the first 8 hex chars of the SHA are shown (the short form the banner prints as "Firmware Build SHA").
void format_firmware_change_summary(const FirmwareChange &change, char *buf, size_t cap);
void format_other_slot_summary(const OtherSlotInfo &info, char *buf, size_t cap);

// ------------------------------------------------------------------------------
// 3. NVS record of the last booted firmware
// ------------------------------------------------------------------------------

constexpr uint8_t HISTORY_RECORD_MAGIC = 0x46;  // 'F'
constexpr uint8_t HISTORY_RECORD_VER = 2;  // 2 adds the build SHA; version-1 records still load (SHA unknown)

struct __attribute__((packed)) FirmwareHistoryRecord {
  uint8_t magic;
  uint8_t record_ver;
  char brand[FW_BRAND_LEN];
  char version[FW_VERSION_LEN];
  char commit[FW_COMMIT_LEN];
  char sha[FW_SHA_LEN];
  uint32_t build_time;
  uint32_t crc;  // CRC-32 of every byte before this field
};
static_assert(sizeof(FirmwareHistoryRecord) == 83, "FirmwareHistoryRecord layout is part of the on-flash format");

// The version-1 layout (no SHA). Only read, never written.
struct __attribute__((packed)) FirmwareHistoryRecordV1 {
  uint8_t magic;
  uint8_t record_ver;
  char brand[FW_BRAND_LEN];
  char version[FW_VERSION_LEN];
  char commit[FW_COMMIT_LEN];
  uint32_t build_time;
  uint32_t crc;
};
static_assert(sizeof(FirmwareHistoryRecordV1) == 66, "version-1 record layout is on-flash format");
constexpr size_t HISTORY_RECORD_V1_LEN = sizeof(FirmwareHistoryRecordV1);

uint32_t crc32_ieee(const uint8_t *data, size_t len);

FirmwareHistoryRecord serialize_history_record(const FirmwareIdentity &identity);

// A version-1 record (record_len == HISTORY_RECORD_V1_LEN, bytes at the start of `rec`) loads with an empty SHA.
// False (and `out` untouched) for a wrong length, magic, version or CRC. Strings are always NUL-terminated in `out`.
bool deserialize_history_record(const FirmwareHistoryRecord &rec, size_t record_len, FirmwareIdentity &out);

// Storage seam so the flow is testable on the host.
class FirmwareHistoryStore {
 public:
  virtual ~FirmwareHistoryStore() = default;
  virtual bool read(FirmwareHistoryRecord &rec, size_t &len) = 0;
  virtual bool write(const FirmwareHistoryRecord &rec) = 0;
};

class FirmwareHistory {
 public:
  static constexpr const char *NAMESPACE = "fw_history";
  static constexpr const char *KEY_LAST_BOOT = "last_boot";

  // NVS-backed store (namespace "fw_history", key "last_boot"); no-op on host builds.
  static FirmwareHistoryStore &nvs_store();

  void set_store(FirmwareHistoryStore *store) { this->store_ = store; }

  // The firmware that booted last time. False when there is no valid record (fresh device or corrupt data).
  bool load_previous(FirmwareIdentity &out);

  // Stores the running firmware as "last booted". Writes only when it differs from `previous`
  // (nullptr = no previous record), so a normal reboot never touches flash. Returns true if it wrote.
  bool remember_running(const FirmwareIdentity &running, const FirmwareIdentity *previous);

 private:
  FirmwareHistoryStore &store() { return this->store_ != nullptr ? *this->store_ : nvs_store(); }

  FirmwareHistoryStore *store_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
