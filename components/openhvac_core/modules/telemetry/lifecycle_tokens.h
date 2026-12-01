#pragma once

// Machine-readable lifecycle lines for the UART0 console and the live TCP diagnostic stream, in the style of
// `[OPENHVAC:BOOT]`, `[OPENHVAC:WIFI_ONLINE]` and `[OPENHVAC:HVAC_ONLINE]`.
//
// One line per fact, ASCII only, `key=value` pairs separated by single spaces, no spaces inside a value, always ending
// with ` up_ms=<board uptime in ms>` and "\r\n". Absent values are written as `-` so every line of a kind has the same
// keys in the same order (a parser can use one regex per kind). The text of a prose log line may change; these may not:
// the OTA bench recorder (RP2040_HVAC_Jig doc 18) and the ESPHome-independent tools read them.
//
// Kinds (see docs/indepth/telemetry_and_diagnostics.md, "Lifecycle tokens"):
//   [OPENHVAC:CHANGE]   every boot: what differs from the firmware that ran before (kind=none when nothing); the
//                       `kind` of the `device_boot` event Home Assistant receives for this boot
//   [OPENHVAC:PREV]     every boot, right after CHANGE: how the previous boot ended (restart diagnostics)
//   [OPENHVAC:DEVICE_BOOT] `device_boot` was DELIVERED to Home Assistant (once per API connect): boot_id, kind, and
//                       stamped=1 on the delivery that wrote the firmware-history stamp (at most once per boot)
//   [OPENHVAC:TRIAL]    the running image is on OTA probation
//   [OPENHVAC:COMMIT]   the running image was sealed VALID (probation passed, or sealed because an OTA started)
//   [OPENHVAC:ROLLBACK] this boot is the result of a rollback
//   [OPENHVAC:SWAP]     user-requested slot swap: initiated | refused | failed
//   [OPENHVAC:OTA]      an update started, was rejected or failed
//   [OPENHVAC:RECOVERY] Safe Recovery entered | cleared
//   [OPENHVAC:SLOTS]    the running slot and what the other OTA slot holds (once per inspection / status change)
//
// Formatting is pure (host-testable) and bounded: the buffer is TOKEN_BUF_LEN bytes, far below the 256-byte nano-printf
// limit; an over-long line is truncated but still terminated with "\r\n". Emit with fputs-style writes only
// (console_uart::write), never printf("%s").

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "../events/openhvac_events.h"
#include "../lifecycle/firmware_history.h"
#include "../lifecycle/restart_diagnostics.h"

namespace esphome {
namespace openhvac_core {
namespace lifecycle_tokens {

static constexpr size_t TOKEN_BUF_LEN = 224;

// Appends `[OPENHVAC:TAG]` and then ` key=value` pairs into a caller-owned buffer. All writes are bounds checked; three
// bytes are always reserved for "\r\n" and the NUL so end() can terminate a truncated line.
class Line {
 public:
  Line(char *dst, size_t cap, const char *tag) : dst_(dst), cap_(cap) {
    this->append_raw("[OPENHVAC:");
    this->append_raw(tag);
    this->append_raw("]");
  }

  // ` key=value`; value is sanitised (anything not printable ASCII, a space or '=' becomes '_'); null or empty is `-`.
  Line &s(const char *key, const char *value) {
    this->append_raw(" ");
    this->append_raw(key);
    this->append_raw("=");
    if (value == nullptr || value[0] == '\0') {
      this->append_raw("-");
      return *this;
    }
    for (const char *p = value; *p != '\0'; p++) {
      const unsigned char c = static_cast<unsigned char>(*p);
      this->append_char((c <= 0x20 || c >= 0x7F || c == '=') ? '_' : static_cast<char>(c));
    }
    return *this;
  }

  Line &u(const char *key, uint32_t value) {
    char num[12];
    snprintf(num, sizeof(num), "%u", static_cast<unsigned int>(value));
    this->append_raw(" ");
    this->append_raw(key);
    this->append_raw("=");
    this->append_raw(num);
    return *this;
  }

  // Appends ` up_ms=<n>` and "\r\n"; returns the number of bytes in the line (without the NUL).
  size_t end(uint32_t up_ms) {
    this->u("up_ms", up_ms);
    if (this->cap_ < 3) {
      return 0;
    }
    if (this->len_ > this->cap_ - 3) {
      this->len_ = this->cap_ - 3;  // truncated: keep the terminator
    }
    this->dst_[this->len_++] = '\r';
    this->dst_[this->len_++] = '\n';
    this->dst_[this->len_] = '\0';
    return this->len_;
  }

