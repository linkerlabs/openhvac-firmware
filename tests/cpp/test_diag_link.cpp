// DiagLink and DiagHandshakePool against a scripted network and a fake cipher: who is served, what leaves the unit before
// authentication, takeover rules, timeouts and whole-frame sending. The real cipher is ESPHome's Noise (board checks).
#include "framework/test_framework.h"
#include "modules/telemetry/diag_link.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

struct FakeNet : DiagNet {
  struct Conn {
    uint32_t ip{0};
    std::string in;
    std::string out;
    bool peer_closed{false};
    bool closed{false};
  };
  std::map<int, Conn> conns;
  std::deque<int> waiting;
  int next_fd{100};
  size_t window{std::numeric_limits<size_t>::max()};  // bytes the peers still take; 0 = full
  size_t recv_limit{std::numeric_limits<size_t>::max()};

  int connect(uint32_t ip, const std::string &input = "") {
    const int fd = this->next_fd++;
    this->conns[fd].ip = ip;
    this->conns[fd].in = input;
    this->waiting.push_back(fd);
    return fd;
  }
  int listen(uint16_t) override { return 1; }
  int accept(int, uint32_t *ip) override {
    if (this->waiting.empty()) return -1;
    const int fd = this->waiting.front();
    this->waiting.pop_front();
    *ip = this->conns[fd].ip;
    return fd;
  }
  int recv(int fd, uint8_t *data, size_t len) override {
    Conn &c = this->conns[fd];
    if (c.in.empty()) return c.peer_closed ? -1 : 0;
    const size_t n = std::min({len, c.in.size(), this->recv_limit});
    std::memcpy(data, c.in.data(), n);
    c.in.erase(0, n);
    return static_cast<int>(n);
  }
  int send(int fd, const uint8_t *data, size_t len) override {
    Conn &c = this->conns[fd];
    if (c.peer_closed) return -1;
    const size_t n = std::min(len, this->window);
    this->window -= n;
    c.out.append(reinterpret_cast<const char *>(data), n);
    return static_cast<int>(n);
  }
  void close(int fd) override { this->conns[fd].closed = true; }
};

constexpr uint8_t TAG_BYTE = 0xA5;

std::string seal(const std::string &plain) {
  std::string out;
  for (char c : plain) out.push_back(static_cast<char>(c ^ 0x5A));
  out.append(diag_wire::MAC_SIZE, static_cast<char>(TAG_BYTE));
  return out;
}

std::string frame(const std::string &payload) {
  uint8_t header[diag_wire::HEADER_SIZE];
  diag_wire::write_header(header, payload.size());
  return std::string(reinterpret_cast<const char *>(header), sizeof(header)) + payload;
}

std::string hello(char key = 'k') { return frame(std::string(1, '\0') + key + "hello"); }
std::string confirm() { return frame(seal("\n")); }

struct FakeSecurity : DiagSecurity {
  DiagMode current{DiagMode::ENCRYPTED};
  uint32_t id{1};
  int handshakes{0};

  struct Cipher : DiagCipher {
    FakeSecurity *owner;
    explicit Cipher(FakeSecurity *o) : owner(o) {}
    const char *handshake(uint8_t *message, size_t, uint8_t *reply, size_t, size_t *reply_len) override {
      this->owner->handshakes++;
      if (message[0] != 'k') return "Handshake MAC failure";
      std::memcpy(reply, "reply", 5);
      *reply_len = 5;
      return nullptr;
    }
    size_t encrypt(uint8_t *buf, size_t len, size_t capacity) override {
      if (len + diag_wire::MAC_SIZE > capacity) return 0;
      for (size_t i = 0; i < len; i++) buf[i] ^= 0x5A;
      std::memset(buf + len, TAG_BYTE, diag_wire::MAC_SIZE);
      return len + diag_wire::MAC_SIZE;
    }
    int decrypt(uint8_t *buf, size_t len) override {
      if (len < diag_wire::MAC_SIZE) return -1;
      const size_t plain = len - diag_wire::MAC_SIZE;
      for (size_t i = plain; i < len; i++) {
        if (buf[i] != TAG_BYTE) return -1;
      }
      for (size_t i = 0; i < plain; i++) buf[i] ^= 0x5A;
      return static_cast<int>(plain);
    }
  };

