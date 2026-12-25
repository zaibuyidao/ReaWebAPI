#pragma once
#include "external_transport.hpp"

namespace reaweb::external {
struct HttpSession {
  std::shared_ptr<ExternalConnection> channel;
  std::chrono::steady_clock::time_point touched;
};

// Each HTTP socket handles one request. Only explicit sessions survive the socket.
struct HttpExchange {
  std::shared_ptr<HttpSession> session;
  size_t length = 0;
  size_t discard = 0;
  bool waiting = false;
  std::string body;
};
class HttpServer {
public:
  explicit HttpServer(std::string token) : token_(std::move(token)) {}
  bool matches(const std::string& token) const { return token_ == token; }
  void expire();
  using Register = std::function<bool(const std::shared_ptr<ExternalConnection>&)>;
  std::string begin(HttpExchange&, const std::shared_ptr<ExternalConnection>& socket, const std::string& method,
                    const std::string& path, const std::map<std::string,std::string>& headers, const Register&);
  std::string step(HttpExchange&, std::string& input);
  static std::string error(int status, const char* code);
private:
  std::string token_;
  std::map<std::string,std::shared_ptr<HttpSession>> sessions_;
};
}
