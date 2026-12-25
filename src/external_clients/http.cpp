#include "http.hpp"
#include "runtime/external_settings.hpp"
#include <algorithm>
#include <charconv>

namespace reaweb::external {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int idle_seconds = 120;
std::string reply(int status, const Json& data) {
  const auto body = data.dump(-1, ' ', true, Json::error_handler_t::replace);
  return "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : " Error") +
    "\r\nContent-Type: application/json; charset=utf-8\r\nConnection: close\r\nCache-Control: no-store\r\n"
    "X-Content-Type-Options: nosniff\r\n" + (status == 401 ? "WWW-Authenticate: Bearer\r\n" : "") +
    "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}
}
std::string HttpServer::error(int status, const char* code) {
  return reply(status, {{"error", {{"code",code}, {"message",code}}}});
}
void HttpServer::expire() {
  const auto now = Clock::now();
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    auto& session = it->second;
    if (session->channel->alive && (session.use_count() > 1 || now - session->touched < std::chrono::seconds(idle_seconds))) {
      ++it;
    } else {
      session->channel->close();
      it = sessions_.erase(it);
    }
  }
}

std::string HttpServer::begin(HttpExchange& request, const std::shared_ptr<ExternalConnection>& socket,
    const std::string& method, const std::string& path, const std::map<std::string,std::string>& headers,
    const Register& add) {
  const auto header = [&](const char* name) -> std::string {
    const auto it = headers.find(name);
    return it == headers.end() ? "" : it->second;
  };
  // Even a rejected request may still be uploading. Record its size without
  // changing authentication precedence or allocating space for the body.
  bool valid_length = true;
  if (headers.count("content-length")) {
    const auto length = header("content-length");
    const auto end = length.data() + length.size();
    const auto parsed = std::from_chars(length.data(), end, request.length);
    valid_length = parsed.ec == std::errc() && parsed.ptr == end;
    if (!valid_length) request.length = 0;
  }
  const auto auth = header("authorization");
  if (token_.empty() || auth.size() != 7 + token_.size() || auth.compare(0, 7, "Bearer ") != 0)
    return error(401, "AUTH_REQUIRED");
  unsigned difference = 0;
  for (size_t i = 0; i < token_.size(); ++i) difference |= unsigned(auth[7 + i] ^ token_[i]);
  if (difference) return error(401, "AUTH_FAILED");
  if (headers.count("transfer-encoding") || headers.count("upgrade") || headers.count("content-encoding"))
    return error(400, "INVALID_REQUEST");
  if (headers.count("expect")) return error(417, "EXPECTATION_FAILED");
  if (!valid_length) return error(400, "INVALID_LENGTH");
  if (request.length > message_limit) return error(413, "REQUEST_LIMIT");
  const bool rpc = path == "/api/v1/rpc" && method == "POST";
  if (rpc) {
    if (!request.length) return error(400, "BODY_REQUIRED");
    const auto type = header("content-type");
    if (type.substr(0, type.find(';')) != "application/json") return error(415, "EXPECTED_JSON");
  } else if (request.length) return error(400, "UNEXPECTED_BODY");
  socket->authenticated = true;
  const auto key = header("x-reaweb-session");
  if (path == "/api/v1/session" && method == "POST") {
    if (headers.count("x-reaweb-session")) return error(400, "INVALID_SESSION");
    auto session = std::make_shared<HttpSession>();
    session->channel = std::make_shared<ExternalConnection>();
    session->channel->lan = socket->lan;
    session->channel->authenticated = true;
    session->channel->http = session->channel->persistent_http = true;
    session->touched = Clock::now();
    const auto id = external_token();
    if (!add(session->channel)) return error(503, "CONNECTION_LIMIT");
    sessions_.emplace(id, std::move(session));
    return reply(200, {{"session",id}, {"idleSeconds",idle_seconds}, {"protocolVersion",1}});
  }
  if (headers.count("x-reaweb-session")) {
    auto found = sessions_.find(key);
    if (found == sessions_.end() || !found->second->channel->alive ||
        found->second->channel->lan.host != socket->lan.host || found->second->channel->lan.peer != socket->lan.peer)
      return error(404, "INVALID_SESSION");
    if (found->second.use_count() != 1) return error(409, "SESSION_BUSY");
    if (path == "/api/v1/session" && method == "DELETE") {
      found->second->channel->close();
      sessions_.erase(found);
      return reply(200, {{"closed",true}});
    }
    request.session = found->second;
    request.session->touched = Clock::now();
  }
  if (path == "/api/v1/events" && method == "GET") {
    if (!request.session) return error(400, "SESSION_REQUIRED");
    auto& channel = *request.session->channel;
    Json events = Json::array();
    {
      std::lock_guard<std::mutex> lock(channel.mutex_);
      while (!channel.responses_.empty()) {
        auto& entry = channel.responses_.front();
        channel.output_bytes_ -= entry.second;
        events.push_back(std::move(entry.first));
        channel.responses_.pop_front();
      }
    }
    return reply(200, {{"events",std::move(events)}});
  }
  if (!rpc) {
    if (method != "GET" || (path != "/api/v1/info" && path != "/api/v1/capabilities")) return error(404,"NOT_FOUND");
    request.body = Json{{"type","request"},{"id",1},{"params",Json::object()},
      {"method",path == "/api/v1/info" ? "system.getInfo" : "system.getCapabilities"}}.dump();
  }
  if (!request.session) {
    socket->http = true;
    request.session = std::make_shared<HttpSession>();
    request.session->channel = socket;
    if (!add(socket)) return error(503, "CONNECTION_LIMIT");
  }
  return {};
}

std::string HttpServer::step(HttpExchange& request, std::string& input) {
  auto& channel = *request.session->channel;
  if (!channel.alive) return error(410,"SESSION_CLOSED");
  if (!request.waiting) {
    if (input.size() < request.length) return {};
    if (input.size() != request.length) return error(400,"INVALID_LENGTH");
    if (!channel.receive(request.body.empty() ? input : request.body)) return error(400,"INVALID_REQUEST");
    input.clear();
    request.waiting = true;
  }
  Json response;
  {
    std::lock_guard<std::mutex> lock(channel.mutex_);
    auto& queue = channel.responses_;
    const auto it = std::find_if(queue.begin(), queue.end(), [](const auto& item) {
      return item.first.at("type") == "response";
    });
    if (it == queue.end()) return {};
    channel.output_bytes_ -= it->second;
    response = std::move(it->first);
    queue.erase(it);
    channel.pending_.erase(response.at("id").get<uint64_t>());
  }
  request.waiting = false;
  request.session->touched = Clock::now();
  return reply(200, response);
}
}
