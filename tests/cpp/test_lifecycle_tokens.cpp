// Lifecycle tokens: [OPENHVAC:CHANGE|TRIAL|COMMIT|ROLLBACK|SWAP|OTA|RECOVERY|SLOTS] one-line machine-readable console lines.
// The format is a contract with the OTA bench recorder (jig doc 18): key order, `-` for absent, trailing up_ms, CRLF.
#include "framework/test_framework.h"
#include "modules/telemetry/lifecycle_tokens.h"
#include "modules/lifecycle/ota_failure.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;
using namespace esphome::openhvac_core::lifecycle_tokens;

TEST_CASE(lifecycle_token_trial_exact_format) {
  OtaTrialStartedEvent e;
  e.slot = "ota_1";
  e.version = "0.1.0-alpha.1";
  e.probation_s = 30;
  e.boot_count = 2;
  char buf[TOKEN_BUF_LEN];
  const size_t n = format_trial(buf, sizeof(buf), e, 3412);
  CHECK_EQ(std::string(buf), "[OPENHVAC:TRIAL] slot=ota_1 version=0.1.0-alpha.1 probation_s=30 boot_count=2 up_ms=3412\r\n");
  CHECK_EQ(n, std::strlen(buf));
}

TEST_CASE(lifecycle_token_commit_with_and_without_wifi_gate) {
  StabilityQualifiedEvent e{30000, "ota_0"};
  e.reason = "probation_passed";
  e.wifi_gate = "connected";
  char buf[TOKEN_BUF_LEN];
  format_commit(buf, sizeof(buf), e, 30012);
  CHECK_EQ(std::string(buf), "[OPENHVAC:COMMIT] slot=ota_0 reason=probation_passed wifi_gate=connected uptime_s=30 up_ms=30012\r\n");

  StabilityQualifiedEvent sealed{12000, "ota_1"};
  sealed.reason = "ota_started";  // no wifi_gate: the key stays, the value is "-"
  format_commit(buf, sizeof(buf), sealed, 12050);
  CHECK_EQ(std::string(buf), "[OPENHVAC:COMMIT] slot=ota_1 reason=ota_started wifi_gate=- uptime_s=12 up_ms=12050\r\n");
}

TEST_CASE(lifecycle_token_rollback_format) {
  OtaRollbackEvent e{"ota_1", "0.1.0-alpha.1", "ota_0", "reset_during_trial", 1};
  char buf[TOKEN_BUF_LEN];
  format_rollback(buf, sizeof(buf), e, 5400);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:ROLLBACK] failed_slot=ota_1 failed_ver=0.1.0-alpha.1 reverted_slot=ota_0 reason=reset_during_trial "
           "count=1 up_ms=5400\r\n");
}

TEST_CASE(lifecycle_token_change_none_and_with_from) {
  FirmwareChange none;  // kind NONE, no from
  char buf[TOKEN_BUF_LEN];
  format_change(buf, sizeof(buf), none, "ota_0", 1800);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:CHANGE] kind=none slot=ota_0 from_brand=- from_version=- from_commit=- from_sha=- up_ms=1800\r\n");

  FirmwareChange rb;
  rb.kind = FirmwareChangeKind::ROLLBACK;
  rb.has_from = true;
  rb.from = make_firmware_identity("hisense", "0.1.0-alpha.1", "36135aa-dirty", 0, "9a1c0e42b7d35f10");
  format_change(buf, sizeof(buf), rb, "ota_0", 1900);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:CHANGE] kind=rollback slot=ota_0 from_brand=hisense from_version=0.1.0-alpha.1 "
           "from_commit=36135aa-dirty from_sha=9a1c0e42b7d35f10 up_ms=1900\r\n");
}

