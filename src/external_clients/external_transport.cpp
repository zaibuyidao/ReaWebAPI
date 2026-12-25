#include "lan.hpp"
#include "http.hpp"
#include <sha.h>
#include <wdl_base64.h>
#include <algorithm>
#include <cerrno>
#include <sstream>
#include <thread>

namespace reaweb {
namespace {
using Time = std::chrono::steady_clock;
using namespace external;
size_t json_cost(const Json& value) {
  size_t size = 64;
  if (value.is_string()) return size + value.get_ref<const std::string&>().size() * 6;
  if (value.is_structured()) for (const auto& item : value.items()) {
    size += (value.is_object() ? item.key().size() * 6 : 0) + json_cost(item.value());
    if (size > message_limit) break;
  }
  return size;
}
std::string frame(const std::string& data, unsigned opcode = 1) {
  std::string result(1, char(128 | opcode));
  if (data.size() < 126) result += char(data.size());
  else if (data.size() <= 65535) { result += char(126); result += char(data.size() >> 8); result += char(data.size()); }
  else { result += char(127); for (int i = 7; i >= 0; --i) result += char(uint64_t(data.size()) >> (8 * i)); }
  result += data;
  return result;
}
std::string lower(std::string text) { for (auto& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return text; }
std::string trim(const std::string& text) {
  const auto a = text.find_first_not_of(" \t\r"), b = text.find_last_not_of(" \t\r");
  return a == std::string::npos ? "" : text.substr(a, b - a + 1);
}
}
bool ExternalConnection::take(Request& request, const std::function<bool(const Json&)>& input) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!alive || closing || requests_.empty()) return false;
  auto next = requests_.begin();
  if (input) for (auto it = requests_.begin(); it != requests_.end(); ++it)
    if (it->authenticated && it->bytes <= 4096 && input(it->data)) { next = it; break; }
  request = std::move(*next); requests_.erase(next); input_bytes_ -= request.bytes;
  return true;
}
bool ExternalConnection::send(Json message, bool finish) {
  auto bytes = json_cost(message);
  if (bytes > message_limit) {
    if (message.value("type", "") != "response") { close(); return false; }
    message = {{"type", "response"}, {"id", message.at("id")},
      {"error", {{"code", "RESPONSE_LIMIT"}, {"message", "Response exceeds the control channel limit"}}}};
    bytes = json_cost(message);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (!alive || closing) return false;
  if (responses_.size() >= 256 || output_bytes_ + bytes > message_limit) { alive = false; return false; }
  responses_.emplace_back(std::move(message), bytes); output_bytes_ += bytes;
  if (finish) closing = true;
  return true;
}
void ExternalConnection::close() { alive = false; }
bool ExternalConnection::receive(const std::string& text) {
  Json data;
  try {
    data = Json::parse(text, [](int depth, Json::parse_event_t, Json&) {
      if (depth > 64) throw Error("INVALID_REQUEST", "JSON nesting exceeds 64 levels");
      return true;
    });
    if (!data.is_object() || !data.contains("id") || !data["id"].is_number_integer() ||
        data["id"].get<double>() < 1 || data["id"].get<double>() > 9007199254740991.0) return false;
  } catch (...) { return false; }
  std::lock_guard<std::mutex> lock(mutex_);
  if (!alive || closing || pending_.size() >= ExternalTransport::pending_limit ||
      input_bytes_ + text.size() > message_limit || !pending_.insert(data["id"].get<uint64_t>()).second) return false;
  requests_.push_back({std::move(data), Time::now(), text.size(), authenticated.load()}); input_bytes_ += text.size();
  return true;
}
std::string ExternalConnection::output() {
  Json data;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (responses_.empty()) return {};
    auto next = std::move(responses_.front()); responses_.pop_front(); output_bytes_ -= next.second;
    data = std::move(next.first);
    if (data.value("type", "") == "response") pending_.erase(data.at("id").get<uint64_t>());
  }
  return frame(data.dump(-1, ' ', true, Json::error_handler_t::replace));
}

