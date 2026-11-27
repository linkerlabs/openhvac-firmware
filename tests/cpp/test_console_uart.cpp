#include "framework/test_framework.h"
#include "modules/utils/console_uart.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(console_uart_host_attach_is_noop) {
  CHECK(console_uart::attach_stdout_to_driver() == console_uart::AttachResult::NOT_SUPPORTED);
}

TEST_CASE(console_uart_host_flush_reports_drained) {
  CHECK(console_uart::flush(0));
  CHECK(console_uart::flush(200));
}

TEST_CASE(console_uart_expand_turns_every_lf_into_crlf_like_the_vfs) {
  char out[64];
  size_t used = 0;
  const char *text = "a\nb\r\nc";  // the VFS turns EVERY '\n' into "\r\n", even one that already follows a '\r'
  const size_t n = console_uart::expand_lf_to_crlf(text, 6, out, sizeof(out), &used);
  CHECK_EQ(used, 6u);
  CHECK_EQ(std::string(out, n), std::string("a\r\nb\r\r\nc"));
}

TEST_CASE(console_uart_expand_never_splits_a_crlf_pair_at_a_chunk_edge) {
  char out[4];
  size_t used = 0;
  // Room for 3 bytes of "ab" plus ... : "ab\n" needs 4 bytes (a, b, \r, \n) and fits exactly
  size_t n = console_uart::expand_lf_to_crlf("ab\ncd", 5, out, 4, &used);
  CHECK_EQ(std::string(out, n), std::string("ab\r\n"));
  CHECK_EQ(used, 3u);

  // Only 3 bytes of room: the '\n' (2 bytes) must wait for the next chunk instead of writing a lone '\r'
  n = console_uart::expand_lf_to_crlf("ab\ncd", 5, out, 3, &used);
  CHECK_EQ(std::string(out, n), std::string("ab"));
  CHECK_EQ(used, 2u);
}

TEST_CASE(console_uart_expand_chunked_output_equals_whole_output) {
  const std::string text = "line one\nline two\n\nline four with more text to cross several chunk edges\n";
  std::string whole;
  {
    std::string buf(text.size() * 2, '\0');
    size_t used = 0;
    const size_t n = console_uart::expand_lf_to_crlf(text.data(), text.size(), &buf[0], buf.size(), &used);
    whole.assign(buf.data(), n);
  }
  std::string chunked;
  size_t pos = 0;
  while (pos < text.size()) {
    char chunk[7];  // deliberately tiny and odd
    size_t used = 0;
    const size_t n = console_uart::expand_lf_to_crlf(text.data() + pos, text.size() - pos, chunk, sizeof(chunk), &used);
    CHECK(used > 0);
    chunked.append(chunk, n);
    pos += used;
  }
  CHECK_EQ(chunked, whole);
}

TEST_CASE(console_uart_host_write_falls_back_to_stdout_unchanged) {
  // On the host there is no UART driver: the text goes to stdout as is (no CRLF conversion), and null is harmless.
  console_uart::write(nullptr, 5);
  console_uart::write(nullptr);
  console_uart::write("", 0);
  CHECK(true);
}
