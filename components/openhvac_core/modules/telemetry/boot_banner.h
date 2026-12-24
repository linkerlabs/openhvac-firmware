#pragma once

#include <cstddef>
#include <cstdint>
#include "../platform_snapshot.h"
#include "../utils/metric_recorder.h"
#include "../utils/system_health.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

/**
 * The single output path of the banner: the UART0 console (tcp == nullptr) or a TCP diagnostic client.
 * UART output goes out through fputs + fflush (no formatting buffers beyond the caller's own);
 * TCP output is CRLF-normalised without any temporary copy of the text.
 */
class BannerSink {
 public:
  explicit BannerSink(DiagServer *tcp = nullptr) : tcp_(tcp) {}

  bool is_tcp() const { return this->tcp_ != nullptr; }

  // Verbatim text. On TCP every bare '\n' is sent as "\r\n".
  void raw(const char *text);
  // "Key : value" row (UART: "[I][openhvac.banner]: key : value\r\n"; TCP: " key : value\r\n").
  // The formatted value is capped at 256 bytes.
  void kv(const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
  // List row under a kv() row: "  - text" (UART: after the log prefix; TCP: after the one-space margin of kv rows).
  void item(const char *text);
  // Separator rule row.
  void sep(const char *rule);
  // One box line, terminated with the medium's line ending (UART "\n", TCP "\r\n").
  void line(const char *text);
  // line() with a formatted text of at most 127 bytes.
  void linef(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

 private:
  DiagServer *tcp_;
};

class BootBanner {
 public:
  // Unified identity banner (UART when tcp_stream is null, otherwise to that TCP client)
  static void dump(const PlatformSnapshot &snap, DiagServer *tcp_stream = nullptr);
  // [OPENHVAC:WIFI_ONLINE] machine token + link box
  static void dump_wifi_connected(const PlatformSnapshot &snap, DiagServer *tcp_stream = nullptr);
  // [OPENHVAC:HVAC_ONLINE] machine token + bus link box
  static void dump_hvac_connected(const PlatformSnapshot &snap, DiagServer *tcp_stream = nullptr);
  static void dump_health_telemetry(const SystemHealthTelemetry &health, DiagServer *tcp_stream = nullptr, bool emit_log = true);
  static void format_compact_health(const SystemHealthTelemetry &health, char *dest, size_t max_len);
};

}  // namespace openhvac_core
}  // namespace esphome
