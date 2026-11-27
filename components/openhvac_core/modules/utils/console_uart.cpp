#include "console_uart.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include <driver/uart.h>
#include <driver/uart_vfs.h>
#include <freertos/FreeRTOS.h>
#endif

namespace esphome {
namespace openhvac_core {
namespace console_uart {

size_t expand_lf_to_crlf(const char *src, size_t src_len, char *dst, size_t dst_cap, size_t *consumed) {
  size_t in = 0;
  size_t out = 0;
  while (in < src_len) {
    if (src[in] == '\n') {
      if (out + 2 > dst_cap) {
        break;  // would split the CR LF pair: leave it for the next chunk
      }
      dst[out++] = '\r';
      dst[out++] = '\n';
    } else {
      if (out + 1 > dst_cap) {
        break;
      }
      dst[out++] = src[in];
    }
    in++;
  }
  if (consumed != nullptr) {
    *consumed = in;
  }
  return out;
}

void write(const char *text) {
  if (text != nullptr) {
    write(text, strlen(text));
  }
}

#ifdef USE_ESP32

AttachResult attach_stdout_to_driver() {
  if (!uart_is_driver_installed(UART_NUM_0)) {
    return AttachResult::DRIVER_NOT_READY;
  }
  uart_vfs_dev_use_driver(UART_NUM_0);
  return AttachResult::ATTACHED;
}

void write(const char *text, size_t len) {
  if (text == nullptr || len == 0) {
    return;
  }
  if (!uart_is_driver_installed(UART_NUM_0)) {
    fwrite(text, 1, len, stdout);  // no driver: plain stdout, as before
    fflush(stdout);
    return;
  }
  fflush(stdout);  // anything still buffered in stdio goes out first, so the order is preserved
  char chunk[128];
  size_t pos = 0;
  while (pos < len) {
    size_t consumed = 0;
    const size_t n = expand_lf_to_crlf(text + pos, len - pos, chunk, sizeof(chunk), &consumed);
    if (consumed == 0) {
      break;  // cannot happen with a 128-byte chunk; never loop forever
    }
    uart_write_bytes(UART_NUM_0, chunk, n);
    pos += consumed;
  }
}

bool flush(uint32_t timeout_ms) {
  if (!uart_is_driver_installed(UART_NUM_0)) {
    return true;
  }
  return uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(timeout_ms)) == ESP_OK;
}

#else

AttachResult attach_stdout_to_driver() { return AttachResult::NOT_SUPPORTED; }

void write(const char *text, size_t len) {
  if (text != nullptr && len > 0) {
    fwrite(text, 1, len, stdout);  // host: the console is stdout, no CRLF conversion
    fflush(stdout);
  }
}

bool flush(uint32_t timeout_ms) {
  (void) timeout_ms;
  return true;
}

#endif

}  // namespace console_uart
}  // namespace openhvac_core
}  // namespace esphome