TEST_CASE(lifecycle_token_swap_states) {
  char buf[TOKEN_BUF_LEN];
  format_swap(buf, sizeof(buf), "initiated", "ota_0", "ota_1", "0.1.0-alpha.6", nullptr, 7000);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:SWAP] state=initiated from=ota_0 target=ota_1 target_version=0.1.0-alpha.6 reason=- up_ms=7000\r\n");
  format_swap(buf, sizeof(buf), "refused", nullptr, nullptr, nullptr, "trial_active", 8000);
  CHECK_EQ(std::string(buf), "[OPENHVAC:SWAP] state=refused from=- target=- target_version=- reason=trial_active up_ms=8000\r\n");
  format_swap(buf, sizeof(buf), "failed", "ota_0", "ota_1", "0.1.0-alpha.6", "image_verify_failed", 8300);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:SWAP] state=failed from=ota_0 target=ota_1 target_version=0.1.0-alpha.6 reason=image_verify_failed "
           "up_ms=8300\r\n");
}

TEST_CASE(lifecycle_token_ota_started_and_rejected) {
  char buf[TOKEN_BUF_LEN];
  format_ota_started(buf, sizeof(buf), true, 9000);
  CHECK_EQ(std::string(buf), "[OPENHVAC:OTA] state=started on_trial=1 up_ms=9000\r\n");
  format_ota_started(buf, sizeof(buf), false, 9001);
  CHECK_EQ(std::string(buf), "[OPENHVAC:OTA] state=started on_trial=0 up_ms=9001\r\n");

  OtaRejectedEvent r;
  r.reason = "no_descriptor";
  r.found_brand = "none";
  r.running_brand = "mitsubishi";
  r.after_reboot = true;
  format_ota_rejected(buf, sizeof(buf), r, 2100);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:OTA] state=rejected reason=no_descriptor found_brand=none running_brand=mitsubishi after_reboot=1 "
           "up_ms=2100\r\n");
}

TEST_CASE(lifecycle_token_recovery_entered_cleared) {
  SafeRecoveryEnteredEvent in;
  in.slot = "ota_0";
  in.unstable_boots = 3;
  in.reset_reason = "POWER_ON (Cold Boot)";  // spaces and brackets must not break key=value parsing
  char buf[TOKEN_BUF_LEN];
  format_recovery_entered(buf, sizeof(buf), in, 4000);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:RECOVERY] state=entered slot=ota_0 unstable_boots=3 reset_reason=POWER_ON_(Cold_Boot) up_ms=4000\r\n");
  SafeRecoveryClearedEvent out;
  out.slot = "ota_0";
  out.uptime_s = 30;
  format_recovery_cleared(buf, sizeof(buf), out, 35000);
  CHECK_EQ(std::string(buf), "[OPENHVAC:RECOVERY] state=cleared slot=ota_0 uptime_s=30 up_ms=35000\r\n");
}

TEST_CASE(lifecycle_token_values_are_sanitised_to_one_ascii_line) {
  OtaTrialStartedEvent e;
  e.slot = "ota_1";
  e.version = "1.0 beta=x\xC3\xA9\n";  // space, '=', non-ASCII bytes and a newline: all become '_'
  char buf[TOKEN_BUF_LEN];
  format_trial(buf, sizeof(buf), e, 1);
  const std::string s(buf);
  CHECK(s.find("version=1.0_beta_x___") != std::string::npos);
  CHECK_EQ(s.find('\n'), s.size() - 1);  // the only newline is the terminator
  CHECK_EQ(s.find('\r'), s.size() - 2);
}

