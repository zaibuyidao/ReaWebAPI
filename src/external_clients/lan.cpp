#include "lan.hpp"
#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#endif
#include <charconv>

namespace reaweb::external {
namespace {
using Time = std::chrono::steady_clock;
// Host byte order. Never bind a wildcard or an interface with a public address.
constexpr bool private_ip(uint32_t ip) {
  return (ip & 0xff000000u) == 0x0a000000u || (ip & 0xfff00000u) == 0xac100000u ||
         (ip & 0xffff0000u) == 0xc0a80000u || (ip & 0xffff0000u) == 0xa9fe0000u;
}
static_assert(!private_ip(0) && !private_ip(0x7f000001) && !private_ip(0xac0fffff) && !private_ip(0xac200000));
static_assert(private_ip(0x0a000001) && private_ip(0xac1fffff) && private_ip(0xc0a80101) && private_ip(0xa9fe0101));
std::string ip_text(uint32_t ip) {
  return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255) + "." +
         std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255);
}
std::set<uint32_t> local_addresses() {
  std::set<uint32_t> addresses;
  const auto add = [&](const sockaddr* address) {
    if (!address || address->sa_family != AF_INET) return;
    const auto ip = ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
    if (private_ip(ip)) addresses.insert(ip);
  };
#ifdef _WIN32
  ULONG size = 16384;
  std::vector<unsigned char> buffer;
  IP_ADAPTER_ADDRESSES* adapters = nullptr;
  ULONG status = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 3 && status == ERROR_BUFFER_OVERFLOW; ++i) {
    buffer.resize(size);
    adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    status = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
      GAA_FLAG_SKIP_DNS_SERVER, nullptr, adapters, &size);
  }
  if (status == ERROR_NO_DATA) return {};
  if (status != NO_ERROR) throw Error("TRANSPORT_UNAVAILABLE", "Cannot enumerate LAN interfaces");
  for (auto* adapter = adapters; adapter; adapter = adapter->Next)
    if (adapter->OperStatus == IfOperStatusUp)
      for (auto* entry = adapter->FirstUnicastAddress; entry; entry = entry->Next)
        add(entry->Address.lpSockaddr);
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list)) throw Error("TRANSPORT_UNAVAILABLE", "Cannot enumerate LAN interfaces");
  std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> guard(list, freeifaddrs);
  for (auto* item = list; item; item = item->ifa_next)
    if (item->ifa_flags & IFF_UP) add(item->ifa_addr);
#endif
  return addresses;
}
}
Socket listen_ipv4(uint32_t ip, uint16_t port) {
  auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  int on = 1;
#ifdef _WIN32
  if (listener != invalid_socket) setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof(on));
#else
  if (listener != invalid_socket) setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
  sockaddr_in address{}; address.sin_family = AF_INET; address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(ip);
  if (listener == invalid_socket || !nonblocking(listener) ||
      bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) || listen(listener, 16)) {
    if (listener != invalid_socket) close_socket(listener);
    throw Error("TRANSPORT_UNAVAILABLE", "Cannot bind External Client server to " + ip_text(ip) + ":" + std::to_string(port));
  }
  return listener;
}
LanServer::LanServer(uint16_t port) {
  for (const auto ip : local_addresses()) {
    auto listener = std::make_unique<Listener>();
    listener->host = ip_text(ip) + ":" + std::to_string(port);
    listener->socket = listen_ipv4(ip, port);
    listeners_.push_back(std::move(listener));
  }
}
Socket LanServer::accept_client(LanRoute& route) {
  for (size_t i = 0; i < listeners_.size(); ++i) {
    const auto& listener = *listeners_[next_];
    next_ = (next_ + 1) % listeners_.size();
    sockaddr_in peer{}; AddressSize size = sizeof(peer);
    auto socket = accept(listener.socket, reinterpret_cast<sockaddr*>(&peer), &size);
    if (socket == invalid_socket) continue;
    const auto ip = ntohl(peer.sin_addr.s_addr);
    if (!private_ip(ip)) { close_socket(socket); continue; }
    route = {listener.host, ip};
    return socket;
  }
  return invalid_socket;
}

