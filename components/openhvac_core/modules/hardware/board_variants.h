#pragma once

#include <cstddef>
#include "board_profile.h"

namespace esphome {
namespace openhvac_core {

// The board table: one block per board, every block with the same lines. Types: board_profile.h.
// A board is found by model, PCB revision and RS485 transceiver. Keep ascending revision order.
// Pins are GPIO numbers. NO_PIN: the board does not have it. Schematics: docs/reference/hardware_rev1_1.md.
// toolchain/factory_contract.py reads this file: after a change run it with --write.
inline const BoardProfile HARDWARE_VARIANTS[] = {
  { // ---- OpenHVAC Rev 1.0, UART ----
    .model = "OH", .rev = {1, 0}, .rs485 = false,
    .rev_name = "Rev 1.0", .hw_sku = "OH-ESP32-R10",
    .bus_supported = true,
    .led_pin = 2,
    .bus = {.rx = 16, .tx = 17, .rx_inverted = false, .tx_inverted = false},
    .rs485_dir_pin = NO_PIN, .rx_pullup_pin = NO_PIN, .rx_sense_pin = NO_PIN,
    .vin_sense = {.pin = NO_PIN},
    .rail_sense = {.pin = 33, .ratio = 2.0f, .cal_mv = 3300, .min_v = 3.0f, .max_v = 3.6f},
  },
  { // ---- OpenHVAC Rev 1.1, UART ----
    .model = "OH", .rev = {1, 1}, .rs485 = false,
    .rev_name = "Rev 1.1", .hw_sku = "OH-ESP32-R11",
    .bus_supported = false,  // until tested on a real board
    .led_pin = 13,
    .bus = {.rx = 16, .tx = 17, .rx_inverted = true, .tx_inverted = true},
    .rs485_dir_pin = NO_PIN, .rx_pullup_pin = 2, .rx_sense_pin = 33,
    .vin_sense = {.pin = 32, .ratio = 15.706f, .cal_mv = 12000, .min_v = 4.2f, .max_v = 24.0f},
    .rail_sense = {.pin = 34, .ratio = 2.0f, .cal_mv = 3300, .min_v = 3.0f, .max_v = 3.6f},
  },
  { // ---- OpenHVAC Rev 1.1, RS485 ----
    .model = "OH", .rev = {1, 1}, .rs485 = true,
    .rev_name = "Rev 1.1", .hw_sku = "OH-ESP32-R11-RS485",
    .bus_supported = false,  // until tested on a real board
    .led_pin = 13,
    .bus = {.rx = 16, .tx = 17, .rx_inverted = false, .tx_inverted = false},
    .rs485_dir_pin = 15, .rx_pullup_pin = NO_PIN, .rx_sense_pin = NO_PIN,
    .vin_sense = {.pin = 32, .ratio = 15.706f, .cal_mv = 12000, .min_v = 4.2f, .max_v = 24.0f},
    .rail_sense = {.pin = 34, .ratio = 2.0f, .cal_mv = 3300, .min_v = 3.0f, .max_v = 3.6f},
  },
};

inline constexpr size_t HARDWARE_VARIANT_COUNT = sizeof(HARDWARE_VARIANTS) / sizeof(HARDWARE_VARIANTS[0]);

}  // namespace openhvac_core
}  // namespace esphome
