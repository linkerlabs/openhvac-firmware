#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

#ifdef USE_ESP32
#include <driver/uart.h>
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

static constexpr uint8_t  RECIPE_MAGIC        = 0x52u; // 'R' for Recipe
static constexpr uint8_t  CURRENT_RECIPE_VER  = 1u;
static constexpr size_t   MAX_RECIPE_NAME_LEN = 20u;   // 19 characters + null terminator

// 32-bit Aggregate Hardware & Protocol Bitfield:
// [0]     : inv_rx     (1 bit: 0 = Normal, 1 = Inverted)
// [1]     : inv_tx     (1 bit: 0 = Normal, 1 = Inverted)
// [2..3]  : parity     (2 bits: 0 = None [8N1], 1 = Even [8E1], 2 = Odd [8O1])
// [4]     : stop_bits  (1 bit: 0 = 1 stop bit, 1 = 2 stop bits)
// [5..31] : reserved   (27 bits: flow control, RS-485 transceiver flags)
static constexpr uint32_t HVAC_FLAG_INV_RX      = (1u << 0);
static constexpr uint32_t HVAC_FLAG_INV_TX      = (1u << 1);
static constexpr uint32_t HVAC_FLAG_PARITY_MASK = (3u << 2);
static constexpr uint32_t HVAC_FLAG_STOP_BITS   = (1u << 4);

// 32-Byte Atomic NVS Record (fits into exactly 1 NVS flash entry slot)
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                              // 0x52 ('R' for Recipe, 1 byte)
  uint8_t  recipe_ver;                         // Recipe version (1 byte)
  uint16_t poll_ms;                            // Polling interval in ms (2 bytes)
  uint32_t baud;                               // Physical UART baud rate (4 bytes)
  uint32_t flags;                              // 32-bit aggregate bitfield (4 bytes)
  char     recipe[MAX_RECIPE_NAME_LEN];        // Capped dongle variant recipe name (20 bytes)
};
static_assert(sizeof(HvacRecipeRecord) == 32, "HvacRecipeRecord must be exactly 32 bytes for 1 NVS slot");

struct HvacProtocolConfig;

// Pure validation, clamping, and serialization helpers (Host-testable without NVS)
bool is_valid_hvac_baud(uint32_t baud);
uint32_t clamp_hvac_baud(uint32_t baud, uint32_t fallback = 9600);
uint16_t clamp_poll_interval(uint16_t poll_ms, uint16_t fallback = 1000);
HvacRecipeRecord serialize_recipe_record(const HvacProtocolConfig &cfg);
bool deserialize_recipe_record(const HvacRecipeRecord &rec, size_t record_len, HvacProtocolConfig &cfg);

struct HvacProtocolConfig {
  std::string recipe{"standard"};              // Capped dongle variant recipe name
  uint8_t     recipe_ver{CURRENT_RECIPE_VER};  // Recipe schema version
  uint32_t    baud{9600};                      // Physical baud rate
  uint8_t     parity{0};                       // 0 = None, 1 = Even, 2 = Odd
  uint8_t     stop_bits{1};                    // 1 or 2
  uint8_t     inv_rx{0};                       // 0 = Normal, 1 = Inverted
  uint8_t     inv_tx{0};                       // 0 = Normal, 1 = Inverted
  uint16_t    poll_ms{1000};                   // Polling cycle in ms

  // Legacy compatibility accessors for driver/slug
  const std::string &driver() const { return this->recipe; }
  const std::string &slug() const { return this->recipe; }

  uint32_t pack_flags() const {
    uint32_t f = 0;
    if (this->inv_rx != 0) f |= HVAC_FLAG_INV_RX;
    if (this->inv_tx != 0) f |= HVAC_FLAG_INV_TX;
    f |= (static_cast<uint32_t>(this->parity) & 0x03u) << 2;
    if (this->stop_bits == 2) f |= HVAC_FLAG_STOP_BITS;
    return f;
  }

  void unpack_flags(uint32_t f) {
    this->inv_rx = (f & HVAC_FLAG_INV_RX) ? 1 : 0;
    this->inv_tx = (f & HVAC_FLAG_INV_TX) ? 1 : 0;
    this->parity = static_cast<uint8_t>((f >> 2) & 0x03u);
    this->stop_bits = (f & HVAC_FLAG_STOP_BITS) ? 2 : 1;
  }

  void set_recipe_name(const std::string &name) {
    if (name.length() >= MAX_RECIPE_NAME_LEN) {
      this->recipe = name.substr(0, MAX_RECIPE_NAME_LEN - 1);
    } else if (!name.empty()) {
      this->recipe = name;
    } else {
      this->recipe = "standard";
    }
  }
};

class HvacConfigManager {
 public:
  static constexpr const char *NAMESPACE  = "hvac_cfg";
  static constexpr const char *KEY_RECIPE = "recipe";

  // Loads active HVAC dongle recipe atomically from user NVS
  static bool load(HvacProtocolConfig &cfg);

  // Commits active HVAC dongle recipe atomically to user NVS in a single write
  static bool save(const HvacProtocolConfig &cfg);

  // Wipes "hvac_cfg" namespace to restore compiled baseline defaults
  static bool reset_defaults();

  // Applies baud, parity, stop bits, and signal inversion directly to ESP32 hardware UART
  static bool apply_uart_hardware(int uart_port, const HvacProtocolConfig &cfg);

  // Dynamically updates hardware UART line inversion and flushes RX FIFO
  static bool apply_inversion(int uart_port, bool inv_rx, bool inv_tx);
};

}  // namespace openhvac_core
}  // namespace esphome
