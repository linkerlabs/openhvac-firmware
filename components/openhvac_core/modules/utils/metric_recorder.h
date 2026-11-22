#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <type_traits>

namespace esphome {
namespace openhvac_core {

/**
 * Embedded-Safe Metric Snapshot
 *
 * Lightweight, zero-allocation value struct representing an immutable capture
 * of statistical telemetry (Min, Max, Avg, Last, Count).
 */
template<typename T>
struct MetricSnapshot {
  T min{0};
  T max{0};
  T avg{0};
  T last{0};
  uint32_t count{0};

  static constexpr MetricSnapshot<T> single(T val) {
    return MetricSnapshot<T>{val, val, val, val, 1};
  }

  constexpr bool empty() const { return count == 0; }
  constexpr bool has_data() const { return count > 0; }

  /**
   * Safe, zero-allocation buffer formatter for console and diagnostic streams.
   * Format: "<last><unit> (Min: <min><unit> | Max: <max><unit> | Avg: <avg><unit>)"
   */
  size_t format(char *buf, size_t buf_len, const char *unit = "") const {
    if (buf == nullptr || buf_len == 0) {
      return 0;
    }
    if (empty()) {
      int w = snprintf(buf, buf_len, "N/A");
      return (w > 0) ? std::min(static_cast<size_t>(w), buf_len - 1) : 0;
    }

    const char *u = (unit != nullptr) ? unit : "";
    int w = 0;

    if constexpr (std::is_floating_point<T>::value) {
      w = snprintf(buf, buf_len, "%.2f%s (Min: %.2f%s | Max: %.2f%s | Avg: %.2f%s)",
                   static_cast<double>(last), u,
                   static_cast<double>(min), u,
                   static_cast<double>(max), u,
                   static_cast<double>(avg), u);
    } else if constexpr (std::is_signed<T>::value) {
      w = snprintf(buf, buf_len, "%lld%s (Min: %lld%s | Max: %lld%s | Avg: %lld%s)",
                   static_cast<long long>(last), u,
                   static_cast<long long>(min), u,
                   static_cast<long long>(max), u,
                   static_cast<long long>(avg), u);
    } else {
      w = snprintf(buf, buf_len, "%llu%s (Min: %llu%s | Max: %llu%s | Avg: %llu%s)",
                   static_cast<unsigned long long>(last), u,
                   static_cast<unsigned long long>(min), u,
                   static_cast<unsigned long long>(max), u,
                   static_cast<unsigned long long>(avg), u);
    }

    return (w > 0) ? std::min(static_cast<size_t>(w), buf_len - 1) : 0;
  }
};

/**
 * MetricRecorder<T>
 *
 * Streaming, online statistical accumulator for embedded systems.
 *
 * Design Guarantees:
 * 1. Zero Dynamic Allocation: Fixed static memory footprint (24-32 bytes).
 * 2. Arithmetic Overflow Protection: 64-bit integer accumulators for integral types
 *    and double accumulator for floating point, preventing 32-bit sum wraps.
 * 3. Type-Agnostic: Handles unsigned types (loop_ms, heap), signed types (RSSI dBm),
 *    and floating point types (rail_v, temperatures).
 * 4. Constant-Time Complexity: O(1) space, O(1) time per record operation.
 */
template<typename T>
class MetricRecorder {
 public:
  static_assert(std::is_arithmetic<T>::value, "MetricRecorder requires an arithmetic type (integral or float)");

  using AccumulatorType = typename std::conditional<
      std::is_floating_point<T>::value,
      double,
      typename std::conditional<
          std::is_signed<T>::value,
          int64_t,
          uint64_t
      >::type
  >::type;

  MetricRecorder() = default;

  /**
   * Ingest a new measurement. Updates min, max, average accumulator, last, and sample count.
   */
  void record(T value) {
    if (count_ == 0) {
      min_ = value;
      max_ = value;
    } else {
      if (value < min_) min_ = value;
      if (value > max_) max_ = value;
    }
    last_ = value;
    sum_ += static_cast<AccumulatorType>(value);
    count_++;
  }

  MetricRecorder& operator+=(T value) {
    record(value);
    return *this;
  }

  constexpr bool empty() const { return count_ == 0; }
  constexpr bool has_data() const { return count_ > 0; }
  constexpr uint32_t count() const { return count_; }
  constexpr T last() const { return last_; }
  constexpr T min() const { return min_; }
  constexpr T max() const { return max_; }

  T avg() const {
    if (count_ == 0) return T{0};
    if constexpr (std::is_floating_point<T>::value) {
      return static_cast<T>(sum_ / static_cast<double>(count_));
    } else {
      return static_cast<T>(sum_ / static_cast<AccumulatorType>(count_));
    }
  }

  AccumulatorType sum() const { return sum_; }

  /**
   * Capture an immutable snapshot of current statistics without resetting.
   */
  MetricSnapshot<T> snapshot() const {
    return MetricSnapshot<T>{
        min_,
        max_,
        avg(),
        last_,
        count_
    };
  }

  /**
   * Atomically capture current statistics and reset accumulator for the next window.
   */
  MetricSnapshot<T> snapshot_and_reset() {
    MetricSnapshot<T> snap = snapshot();
    reset();
    return snap;
  }

  /**
   * Reset all counters and accumulators to initial empty state.
   */
  void reset() {
    min_ = T{0};
    max_ = T{0};
    last_ = T{0};
    sum_ = AccumulatorType{0};
    count_ = 0;
  }

 private:
  T min_{0};
  T max_{0};
  T last_{0};
  AccumulatorType sum_{0};
  uint32_t count_{0};
};

/**
 * WindowedMetric<T>
 *
 * Dual-Latch / Double-Buffered Windowed Metric Recorder.
 *
 * Solves the telemetry race and coupling problem:
 * - Active window receives high-frequency streaming samples via record().
 * - When telemetry interval triggers, commit_window() latches active into published
 *   snapshot and resets active in a single clean operation.
 * - Sinks (telemetry formatters, Web UI, Diag streams) consume published() at any time
 *   without perturbing ongoing sampling or requiring locks.
 */
template<typename T>
class WindowedMetric {
 public:
  void record(T value) { active_.record(value); }

  WindowedMetric& operator+=(T value) {
    active_.record(value);
    return *this;
  }

  /**
   * Latch active statistics into the published snapshot and reset active window.
   * Returns a reference to the newly published snapshot.
   */
  const MetricSnapshot<T>& commit_window() {
    published_ = active_.snapshot_and_reset();
    return published_;
  }

  /**
   * Read the stable snapshot latched by the most recent commit_window().
   */
  const MetricSnapshot<T>& published() const { return published_; }

  /**
   * Inspect current in-progress window.
   */
  const MetricRecorder<T>& active() const { return active_; }

  void reset() {
    active_.reset();
    published_ = MetricSnapshot<T>{};
  }

 private:
  MetricRecorder<T> active_{};
  MetricSnapshot<T> published_{};
};

}  // namespace openhvac_core
}  // namespace esphome
