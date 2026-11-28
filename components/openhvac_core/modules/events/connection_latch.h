#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

namespace esphome {
namespace openhvac_core {

/**
 * @brief Zero-allocation connection-gated one-shot latch for startup/lifecycle events.
 *
 * Latches critical boot diagnostics (such as OTA rollbacks, flash stability confirmation,
 * or hardware profile warnings) that occur before the network or Home Assistant Native API
 * finishes its TCP handshake. When the API client completes connection, flush() safely
 * dispatches the latched event payload.
 */
template <typename T>
class ConnectionLatch {
 public:
  ConnectionLatch() = default;

  void set(const T &event) {
    this->event_ = event;
    this->pending_ = true;
  }

  bool is_pending() const { return this->pending_; }
  const T &get() const { return this->event_; }

  void clear() {
    this->pending_ = false;
  }

  void reset() {
    this->pending_ = false;
    this->event_ = T{};
  }

  /**
   * Hand the latched event to emit_fn. If emit_fn returns bool, `false` means "not delivered": the
   * event stays pending and flush() returns false, so the caller can retry later (for example when
   * the API client has connected but has not yet subscribed to Home Assistant actions). A void
   * emit_fn is treated as always delivered.
   */
  template <typename EmitFn>
  bool flush(EmitFn &&emit_fn) {
    if (!this->pending_) {
      return false;
    }
    if constexpr (std::is_void_v<decltype(emit_fn(this->event_))>) {
      emit_fn(this->event_);
    } else {
      if (!emit_fn(this->event_)) {
        return false;
      }
    }
    this->pending_ = false;
    return true;
  }

 private:
  bool pending_{false};
  T event_{};
};

}  // namespace openhvac_core
}  // namespace esphome