  DiagMode mode() override { return this->current; }
  uint32_t key_id() override { return this->current == DiagMode::ENCRYPTED ? this->id : 0; }
  std::unique_ptr<DiagCipher> create_cipher() override { return std::unique_ptr<DiagCipher>(new Cipher(this)); }
};

struct Rig {
  FakeNet net;
  FakeSecurity security;
  DiagLink link;
  uint32_t now{1000};
  explicit Rig(DiagMode mode = DiagMode::ENCRYPTED) {
    this->security.current = mode;
    this->link.bind(&this->net, &this->security);
    this->link.listen(8888);
    this->link.tick(this->now);  // settle the security state
  }
  DiagLinkEvent tick(uint32_t advance = 10) {
    this->now += advance;
    return this->link.tick(this->now);
  }
  // Connects, hands over hello and confirmation, and ticks until served
  int authenticate(uint32_t ip) {
    const int fd = this->net.connect(ip, hello());
    this->tick();
    this->net.conns[fd].in += confirm();
    this->tick();
    this->net.conns[fd].out.clear();
    return fd;
  }
  int write(const std::string &text) {
    return this->link.write(reinterpret_cast<const uint8_t *>(text.data()), text.size());
  }
};

// The plaintext of a stream of encrypted frames; "?" on any damage
std::string open_frames(const std::string &stream) {
  std::string plain;
  size_t at = 0;
  while (at < stream.size()) {
    if (at + 3 > stream.size() || static_cast<uint8_t>(stream[at]) != diag_wire::FRAME_INDICATOR) return "?";
    const size_t len = (static_cast<uint8_t>(stream[at + 1]) << 8) | static_cast<uint8_t>(stream[at + 2]);
    if (len <= diag_wire::MAC_SIZE || len > diag_wire::MAX_TX_PLAINTEXT + diag_wire::MAC_SIZE ||
        at + 3 + len > stream.size()) {
      return "?";
    }
    for (size_t i = 0; i < len - diag_wire::MAC_SIZE; i++) plain.push_back(static_cast<char>(stream[at + 3 + i] ^ 0x5A));
    at += 3 + len;
  }
  return plain;
}

std::string reject(const char *reason) { return frame(std::string(1, '\x01') + reason); }

}  // namespace

TEST_CASE(diag_link_plain_unit_serves_at_once_and_the_newest_client_wins) {
  Rig rig(DiagMode::PLAIN);
  const int first = rig.net.connect(1);
  CHECK(rig.tick().opened);
  CHECK_EQ(rig.write("banner"), 6);
  CHECK(rig.net.conns[first].out == "banner");
  const int second = rig.net.connect(2);
  const DiagLinkEvent event = rig.tick();
  CHECK(event.opened);
  CHECK(event.closed != nullptr);
  CHECK(rig.net.conns[first].closed);
  rig.net.conns[second].in = "q";
  uint8_t in[8];
  CHECK_EQ(rig.link.read(in, sizeof(in)), 1);
  CHECK(in[0] == 'q');
}

TEST_CASE(diag_link_serves_nobody_before_the_key_is_known) {
  Rig rig(DiagMode::CLOSED);
  const int fd = rig.net.connect(1);
  CHECK_FALSE(rig.tick().opened);
  CHECK(rig.net.conns[fd].closed);
  CHECK(rig.net.conns[fd].out.empty());
}