 private:
  void append_char(char c) {
    if (this->cap_ >= 3 && this->len_ + 3 < this->cap_) {
      this->dst_[this->len_++] = c;
    }
  }
  void append_raw(const char *text) {
    for (const char *p = text; p != nullptr && *p != '\0'; p++) {
      this->append_char(*p);
    }
  }

  char *dst_;
  size_t cap_;
  size_t len_{0};
};

// ---- one formatter per kind; each returns the line length (0 when the buffer is unusable) ----

inline size_t format_change(char *dst, size_t cap, const FirmwareChange &c, const char *running_slot, uint32_t up_ms) {
  Line l(dst, cap, "CHANGE");
  l.s("kind", firmware_change_kind_str(c.kind)).s("slot", running_slot);
  l.s("from_brand", c.has_from ? c.from.brand : nullptr);
  l.s("from_version", c.has_from ? c.from.version : nullptr);
  l.s("from_commit", c.has_from ? c.from.commit : nullptr);
  l.s("from_sha", c.has_from ? c.from.sha : nullptr);
  return l.end(up_ms);
}

// `device_boot` reached Home Assistant. `stamped` is 1 when this delivery wrote the firmware-history stamp (the first
// delivery of a boot whose stamp was not already current); a reconnect of the same boot repeats the line with stamped=0.
inline size_t format_device_boot(char *dst, size_t cap, const char *boot_id, const char *kind, bool stamped,
                                 uint32_t up_ms) {
  Line l(dst, cap, "DEVICE_BOOT");
  l.s("boot_id", boot_id).s("kind", kind).u("delivered", 1).u("stamped", stamped ? 1u : 0u);
  return l.end(up_ms);
}

inline size_t format_trial(char *dst, size_t cap, const OtaTrialStartedEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "TRIAL");
  l.s("slot", e.slot.c_str()).s("version", e.version.c_str()).u("probation_s", e.probation_s).u("boot_count", e.boot_count);
  return l.end(up_ms);
}

inline size_t format_commit(char *dst, size_t cap, const StabilityQualifiedEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "COMMIT");
  l.s("slot", e.active_slot.c_str()).s("reason", e.reason.c_str()).s("wifi_gate", e.wifi_gate.c_str());
  l.u("uptime_s", e.uptime_ms / 1000);
  return l.end(up_ms);
}

inline size_t format_rollback(char *dst, size_t cap, const OtaRollbackEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "ROLLBACK");
  l.s("failed_slot", e.failed_slot.c_str()).s("failed_ver", e.failed_ver.c_str());
  l.s("reverted_slot", e.reverted_slot.c_str()).s("reason", e.reason.c_str()).u("count", e.rollback_count);
  return l.end(up_ms);
}

// state: "initiated" (from, target, target_version), "refused" or "failed" (reason).
inline size_t format_swap(char *dst, size_t cap, const char *state, const char *from_slot, const char *target_slot,
                          const char *target_version, const char *reason, uint32_t up_ms) {
  Line l(dst, cap, "SWAP");
  l.s("state", state).s("from", from_slot).s("target", target_slot).s("target_version", target_version);
  l.s("reason", reason);
  return l.end(up_ms);
}

// An update began; `on_trial` says the running image was still on probation (it is sealed VALID first: a [COMMIT]
// line with reason=ota_started follows).
inline size_t format_ota_started(char *dst, size_t cap, bool on_trial, uint32_t up_ms) {
  Line l(dst, cap, "OTA");
  l.s("state", "started").u("on_trial", on_trial ? 1u : 0u);
  return l.end(up_ms);
}

inline size_t format_ota_rejected(char *dst, size_t cap, const OtaRejectedEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "OTA");
  l.s("state", "rejected").s("reason", e.reason.c_str()).s("found_brand", e.found_brand.c_str());
  l.s("running_brand", e.running_brand.c_str()).u("after_reboot", e.after_reboot ? 1u : 0u);
  return l.end(up_ms);
}

