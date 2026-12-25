#include "native.hpp"
#include "protocol.hpp"
#include "runtime/native_api.hpp"
#include <limits>

namespace reaweb {
namespace {
using external::shape;
const std::string& sdk_name(const Json& p) {
  if (!p.at("name").is_string()) throw Error("INVALID_ARGUMENT", "Expected an SDK name");
  const auto& name = p.at("name").get_ref<const std::string&>();
  if (name.empty() || name.size() > 128 || name.find('\0') != std::string::npos)
    throw Error("INVALID_ARGUMENT", "Invalid SDK name");
  return name;
}
const Json& arguments(const Json& p) {
  static const auto empty = Json::array();
  if (!p.contains("args")) return empty;
  if (!p["args"].is_array()) throw Error("INVALID_ARGUMENT", "Expected an array of SDK arguments");
  return p["args"];
}
bool reference(const Json& arg) { return arg.is_object() && arg.size() == 1 && arg.contains("$result"); }

Json batch(NativeTask& task, const Json& calls) {
  if (!calls.is_array() || calls.empty() || calls.size() > native_task_call_limit)
    throw Error("INVALID_ARGUMENT", "Expected 1..2048 calls");
  // Validate all envelopes and references before the first host side effect.
  size_t index = 0;
  for (const auto& call : calls) {
    shape(call, {"name"}, {"args"});
    if (!is_native_script_name(sdk_name(call))) throw Error("UNKNOWN_API", "Unknown SDK name", {{"index",index}});
    for (const auto& arg : arguments(call)) if (reference(arg)) {
      const auto& ref = arg["$result"];
      if (!ref.is_number_integer() || ref.get<double>() < 0 || ref.get<double>() >= index)
        throw Error("INVALID_ARGUMENT", "Expected an earlier batch result", {{"index",index}});
    }
    ++index;
  }
  Json results = Json::array();
  size_t remaining = message_limit;
  for (const auto& call : calls) {
    try {
      task.check();
      auto args = arguments(call);
      for (auto& arg : args) if (reference(arg)) {
        const auto& value = results.at(arg["$result"].get<size_t>());
        const auto size = value.dump().size();
        if (size > remaining) throw Error("RESPONSE_LIMIT", "Expanded batch too large");
        remaining -= size;
        arg = value;
      }
      auto value = task.call(sdk_name(call), args, false);
      const auto size = value.dump().size();
      if (size > remaining) throw Error("RESPONSE_LIMIT", "Batch result too large");
      remaining -= size;
      results.push_back(std::move(value));
    } catch (const Error& error) {
      throw Error(error.code, error.what(), {{"index",results.size()}, {"api",sdk_name(call)},
        {"completed",results.size()}, {"cause",error.details}});
    }
  }
  return results;
}
Json perform(NativeTask& task, const std::string& method, const Json& p) {
  task.deadline = Clock::now() + std::chrono::milliseconds(25);
  if (method == "native.list") {
    shape(p, {}, {"projectEpoch"});
    Json names = Json::array();
    for (const std::string_view name : native_script_names())
      if (name != "method" && name != "read" && name != "release") names.push_back(std::string(name));
    return names;
  }
  if (method == "native.describe" || method == "native.has") {
    shape(p, {"name"}, {"projectEpoch"});
    auto info = task.describe(sdk_name(p));
    if (method == "native.has") return info.at("available");
    return info;
  }
  if (method == "native.call") {
    shape(p, {"name"}, {"args", "projectEpoch"});
    return task.call(sdk_name(p), arguments(p), false);
  }
  if (method == "native.read" || method == "native.release") {
    shape(p, {"handle"}, {"projectEpoch"});
    return task.call(method.substr(7), Json::array({Json{{"handle",p["handle"]}}}), false);
  }
  if (method == "native.batch") {
    shape(p, {"calls"}, {"projectEpoch"});
    return batch(task, p["calls"]);
  }
  if (method == "native.run") {
    shape(p, {"source"}, {"input", "projectEpoch"});
    if (!p["source"].is_string()) throw Error("INVALID_ARGUMENT", "Expected Native Bridge JavaScript source");
    return native_run(task, p["source"].get_ref<const std::string&>(), p.value("input", Json()));
  }
  throw Error("UNKNOWN_METHOD", "Unknown Native Bridge method");
}
}

ExternalNative::ExternalNative(Runtime& runtime, uint64_t id, const std::string& identity) : runtime_(runtime) {
  // Window IDs are positive. Never put a network client in Runtime::sessions_.
  if (id > std::numeric_limits<int>::max()) throw Error("HANDLE_LIMIT", "External session ID limit reached");
  owner_.id = -static_cast<int>(id);
  owner_.entry = runtime_.resource_ / "Scripts" / ("external-" + identity);
  runtime_.native_bridge_.attach(owner_);
}
ExternalNative::~ExternalNative() {
  runtime_.native_bridge_.detach(runtime_, owner_);
}
const std::vector<std::string>& ExternalNative::methods() {
  static const std::vector<std::string> list{"native.list","native.has","native.describe","native.call",
    "native.batch","native.run","native.read","native.release"};
  return list;
}
Json ExternalNative::invoke(const std::string& method, const Json& p, const std::function<bool()>& revoked) {
  if (!p.is_object() || (p.contains("projectEpoch") && !p["projectEpoch"].is_number_integer()))
    throw Error("INVALID_ARGUMENT", "Expected an object and an optional integer projectEpoch");
  const bool stale = p.contains("projectEpoch") && p["projectEpoch"] != runtime_.project_epoch_;
  try {
    return runtime_.native_bridge_.execute(runtime_, owner_, Runtime::NativeBridge::all_access,
      stale, false, revoked, [&](NativeTask& task) { return perform(task, method, p); });
  } catch (...) {
    if (owner_.native.handles) owner_.native.handles->finish_edits();
    runtime_.native_bridge_.finish_undo(runtime_, owner_.id);
    throw;
  }
}
}
