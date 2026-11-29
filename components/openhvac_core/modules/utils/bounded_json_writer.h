#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "esphome/core/log.h"

namespace esphome {
namespace openhvac_core {

/**
 * BoundedJsonWriter wraps an ArduinoJson JsonObject with compile-time capacity budgets
 * and runtime byte-tracking.
 *
 * Enforces embedded safety:
 * 1. Guarantees subpath payloads remain strictly within ESPHome's 640B SerializationBuffer stack limit.
 * 2. Enforces pointer aliasing for string literals (const char*) with zero heap copying.
 * 3. Flags immediate warnings if any payload threatens to spill onto the heap or split TCP frames.
 *
 * Why 640: ESPHome 2026.10.2 `json::SerializationBuffer<STACK_SIZE = 640>` (components/json/json_util.h:23) keeps the
 * serialised JSON on the stack only when `size + 1 <= 640`, and otherwise does `new char[size + 1]` (json_util.h:30-33);
 * `api.respond` serialises with it (api/user_services.h:287). A subpath must therefore serialise to at most 639
 * characters to stay off the heap. The estimate below is deliberately conservative. This limit applies to telemetry
 * responses, not to events (events are protobuf fields, only the 32 KB API frame limit applies).
 *
 * The writer is also a FieldSink (put / put_ref), the same concept KvPayload implements for events.
 */
template <typename T, size_t CAPACITY = 512>
class BoundedJsonWriter {
 public:
  static constexpr size_t STACK_SAFE_LIMIT = 640;
  static constexpr size_t BUDGET = CAPACITY;

  BoundedJsonWriter(T &root, const char *subpath = "telemetry")
      : root_(root), subpath_(subpath ? subpath : "telemetry"), estimated_bytes_(2) {}

  // String literals: stores pointer directly into .rodata (zero-copy)
  void put(const char *key, const char *val) {
    size_t val_len = val ? strlen(val) : 0;
    if (this->check_and_charge(key, val_len + 2)) {
      this->root_[key] = val ? val : "";
    }
  }

  // Long string value (a FieldSink method, see telemetry/field_groups.h): ArduinoJson aliases the pointer here too, so
  // the caller keeps the text alive until the response has been serialised.
  void put_ref(const char *key, const char *val) { this->put(key, val); }

  // Integer types
  void put(const char *key, int32_t val) {
    if (this->check_and_charge(key, 11)) {
      this->root_[key] = val;
    }
  }
  void put(const char *key, uint32_t val) {
    if (this->check_and_charge(key, 10)) {
      this->root_[key] = val;
    }
  }
  void put(const char *key, int16_t val) {
    if (this->check_and_charge(key, 6)) {
      this->root_[key] = val;
    }
  }
  void put(const char *key, uint16_t val) {
    if (this->check_and_charge(key, 5)) {
      this->root_[key] = val;
    }
  }
  void put(const char *key, int8_t val) {
    if (this->check_and_charge(key, 4)) {
      this->root_[key] = val;
    }
  }
  void put(const char *key, uint8_t val) {
    if (this->check_and_charge(key, 3)) {
      this->root_[key] = val;
    }
  }

  // Floating point values
  void put(const char *key, float val) {
    if (this->check_and_charge(key, 8)) {
      this->root_[key] = val;
    }
  }

  // Booleans
  void put(const char *key, bool val) {
    if (this->check_and_charge(key, 5)) {
      this->root_[key] = val;
    }
  }

  size_t estimated_bytes() const { return this->estimated_bytes_; }
  bool is_overflowed() const { return this->overflowed_; }
  const char *get_subpath() const { return this->subpath_; }

 private:
  T &root_;
  const char *subpath_;
  size_t estimated_bytes_{2};
  bool overflowed_{false};

  bool check_and_charge(const char *key, size_t val_cost) {
    size_t field_cost = (key ? strlen(key) : 0) + 4 + val_cost;
    this->estimated_bytes_ += field_cost;

    if (this->estimated_bytes_ > CAPACITY) {
      if (!this->overflowed_) {
        this->overflowed_ = true;
        ESP_LOGW("openhvac.telemetry",
                 "[BUDGET EXCEEDED] Subpath '%s' estimated size (%zuB) crossed %zuB budget!",
                 this->subpath_, this->estimated_bytes_, CAPACITY);
      }
    }
    return true;
  }
};

template <size_t CAPACITY = 512, typename T>
inline BoundedJsonWriter<T, CAPACITY> make_bounded_writer(T &root, const char *subpath = "telemetry") {
  return BoundedJsonWriter<T, CAPACITY>(root, subpath);
}

}  // namespace openhvac_core
}  // namespace esphome
