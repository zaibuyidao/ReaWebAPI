// Headless C++17 example. Use a trusted private network or loopback.
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

using Json = nlohmann::json;

int number(std::string_view text, int max) {
  int n = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, n);
  if (parsed.ec != std::errc() || parsed.ptr != end || n < 0 || n > max)
    throw std::runtime_error("Invalid IPv4 address or port");
  return n;
}

bool trusted_address(std::string_view text) {
  int ip[4];
  for (int i = 0; i < 4; ++i) {
    auto dot = text.find('.');
    if ((dot == text.npos) != (i == 3)) return false;
    const auto part = text.substr(0, dot);
    if (part.size() > 1 && part.front() == '0') return false;
    ip[i] = number(part, 255);
    if (i != 3) text.remove_prefix(dot + 1);
  }
  return (ip[0] == 127 && !ip[1] && !ip[2] && ip[3] == 1) ||
    ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
    (ip[0] == 192 && ip[1] == 168) || (ip[0] == 169 && ip[1] == 254);
}

Json checked(const httplib::Result& response) {
  if (!response) throw std::runtime_error(httplib::to_string(response.error()));
  const auto body = Json::parse(response->body);
  if (body.contains("error")) throw std::runtime_error(body.at("error").dump());
  if (response->status != 200) throw std::runtime_error("HTTP " + std::to_string(response->status));
  return body;
}

int main(int argc, char** argv) try {
  const std::string host = argc > 1 ? argv[1] : "127.0.0.1";
  const int port = argc > 2 ? number(argv[2], 65535) : 9123;
  if (argc > 3 || !trusted_address(host) || !port)
    throw std::runtime_error("Usage: reaweb_http_client [private-ipv4 [port]]");
  const char* token = std::getenv("REAWEB_TOKEN");
  if (!token || std::string_view(token).size() != 64 ||
      std::string_view(token).find_first_not_of("0123456789abcdef") != std::string_view::npos)
    throw std::runtime_error("Set REAWEB_TOKEN to the External Clients access token");
  httplib::Client client(host, port);
  client.set_connection_timeout(3);
  client.set_read_timeout(35);
  httplib::Headers headers{{"Authorization", std::string("Bearer ") + token}};
  const auto session = checked(client.Post("/api/v1/session", headers, "", "application/json"));
  headers.emplace("X-ReaWeb-Session", session.at("session").get<std::string>());
  int id = 0;
  auto call = [&](const char* name, Json args = Json::array()) {
    const Json request{{"type", "request"}, {"id", ++id}, {"method", "native.call"},
                       {"params", {{"name", name}, {"args", std::move(args)}}}};
    const auto result = checked(client.Post("/api/v1/rpc", headers, request.dump(), "application/json"));
    if (result.at("type") != "response" || result.at("id") != id)
      throw std::runtime_error("Unexpected response");
    return result.at("result");
  };
  try {
    Json snapshot{{"version", call("GetAppVersion")}, {"tracks", call("CountTracks", {0})}};
    if (snapshot.at("tracks").get<int>() > 0) {
      const auto track = call("GetTrack", {0, 0});
      snapshot["firstTrackVolume"] = call("GetMediaTrackInfo_Value", {track, "D_VOL"});
    }
    std::cout << snapshot.dump() << '\n';
  } catch (...) {
    client.Delete("/api/v1/session", headers);
    throw;
  }
  checked(client.Delete("/api/v1/session", headers));
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