TEST_CASE(diag_link_keyed_unit_serves_only_after_handshake_and_confirmation) {
  Rig rig;
  const int fd = rig.net.connect(1);
  CHECK_FALSE(rig.tick().opened);
  CHECK(rig.net.conns[fd].out.empty());  // the client speaks first
  rig.net.conns[fd].in = hello();
  CHECK_FALSE(rig.tick().opened);
  CHECK(rig.net.conns[fd].out == frame(std::string(1, '\0') + "reply"));
  CHECK_FALSE(rig.link.has_client());
  CHECK_EQ(rig.write("secret"), -1);
  rig.net.conns[fd].out.clear();
  rig.net.conns[fd].in = confirm();
  CHECK(rig.tick().opened);
  CHECK(rig.link.is_encrypted());
  CHECK_EQ(rig.write("banner"), 6);
  CHECK(rig.net.conns[fd].out.find("banner") == std::string::npos);
  CHECK(open_frames(rig.net.conns[fd].out) == "banner");
}

TEST_CASE(diag_link_reassembles_a_hello_that_arrives_byte_by_byte) {
  Rig rig;
  rig.net.recv_limit = 1;
  const int fd = rig.authenticate(1);
  for (int i = 0; i < 40 && !rig.link.has_client(); i++) rig.tick();
  CHECK(rig.link.has_client());
  CHECK_FALSE(rig.net.conns[fd].closed);
}

TEST_CASE(diag_link_tells_a_plain_client_that_encryption_is_required) {
  Rig rig;
  const int typed = rig.net.connect(1, "\n");
  const DiagLinkEvent event = rig.tick();
  CHECK(rig.net.conns[typed].out == reject("Encryption required"));
  CHECK(rig.net.conns[typed].closed);
  CHECK(event.refused != nullptr);
  CHECK_EQ(event.refused_ip, 1u);

  const int silent = rig.net.connect(2);
  rig.tick();
  rig.tick(DiagHandshakePool::TIMEOUT_MS - 100);
  CHECK(rig.net.conns[silent].out.empty());
  rig.tick(200);
  CHECK(rig.net.conns[silent].out == reject("Encryption required"));
  CHECK(rig.net.conns[silent].closed);
}

TEST_CASE(diag_link_rejects_a_wrong_key_and_keeps_the_served_client) {
  Rig rig;
  const int owner = rig.authenticate(1);
  const int stranger = rig.net.connect(2, hello('x'));
  const DiagLinkEvent event = rig.tick();
  CHECK(event.closed == nullptr);
  CHECK(rig.net.conns[stranger].out == reject("Handshake MAC failure"));
  CHECK_FALSE(rig.net.conns[owner].closed);
}

TEST_CASE(diag_link_a_replayed_hello_neither_takes_over_nor_gets_data) {
  Rig rig;
  const int owner = rig.authenticate(1);
  const int replay = rig.net.connect(2, hello());
  rig.tick();
  CHECK_FALSE(rig.net.conns[owner].closed);
  rig.write("live");
  CHECK(rig.net.conns[replay].out == frame(std::string(1, '\0') + "reply"));
  const DiagLinkEvent event = rig.tick(DiagHandshakePool::TIMEOUT_MS);
  CHECK(event.refused != nullptr);
  CHECK(rig.net.conns[replay].closed);
  CHECK_FALSE(rig.net.conns[owner].closed);

  const int garbage = rig.net.connect(3, hello());
  rig.tick();
  rig.net.conns[garbage].in = frame(std::string(20, 'z'));  // no valid MAC
  rig.tick();
  CHECK(rig.net.conns[garbage].closed);
  CHECK_FALSE(rig.net.conns[owner].closed);
}

TEST_CASE(diag_link_a_newer_authenticated_client_wins) {
  Rig rig;
  const int first = rig.authenticate(1);
  const int second = rig.net.connect(2, hello());
  rig.tick();
  rig.net.conns[second].in = confirm();
  const DiagLinkEvent event = rig.tick();
  CHECK(event.opened);
  CHECK(event.closed != nullptr);
  CHECK(rig.net.conns[first].closed);
  CHECK_EQ(rig.link.client_ip(), 2u);
}

