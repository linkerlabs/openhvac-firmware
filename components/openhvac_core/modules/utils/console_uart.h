#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace console_uart {

// Result of attach_stdout_to_driver(), so the caller can log it once the console is usable.
enum class AttachResult : uint8_t {
  ATTACHED,          // stdout now writes through the UART0 driver TX ring (single writer with the logger)
  DRIVER_NOT_READY,  // logger did not install the UART0 driver; stdout stays in polling mode
  NOT_SUPPORTED,     // host build / non-ESP32 target: nothing to do
};

// Route stdout (fputs/fflush banners and markers) through the UART0 driver that ESPHome's logger installed, so the
// logger and OpenHVAC share one TX ring and one writer. Call once, before the first fputs, from a component whose
// setup runs after Logger::pre_setup(). Idempotent.
AttachResult attach_stdout_to_driver();

// Writes `len` bytes to the console in a few large chunks instead of one character at a time.
// Why: with stdout on the UART driver, the VFS write path calls the driver once PER CHARACTER (about 70-90 us each,
// each with its own locking), so a 700-character box blocked the loop for ~55 ms. Here every '\n' still goes out as
// "\r\n" (exactly what the VFS produced), but the bytes are converted into a small stack chunk and sent with one
// uart_write_bytes() per chunk. Without the UART0 driver (or on the host) it falls back to plain stdout.
void write(const char *text, size_t len);
// NUL-terminated convenience form.
void write(const char *text);

// Pure helper behind write(): copies up to `consumed` source bytes into dst (capacity dst_cap), turning every '\n' into
// "\r\n". Never splits a "\r\n" pair: it stops before a '\n' that would not fit. Returns the bytes written to dst.
size_t expand_lf_to_crlf(const char *src, size_t src_len, char *dst, size_t dst_cap, size_t *consumed);

// Wait up to timeout_ms for the UART0 TX ring and FIFO to drain. Call before any reboot so queued lines are not cut
// off. Returns true when drained (always true on host builds). Safe to call when the driver is not installed.
bool flush(uint32_t timeout_ms);

}  // namespace console_uart
}  // namespace openhvac_core
}  // namespace esphome
