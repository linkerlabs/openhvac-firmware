#pragma once

#include <cstdint>
#include <functional>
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
   * @param emit_fn Callback invoked if the state is emitted immediately.
   * @return true if emitted on the leading edge, false if suppressed or latched.
   */
  bool update(const T &candidate, uint32_t now, const std::function<void(const T &state)> &emit_fn) {
    if (this->initialized_ && candidate == this->emitted_state_) {
      // Hardware bounced back to the already-emitted state -> cancel any pending update
      this->has_pending_ = false;
      return false;
    }

    uint32_t elapsed = (now >= this->last_emit_ms_) ? (now - this->last_emit_ms_) : this->cooldown_ms_;

    if (!this->initialized_ || elapsed >= this->cooldown_ms_) {
      // Cooldown expired or initial trigger: emit immediately on leading edge
      this->emitted_state_ = candidate;
      this->last_emit_ms_ = now;
      this->initialized_ = true;
      this->has_pending_ = false;
      if (emit_fn) {
        emit_fn(this->emitted_state_);
      }
      return true;
    }

    // Within cooldown window: latch trailing candidate
    this->pending_state_ = candidate;
    this->has_pending_ = true;
    return false;
  }

  /**
   * @brief Periodic loop tick. Flushes trailing settled state once cooldown window expires.
   * @param now Current timestamp in milliseconds.
   * @param emit_fn Callback invoked if settled trailing state is dispatched.
   * @return true if a trailing state was dispatched, false otherwise.
   */
  bool loop(uint32_t now, const std::function<void(const T &state)> &emit_fn) {
    if (!this->has_pending_) {
      return false;
    }

    uint32_t elapsed = (now >= this->last_emit_ms_) ? (now - this->last_emit_ms_) : this->cooldown_ms_;
    if (elapsed >= this->cooldown_ms_) {
      if (this->pending_state_ != this->emitted_state_) {
        this->emitted_state_ = this->pending_state_;
        this->last_emit_ms_ = now;
        if (emit_fn) {
          emit_fn(this->emitted_state_);
        }
      }
      this->has_pending_ = false;
      return true;
    }
    return false;
  }

  void reset() {
    this->initialized_ = false;
    this->has_pending_ = false;
    this->last_emit_ms_ = 0;
    this->emitted_state_ = T{};
    this->pending_state_ = T{};
  }

  bool is_pending() const { return this->has_pending_; }
  bool is_initialized() const { return this->initialized_; }
  const T &get_emitted_state() const { return this->emitted_state_; }
  const T &get_pending_state() const { return this->pending_state_; }

 private:
  uint32_t cooldown_ms_{timeouts::DEFAULT_EGRESS_DEBOUNCE_MS};
  uint32_t last_emit_ms_{0};
  bool initialized_{false};
  bool has_pending_{false};
  T emitted_state_{};
  T pending_state_{};
};

}  // namespace openhvac_core
}  // namespace esphome
