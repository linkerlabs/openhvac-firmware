#pragma once

#include <cstdint>
#include <string>
#include <cstdio>

#ifdef USE_ESP32
#include <esp_err.h>
#include <nvs_flash.h>
#include <nvs.h>
#endif

#include "factory_data.h"

namespace esphome {
namespace openhvac_core {

class FactoryNVS {
 public:
  static constexpr const char *PARTITION_NAME = "factory_cal";
  static constexpr const char *NAMESPACE      = "openhvac";

  static constexpr const char *KEY_BOARD_NAME   = "board_name";
  static constexpr const char *KEY_REV_MAJOR    = "board_rev_major";
  static constexpr const char *KEY_REV_MINOR    = "board_rev_minor";
  static constexpr const char *KEY_HW_VARIANT   = "hw_variant";
  static constexpr const char *KEY_MFG_YEAR     = "mfg_year";
  static constexpr const char *KEY_MFG_WEEK     = "mfg_week";
  static constexpr const char *KEY_SCHEMA_VER   = "schema_version";
  static constexpr const char *KEY_IDENTITY_CRC = "identity_crc";
  static constexpr const char *KEY_CAL_VREF     = "cal_vref";
  static constexpr const char *KEY_CAL_DIVIDER  = "cal_divider";
  static constexpr const char *KEY_MFG_BATCH    = "mfg_batch";
  static constexpr const char *KEY_AUTH_SIG     = "auth_sig";

  // Ensures factory calibration partition is mounted and formatted cleanly
  static bool ensure_mounted() {
#ifdef USE_ESP32
    esp_err_t err = nvs_flash_init_partition(PARTITION_NAME);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      nvs_flash_erase_partition(PARTITION_NAME);
      err = nvs_flash_init_partition(PARTITION_NAME);
    }
    return (err == ESP_OK);
#else
    return true;
#endif
  }