struct ExternalTransport::Impl {
  struct Client {
    Socket socket;
    explicit Client(Socket value) : socket(value) {}
    std::shared_ptr<ExternalConnection> channel = std::make_shared<ExternalConnection>();
    std::weak_ptr<LanServer> server;
    std::unique_ptr<StreamRelay> relay;
    std::unique_ptr<HttpExchange> http;
    std::weak_ptr<HttpServer> api;
    std::string input, fragments, output;
    size_t offset = 0;
    bool upgraded = false, fragmented = false, finish = false;
    Time::time_point opened = Time::now(), progress = Time::now(), message_started = Time::now();
  };
  Socket listener = invalid_socket;
  uint16_t port;
  std::atomic<bool> stopping{false};
  std::thread thread;
  std::mutex mutex;
  std::vector<std::shared_ptr<ExternalConnection>> channels;
  std::vector<Client> clients;
  std::shared_ptr<LanServer> lan;
  std::shared_ptr<HttpServer> http;
  explicit Impl(uint16_t requested) : port(requested) {
#ifdef _WIN32
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) throw Error("TRANSPORT_UNAVAILABLE", "Cannot initialize local sockets");
#endif
    try {
      listener = listen_ipv4(INADDR_LOOPBACK, port);
      sockaddr_in address{}; AddressSize size = sizeof(address);
      if (getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size))
        throw Error("TRANSPORT_UNAVAILABLE", "Cannot get External Client port");
      port = ntohs(address.sin_port);
      thread = std::thread([this] { run(); });
    } catch (...) {
      if (listener != invalid_socket) close_socket(listener);
#ifdef _WIN32
      WSACleanup();
#endif
      throw;
    }
  }
  ~Impl() {
    stopping = true;
    if (thread.joinable()) thread.join();
    for (auto& client : clients) { client.channel->close(); close_socket(client.socket); }
    clients.clear(); lan.reset(); close_socket(listener);
#ifdef _WIN32
    WSACleanup();
#endif
  }
  bool handshake(Client& client) {
    const auto end = client.input.find("\r\n\r\n");
    if (end == std::string::npos) return client.input.size() <= 8192;
    if (end > 8192) return false;
    std::istringstream input(client.input.substr(0, end)); std::string line, method, path, version;
    std::getline(input, line); std::istringstream first(line); first >> method >> path >> version;
    std::string extra;
    if (version != "HTTP/1.1" || (first >> extra)) return false;
    std::map<std::string, std::string> headers;
    while (std::getline(input, line)) {
      auto colon = line.find(':');
      if (colon == std::string::npos || !headers.emplace(lower(line.substr(0, colon)), trim(line.substr(colon + 1))).second) return false;
    }
    const auto& route = client.channel->lan;
    const auto host = route.host.empty() ? "127.0.0.1:" + std::to_string(port) : route.host;
    if (headers["host"] != host && !(port == 80 && headers["host"] == host.substr(0, host.size() - 3))) return false;
    if (path.compare(0,5,"/api/") == 0) {
      std::shared_ptr<HttpServer> api;
      { std::lock_guard<std::mutex> lock(mutex); api = http; }
      if (!api) return false;
      client.api = api;
      client.http = std::make_unique<HttpExchange>();
      client.input.erase(0, end + 4);
      client.output = api->begin(*client.http, client.channel, method, path, headers, [&](const auto& channel) {
        std::lock_guard<std::mutex> lock(mutex);
        if (api != http || channels.size() >= connection_limit || (!route.host.empty() && client.server.expired())) return false;
        channels.push_back(channel);
        return true;
      });
      client.finish = !client.output.empty();
      if (client.finish && client.http->length > client.input.size())
        client.http->discard = client.http->length - client.input.size();
      return true;
    }
    if (method != "GET" ||
        lower(headers["upgrade"]) != "websocket" ||
        lower(headers["connection"]).find("upgrade") == std::string::npos || headers["sec-websocket-version"] != "13" ||
        headers["sec-websocket-key"].size() != 24) return false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!route.host.empty() && client.server.expired()) return false;
      if (path != "/") {
        if (route.host.empty() || path.size() != 65 || path[0] != '/' || end + 4 != client.input.size()) return false;
        client.relay = lan->open(route, path.substr(1), headers["sec-websocket-key"]);
        client.input.clear();
        return bool(client.relay);
      }
      if (channels.size() >= connection_limit) return false;
      channels.push_back(client.channel);
    }
    const auto key = headers["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char digest[20]; char accept[32]; WDL_SHA1 sha; sha.add(key.data(), int(key.size())); sha.result(digest);
    wdl_base64encode(digest, accept, 20);
    client.output = std::string("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ") + accept + "\r\n\r\n";
    client.upgraded = true; client.input.erase(0, end + 4);
    return true;
  }
  bool incoming(Client& client) {
    for (int n = 0; n < 16 && client.input.size() >= 2; ++n) {
      const auto* data = reinterpret_cast<const unsigned char*>(client.input.data());
      const unsigned opcode = data[0] & 15;
      const bool fin = (data[0] & 128) != 0;
      if ((data[0] & 112) || !(data[1] & 128)) return false;
      uint64_t length = data[1] & 127; size_t header = 2;
      if (length == 126) {
        if (client.input.size() < 4) return true;
        length = uint64_t(data[2]) * 256 + data[3]; header = 4;
        if (length < 126) return false;
      } else if (length == 127) {
        if (client.input.size() < 10) return true;
        length = 0; for (int i = 2; i < 10; ++i) length = (length << 8) | data[i]; header = 10;
        if (length <= 65535) return false;
      }
      if (!client.channel->lan.host.empty() && !client.channel->authenticated &&
          (length > 8192 || client.fragments.size() + length > 8192)) return false;
      if (length > message_limit || (opcode >= 8 && (!fin || length > 125))) return false;
      if (client.input.size() < header + 4 + length) return true;
      std::string payload(size_t(length), '\0');
      for (size_t i = 0; i < length; ++i) payload[i] = char(data[header + 4 + i] ^ data[header + i % 4]);
      client.input.erase(0, header + 4 + size_t(length));
      if (opcode == 8) return false;
      if (opcode == 9) {
        if (client.output.size() > message_limit) return false;
        client.output += frame(payload, 10);
        continue;
      }
      if (opcode == 10) continue;
      if ((opcode != 1 && opcode != 0) || (opcode == 0) != client.fragmented) return false;
      if (client.fragments.size() + payload.size() > message_limit) return false;
      if (!client.fragmented) client.message_started = Time::now();
      client.fragments += payload; client.fragmented = !fin;
      if (fin) {
        if (!client.channel->receive(client.fragments)) return false;
        client.fragments.clear();
      }
    }
    return true;
  }
  bool pump(Client& client) {
    if (!client.channel->alive || (!client.channel->lan.host.empty() && client.server.expired())) return false;
    if (client.relay) return client.relay->pump(client.socket);
    if (client.http && client.http->discard && client.output.empty()) {
      // Drain in-flight bytes without buffering or dispatching them. Never let
      // an incomplete upload keep a rejected connection alive indefinitely.
      if (Time::now() - client.progress >= std::chrono::seconds(1)) return false;
      char bytes[65536];
      const auto n = recv(client.socket, bytes, sizeof(bytes), 0);
      if (n <= 0) return n < 0 && blocked();
      if (size_t(n) >= client.http->discard) return false;
      client.http->discard -= size_t(n);
      return true;
    }
    if (!client.channel->authenticated && Time::now() - client.opened > std::chrono::seconds(5)) return false;
    if (!client.channel->closing && !client.finish) {
      char bytes[65536]; const auto read = recv(client.socket, bytes, sizeof(bytes), 0);
      if (!read || (read < 0 && !blocked())) return false;
      if (read > 0) {
        if (client.input.empty() && !client.fragmented) client.message_started = Time::now();
        client.input.append(bytes, size_t(read));
      }
      if (!client.upgraded && !client.http && !handshake(client)) return false;
      if (client.http && !client.finish) {
        auto api = client.api.lock();
        if (!api || (client.http->waiting && read > 0)) return false;
        client.output = api->step(*client.http, client.input);
        client.finish = !client.output.empty();
        if (!client.finish && Time::now() - client.opened > std::chrono::seconds(65)) return false;
      } else if (client.upgraded) {
        const auto limit = !client.channel->lan.host.empty() && !client.channel->authenticated ? 8192 : message_limit;
        if (client.input.size() + client.fragments.size() > limit + 14 || !incoming(client)) return false;
      }
      if ((!client.input.empty() || client.fragmented) && Time::now() - client.message_started > std::chrono::seconds(30)) return false;
    }
    if (client.output.empty() && client.upgraded) {
      client.output = client.channel->output();
      if (client.output.empty() && client.channel->closing) {
        client.output = frame(std::string("\x03\xe8", 2), 8); client.finish = true;
      }
    }
    if (!client.output.empty()) {
#ifdef MSG_NOSIGNAL
      constexpr int flags = MSG_NOSIGNAL;
#else
      constexpr int flags = 0;
#endif
      auto written = ::send(client.socket, client.output.data() + client.offset,
        int(std::min<size_t>(65536, client.output.size() - client.offset)), flags);
      if (written < 0 && !blocked()) return false;
      if (written > 0) { client.offset += size_t(written); client.progress = Time::now(); }
      if (client.offset == client.output.size()) {
        client.output.clear(); client.offset = 0;
        if (client.finish) {
          if (!client.http || !client.http->discard) return false;
          // Closing with unread POST data can reset TCP and lose the error reply.
#ifdef _WIN32
          return shutdown(client.socket, SD_SEND) == 0;
#else
          return shutdown(client.socket, SHUT_WR) == 0;
#endif
        }
      }
      if (Time::now() - client.progress > std::chrono::seconds(30)) return false;
    } else client.progress = Time::now();
    return true;
  }
  void accept_clients(bool remote) {
    for (int n = 0; n < 4; ++n) {
      LanRoute route;
      auto connection = remote ? lan->accept_client(route) : accept(listener, nullptr, nullptr);
      if (connection == invalid_socket) break;
      // A stream upgrade must still fit when all control sessions are in use.
      const auto limit = connection_limit + (remote ? 4 : 0);
      const auto occupied = std::count_if(clients.begin(), clients.end(), [](const Client& client) { return !client.relay; });
      if (size_t(occupied) >= limit || clients.size() >= connection_limit + 64 + 4 || !nonblocking(connection)) {
        close_socket(connection); continue;
      }
      int on = 1;
      setsockopt(connection, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
#ifdef SO_NOSIGPIPE
      setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
      clients.emplace_back(connection);
      if (remote) {
        clients.back().channel->lan = std::move(route);
        clients.back().server = lan;
      }
    }
  }
  void run() noexcept {
    try {
      while (!stopping) {
        accept_clients(false);
        {
          std::lock_guard<std::mutex> lock(mutex);
          if (lan) accept_clients(true);
          if (http) http->expire();
        }
        for (auto it = clients.begin(); it != clients.end();) {
          if (pump(*it)) { ++it; continue; }
          if (it->http && it->http->waiting) it->http->session->channel->close();
          it->channel->close(); close_socket(it->socket); it = clients.erase(it);
        }
        { std::lock_guard<std::mutex> lock(mutex);
          channels.erase(std::remove_if(channels.begin(), channels.end(), [](const auto& channel) { return !channel->alive; }), channels.end()); }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    } catch (...) { for (auto& client : clients) client.channel->close(); }
  }
};
ExternalTransport::ExternalTransport(uint16_t port) : impl_(std::make_unique<Impl>(port)) {}
ExternalTransport::~ExternalTransport() = default;
void ExternalTransport::set_lan(bool enabled) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (enabled == bool(impl_->lan)) return;
  if (enabled) impl_->lan = std::make_shared<LanServer>(impl_->port);
  else {
    impl_->lan.reset();
    for (auto& channel : impl_->channels) if (!channel->lan.host.empty()) channel->close();
  }
}
void ExternalTransport::set_http(bool enabled, const std::string& token) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (enabled && impl_->http && impl_->http->matches(token)) return;
  if (impl_->http) for (auto& channel : impl_->channels) if (channel->http) channel->close();
  impl_->http = enabled ? std::make_shared<HttpServer>(token) : nullptr;
}
std::string ExternalTransport::stream_endpoint(const std::shared_ptr<ExternalConnection>& owner,
                                               const std::string& ticket, const std::string& local) {
  if (owner->lan.host.empty()) return local;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (!impl_->lan || !owner->alive) throw Error("TRANSPORT_UNAVAILABLE", "LAN connection closed");
  return impl_->lan->publish(owner, ticket, local);
}
void ExternalTransport::revoke_stream(const std::string& ticket) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (impl_->lan) impl_->lan->revoke(ticket);
}
uint16_t ExternalTransport::port() const { return impl_->port; }
std::vector<std::shared_ptr<ExternalConnection>> ExternalTransport::connections() {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->channels;
}
}