TEST_CASE(lifecycle_token_truncation_keeps_the_terminator_and_stays_bounded) {
  OtaRollbackEvent e{"ota_1", "0.1.0-alpha.1", "ota_0", "reset_during_trial", 99};
  char small[48];
  std::memset(small, 'Z', sizeof(small));
  const size_t n = format_rollback(small, sizeof(small), e, 123456);
  CHECK(n <= sizeof(small) - 1);
  CHECK_EQ(n, std::strlen(small));
  CHECK_EQ(std::string(small).substr(n - 2), "\r\n");
  CHECK(std::string(small).rfind("[OPENHVAC:ROLLBACK] failed_slot=ota_1", 0) == 0);

  char tiny[2];
  CHECK_EQ(format_rollback(tiny, sizeof(tiny), e, 1), 0u);  // unusable buffer: nothing written, no overflow

  // Every real token fits the production buffer with room to spare (nano-printf limit is 256 bytes).
  FirmwareChange longest;
  longest.kind = FirmwareChangeKind::BRAND_SWITCH;
  longest.has_from = true;
  longest.from = make_firmware_identity("mitsubishi", "0.123.456-alpha.789", "0123456789abcdef", 0, "0123456789abcdef");
  char buf[TOKEN_BUF_LEN];
  const size_t m = format_change(buf, sizeof(buf), longest, "ota_1", 4294967295u);
  CHECK(m < TOKEN_BUF_LEN - 8);
  CHECK(TOKEN_BUF_LEN < 256);
}

TEST_CASE(lifecycle_token_slots_exact_format_and_absent_image) {
  char buf[SLOTS_BUF_LEN];
  const size_t n = format_slots(buf, sizeof(buf), "ota_0", "mitsubishi", "0.1.0-alpha.6", "9a1c0e42b7d35f10", "ota_1",
                                "bootable", "hisense", "0.1.0-alpha.1", "f54435f-dirty", "31c83aa3deadbeef", 8123);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:SLOTS] running=ota_0 running_brand=mitsubishi running_version=0.1.0-alpha.6 "
           "running_sha=9a1c0e42b7d35f10 other=ota_1 other_status=bootable other_brand=hisense "
           "other_version=0.1.0-alpha.1 other_commit=f54435f-dirty other_sha=31c83aa3deadbeef up_ms=8123\r\n");
  CHECK_EQ(n, std::strlen(buf));

  // Nothing readable in the other slot (empty, or a half-written image): the keys stay, the values are `-`.
  format_slots(buf, sizeof(buf), "ota_1", "mitsubishi", "0.1.0-alpha.6", "9a1c0e42b7d35f10", "ota_0", "invalid", nullptr,
               "", nullptr, nullptr, 900);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:SLOTS] running=ota_1 running_brand=mitsubishi running_version=0.1.0-alpha.6 "
           "running_sha=9a1c0e42b7d35f10 other=ota_0 other_status=invalid other_brand=- other_version=- other_commit=- "
           "other_sha=- up_ms=900\r\n");

  // Early line of the boot: the other slot is not inspected yet.
  format_slots(buf, sizeof(buf), "ota_1", "mitsubishi", "0.1.0-alpha.6", "9a1c0e42b7d35f10", "ota_0", "pending", nullptr,
               nullptr, nullptr, nullptr, 1300);
  CHECK(std::string(buf).find(" other=ota_0 other_status=pending other_brand=- ") != std::string::npos);
}

TEST_CASE(lifecycle_token_slots_longest_line_fits_the_buffer) {
  char buf[SLOTS_BUF_LEN];
  const size_t n = format_slots(buf, sizeof(buf), "ota_0", "mitsubishi-xxxx", "0.123.456-alpha.7890123", "0123456789abcdef",
                                "ota_1", "condemned", "mitsubishi-xxxx", "0.123.456-alpha.7890123", "0123456789abcde",
                                "0123456789abcdef", 4294967295u);
  CHECK(n < SLOTS_BUF_LEN - 8);  // not truncated: up_ms is still there
  CHECK(SLOTS_BUF_LEN < 512);
  CHECK(std::string(buf).find(" up_ms=4294967295\r\n") != std::string::npos);
}

