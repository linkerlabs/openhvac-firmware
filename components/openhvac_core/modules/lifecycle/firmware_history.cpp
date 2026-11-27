#include "firmware_history.h"
#include <cstdio>
#include <cstring>
#include <string>
#include "partition_inspector.h"
#include "../events/openhvac_events.h"
#include "../utils/system_info.h"
#include "../utils/build_epoch.h"

#ifdef USE_ESP32
#include <nvs.h>
#include <nvs_flash.h>
#include "esphome/core/log.h"
#endif

namespace esphome {
namespace openhvac_core {

#ifdef USE_ESP32
static const char *const TAG = "openhvac.history";
#endif

// ==============================================================================
// Identity helpers
// ==============================================================================

void copy_text(char *dst, size_t capacity, const char *src) {
  if (dst == nullptr || capacity == 0) {
    return;
  }
  size_t n = 0;
  if (src != nullptr) {
    while (n + 1 < capacity && src[n] != '\0') {
      dst[n] = src[n];
      n++;
    }
  }
  dst[n] = '\0';
}

// Copy of a fixed-size field that may lack a terminator: reads at most src_capacity bytes.
static void copy_field(char *dst, size_t capacity, const char *src, size_t src_capacity) {
  size_t n = 0;
  while (n + 1 < capacity && n < src_capacity && src[n] != '\0') {
    dst[n] = src[n];
    n++;
  }
  dst[n] = '\0';
}

FirmwareIdentity make_firmware_identity(const char *brand, const char *version, const char *commit,
                                        uint32_t build_time, const char *sha) {
  FirmwareIdentity id;
  copy_text(id.brand, sizeof(id.brand), brand);
  copy_text(id.version, sizeof(id.version), version);
  copy_text(id.commit, sizeof(id.commit), commit);
  copy_text(id.sha, sizeof(id.sha), sha);
  id.build_time = build_time;
  return id;
}

static bool is_same_brand(const FirmwareIdentity &a, const FirmwareIdentity &b) {
  return normalize_brand(a.brand, sizeof(a.brand)) == normalize_brand(b.brand, sizeof(b.brand));
}

bool is_same_firmware(const FirmwareIdentity &a, const FirmwareIdentity &b) {
  return is_same_brand(a, b) && strcmp(a.version, b.version) == 0 && strcmp(a.commit, b.commit) == 0;
}

// Two build SHAs disagree only when both are known: an unknown SHA (v1 record, unreadable image) proves nothing.
static bool sha_differs(const FirmwareIdentity &a, const FirmwareIdentity &b) {
  return a.has_sha() && b.has_sha() && strcmp(a.sha, b.sha) != 0;
}

bool is_same_image(const FirmwareIdentity &a, const FirmwareIdentity &b) {
  return is_same_firmware(a, b) && !sha_differs(a, b);
}

// ==============================================================================
// 1. SemVer
// ==============================================================================

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_semver_char(char c) { return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-'; }

// One or more digits (at most 9, so the value always fits in uint32_t). Advances `p` past them.
static bool parse_number(const char *&p, uint32_t &out) {
  size_t digits = 0;
  uint32_t value = 0;
  while (is_digit(*p)) {
    if (++digits > 9) {
      return false;
    }
    value = value * 10 + static_cast<uint32_t>(*p - '0');
    p++;
  }
  out = value;
  return digits > 0;
}

// Dot-separated identifiers of [0-9A-Za-z-], none empty. Walks to the end of the run and returns its length.
static bool scan_dotted_identifiers(const char *start, size_t &len_out) {
  const char *p = start;
  bool identifier_has_chars = false;
  while (is_semver_char(*p) || *p == '.') {
    if (*p == '.') {
      if (!identifier_has_chars) {
        return false;  // empty identifier
      }
      identifier_has_chars = false;
    } else {
      identifier_has_chars = true;
    }
    p++;
  }
  len_out = static_cast<size_t>(p - start);
  return identifier_has_chars;  // also rejects an empty run and a trailing '.'
}

bool parse_semver(const char *text, SemVer &out) {
  if (text == nullptr) {
    return false;
  }
  const char *p = text;
  if (*p == 'v' || *p == 'V') {
    p++;  // a leading "v" is ignored: "v1.2.3" == "1.2.3"
  }

  SemVer v;
  if (!parse_number(p, v.major) || *p++ != '.') return false;
  if (!parse_number(p, v.minor) || *p++ != '.') return false;
  if (!parse_number(p, v.patch)) return false;

  if (*p == '-') {
    p++;
    size_t pre_len = 0;
    if (!scan_dotted_identifiers(p, pre_len)) {
      return false;
    }
    v.pre = p;
    v.pre_len = pre_len;
    p += pre_len;
  }
  if (*p == '+') {
    p++;
    size_t build_len = 0;
    if (!scan_dotted_identifiers(p, build_len)) {
      return false;
    }
    p += build_len;
  }
  if (*p != '\0') {
    return false;
  }
  out = v;
  return true;
}

static int compare_u32(uint32_t a, uint32_t b) { return (a > b) - (a < b); }

// Next dot-separated identifier of [p, end): returns its length and moves `p` past it and the dot.
static size_t take_identifier(const char *&p, const char *end) {
  const char *start = p;
  while (p < end && *p != '.') {
    p++;
  }
  const size_t len = static_cast<size_t>(p - start);
  if (p < end) {
    p++;  // skip the dot
  }
  return len;
}

static bool is_numeric_identifier(const char *s, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (!is_digit(s[i])) return false;
  }
  return len > 0;
}

// Numeric identifiers compare by value (no overflow: strip leading zeros, then length, then digits).
static int compare_numeric_identifiers(const char *a, size_t alen, const char *b, size_t blen) {
  while (alen > 1 && *a == '0') { a++; alen--; }
  while (blen > 1 && *b == '0') { b++; blen--; }
  if (alen != blen) {
    return alen < blen ? -1 : 1;
  }
  const int c = memcmp(a, b, alen);
  return (c > 0) - (c < 0);
}

static int compare_identifiers(const char *a, size_t alen, const char *b, size_t blen) {
  const bool a_num = is_numeric_identifier(a, alen);
  const bool b_num = is_numeric_identifier(b, blen);
  if (a_num && b_num) {
    return compare_numeric_identifiers(a, alen, b, blen);
  }
  if (a_num != b_num) {
    return a_num ? -1 : 1;  // numeric identifiers rank below alphanumeric ones
  }
  const size_t common = alen < blen ? alen : blen;
  const int c = memcmp(a, b, common);
  if (c != 0) {
    return (c > 0) - (c < 0);
  }
  return compare_u32(static_cast<uint32_t>(alen), static_cast<uint32_t>(blen));
}

static int compare_prerelease(const SemVer &a, const SemVer &b) {
  if (a.pre_len == 0 && b.pre_len == 0) return 0;
  if (a.pre_len == 0) return 1;   // a release outranks any of its pre-releases
  if (b.pre_len == 0) return -1;

  const char *pa = a.pre;
  const char *pb = b.pre;
  const char *end_a = a.pre + a.pre_len;
  const char *end_b = b.pre + b.pre_len;
  while (pa < end_a && pb < end_b) {
    const char *id_a = pa;
    const char *id_b = pb;
    const size_t len_a = take_identifier(pa, end_a);
    const size_t len_b = take_identifier(pb, end_b);
    const int c = compare_identifiers(id_a, len_a, id_b, len_b);
    if (c != 0) {
      return c;
    }
  }
  // Same leading identifiers: the one with more identifiers is higher.
  if (pa < end_a) return 1;
  if (pb < end_b) return -1;
  return 0;
}

int compare_semver(const SemVer &a, const SemVer &b) {
  int c = compare_u32(a.major, b.major);
  if (c != 0) return c;
  c = compare_u32(a.minor, b.minor);
  if (c != 0) return c;
  c = compare_u32(a.patch, b.patch);
  if (c != 0) return c;
  return compare_prerelease(a, b);
}

// ==============================================================================
// 2. Change classification
// ==============================================================================

const char *firmware_change_kind_str(FirmwareChangeKind kind) {
  switch (kind) {
    case FirmwareChangeKind::NONE:          return "none";
    case FirmwareChangeKind::FIRST_INSTALL: return "first_install";
    case FirmwareChangeKind::UPDATE:        return "update";
    case FirmwareChangeKind::DOWNGRADE:     return "downgrade";
    case FirmwareChangeKind::REBUILD:       return "rebuild";
    case FirmwareChangeKind::BRAND_SWITCH:  return "brand_switch";
    case FirmwareChangeKind::ROLLBACK:      return "rollback";
    case FirmwareChangeKind::REVERT:        return "revert";
  }
  return "none";
}

static FirmwareChange make_change(FirmwareChangeKind kind, const FirmwareIdentity *from) {
  FirmwareChange change;
  change.kind = kind;
  if (from != nullptr) {
    change.from = *from;
    change.has_from = true;
  }
  return change;
}

// Rules 4-7: how does the running image differ from the one that ran before it?
static FirmwareChange compare_images(const FirmwareIdentity &before, const FirmwareIdentity &running) {
  // Rule 4: a different HVAC brand is the most important change, even if the version moved as well.
  if (!is_same_brand(before, running)) {
    return make_change(FirmwareChangeKind::BRAND_SWITCH, &before);
  }

  // Rule 5: same brand, so the version decides. Versions that are not SemVer fall through to the commit check.
  SemVer before_ver;
  SemVer running_ver;
  if (parse_semver(before.version, before_ver) && parse_semver(running.version, running_ver)) {
    const int order = compare_semver(running_ver, before_ver);
    if (order > 0) return make_change(FirmwareChangeKind::UPDATE, &before);
    if (order < 0) return make_change(FirmwareChangeKind::DOWNGRADE, &before);
  }

  // Rule 6: same version, different build (typical for development builds): another commit, or the same commit
  // (every "-dirty" desk build) with a different image build SHA. An unknown SHA never counts as different.
  if (strcmp(before.commit, running.commit) != 0 || sha_differs(before, running)) {
    return make_change(FirmwareChangeKind::REBUILD, &before);
  }

  // Rule 7: nothing changed (brand, version, commit and, when both are known, SHA all equal).
  return make_change(FirmwareChangeKind::NONE, nullptr);
}

FirmwareChange classify_firmware_change(const FirmwareIdentity *previous, const FirmwareIdentity &running,
                                        const FirmwareIdentity *other_slot, bool rolled_back, bool manual_revert) {
  const FirmwareIdentity *before = (previous != nullptr && !previous->is_empty()) ? previous : nullptr;

  // Rule 1: the bootloader fell back from an image that failed its trial. The record still names that image.
  if (rolled_back) {
    return make_change(FirmwareChangeKind::ROLLBACK, before);
  }

  // Rule 2: the user asked for the other slot (rollback_boot_slot). The record names the image they left.
  if (manual_revert) {
    return make_change(FirmwareChangeKind::REVERT, before);
  }

  // Rule 3: no record yet. A board that ran older firmware still has that image in the other slot, so compare with it
  // instead of reporting a false first install.
  if (before == nullptr) {
    if (other_slot != nullptr && !other_slot->is_empty()) {
      return compare_images(*other_slot, running);
    }
    return make_change(FirmwareChangeKind::FIRST_INSTALL, nullptr);
  }

  return compare_images(*before, running);
}

// ==============================================================================
// 2b. The other OTA slot
// ==============================================================================

const char *other_slot_status_str(OtherSlotStatus status) {
  switch (status) {
    case OtherSlotStatus::PENDING:   return "pending";
    case OtherSlotStatus::BOOTABLE:  return "bootable";
    case OtherSlotStatus::EMPTY:     return "empty";
    case OtherSlotStatus::INVALID:   return "invalid";
    case OtherSlotStatus::CONDEMNED: return "condemned";
  }
  return "invalid";
}

const char *other_slot_label(const char *running_label) {
  if (running_label != nullptr && strcmp(running_label, "ota_0") == 0) return "ota_1";
  if (running_label != nullptr && strcmp(running_label, "ota_1") == 0) return "ota_0";
  return "?";
}

OtherSlotInfo other_slot_info_pending(const char *running_label) {
  OtherSlotInfo info;
  copy_text(info.slot, sizeof(info.slot), other_slot_label(running_label));
  return info;
}

OtherSlotInfo other_slot_info_from_inspection(const SlotInspectionResult &inspection, const char *running_label) {
  OtherSlotInfo info = other_slot_info_pending(running_label);
  // The inspection knows the slot label for certain; the running label is only the fallback.
  if (inspection.inactive_slot != "unknown" && !inspection.inactive_slot.empty()) {
    copy_text(info.slot, sizeof(info.slot), inspection.inactive_slot.c_str());
  }

  // Why this order: a safe image is bootable whatever else is true; an unwritten slot is not an error; a condemned
  // slot is reported as such; everything else is simply not bootable.
  if (inspection.is_safe_to_boot) {
    info.status = OtherSlotStatus::BOOTABLE;
  } else if (inspection.is_empty) {
    info.status = OtherSlotStatus::EMPTY;
  } else if (inspection.is_condemned) {
    info.status = OtherSlotStatus::CONDEMNED;
  } else {
    info.status = OtherSlotStatus::INVALID;
  }

  // Brand, version and commit are shown only when the inspection read an OpenHVAC descriptor.
  if (!inspection.found_brand.empty()) {
    info.has_image = true;
    info.official = inspection.is_official;
    info.image = make_firmware_identity(inspection.found_brand.c_str(), inspection.desc_version.c_str(),
                                        inspection.desc_commit.c_str(), inspection.desc_build_time,
                                        inspection.short_sha.size() == 16 ? inspection.short_sha.c_str() : nullptr);
  }
  return info;
}

FirmwareIdentity running_firmware_identity() {
  char sha[FW_SHA_LEN] = {};
  system_info::get_build_sha(sha, sizeof(sha));
  return make_firmware_identity(system_info::get_brand(), system_info::get_firmware_version(),
                                system_info::get_git_commit(), system_info::get_build_epoch(), sha);
}

FirmwareChangedEvent build_firmware_changed_event(const FirmwareChange &change, const char *running_slot) {
  FirmwareChangedEvent evt;
  evt.kind = firmware_change_kind_str(change.kind);
  evt.slot = running_slot;
  if (change.has_from) {
    evt.has_from = true;
    evt.from_brand = change.from.brand;
    evt.from_version = change.from.version;
    evt.from_commit = change.from.commit;
    evt.from_sha = change.from.sha;
  }
  // recipe_cleared travels only with a brand switch: it is the only change that erases a recipe.
  evt.is_brand_switch = (change.kind == FirmwareChangeKind::BRAND_SWITCH);
  evt.recipe_cleared = change.recipe_cleared;
  return evt;
}

void format_firmware_change_summary(const FirmwareChange &change, char *buf, size_t cap) {
  if (buf == nullptr || cap == 0) {
    return;
  }
  if (change.kind == FirmwareChangeKind::FIRST_INSTALL) {
    snprintf(buf, cap, "first install");
  } else if (change.kind == FirmwareChangeKind::NONE) {
    snprintf(buf, cap, "none");
  } else if (change.has_from) {
    snprintf(buf, cap, "%s from %s %s (%s) [%.8s]", firmware_change_kind_str(change.kind), change.from.brand,
             change.from.version, change.from.commit, change.from.has_sha() ? change.from.sha : "?");
  } else {
    snprintf(buf, cap, "%s", firmware_change_kind_str(change.kind));
  }
}

void format_other_slot_summary(const OtherSlotInfo &info, char *buf, size_t cap) {
  if (buf == nullptr || cap == 0) {
    return;
  }
  if (info.has_image) {
    snprintf(buf, cap, "%s %s %s %s (%s) [%.8s]", info.slot, other_slot_status_str(info.status), info.image.brand,
             info.image.version, info.image.commit, info.image.has_sha() ? info.image.sha : "?");
  } else {
    snprintf(buf, cap, "%s %s", info.slot, other_slot_status_str(info.status));
  }
}

// ==============================================================================
// 3. NVS record
// ==============================================================================

uint32_t crc32_ieee(const uint8_t *data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

static uint32_t record_crc(const FirmwareHistoryRecord &rec) {
  return crc32_ieee(reinterpret_cast<const uint8_t *>(&rec), offsetof(FirmwareHistoryRecord, crc));
}

FirmwareHistoryRecord serialize_history_record(const FirmwareIdentity &identity) {
  FirmwareHistoryRecord rec;
  memset(&rec, 0, sizeof(rec));
  rec.magic = HISTORY_RECORD_MAGIC;
  rec.record_ver = HISTORY_RECORD_VER;
  copy_text(rec.brand, sizeof(rec.brand), identity.brand);
  copy_text(rec.version, sizeof(rec.version), identity.version);
  copy_text(rec.commit, sizeof(rec.commit), identity.commit);
  copy_text(rec.sha, sizeof(rec.sha), identity.sha);
  rec.build_time = identity.build_time;
  rec.crc = record_crc(rec);
  return rec;
}

bool deserialize_history_record(const FirmwareHistoryRecord &rec, size_t record_len, FirmwareIdentity &out) {
  FirmwareIdentity id;
  if (record_len == HISTORY_RECORD_V1_LEN) {
    // Version 1: the same fields without the SHA, which stays empty (unknown).
    FirmwareHistoryRecordV1 v1;
    memcpy(&v1, &rec, sizeof(v1));
    if (v1.magic != HISTORY_RECORD_MAGIC || v1.record_ver != 1) return false;
    if (v1.crc != crc32_ieee(reinterpret_cast<const uint8_t *>(&v1), offsetof(FirmwareHistoryRecordV1, crc))) {
      return false;
    }
    copy_field(id.brand, sizeof(id.brand), v1.brand, sizeof(v1.brand));
    copy_field(id.version, sizeof(id.version), v1.version, sizeof(v1.version));
    copy_field(id.commit, sizeof(id.commit), v1.commit, sizeof(v1.commit));
    id.build_time = v1.build_time;
    out = id;
    return true;
  }
  if (record_len != sizeof(FirmwareHistoryRecord)) return false;
  if (rec.magic != HISTORY_RECORD_MAGIC || rec.record_ver != HISTORY_RECORD_VER) return false;
  if (rec.crc != record_crc(rec)) return false;

  // The CRC passed, but never trust a string without a terminator: read each field only up to its own size.
  copy_field(id.brand, sizeof(id.brand), rec.brand, sizeof(rec.brand));
  copy_field(id.version, sizeof(id.version), rec.version, sizeof(rec.version));
  copy_field(id.commit, sizeof(id.commit), rec.commit, sizeof(rec.commit));
  copy_field(id.sha, sizeof(id.sha), rec.sha, sizeof(rec.sha));
  id.build_time = rec.build_time;
  out = id;
  return true;
}

namespace {

class NvsFirmwareHistoryStore : public FirmwareHistoryStore {
 public:
  bool read(FirmwareHistoryRecord &rec, size_t &len) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(FirmwareHistory::NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;
    }
    size_t stored_size = 0;
    esp_err_t err = nvs_get_blob(handle, FirmwareHistory::KEY_LAST_BOOT, nullptr, &stored_size);
    // Current (v2) and version-1 records are both accepted; deserialize_history_record() tells them apart by length.
    if (err != ESP_OK || (stored_size != sizeof(rec) && stored_size != HISTORY_RECORD_V1_LEN)) {
      nvs_close(handle);
      return false;
    }
    memset(&rec, 0, sizeof(rec));
    len = stored_size;
    err = nvs_get_blob(handle, FirmwareHistory::KEY_LAST_BOOT, &rec, &len);
    nvs_close(handle);
    return err == ESP_OK;
#else
    (void) rec;
    (void) len;
    return false;
#endif
  }

  bool write(const FirmwareHistoryRecord &rec) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(FirmwareHistory::NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      ESP_LOGE(TAG, "Failed to open NVS namespace '%s' for writing", FirmwareHistory::NAMESPACE);
      return false;
    }
    esp_err_t err = nvs_set_blob(handle, FirmwareHistory::KEY_LAST_BOOT, &rec, sizeof(rec));
    if (err == ESP_OK) {
      err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to commit firmware history to NVS (err=%d)", err);
    }
    return err == ESP_OK;
#else
    (void) rec;
    return false;
#endif
  }
};

}  // namespace

FirmwareHistoryStore &FirmwareHistory::nvs_store() {
  static NvsFirmwareHistoryStore store;
  return store;
}

bool FirmwareHistory::load_previous(FirmwareIdentity &out) {
  FirmwareHistoryRecord rec{};
  size_t len = 0;
  if (!this->store().read(rec, len)) {
    return false;
  }
  return deserialize_history_record(rec, len, out);
}

bool FirmwareHistory::remember_running(const FirmwareIdentity &running, const FirmwareIdentity *previous) {
  // Why: a normal reboot runs the same image, and flash writes are a finite resource.
  // A version-1 record has no SHA, so one write upgrades it; an unchanged image never writes again.
  if (previous != nullptr && is_same_image(*previous, running) && strcmp(previous->sha, running.sha) == 0) {
    return false;
  }
  return this->store().write(serialize_history_record(running));
}

}  // namespace openhvac_core
}  // namespace esphome
