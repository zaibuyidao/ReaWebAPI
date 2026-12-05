#include "runtime/native_api.hpp"
#include <quickjs.h>
#include <chrono>
#include <cmath>
#include <set>
#include <string_view>

namespace reaweb {
namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t payload_limit = 256 * 1024;

struct Value {
  JSContext* ctx;
  JSValue v;
  Value(JSContext* c, JSValue x) : ctx(c), v(x) {}
  Value(const Value&) = delete;
  ~Value() { JS_FreeValue(ctx, v); }
};
struct Properties {
  JSContext* ctx;
  JSPropertyEnum* items = nullptr;
  uint32_t count = 0;
  ~Properties() { JS_FreePropertyEnum(ctx, items, count); }
};
struct Job {
  NativeTask& task;
  JSClassID plain = 0;
  void* prototype = nullptr;
  std::string stop, message;
  bool interrupted() {
    if (stop.empty() && task.cancelled()) stop = "NATIVE_CANCELLED";
    if (stop.empty() && Clock::now() >= task.deadline) stop = "NATIVE_TIMEOUT";
    return !stop.empty();
  }
  void check() {
    if (interrupted()) throw Error(stop, message.empty() ? "Native task interrupted" : message);
  }
};

void unsupported() { throw Error("NATIVE_DATA", "Expected finite JSON data with plain objects and dense arrays"); }
Json number(double value) {
  if (!std::isfinite(value)) unsupported();
  if (std::trunc(value) != value) return value;
  if (std::abs(value) > 9007199254740991.0) unsupported();
  return static_cast<int64_t>(value);
}
void spend(size_t& remaining, size_t bytes) {
  if (bytes > remaining) throw Error("NATIVE_DATA_LIMIT", "Native payload exceeds 256 KiB");
  remaining -= bytes;
}
struct Reader {
  JSContext* ctx;
  Job& job;
  size_t remaining = payload_limit;
  std::set<void*> path;
  std::string string(JSValueConst v) {
    size_t len = 0;
    auto ptr = JS_ToCStringLen(ctx, &len, v);
    if (!ptr) unsupported();
    std::unique_ptr<const char, std::function<void(const char*)>> owned(ptr, [this](const char* p){ JS_FreeCString(ctx, p); });
    spend(remaining, len);
    return {ptr, len};
  }
  Json read(JSValueConst v) {
    job.check();
    spend(remaining, 1);
    if (JS_IsNull(v)) return nullptr;
    if (JS_IsBool(v)) return JS_ToBool(ctx, v) != 0;
    if (JS_IsString(v)) return string(v);
    if (JS_IsNumber(v)) {
      double n;
      if (JS_ToFloat64(ctx, &n, v) < 0) unsupported();
      return number(n);
    }
    bool array = JS_IsArray(v);
    if (!JS_IsObject(v) || (!array && JS_GetClassID(v) != job.plain)) unsupported();
    if (!array) {
      Value proto(ctx, JS_GetPrototype(ctx, v));
      if (!JS_IsNull(proto.v) && (!JS_IsObject(proto.v) || JS_VALUE_GET_PTR(proto.v) != job.prototype)) unsupported();
    }
    auto address = JS_VALUE_GET_PTR(v);
    if (path.size() >= 32 || !path.insert(address).second) unsupported();
    Json out = array ? Json::array() : Json::object();
    Properties props{ctx};
    if (JS_GetOwnPropertyNames(ctx, &props.items, &props.count, v, JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
      unsupported();
    spend(remaining, props.count);
    uint32_t length = 0;
    if (array) {
      Value size(ctx, JS_GetPropertyStr(ctx, v, "length"));
      if (JS_ToUint32(ctx, &length, size.v) < 0 || length > remaining || props.count != length + 1) unsupported();
    }
    for (uint32_t i = 0; i < props.count; ++i) {
      auto atom = props.items[i].atom;
      Value key(ctx, JS_AtomToValue(ctx, atom));
      if (!JS_IsString(key.v)) unsupported();
      auto name = string(key.v);
      if (array && name == "length") continue;
      if (array && name != std::to_string(out.size())) unsupported();
      JSPropertyDescriptor desc{};
      if (JS_GetOwnProperty(ctx, &desc, v, atom) != 1) unsupported();
      Value value(ctx, desc.value), get(ctx, desc.getter), set(ctx, desc.setter);
      if (!(desc.flags & JS_PROP_ENUMERABLE) || !JS_IsUndefined(get.v) || !JS_IsUndefined(set.v)) unsupported();
      if (array) out.push_back(read(value.v));
      else out[name] = read(value.v);
    }
    path.erase(address);
    return out;
  }
};

JSValue parse(JSContext* ctx, const Json& value) {
  auto text = value.dump();
  if (text.size() > payload_limit) throw Error("NATIVE_DATA_LIMIT", "Native payload exceeds 256 KiB");
  return JS_ParseJSON(ctx, text.c_str(), text.size(), "<data>");
}
void checked(JSContext* ctx, JSValueConst result, Job& job);

void fill_sort_record(JSContext* ctx, Job& job, JSValueConst record, const unsigned char* bytes, size_t width) {
  checked(ctx,record,job);
  for (size_t i=0; i<width; ++i) {
    if (i%256==0) job.check();
    if (JS_DefinePropertyValueUint32(ctx,record,static_cast<uint32_t>(i),JS_NewInt32(ctx,bytes[i]),JS_PROP_C_W_E)<0)
      checked(ctx,JS_EXCEPTION,job);
  }
}

JSValue dispatch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int index) {
  auto& job = *static_cast<Job*>(JS_GetContextOpaque(ctx));
  try {
    job.check();
    if (job.task.sort_comparator) throw Error("NATIVE_SORT_COMPARATOR", "A sort comparator cannot call the SDK");
    Reader reader{ctx, job};
    const std::string name = native_script_names()[index];
    spend(reader.remaining, name.size());
    job.task.api = name;
    if (job.task.calls >= native_task_call_limit) throw Error("NATIVE_CALL_LIMIT", "Native task exceeded 2048 SDK calls");
    if (argc > 32) throw Error("INVALID_ARGUMENT", "Too many SDK arguments");
    const bool custom_sort=name=="__mergesort" && argc==5 && JS_IsFunction(ctx,argv[3]);
    Json args = Json::array();
    for (int i = 0; i < argc; ++i) args.push_back(custom_sort && i==3 ? Json(nullptr) : reader.read(argv[i]));
    Json result;
    if (custom_sort) {
      const NativeTask::SortComparator compare=[&](const unsigned char* a,const unsigned char* b,size_t width) {
        job.check();
        Value left(ctx,JS_NewArray(ctx));
        fill_sort_record(ctx,job,left.v,a,width);
        Value right(ctx,JS_NewArray(ctx));
        fill_sort_record(ctx,job,right.v,b,width);
        JSValue records[]={left.v,right.v};
        Value order(ctx,JS_Call(ctx,argv[3],JS_UNDEFINED,2,records));
        checked(ctx,order.v,job);
        double n;
        if (!JS_IsNumber(order.v) || JS_ToFloat64(ctx,&n,order.v)<0 || !std::isfinite(n))
          throw Error("NATIVE_SORT_COMPARATOR", "Expected a finite number from the sort comparator");
        return (n>0)-(n<0);
      };
      struct ResetComparator {
        NativeTask& task;
        ~ResetComparator() { task.sort_comparator=nullptr; }
      } reset{job.task};
      job.task.sort_comparator=&compare;
      result=job.task.call(name,args,true);
    } else result=job.task.call(name,args,true);
    job.check();
    return parse(ctx, result);
  } catch (const Error& e) { job.stop = e.code; job.message = e.what(); }
  catch (const std::exception& e) { job.stop = "NATIVE_ERROR"; job.message = e.what(); }
  JS_ThrowInternalError(ctx, "%s", job.message.c_str());
  auto error = JS_GetException(ctx);
  JS_SetUncatchableError(ctx, error);
  return JS_Throw(ctx, error);
}
const std::vector<JSCFunctionListEntry>& script_bindings() {
  // QuickJS retains these descriptors and materializes the C functions on lookup.
  static const auto table = [] {
    const auto& names = native_script_names();
    if (names.size() > 32768) throw Error("NATIVE_MEMORY", "Too many native script bindings");
    std::vector<JSCFunctionListEntry> bindings(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
      auto& entry = bindings[i];
      entry.name = names[i];
      entry.prop_flags = JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
      entry.def_type = JS_DEF_CFUNC;
      entry.magic = static_cast<int16_t>(i);
      entry.u.func.cproto = JS_CFUNC_generic_magic;
      entry.u.func.cfunc.generic_magic = dispatch;
    }
    return bindings;
  }();
  return table;
}
void checked(JSContext* ctx, JSValueConst result, Job& job) {
  job.check();
  if (!JS_IsException(result)) return;
  Value error(ctx, JS_GetException(ctx));
  const char* text = JS_ToCString(ctx, error.v);
  std::string message = text ? std::string(text).substr(0, 1024) : "JavaScript exception";
  if (text) JS_FreeCString(ctx, text);
  job.check();
  throw Error("NATIVE_JS_ERROR", message);
}
}

namespace {
void validate_input(const Json& v, unsigned depth = 0) {
  if (depth > 32) throw Error("NATIVE_DATA_LIMIT", "Native input nesting exceeds 32 levels");
  if (v.is_number()) {
    double n = v.get<double>();
    if (!std::isfinite(n) || (std::trunc(n) == n && std::abs(n) > 9007199254740991.0))
      throw Error("NATIVE_DATA", "Represent wide integers as decimal strings");
  } else if (v.is_structured()) {
    for (const auto& child : v) validate_input(child, depth + 1);
  }
}

struct SingleCall {
  std::string name;
  Json args = Json::array();
};

bool horizontal(char c) { return c == ' ' || c == '\t' || c == '\v' || c == '\f'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool identifier_start(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

// Recognize a complete return expression before performing any SDK work.
struct SingleCallParser {
  std::string_view rest;
  const Json& input;

  void space() {
    while (!rest.empty() && (horizontal(rest.front()) || rest.front() == '\r' || rest.front() == '\n'))
      rest.remove_prefix(1);
  }
  bool take(std::string_view token) {
    if (rest.substr(0, token.size()) != token) return false;
    rest.remove_prefix(token.size());
    return true;
  }
  bool list(Json& args, std::string_view end, size_t limit, unsigned depth) {
    space();
    if (take(end)) return true;
    do {
      Json value;
      if (args.size() == limit || !argument(value, depth)) return false;
      args.push_back(std::move(value));
      space();
      if (take(end)) return true;
    } while (take(","));
    return false;
  }
  bool argument(Json& value, unsigned depth) {
    space();
    if (depth == 32 || rest.empty()) return false;
    if (take("input")) { value = input; return true; }
    if (take("true")) { value = true; return true; }
    if (take("false")) { value = false; return true; }
    if (take("null")) { value = nullptr; return true; }
    if (take("[")) {
      value = Json::array();
      return list(value, "]", payload_limit, depth + 1);
    }
    size_t count = 0;
    const char first = rest.front();
    if (first == '\'' || first == '"') {
      for (count = 1; count < rest.size() && rest[count] != first; ++count) {
        const auto c = static_cast<unsigned char>(rest[count]);
        if (c < 0x20 || (first == '\'' && c >= 0x80)) return false;
        if (c == '\\') {
          if (first == '\'' || ++count == rest.size()) return false;
        }
      }
      if (count == rest.size()) return false;
      if (first == '\'') {
        value = std::string(rest.substr(1, count - 1));
        rest.remove_prefix(count + 1);
        return true;
      }
      ++count;
    } else {
      if (first != '-' && !digit(first)) return false;
      while (count < rest.size() && (digit(rest[count]) || std::string_view("-.+eE").find(rest[count]) != std::string_view::npos))
        ++count;
    }
    const auto token = rest.substr(0, count);
    value = Json::parse(token.begin(), token.end(), nullptr, false);
    rest.remove_prefix(count);
    return !value.is_discarded();
  }
  bool parse(SingleCall& call) {
    space();
    if (!take("return") || rest.empty() || !horizontal(rest.front())) return false;
    // A line terminator after return would trigger automatic semicolon insertion.
    while (!rest.empty() && horizontal(rest.front())) rest.remove_prefix(1);
    if (rest.empty() || !identifier_start(rest.front())) return false;
    size_t length = 1;
    while (length < rest.size() && (identifier_start(rest[length]) || digit(rest[length]))) ++length;
    if (length > 128) return false;
    call.name = rest.substr(0, length);
    rest.remove_prefix(length);
    space();
    if (!take("(")) return false;
    space();
    if (take("...")) {
      space();
      if (!take("input") || !input.is_array() || input.size() > 32) return false;
      space();
      if (!take(")")) return false;
      call.args = input;
    } else if (!list(call.args, ")", 32, 0)) return false;
    space();
    take(";");
    space();
    return rest.empty();
  }
};

// Apply the same JSON value and traversal limits as Reader without an engine round trip.
void normalize(Json& value, Job& job, size_t& remaining, unsigned depth = 0) {
  job.check();
  spend(remaining, 1);
  if (value.is_number()) value = number(value.get<double>());
  else if (value.is_string()) spend(remaining, value.get_ref<const std::string&>().size());
  else if (value.is_structured()) {
    if (depth == 32) unsupported();
    const bool array = value.is_array();
    spend(remaining, value.size() + (array ? 1 : 0));
    if (array && value.size() > remaining) unsupported();
    size_t index = 0;
    for (auto it = value.begin(); it != value.end(); ++it) {
      spend(remaining, array ? std::to_string(index++).size() : it.key().size());
      normalize(*it, job, remaining, depth + 1);
    }
    if (array) spend(remaining, sizeof("length") - 1);
  } else if (!value.is_null() && !value.is_boolean()) unsupported();
}

Json run_single(NativeTask& task, Job& job, SingleCall& call, const Json& input, const char*& phase) {
  phase = "execute";
  validate_input(input);
  job.check();
  task.api = call.name;
  size_t remaining = payload_limit;
  spend(remaining, call.name.size());
  for (auto& arg : call.args) normalize(arg, job, remaining);
  Json value;
  try {
    value = task.call(call.name, call.args, true);
    job.check();
    if (value.dump().size() > payload_limit)
      throw Error("NATIVE_DATA_LIMIT", "Native payload exceeds 256 KiB");
  } catch (const Error&) { throw; }
  catch (const std::exception& e) { throw Error("NATIVE_ERROR", e.what()); }
  phase = "result";
  remaining = payload_limit;
  normalize(value, job, remaining);
  if (value.dump().size() > payload_limit)
    throw Error("NATIVE_DATA_LIMIT", "Native result exceeds 256 KiB");
  job.check();
  return value;
}
}

Json native_run(NativeTask& task, const std::string& source, const Json& input) {
  if (!(task.access & 4)) throw Error("PERMISSION_DENIED", "Native execution requires a run grant");
  if (source.size() > 32768 || input.dump().size() > payload_limit)
    throw Error("NATIVE_DATA_LIMIT", "Native source or input exceeds its limit");
  const auto started = Clock::now();
  Job job{task};
  task.init_ms = 0;
  task.deadline = started + std::chrono::milliseconds(25);
  const char* phase = "initialization";
  try {
    SingleCall call;
    if (SingleCallParser{source, input}.parse(call) && is_native_script_name(call.name))
      return run_single(task, job, call, input, phase);
    std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)> runtime(JS_NewRuntime(), JS_FreeRuntime);
    if (!runtime) throw Error("NATIVE_MEMORY", "Cannot allocate JavaScript runtime");
    JS_SetMemoryLimit(runtime.get(), 8 * 1024 * 1024);
    JS_SetMaxStackSize(runtime.get(), 192 * 1024);
    JS_SetInterruptHandler(runtime.get(), [](JSRuntime*, void* opaque) -> int {
      return static_cast<Job*>(opaque)->interrupted();
    }, &job);
    std::unique_ptr<JSContext, decltype(&JS_FreeContext)> context(JS_NewContextRaw(runtime.get()), JS_FreeContext);
    auto ctx = context.get();
    if (!ctx || JS_AddIntrinsicBaseObjects(ctx) < 0 || JS_AddIntrinsicEval(ctx) < 0 ||
        JS_AddIntrinsicJSON(ctx) < 0 || JS_AddIntrinsicProxy(ctx) < 0 || JS_AddIntrinsicPromise(ctx) < 0)
      throw Error("NATIVE_MEMORY", "Cannot initialize JavaScript context");
    JS_SetContextOpaque(ctx, &job);
    Value object(ctx, JS_NewObject(ctx));
    checked(ctx, object.v, job);
    job.plain = JS_GetClassID(object.v);
    Value proto(ctx, JS_GetPrototype(ctx, object.v));
    checked(ctx, proto.v, job);
    job.prototype = JS_VALUE_GET_PTR(proto.v);
    Value global(ctx, JS_GetGlobalObject(ctx));
    const auto& bindings = script_bindings();
    if (JS_SetPropertyFunctionList(ctx, global.v, bindings.data(), static_cast<int>(bindings.size())) < 0)
      throw Error("NATIVE_MEMORY", "Cannot initialize native script bindings");
    job.check();
    task.init_ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    phase = "compile";
    Value ctor(ctx, JS_GetPropertyStr(ctx, global.v, "Function"));
    Value param(ctx, JS_NewString(ctx, "input"));
    auto body = "\"use strict\";\n" + source;
    Value code(ctx, JS_NewStringLen(ctx, body.data(), body.size()));
    checked(ctx, code.v, job);
    JSValue params[] = {param.v, code.v};
    Value fn(ctx, JS_CallConstructor(ctx, ctor.v, 2, params));
    checked(ctx, fn.v, job);
    phase = "execute";
    validate_input(input);
    Value data(ctx, parse(ctx, input));
    checked(ctx, data.v, job);
    Value result(ctx, JS_Call(ctx, fn.v, JS_UNDEFINED, 1, &data.v));
    checked(ctx, result.v, job);
    phase = "result";
    Reader reader{ctx, job};
    auto value = reader.read(result.v);
    if (value.dump().size() > payload_limit) throw Error("NATIVE_DATA_LIMIT", "Native result exceeds 256 KiB");
    job.check();
    return value;
  } catch (const Error& e) {
    throw Error(e.code, e.what(), {{"phase", phase}, {"api", task.api}, {"calls", task.calls},
      {"execution", task.calls ? "partial" : "none"}});
  }
}
}
