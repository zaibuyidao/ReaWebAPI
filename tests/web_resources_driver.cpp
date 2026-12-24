#include "web/web_resources.hpp"
#include "runtime/services.hpp"
#include <iostream>
int main(int argc, char** argv) {
  if (argc < 3 || argc > 5) return 1;
  try {
    const auto root = reaweb::fs::u8path(argv[1]);
    const auto profile = reaweb::fs::u8path(argv[2]);
    const auto entry = reaweb::fs::u8path(argc == 5 ? argv[4] : "index.html");
    // Exercise low-level collision/recovery independently of automatic copy allocation.
    const std::string mode = argc > 3 ? argv[3] : "";
    const bool bound = mode == "--bound" || mode == "--isolated";
    auto binding = bound
      ? reaweb::AppBinding{"timefold", reaweb::bind_app_identity(root, profile, "timefold", entry), {}}
      : reaweb::open_app_binding(root, profile, entry);
    reaweb::WebResources resources(root, binding.id, mode == "--isolated");
    std::cout << resources.origin() << std::endl;
    std::string line;
    while (std::getline(std::cin, line) && !line.empty()) {
      const auto input = reaweb::Json::parse(line);
      const auto response = resources.request(input.at("uri"), input.value("method", "GET"),
        input.value("headers", std::map<std::string, std::string>{}));
      std::cout << reaweb::Json{{"status", response.status}, {"headers", response.headers},
        {"body", reaweb::encode_binary(response.data, response.size)}}.dump() << std::endl;
    }
  } catch (const reaweb::Error& e) {
    std::cout << e.code << ": " << e.what() << std::endl;
    return 2;
  } catch (const std::exception& e) { std::cout << e.what() << std::endl; return 3; }
}
