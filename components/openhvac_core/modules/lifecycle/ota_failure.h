#pragma once

// Maps the error byte of ESPHome's OTA_ERROR state notification to the `ota_failed` event's stage and reason.
//
// What the listener can distinguish (ESPHome components/ota/ota_backend.h, esphome/ota/ota_esphome.cpp,
// web_server/ota/ota_web_server.cpp, read from the ghcr.io/esphome/esphome:stable image): OTA_ERROR carries ONE byte, an
// OTAResponseTypes value, and a progress of 0.0 (so the last OTA_IN_PROGRESS percentage has to be remembered by the
// listener). There is no separate "write failed" / "verify failed" notification; the stage is derived from the code:
//   auth     0x82 the OTA password was wrong
//   prepare  begin() or the request header failed, before any byte was written (bad magic, no space, no update
//            partition, unsupported type, encryption required, partition checks)
//   write    0x83 a flash write failed while receiving
//   verify   end() rejected the image: MD5 mismatch, signature invalid, version downgrade, partition table or
//            bootloader verify
//   finish   0x84 / 0x90 / 0x92 end() could not finalise (esp_ota_end / set boot partition, table or bootloader update)
//   unknown  0xFF (and any value not in the table). ESPHome also uses 0xFF when the CLIENT stops sending (socket
//            timeout, connection lost mid-transfer, MD5 line not received) and for every web_server upload failure, so a
//            lost connection cannot be told apart from an internal error. The transferred percentage tells how far it got.
// Pure and host-testable; no ESPHome include (the codes are the wire values, pinned by a test).

#include <cstdint>

namespace esphome {
namespace openhvac_core {

struct OtaFailureClass {
  const char *stage;
  const char *reason;
};

inline OtaFailureClass classify_ota_error(uint8_t code) {
  switch (code) {
    case 0x80: return {"prepare", "bad_magic"};
    case 0x81: return {"prepare", "prepare_failed"};
    case 0x82: return {"auth", "auth_invalid"};
    case 0x83: return {"write", "flash_write"};
    case 0x84: return {"finish", "update_end"};
    case 0x85: return {"prepare", "invalid_bootstrapping"};
    case 0x86: return {"prepare", "wrong_current_flash"};
    case 0x87: return {"prepare", "wrong_new_flash"};
    case 0x88: return {"prepare", "not_enough_space"};
    case 0x89: return {"prepare", "not_enough_space"};
    case 0x8A: return {"prepare", "no_update_partition"};
    case 0x8B: return {"verify", "md5_mismatch"};
    case 0x8C: return {"prepare", "not_enough_space"};
    case 0x8D: return {"verify", "signature_invalid"};
    case 0x8E: return {"prepare", "unsupported_type"};
    case 0x8F: return {"verify", "partition_table_verify"};
    case 0x90: return {"finish", "partition_table_update"};
    case 0x91: return {"verify", "bootloader_verify"};
    case 0x92: return {"finish", "bootloader_update"};
    case 0x93: return {"verify", "version_downgrade"};
    case 0x94: return {"prepare", "encryption_required"};
    default:   return {"unknown", "unknown_error"};
  }
}

}  // namespace openhvac_core
}  // namespace esphome
