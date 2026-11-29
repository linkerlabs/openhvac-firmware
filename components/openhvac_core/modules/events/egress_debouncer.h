#pragma once

#include <cstdint>
#include <functional>
#include <type_traits>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

/**
 * @brief Clean, modular, zero-allocation egress rate limiter & debouncer.
 *
 * Implements a dual-phase rate limiter:
 * 1. Leading-edge dispatch: When transitioning to a new state after being idle,
 *    fires immediately (0ms latency).
 * 2. Trailing-edge latch: If further transitions occur within the cooldown window,
 *    intermediate noise/chatter is absorbed and the final settled state is dispatched
 *    once the cooldown expires via loop().
 *
 * Checked delivery: emit_fn may return bool. `false` means "not delivered" (no client subscribed yet): the state is NOT
 * recorded as emitted, it stays pending and loop() retries it every cooldown window. So a state that nobody received is
 * delivered when a client appears, and a later state replaces it (only the newest settled state is ever sent). A void
 * emit_fn counts as always delivered.
 */
template <typename T>
class EgressDebouncer {
 public:
  explicit EgressDebouncer(uint32_t cooldown_ms = timeouts::DEFAULT_EGRESS_DEBOUNCE_MS)
      : cooldown_ms_(cooldown_ms) {}

  void set_cooldown(uint32_t cooldown_ms) { this->cooldown_ms_ = cooldown_ms; }
  uint32_t get_cooldown() const { return this->cooldown_ms_; }

  /**
   * @brief Submit a candidate state.
   * @param candidate The state to evaluate.
   * @param now Current timestamp in milliseconds.
   * @param emit_fn Callback invoked when an attempt is made on the leading edge (void or bool, see class comment).
   * @return true if delivered on the leading edge, false if suppressed, latched or not delivered.
   */
  template <typename EmitFn>
  bool update(const T &candidate, uint32_t now, EmitFn &&emit_fn) {
    if (this->initialized_ && candidate == this->emitted_state_) {
      // Hardware bounced back to the already-emitted state -> cancel any pending update
      this->has_pending_ = false;
      return false;
    }
    if (this->has_pending_ && candidate == this->pending_state_) {
      return false;  // already waiting; loop() makes the (re)try when the cooldown allows
    }

    if (!this->attempted_ || this->cooldown_elapsed(now)) {
      // Cooldown expired or first ever trigger: attempt on the leading edge
      this->attempted_ = true;
      this->last_emit_ms_ = now;
      if (this->deliver(candidate, emit_fn)) {
        this->emitted_state_ = candidate;
        this->initialized_ = true;
        this->has_pending_ = false;
        return true;
      }
    }

    // Within the cooldown window, or the attempt was not delivered: keep the newest candidate pending
    this->pending_state_ = candidate;
    this->has_pending_ = true;
    return false;
  }

  /**
   * @brief Periodic loop tick. Flushes (or retries) the pending settled state once the cooldown window expires.
   * @param now Current timestamp in milliseconds.
   * @param emit_fn Callback invoked when the pending state is attempted.
   * @return true if the pending state was resolved (delivered, or dropped because it equals the emitted state),
   *         false if nothing was pending, the cooldown has not expired, or the attempt was not delivered.
   */
  template <typename EmitFn>
  bool loop(uint32_t now, EmitFn &&emit_fn) {
    if (!this->has_pending_ || !this->cooldown_elapsed(now)) {
      return false;
    }
    if (this->initialized_ && this->pending_state_ == this->emitted_state_) {
      this->has_pending_ = false;
      return true;
    }
    this->last_emit_ms_ = now;
    if (!this->deliver(this->pending_state_, emit_fn)) {
      return false;  // stays pending; next attempt one cooldown later
    }
    this->emitted_state_ = this->pending_state_;
    this->initialized_ = true;
    this->has_pending_ = false;
    return true;
  }

  void reset() {
    this->initialized_ = false;
    this->attempted_ = false;
    this->has_pending_ = false;
    this->last_emit_ms_ = 0;
    this->emitted_state_ = T{};
    this->pending_state_ = T{};
  }

  bool is_pending() const { return this->has_pending_; }
  // True once a state has been DELIVERED (a state that was attempted but not delivered does not count).
  bool is_initialized() const { return this->initialized_; }
  const T &get_emitted_state() const { return this->emitted_state_; }
  const T &get_pending_state() const { return this->pending_state_; }

 private:
  bool cooldown_elapsed(uint32_t now) const {
    const uint32_t elapsed = (now >= this->last_emit_ms_) ? (now - this->last_emit_ms_) : this->cooldown_ms_;
    return elapsed >= this->cooldown_ms_;
  }

  template <typename EmitFn>
  static bool deliver(const T &state, EmitFn &emit_fn) {
    if constexpr (std::is_void_v<decltype(emit_fn(state))>) {
      emit_fn(state);
      return true;
    } else {
      return static_cast<bool>(emit_fn(state));
    }
  }

  uint32_t cooldown_ms_{timeouts::DEFAULT_EGRESS_DEBOUNCE_MS};
  uint32_t last_emit_ms_{0};  // time of the last delivery ATTEMPT (throttles retries as well as the leading edge)
  bool initialized_{false};   // a state was delivered: emitted_state_ is the receiver's view
  bool attempted_{false};     // at least one attempt was made (first trigger fires without waiting)
  bool has_pending_{false};
  T emitted_state_{};
  T pending_state_{};
};

}  // namespace openhvac_core
}  // namespace esphome
