#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace esphome {
namespace openhvac_core {

/**
 * @brief Fixed-size key/value payload for Home Assistant events (no heap, no std::map, no virtuals).
 *
 * It is a FieldSink (see field_groups.h): a writer calls put(key, value) for every fact. Keys are string literals and are
 * never copied. A value up to VALUE_CAP - 1 characters is copied into the entry; a longer string must go through
 * put_ref(), which stores the pointer (the caller keeps the text alive until the event has been handed to the API).
 *
 * One instance is a member of EventDispatcher and is shared by every event: only the main loop builds events, one at a
 * time, so the payload is cleared, filled and sent without ever living on the stack (the old StaticEventPayload held
 * 448 B of stack per event and could not hold a 192-character value).
 *
 * Overflow policy: the 49th entry or a string longer than 39 characters sets overflow() and the entry is dropped /
 * truncated. Tests assert that no current event overflows, so the flag only fires for a future key nobody sized.
 */
struct KvEntry {
  const char *key{nullptr};
  const char *ref{nullptr};  // set by put_ref(): the value is this pointer, `val` is unused
  char val[40]{};
};

template <size_t N>
class KvPayload {
 public:
  static constexpr size_t CAPACITY = N;
  static constexpr size_t VALUE_CAP = sizeof(KvEntry::val);

  void clear() {
    this->count_ = 0;
    this->overflow_ = false;
  }

  // Strings: truncated at VALUE_CAP - 1 characters (sets overflow()).
  void put(const char *key, const char *val) {
    KvEntry *e = this->next(key);
    if (e == nullptr) {
      return;
    }
    size_t n = 0;
    if (val != nullptr) {
      while (val[n] != '\0' && n + 1 < VALUE_CAP) {
        e->val[n] = val[n];
        n++;
      }
      if (val[n] != '\0') {
        this->overflow_ = true;
      }
    }
    e->val[n] = '\0';
  }

  void put(const char *key, bool val) { this->put(key, val ? "true" : "false"); }

  // Every integer type (not bool): decimal text, at most 11 characters.
  template <typename T, typename std::enable_if<std::is_integral<T>::value && !std::is_same<T, bool>::value, int>::type = 0>
  void put(const char *key, T val) {
    KvEntry *e = this->next(key);
    if (e == nullptr) {
      return;
    }
    if (std::is_signed<T>::value) {
      snprintf(e->val, sizeof(e->val), "%ld", static_cast<long>(val));
    } else {
      snprintf(e->val, sizeof(e->val), "%lu", static_cast<unsigned long>(val));
    }
  }

  // Events carry no floating point values (a float would silently convert to bool): refuse at compile time.
  template <typename T, typename std::enable_if<std::is_floating_point<T>::value, int>::type = 0>
  void put(const char *key, T val) = delete;

  // Long value (for example a 192-character hex block): stored by pointer, never copied.
  void put_ref(const char *key, const char *val) {
    KvEntry *e = this->next(key);
    if (e == nullptr) {
      return;
    }
    e->ref = (val != nullptr) ? val : "";
  }

  size_t size() const { return this->count_; }
  bool overflow() const { return this->overflow_; }
  const char *key_at(size_t i) const { return this->e_[i].key; }
  const char *value_at(size_t i) const { return (this->e_[i].ref != nullptr) ? this->e_[i].ref : this->e_[i].val; }

  // Value of `key`, or nullptr when it was not put (linear search; for tests and the support log, not for hot paths).
  const char *find(const char *key) const {
    for (size_t i = 0; i < this->count_; i++) {
      if (strcmp(this->e_[i].key, key) == 0) {
        return this->value_at(i);
      }
    }
    return nullptr;
  }

 private:
  KvEntry *next(const char *key) {
    if (key == nullptr) {
      return nullptr;
    }
    if (this->count_ >= N) {
      this->overflow_ = true;
      return nullptr;
    }
    KvEntry *e = &this->e_[this->count_++];
    e->key = key;
    e->ref = nullptr;
    e->val[0] = '\0';
    return e;
  }

  KvEntry e_[N]{};
  size_t count_{0};
  bool overflow_{false};
};

// The one payload type the dispatcher shares. 48 entries: the largest event (device_boot) puts at most 46 keys plus the
// two common ones (mac, event) once the identity keys of WP-ID-1c are added; today it is 42. Sized by a capacity test.
using EventPayload = KvPayload<48>;

}  // namespace openhvac_core
}  // namespace esphome
