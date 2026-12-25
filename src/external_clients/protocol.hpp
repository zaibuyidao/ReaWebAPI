#pragma once
#include "core/core.hpp"
#include <algorithm>

namespace reaweb::external {
inline void shape(const Json& params, std::initializer_list<const char*> required, std::initializer_list<const char*> optional = {}) {
  if (!params.is_object()) throw Error("INVALID_ARGUMENT", "params must be an object");
  for (const auto* key : required) if (!params.contains(key)) throw Error("INVALID_ARGUMENT", std::string("Missing parameter: ") + key);
  for (const auto& item : params.items()) {
    auto contains = [&](auto names) { return std::any_of(names.begin(), names.end(), [&](auto key) { return item.key() == key; }); };
    if (!contains(required) && !contains(optional)) throw Error("INVALID_ARGUMENT", "Unknown parameter: " + item.key());
  }
}
}
