#pragma once
#include "runtime/runtime.hpp"

namespace reaweb {
class ExternalNative {
public:
  ExternalNative(Runtime& runtime, uint64_t id, const std::string& identity);
  ~ExternalNative();
  ExternalNative(const ExternalNative&) = delete;
  ExternalNative& operator=(const ExternalNative&) = delete;
  static const std::vector<std::string>& methods();
  Json invoke(const std::string& method, const Json& params, const std::function<bool()>& revoked);
private:
  Runtime& runtime_;
  Runtime::NativeOwner owner_;
};
}
