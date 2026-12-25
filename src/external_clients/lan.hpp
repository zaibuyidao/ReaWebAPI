#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "external_transport.hpp"

namespace reaweb::external {
#ifdef _WIN32
using Socket = SOCKET;
using AddressSize = int;
constexpr Socket invalid_socket = INVALID_SOCKET;
inline void close_socket(Socket socket) { closesocket(socket); }
inline bool blocked() { return WSAGetLastError() == WSAEWOULDBLOCK; }
inline bool nonblocking(Socket socket) { u_long on = 1; return !ioctlsocket(socket, FIONBIO, &on); }
#else
using Socket = int;
using AddressSize = socklen_t;
constexpr Socket invalid_socket = -1;
inline void close_socket(Socket socket) { ::close(socket); }
inline bool blocked() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
inline bool nonblocking(Socket socket) { return !fcntl(socket, F_SETFL, fcntl(socket, F_GETFL) | O_NONBLOCK); }
#endif
Socket listen_ipv4(uint32_t ip, uint16_t port);

// Relay only stream endpoints minted by this module. The existing StreamHub
// continues to own the loopback listener, wire protocol, ticket and ACK limits.
class StreamRelay {
public:
  ~StreamRelay();
  bool pump(Socket remote);
private:
  friend class LanServer;
  Socket local_ = invalid_socket;
  std::weak_ptr<ExternalConnection> owner_;
  struct Buffer {
    std::string data;
    size_t offset = 0;
    std::chrono::steady_clock::time_point progress = std::chrono::steady_clock::now();
    bool forward(Socket source, Socket target);
  } upstream_, downstream_;
  bool connecting_ = true;
};

// Accessed under the transport mutex. Destroying this object closes every
// LAN listener and revokes all unused LAN tickets without rebinding loopback.
class LanServer {
public:
  explicit LanServer(uint16_t port);
  Socket accept_client(LanRoute& route);
  std::string publish(const std::shared_ptr<ExternalConnection>& owner, const std::string& ticket,
                      const std::string& endpoint);
  void revoke(const std::string& ticket) { tickets_.erase(ticket); }
  std::unique_ptr<StreamRelay> open(const LanRoute& route, const std::string& ticket, const std::string& key);
private:
  struct Listener {
    Socket socket = invalid_socket;
    std::string host;
    ~Listener() { if (socket != invalid_socket) close_socket(socket); }
  };
  struct Ticket {
    std::weak_ptr<ExternalConnection> owner;
    uint16_t port;
    std::chrono::steady_clock::time_point expires;
  };
  std::vector<std::unique_ptr<Listener>> listeners_;
  size_t next_ = 0;
  std::map<std::string, Ticket> tickets_;
};
}
