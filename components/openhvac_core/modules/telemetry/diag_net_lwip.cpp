#include "diag_net_lwip.h"

#ifdef USE_ESP32
#include <lwip/sockets.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>

namespace esphome {
namespace openhvac_core {
namespace {

bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

class LwipDiagNet : public DiagNet {
 public:
  int listen(uint16_t port) override {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    fcntl(fd, F_SETFL, O_NONBLOCK);
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 || ::listen(fd, 1) < 0) {
      ::close(fd);
      return -1;
    }
    return fd;
  }

  int accept(int listen_fd, uint32_t *ip) override {
    struct sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    const int fd = ::accept(listen_fd, reinterpret_cast<struct sockaddr *>(&addr), &len);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    *ip = addr.sin_addr.s_addr;
    return fd;
  }

  int recv(int fd, uint8_t *data, size_t len) override {
    const int n = ::recv(fd, data, len, MSG_DONTWAIT);
    if (n > 0) return n;
    if (n == 0) return -1;  // orderly close by the peer
    return would_block() ? 0 : -1;
  }

  int send(int fd, const uint8_t *data, size_t len) override {
    const int n = ::send(fd, data, len, MSG_DONTWAIT);
    if (n >= 0) return n;
    return would_block() ? 0 : -1;
  }

  void close(int fd) override {
    shutdown(fd, SHUT_RDWR);  // FIN, so the client (curl / nc) exits at once
    ::close(fd);
  }
};

}  // namespace

DiagNet &lwip_diag_net() {
  static LwipDiagNet net;
  return net;
}

}  // namespace openhvac_core
}  // namespace esphome
#endif  // USE_ESP32