  // Reads and CRC-validates SiliconIdentity from the factory partition
  static bool read_identity(SiliconIdentity &id) {
#ifdef USE_ESP32
    // 1. Try reading modern raw signed FactoryData partition first (0x3FF000)
    if (FactoryData::read_identity(id)) {
      return true;
    }

    // 2. Legacy fallback: Check factory_cal NVS partition
    if (!ensure_mounted()) return false;

    nvs_handle_t handle;
    if (nvs_open_from_partition(PARTITION_NAME, NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;
    }

    uint8_t maj = 1, min = 0, var = 0, yr = 26, wk = 1, schema = 1;
    uint16_t crc = 0;
    bool success = false;

    if (nvs_get_u8(handle, KEY_REV_MINOR, &min) == ESP_OK) {
      nvs_get_u8(handle, KEY_REV_MAJOR, &maj);
      nvs_get_u8(handle, KEY_HW_VARIANT, &var);
      nvs_get_u8(handle, KEY_MFG_YEAR, &yr);
      nvs_get_u8(handle, KEY_MFG_WEEK, &wk);
      nvs_get_u8(handle, KEY_SCHEMA_VER, &schema);
      if (nvs_get_u16(handle, KEY_IDENTITY_CRC, &crc) == ESP_OK) {
        id.magic = OPENHVAC_EFUSE_MAGIC;
        id.pcb_major = maj;
        id.pcb_minor = min;
        id.hw_variant = var;
        id.mfg_year = yr;
        id.mfg_week = wk;
        id.schema_ver = schema;
        id.crc16 = crc;

        if (id.schema_ver == 1 && calculate_identity_crc16(id) == crc) {
          success = true;
        }
      }
    }

    nvs_close(handle);
    return success;
#else
    return false;
#endif
  }

  // Reads calibration and board name parameters from the factory partition
  static bool read_calibration(std::string &board_name, uint16_t &vref, float &divider, std::string &batch) {
#ifdef USE_ESP32
    std::string auth_sig;
    uint32_t hw_flags = 0;
    if (FactoryData::read_calibration(board_name, vref, divider, batch, auth_sig, hw_flags)) {
      return true;
    }

    if (!ensure_mounted()) return false;

    nvs_handle_t handle;
    if (nvs_open_from_partition(PARTITION_NAME, NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;
    }

    char buf[32] = {0};
    size_t len = sizeof(buf);
    if (nvs_get_str(handle, KEY_BOARD_NAME, buf, &len) == ESP_OK) {
      board_name = std::string(buf);
    }

    uint16_t raw_vref = 0;
    if (nvs_get_u16(handle, KEY_CAL_VREF, &raw_vref) == ESP_OK) {
      if (raw_vref >= 900 && raw_vref <= 1300) {
        vref = raw_vref;
      }
    }

    uint16_t div_milli = 0;
    if (nvs_get_u16(handle, KEY_CAL_DIVIDER, &div_milli) == ESP_OK) {
      if (div_milli >= 500 && div_milli <= 25000) {
        divider = static_cast<float>(div_milli) / 1000.0f;
      }
    }

    len = sizeof(buf);
    if (nvs_get_str(handle, KEY_MFG_BATCH, buf, &len) == ESP_OK) {
      batch = std::string(buf);
    }

    nvs_close(handle);
    return true;
#else
    return false;
#endif
  }

  // Reads the 64-byte Ed25519 hardware authenticity signature from factory partition
  static bool read_auth_signature(std::string &hex_sig) {
#ifdef USE_ESP32
    OpenHVACFactoryV1Block block{};
    if (FactoryData::read(block)) {
      char hex_buf[129] = {0};
      for (size_t i = 0; i < 64; i++) {
        snprintf(&hex_buf[i * 2], 3, "%02x", block.signature[i]);
      }
      hex_sig = std::string(hex_buf);
      return true;
    }

    if (!ensure_mounted()) return false;

    nvs_handle_t handle;
    if (nvs_open_from_partition(PARTITION_NAME, NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;
    }

    uint8_t raw_sig[64] = {0};
    size_t blob_len = sizeof(raw_sig);
    bool success = false;

    // 1. Primary: Read 64-byte raw binary blob written by RP2040 test jig
    if (nvs_get_blob(handle, KEY_AUTH_SIG, raw_sig, &blob_len) == ESP_OK && blob_len == 64) {
      char hex_buf[129] = {0};
      for (size_t i = 0; i < 64; i++) {
        snprintf(&hex_buf[i * 2], 3, "%02x", raw_sig[i]);
      }
      hex_sig = std::string(hex_buf);
      success = true;
    } else {
      // 2. Fallback: Check if written as 128-char hex string
      char str_buf[130] = {0};
      size_t str_len = sizeof(str_buf);
      if (nvs_get_str(handle, KEY_AUTH_SIG, str_buf, &str_len) == ESP_OK && str_len >= 128) {
        hex_sig = std::string(str_buf);
        success = true;
      }
    }

    nvs_close(handle);
    return success;
#else
    return false;
#endif
  }

  // Commits calibrated divider ratio (in milli-units, e.g. 2018 for 2.018x) into factory_cal partition
  static bool write_cal_divider(uint16_t div_milli) {
#ifdef USE_ESP32
    if (!ensure_mounted()) return false;

    nvs_handle_t handle;
    if (nvs_open_from_partition(PARTITION_NAME, NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      return false;
    }

    esp_err_t err = nvs_set_u16(handle, KEY_CAL_DIVIDER, div_milli);
    if (err == ESP_OK) {
      err = nvs_commit(handle);
    }
    nvs_close(handle);
    return (err == ESP_OK);
#else
    return true;
#endif
  }

  // Auto-heals factory NVS from permanent eFuse identity and Rainbow Table defaults
  static bool auto_heal(const SiliconIdentity &id, const BoardProfile &prof) {
#ifdef USE_ESP32
    if (!ensure_mounted()) return false;

    nvs_handle_t handle;
    if (nvs_open_from_partition(PARTITION_NAME, NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      return false;
    }

    nvs_set_str(handle, KEY_BOARD_NAME, "openhvac");
    nvs_set_u8(handle, KEY_REV_MAJOR, id.pcb_major);
    nvs_set_u8(handle, KEY_REV_MINOR, id.pcb_minor);
    nvs_set_u8(handle, KEY_HW_VARIANT, id.hw_variant);
    nvs_set_u8(handle, KEY_MFG_YEAR, id.mfg_year);
    nvs_set_u8(handle, KEY_MFG_WEEK, id.mfg_week);
    nvs_set_u8(handle, KEY_SCHEMA_VER, id.schema_ver);
    nvs_set_u16(handle, KEY_IDENTITY_CRC, id.crc16);

    nvs_set_u16(handle, KEY_CAL_VREF, 1100);
    uint16_t div_milli = static_cast<uint16_t>(prof.divider_ratio * 1000.0f + 0.5f);
    nvs_set_u16(handle, KEY_CAL_DIVIDER, div_milli);

    char batch_buf[16];
    snprintf(batch_buf, sizeof(batch_buf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
    nvs_set_str(handle, KEY_MFG_BATCH, batch_buf);

    esp_err_t err = nvs_commit(handle);
    nvs_close(handle);
    return (err == ESP_OK);
#else
    return true;
#endif
  }
};

}  // namespace openhvac_core
}  // namespace esphome