// WP-ID-1a: [OPENHVAC:OTA] state=failed, same key style as state=started / state=rejected.
TEST_CASE(lifecycle_token_ota_failed) {
  OtaFailedEvent e;
  e.stage = "write";
  e.reason = "flash_write";
  e.progress_pct = 42;
  e.has_progress = true;
  char buf[TOKEN_BUF_LEN];
  const size_t n = format_ota_failed(buf, sizeof(buf), e, 123456);
  CHECK_EQ(std::string(buf), "[OPENHVAC:OTA] state=failed stage=write reason=flash_write progress_pct=42 up_ms=123456\r\n");
  CHECK_EQ(n, std::strlen(buf));

  // No transfer data seen: the key stays, the value is `-`
  OtaFailedEvent early;
  early.stage = "prepare";
  early.reason = "not_enough_space";
  format_ota_failed(buf, sizeof(buf), early, 900);
  CHECK_EQ(std::string(buf), "[OPENHVAC:OTA] state=failed stage=prepare reason=not_enough_space progress_pct=- up_ms=900\r\n");
}

// The ESPHome OTAResponseTypes error byte (components/ota/ota_backend.h) is the only thing the OTA_ERROR listener gets.
// These literals pin the wire values the mapping depends on.
TEST_CASE(ota_failure_classifies_the_esphome_error_byte) {
  auto check = [](uint8_t code, const char *stage, const char *reason) {
    const OtaFailureClass c = classify_ota_error(code);
    CHECK_EQ(std::string(c.stage), stage);
    CHECK_EQ(std::string(c.reason), reason);
  };
  check(0x80, "prepare", "bad_magic");
  check(0x81, "prepare", "prepare_failed");
  check(0x82, "auth", "auth_invalid");
  check(0x83, "write", "flash_write");
  check(0x84, "finish", "update_end");
  check(0x89, "prepare", "not_enough_space");
  check(0x8A, "prepare", "no_update_partition");
  check(0x8B, "verify", "md5_mismatch");
  check(0x8D, "verify", "signature_invalid");
  check(0x93, "verify", "version_downgrade");
  check(0x94, "prepare", "encryption_required");
  check(0xFF, "unknown", "unknown_error");  // also: client lost / timeout mid-transfer, any web_server upload failure
  check(0x00, "unknown", "unknown_error");  // not an error code at all
  check(0x55, "unknown", "unknown_error");
}

TEST_CASE(lifecycle_token_device_boot_delivery) {
  char buf[TOKEN_BUF_LEN];
  format_device_boot(buf, sizeof(buf), "9f3a1c07b2e4d658", "update", true, 31000);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:DEVICE_BOOT] boot_id=9f3a1c07b2e4d658 kind=update delivered=1 stamped=1 up_ms=31000\r\n");
  format_device_boot(buf, sizeof(buf), "9f3a1c07b2e4d658", "update", false, 90000);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:DEVICE_BOOT] boot_id=9f3a1c07b2e4d658 kind=update delivered=1 stamped=0 up_ms=90000\r\n");
}

// [OPENHVAC:PREV]: how the previous boot ended. Fixed key order ended cause stage last_up_ms rst caller up_ms, `-` for absent.
TEST_CASE(lifecycle_token_prev_requested_restart) {
  restart_diag::PrevBoot p;
  p.record_valid = true;
  p.ended = restart_diag::Ended::REQUESTED;
  p.cause = restart_diag::Cause::SLOT_SWAP;
  p.stage = restart_diag::Stage::STABLE_30S;
  p.last_up_ms = 30220;
  p.rom_rst[0] = 0x0C;
  p.rom_rst[1] = 0x0C;
  char buf[TOKEN_BUF_LEN];
  const size_t n = format_prev(buf, sizeof(buf), p, 1250);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:PREV] ended=requested cause=slot_swap stage=stable_30s last_up_ms=30220 rst=0xc caller=- up_ms=1250\r\n");
  CHECK_EQ(n, std::strlen(buf));
}

