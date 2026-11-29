#pragma once

// Test-only FieldSink: records the keys a field writer puts (WP-ID-1). The drift tests compare them with what
// BoundedJsonWriter (telemetry) and KvPayload (events) receive for the same input.

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

struct KeyRecorder {
  std::vector<std::string> keys;

  void put(const char *key, const char *) { this->keys.push_back(key); }
  template <typename T, typename std::enable_if<!std::is_convertible<T, const char *>::value, int>::type = 0>
  void put(const char *key, T) {
    this->keys.push_back(key);
  }
  void put_ref(const char *key, const char *) { this->keys.push_back(key); }
};