std::string LanServer::publish(const std::shared_ptr<ExternalConnection>& owner, const std::string& ticket,
                               const std::string& endpoint) {
  const std::string prefix = "ws://127.0.0.1:";
  const auto slash = endpoint.find('/', prefix.size());
  uint16_t port = 0;
  if (endpoint.compare(0, prefix.size(), prefix) != 0 || slash == std::string::npos ||
      endpoint.substr(slash + 1) != ticket || ticket.size() != 64)
    throw Error("TRANSPORT_UNAVAILABLE", "Invalid local stream endpoint");
  const auto end = endpoint.data() + slash;
  const auto parsed = std::from_chars(endpoint.data() + prefix.size(), end, port);
  if (parsed.ec != std::errc() || parsed.ptr != end || !port)
    throw Error("TRANSPORT_UNAVAILABLE", "Invalid local stream port");
  const auto now = Time::now();
  for (auto it = tickets_.begin(); it != tickets_.end();)
    if (it->second.expires <= now || it->second.owner.expired()) it = tickets_.erase(it);
    else ++it;
  tickets_.emplace(ticket, Ticket{owner, port, now + std::chrono::seconds(10)});
  return "ws://" + owner->lan.host + "/" + ticket;
}
std::unique_ptr<StreamRelay> LanServer::open(const LanRoute& route, const std::string& ticket, const std::string& key) {
  auto it = tickets_.find(ticket);
  if (it == tickets_.end() || it->second.expires <= Time::now()) return {};
  auto owner = it->second.owner.lock();
  if (!owner || !owner->alive || !owner->authenticated || owner->lan.host != route.host ||
      owner->lan.peer != route.peer || key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos) return {};
  const auto port = it->second.port;
  tickets_.erase(it);
  auto relay = std::make_unique<StreamRelay>();
  relay->owner_ = owner;
  auto& local = relay->local_;
  local = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (local == invalid_socket || !nonblocking(local)) return {};
  int on = 1;
  setsockopt(local, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
#ifdef SO_NOSIGPIPE
  setsockopt(local, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  sockaddr_in address{}; address.sin_family = AF_INET; address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (!connect(local, reinterpret_cast<sockaddr*>(&address), sizeof(address))) relay->connecting_ = false;
#ifdef _WIN32
  else if (!blocked()) return {};
#else
  else if (errno != EINPROGRESS) return {};
#endif
  relay->upstream_.data = "GET /" + ticket + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
    "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + key + "\r\n\r\n";
  return relay;
}
StreamRelay::~StreamRelay() { if (local_ != invalid_socket) close_socket(local_); }
bool StreamRelay::Buffer::forward(Socket source, Socket target) {
  // One outstanding chunk in each direction. Never consume ahead of a slow reader.
  if (data.empty()) {
    char bytes[65536];
    const auto n = recv(source, bytes, sizeof(bytes), 0);
    if (n <= 0) return n < 0 && blocked();
    data.assign(bytes, size_t(n)); progress = Time::now();
  }
#ifdef MSG_NOSIGNAL
  constexpr int flags = MSG_NOSIGNAL;
#else
  constexpr int flags = 0;
#endif
  const auto n = send(target, data.data() + offset, int(data.size() - offset), flags);
  if (n <= 0) return n < 0 && blocked() && Time::now() - progress < std::chrono::seconds(30);
  progress = Time::now(); offset += size_t(n);
  if (offset == data.size()) { offset = 0; data.clear(); }
  return true;
}
bool StreamRelay::pump(Socket remote) {
  const auto owner = owner_.lock();
  if (!owner || !owner->alive) return false;
  if (connecting_) {
#ifdef _WIN32
    WSAPOLLFD fd{local_, POLLWRNORM, 0};
    const auto ready = WSAPoll(&fd, 1, 0);
#else
    pollfd fd{local_, POLLOUT, 0};
    const auto ready = poll(&fd, 1, 0);
#endif
    if (!ready) return Time::now() - upstream_.progress < std::chrono::seconds(3);
    if (ready < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) return false;
    connecting_ = false;
  }
  return upstream_.forward(remote, local_) && downstream_.forward(local_, remote);
}
}