TEST_CASE(diag_link_one_flooding_address_holds_only_one_slot) {
  Rig rig;
  const int honest = rig.net.connect(1);
  rig.tick();
  int last = -1;
  for (int i = 0; i < 20; i++) {
    last = rig.net.connect(9);
    rig.tick();
  }
  CHECK_FALSE(rig.net.conns[honest].closed);
  CHECK_FALSE(rig.net.conns[last].closed);
  CHECK(rig.net.conns[last - 1].closed);
  rig.net.conns[honest].in = hello();
  rig.tick();
  rig.net.conns[honest].in += confirm();
  CHECK(rig.tick().opened);
}

TEST_CASE(diag_link_a_third_address_replaces_the_oldest_pending_one) {
  Rig rig;
  const int a = rig.net.connect(1);
  rig.tick();
  const int b = rig.net.connect(2);
  rig.tick();
  const int c = rig.net.connect(3);
  rig.tick();
  CHECK(rig.net.conns[a].closed);
  CHECK_FALSE(rig.net.conns[b].closed);
  CHECK_FALSE(rig.net.conns[c].closed);
}

TEST_CASE(diag_link_computes_at_most_one_handshake_per_tick) {
  Rig rig;
  const int a = rig.net.connect(1);
  rig.tick();
  const int b = rig.net.connect(2);
  rig.tick();
  rig.net.conns[a].in = hello();
  rig.net.conns[b].in = hello();
  rig.tick();
  CHECK_EQ(rig.security.handshakes, 1);
  rig.tick();
  CHECK_EQ(rig.security.handshakes, 2);
}

TEST_CASE(diag_link_drops_everybody_when_the_security_state_or_key_changes) {
  Rig plain(DiagMode::PLAIN);
  const int open = plain.net.connect(1);
  plain.tick();
  plain.security.current = DiagMode::ENCRYPTED;
  CHECK(plain.tick().closed != nullptr);
  CHECK(plain.net.conns[open].closed);

  Rig keyed;
  const int served = keyed.authenticate(1);
  const int waiting = keyed.net.connect(2);
  keyed.tick();
  keyed.security.id = 2;
  CHECK(keyed.tick().closed != nullptr);
  CHECK(keyed.net.conns[served].closed);
  CHECK(keyed.net.conns[waiting].closed);
}

TEST_CASE(diag_link_never_cuts_an_encrypted_frame) {
  Rig rig;
  const int fd = rig.authenticate(1);
  rig.net.window = 5;
  const std::string first(100, 'a');
  CHECK_EQ(rig.write(first), 100);  // taken: the frame is completed later
  CHECK_EQ(rig.write("dropped"), 0);  // window full, nothing new is encrypted
  for (int i = 0; i < 40; i++) {
    rig.net.window = 5;
    rig.tick();
  }
  rig.net.window = std::numeric_limits<size_t>::max();
  CHECK_EQ(rig.write("tail"), 4);
  CHECK(open_frames(rig.net.conns[fd].out) == first + "tail");
}

TEST_CASE(diag_link_splits_large_writes_into_frames) {
  Rig rig;
  const int fd = rig.authenticate(1);
  const std::string big(3000, 'x');
  size_t sent = 0;
  while (sent < big.size()) {
    const int n = rig.write(big.substr(sent));
    CHECK(n > 0);
    CHECK(n <= static_cast<int>(diag_wire::MAX_TX_PLAINTEXT));
    sent += static_cast<size_t>(n);
  }
  CHECK(open_frames(rig.net.conns[fd].out) == big);
}

TEST_CASE(diag_link_client_input_is_decrypted_and_bad_frames_end_the_session) {
  Rig rig;
  const int fd = rig.authenticate(1);
  uint8_t in[32];
  rig.net.conns[fd].in = frame(seal("q"));
  CHECK_EQ(rig.link.read(in, sizeof(in)), 1);
  CHECK(in[0] == 'q');
  CHECK_EQ(rig.link.read(in, sizeof(in)), 0);
  rig.net.conns[fd].in = "plain text";
  CHECK_EQ(rig.link.read(in, sizeof(in)), -1);
}
