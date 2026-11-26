#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <algorithm>
#include <functional>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;
class FlightLogBuffer;

using BannerEmitter = std::function<void(DiagServer &stream)>;

// Session phases. Every phase except IDLE and LIVE_STREAMING holds the "replay semaphore":
// live producers must not write to the client, they are held (bus frames) or counted (everything else).
//
//   IDLE ──connect──> REPLAY_BOOT_LOG ──log done──> DRAIN_HOLD_BUFFER ──queue empty──> LIVE_STREAMING
//     ^                    │ (no boot log: connect jumps straight to DRAIN_HOLD_BUFFER)        │
//     └──────────── disconnect / fatal send error (from any phase) ───────────────────────────┘
enum class OrchestratorPhase : uint8_t {
  IDLE = 0,
  REPLAY_BOOT_LOG,
  DRAIN_HOLD_BUFFER,
  LIVE_STREAMING
};

const char *orchestrator_phase_to_string(OrchestratorPhase phase);

// Held frame during boot log replay with payload capacity of up to 256 bytes
struct HeldFrame {
  uint32_t timestamp_ms{0};
  char direction[8]{0};  // "TX ->" or "RX <-"
  uint16_t len{0};
  uint8_t data[256]{0};  // Full 256-byte frame payload capacity
};

class DiagOrchestrator {
 public:
  static constexpr size_t CHUNK_SIZE = 512;            // Max boot-log bytes offered to the socket per loop() tick
  static constexpr size_t MAX_HELD_FRAMES = 16;        // Hold FIFO depth
  static constexpr size_t MAX_FRAME_PAYLOAD = 256;     // Per-frame payload clamp (hold queue and live path)
  static constexpr size_t DRAIN_FRAMES_PER_TICK = 2;   // Held frames flushed per loop() tick
  // "[+000000.000s] RX <- [256B] " header + 3 chars per byte + CRLF + NUL
  static constexpr size_t FRAME_LINE_MAX = 40 + MAX_FRAME_PAYLOAD * 3 + 3;

  DiagOrchestrator() = default;

  void setup(DiagServer *server, FlightLogBuffer *flight_log);

  // Client lifecycle triggers
  void on_client_connected(BannerEmitter banner_emitter = nullptr);
  void on_client_disconnected();

  // Single gate for every live producer (logs, climate, health, HVAC-online, ...).
  // Returns the server only when a client is connected and replay is finished.
  // While replay holds the semaphore it returns nullptr and counts the suppressed write,
  // which is reported to the client once, when the stream goes live.
  DiagServer *live_stream();

  // Producer entrypoints (phase-aware)
  void post_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  void post_line(const char *line);
  void post_line(const char *line, size_t len);

  // Cooperative loop tick: paced boot-log chunks, paced hold-queue drain. Never blocks.
  void loop();

  // State inspection & metrics
  OrchestratorPhase get_phase() const { return this->phase_; }
  bool is_semaphore_held() const {
    return this->phase_ == OrchestratorPhase::REPLAY_BOOT_LOG ||
           this->phase_ == OrchestratorPhase::DRAIN_HOLD_BUFFER;
  }
  size_t get_held_frame_count() const { return this->hold_count_; }
  size_t get_replay_cursor() const { return this->replay_cursor_; }
  uint32_t get_dropped_frames() const { return this->dropped_frames_; }
  uint32_t get_suppressed_writes() const { return this->suppressed_writes_; }

 private:
  DiagServer *server_{nullptr};
  FlightLogBuffer *flight_log_{nullptr};
  OrchestratorPhase phase_{OrchestratorPhase::IDLE};

  size_t replay_cursor_{0};
  bool drain_started_{false};
  uint32_t dropped_frames_{0};      // Frames evicted from a full hold queue during this session
  uint32_t suppressed_writes_{0};   // Non-frame live writes gated out during this session

  // Static hold FIFO queue (16 frames x 256B payload capacity = ~4.3 KB static RAM)
  HeldFrame hold_queue_[MAX_HELD_FRAMES]{};
  size_t hold_head_{0};
  size_t hold_count_{0};

  void reset_session_state();
  void send_reliable(const char *text);
  void push_held_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  bool pop_held_frame(HeldFrame &frame);
  void format_and_send_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  void tick_replay_boot_log();
  void tick_drain_hold_buffer();
  void emit_gate_summary();
};

}  // namespace openhvac_core
}  // namespace esphome