TEST_CASE(lifecycle_token_prev_unnamed_restart_carries_the_first_caller) {
  restart_diag::PrevBoot p;
  p.record_valid = true;
  p.ended = restart_diag::Ended::UNNAMED_RESTART;
  p.cause = restart_diag::Cause::ESP_RESTART_UNNAMED;
  p.stage = restart_diag::Stage::BANNER_STARTED;
  p.last_up_ms = 2210;
  p.rom_rst[0] = 0x0C;
  p.pc_count = 2;
  p.caller_pc[0] = 0x400D1234;
  p.caller_pc[1] = 0x400D5678;
  char buf[TOKEN_BUF_LEN];
  format_prev(buf, sizeof(buf), p, 2300);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:PREV] ended=unnamed_restart cause=esp_restart_unnamed stage=banner_started last_up_ms=2210 rst=0xc "
           "caller=0x400d1234 up_ms=2300\r\n");
  // the caller is shown only for an unnamed restart, whatever the PC array holds
  p.ended = restart_diag::Ended::REQUESTED;
  p.cause = restart_diag::Cause::SAFE_REBOOT;
  format_prev(buf, sizeof(buf), p, 2300);
  CHECK(std::string(buf).find("caller=- ") != std::string::npos);
  // an unnamed restart whose backtrace failed has no caller
  p.cause = restart_diag::Cause::ESP_RESTART_UNNAMED;
  p.pc_count = 0;
  format_prev(buf, sizeof(buf), p, 2300);
  CHECK(std::string(buf).find("caller=- ") != std::string::npos);
}

TEST_CASE(lifecycle_token_prev_without_a_record_uses_dash_placeholders) {
  restart_diag::PrevBoot p;  // a cold power-on: no record
  char buf[TOKEN_BUF_LEN];
  format_prev(buf, sizeof(buf), p, 900);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:PREV] ended=power cause=- stage=- last_up_ms=- rst=- caller=- up_ms=900\r\n");

  p.ended = restart_diag::Ended::NO_RECORD;
  p.rom_rst[0] = 0x0C;  // a software reset but nothing recorded (an older image)
  format_prev(buf, sizeof(buf), p, 900);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:PREV] ended=no_record cause=- stage=- last_up_ms=- rst=0xc caller=- up_ms=900\r\n");

  // a crash with a valid record keeps the recorded facts, rst is what ended it
  p.record_valid = true;
  p.ended = restart_diag::Ended::CRASH;
  p.cause = restart_diag::Cause::NONE;
  p.stage = restart_diag::Stage::FIRST_LOOP;
  p.last_up_ms = 7000;
  p.rom_rst[0] = 0x0C;
  format_prev(buf, sizeof(buf), p, 900);
  CHECK_EQ(std::string(buf),
           "[OPENHVAC:PREV] ended=crash cause=none stage=first_loop last_up_ms=7000 rst=0xc caller=- up_ms=900\r\n");
}

TEST_CASE(lifecycle_token_prev_worst_case_fits_and_truncation_keeps_the_terminator) {
  restart_diag::PrevBoot p;
  p.record_valid = true;
  p.ended = restart_diag::Ended::UNNAMED_RESTART;
  p.cause = restart_diag::Cause::ESP_RESTART_UNNAMED;
  p.stage = restart_diag::Stage::SLOTS_INSPECTED;  // the longest stage name
  p.last_up_ms = 4294967295u;
  p.rom_rst[0] = 0xFF;
  p.pc_count = 3;
  p.caller_pc[0] = 0xFFFFFFFFu;
  char buf[TOKEN_BUF_LEN];
  const size_t n = format_prev(buf, sizeof(buf), p, 4294967295u);
  CHECK(n < TOKEN_BUF_LEN - 40);  // the worst case leaves a wide margin below the buffer
  CHECK_EQ(std::string(buf).substr(n - 2), "\r\n");
  CHECK(std::string(buf).find(" up_ms=4294967295\r\n") != std::string::npos);

  // a tiny buffer truncates but still ends the line
  char small[40];
  const size_t m = format_prev(small, sizeof(small), p, 1);
  CHECK(m < sizeof(small));
  CHECK_EQ(std::string(small).substr(m - 2), "\r\n");
  CHECK_EQ(std::string(small).substr(0, 15), "[OPENHVAC:PREV]");
}