// An update failed (ESPHome OTA_ERROR). stage and reason come from classify_ota_error(); progress_pct is the last transfer
// percentage seen, `-` when no data had been received yet.
inline size_t format_ota_failed(char *dst, size_t cap, const OtaFailedEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "OTA");
  l.s("state", "failed").s("stage", e.stage.c_str()).s("reason", e.reason.c_str());
  if (e.has_progress) {
    l.u("progress_pct", e.progress_pct);
  } else {
    l.s("progress_pct", nullptr);
  }
  return l.end(up_ms);
}

inline size_t format_recovery_entered(char *dst, size_t cap, const SafeRecoveryEnteredEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "RECOVERY");
  l.s("state", "entered").s("slot", e.slot.c_str()).u("unstable_boots", e.unstable_boots);
  l.s("reset_reason", e.reset_reason.c_str());
  return l.end(up_ms);
}

inline size_t format_recovery_cleared(char *dst, size_t cap, const SafeRecoveryClearedEvent &e, uint32_t up_ms) {
  Line l(dst, cap, "RECOVERY");
  l.s("state", "cleared").s("slot", e.slot.c_str()).u("uptime_s", e.uptime_s);
  return l.end(up_ms);
}

// How the PREVIOUS boot ended, once per boot right after [OPENHVAC:CHANGE]. Keys: ended (power | no_record | requested |
// unnamed_restart | unexplained | crash | other), cause (what the firmware announced, `-` without a valid record), stage (how
// far the previous boot got), last_up_ms (its last recorded uptime), rst (this boot's ROM reset code of core 0, `0xc` = SW_CPU),
// caller (first PC of an unannounced esp_restart(), `0x400d1234`, else `-`). A bench should flag ended=unexplained and
// ended=unnamed_restart. Two small number buffers on the stack, nothing else.
inline size_t format_prev(char *dst, size_t cap, const restart_diag::PrevBoot &p, uint32_t up_ms) {
  Line l(dst, cap, "PREV");
  l.s("ended", restart_diag::ended_str(p.ended));
  l.s("cause", p.record_valid ? restart_diag::cause_str(p.cause) : nullptr);
  l.s("stage", p.record_valid ? restart_diag::stage_str(p.stage) : nullptr);
  if (p.record_valid) {
    l.u("last_up_ms", p.last_up_ms);
  } else {
    l.s("last_up_ms", nullptr);
  }
  char rst[8];
  if (p.rom_rst[0] != 0) {
    snprintf(rst, sizeof(rst), "0x%x", static_cast<unsigned int>(p.rom_rst[0]));
    l.s("rst", rst);
  } else {
    l.s("rst", nullptr);
  }
  char caller[12];
  if (p.record_valid && p.cause == restart_diag::Cause::ESP_RESTART_UNNAMED && p.pc_count > 0) {
    snprintf(caller, sizeof(caller), "0x%08x", static_cast<unsigned int>(p.caller_pc[0]));
    l.s("caller", caller);
  } else {
    l.s("caller", nullptr);
  }
  return l.end(up_ms);
}

// The running image's identity and what the other OTA slot holds, as one line. Stack budget: a typical line is about
// 270 bytes and the worst case (brand 15, version 23, commit 15 characters, 10-digit up_ms) about 305, so this one token
// uses SLOTS_BUF_LEN (320) instead of TOKEN_BUF_LEN. That is safe: Line appends by hand and the result goes out through
// console_uart::write, no vsnprintf ever sees the whole line (only the 12-byte number buffer). `other_*` are null/empty
// when the inspection read no OpenHVAC descriptor (written as `-`). `other_status` is the OtherSlotStatus name.
static constexpr size_t SLOTS_BUF_LEN = 320;

inline size_t format_slots(char *dst, size_t cap, const char *running, const char *running_brand,
                           const char *running_version, const char *running_sha, const char *other,
                           const char *other_status, const char *other_brand, const char *other_version,
                           const char *other_commit, const char *other_sha, uint32_t up_ms) {
  Line l(dst, cap, "SLOTS");
  l.s("running", running).s("running_brand", running_brand).s("running_version", running_version);
  l.s("running_sha", running_sha).s("other", other).s("other_status", other_status).s("other_brand", other_brand);
  l.s("other_version", other_version).s("other_commit", other_commit).s("other_sha", other_sha);
  return l.end(up_ms);
}

}  // namespace lifecycle_tokens
}  // namespace openhvac_core
}  // namespace esphome
