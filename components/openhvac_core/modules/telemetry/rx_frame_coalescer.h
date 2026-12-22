#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "../utils/timer_math.h"

namespace esphome {
namespace openhvac_core {

// Joins the chunks of one bus frame back together before the sniffer and the flight log see them (pure, host-testable).
//
// Why: the HVAC bytes reach OpenHVAC through ESPHome's uart `debug:` hook, which flushes its buffer once 50 ms pass
// without a new byte (measured in main-loop time, not wire time). A frame is read in pieces (what the UART FIFO holds at
// that moment). When the loop stalls between two pieces of one frame (for example while a diag client connects and the
// replay hands over to the live stream) the debugger flushes the first piece, and the rest arrives a few milliseconds
// later in loop time: one 22-byte frame showed up as 19 B + 3 B. Chunks of the same direction that follow each other
// within IDLE_GAP_MS of loop time belong to one frame; a longer gap, a direction change or a full buffer ends it.
// The debug hook must flush at least MAX_BYTES at once (yaml substitution hvac_debug_bytes = 256): a smaller flush size
// splits long frames (Hisense status reply = 82 B) into pieces spaced by wire time (~33 ms at 9600 baud), which no
// coalescer can rejoin.
class RxFrameCoalescer {
 public:
  static constexpr uint32_t IDLE_GAP_MS = 15;  // loop time, not wire time: pieces of one frame follow within a few ms
  static constexpr size_t MAX_BYTES = 256;     // same clamp as the diag sniffer line

  // emit(context, timestamp_ms, direction, data, len): one finished frame. timestamp_ms is the first chunk's.
  using EmitFn = void (*)(void *context, uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);

  RxFrameCoalescer() = default;
  RxFrameCoalescer(EmitFn emit, void *context) : emit_(emit), context_(context) {}

  void set_emitter(EmitFn emit, void *context) {
    this->emit_ = emit;
    this->context_ = context;
  }

  // A chunk as delivered by the UART hook.
  void push(uint32_t now_ms, const char *direction, const uint8_t *data, size_t len) {
    if (data == nullptr || len == 0) {
      return;
    }
    const char *dir = direction != nullptr ? direction : "??";
    if (this->len_ > 0) {
      const bool same_direction = strncmp(this->direction_, dir, sizeof(this->direction_) - 1) == 0;
      const bool close = elapsed_ms(now_ms, this->last_ms_) <= IDLE_GAP_MS;
      if (same_direction && close && this->len_ + len <= MAX_BYTES) {
        memcpy(this->data_ + this->len_, data, len);
        this->len_ += len;
        this->last_ms_ = now_ms;
        return;
      }
      this->flush();
    }
    if (len > MAX_BYTES) {
      // Longer than any frame: pass through untouched, nothing to join.
      this->emit(now_ms, dir, data, len);
      return;
    }
    strncpy(this->direction_, dir, sizeof(this->direction_) - 1);
    this->direction_[sizeof(this->direction_) - 1] = '\0';
    memcpy(this->data_, data, len);
    this->len_ = len;
    this->first_ms_ = now_ms;
    this->last_ms_ = now_ms;
  }

  // Cooperative tick: ends the pending frame once the line has been quiet for IDLE_GAP_MS.
  void tick(uint32_t now_ms) {
    if (this->len_ > 0 && elapsed_ms(now_ms, this->last_ms_) > IDLE_GAP_MS) {
      this->flush();
    }
  }

  bool has_pending() const { return this->len_ > 0; }
  size_t pending_bytes() const { return this->len_; }

  void flush() {
    if (this->len_ == 0) {
      return;
    }
    const size_t n = this->len_;
    this->len_ = 0;  // cleared first: the emitter may call back into the streamer
    this->emit(this->first_ms_, this->direction_, this->data_, n);
  }

 private:
  void emit(uint32_t ts, const char *dir, const uint8_t *data, size_t len) {
    if (this->emit_ != nullptr) {
      this->emit_(this->context_, ts, dir, data, len);
    }
  }

  EmitFn emit_{nullptr};
  void *context_{nullptr};
  char direction_[8]{0};
  uint8_t data_[MAX_BYTES]{0};
  size_t len_{0};
  uint32_t first_ms_{0};
  uint32_t last_ms_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
