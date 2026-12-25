#include "external_transport.hpp"
#include "native.hpp"
#include "protocol.hpp"
#include "runtime/runtime.hpp"
#include <algorithm>
#include <regex>

namespace reaweb {
namespace {
constexpr char track_selection_event[] = "track-selection-changed";
const std::vector<std::string>& external_events() {
  static const auto names = with_runtime_event_aliases({"trackSelectionChanged", "trackStateChanged", "transportChanged", "transport-state-changed",
    "projectChanged", "markersChanged", "regionsChanged", "currentRegionChanged", "loopPointsChanged", "timeSelectionChanged", track_selection_event});
  return names;
}
const std::vector<std::string> methods = {"auth.authenticate", "system.getInfo", "system.getCapabilities",
  "service.invoke", "service.send", "service.subscribe", "service.unsubscribe", "events.subscribe", "events.unsubscribe", "stream.open", "stream.close"};
using external::shape;
std::string name(const Json& params, const char* field) {
  static const std::regex pattern("^[A-Za-z0-9_.-]{1,128}$");
  if (!params.at(field).is_string() || !std::regex_match(params.at(field).get_ref<const std::string&>(), pattern))
    throw Error("INVALID_ARGUMENT", std::string("Invalid name: ") + field);
  return params.at(field).get<std::string>();
}
std::string identifier(const Json& params, const char* field) {
  if (!params.at(field).is_string() || params.at(field).get_ref<const std::string&>().size() > 128)
    throw Error("INVALID_ARGUMENT", "Expected an opaque identifier");
  return params.at(field).get<std::string>();
}
bool token_matches(const std::string& supplied, const std::string& expected) {
  size_t difference = supplied.size() ^ expected.size();
  for (size_t i = 0; i < expected.size(); ++i) difference |= unsigned(expected[i] ^ (i < supplied.size() ? supplied[i] : 0));
  return difference == 0 && !expected.empty();
}

class ExternalClients final : public ClientModule, public std::enable_shared_from_this<ExternalClients> {
public:
  ExternalClients(Runtime& runtime, const Host& host, ServiceRegistry& services, StreamHub& streams, NativeMonitorManager& monitors,
                  const uint64_t& epoch, const uint64_t& jsfx, const ExternalSettings& settings)
    : runtime_(runtime), host_(host), services_(services), streams_(streams), monitors_(monitors), project_epoch_(epoch),
      jsfx_service_(jsfx) {
    configure(settings);
  }
  ~ExternalClients() override {
    external_transport_.reset();
    disconnect();
  }
  void configure(const ExternalSettings& settings) override;
  uint16_t port() const override { return external_transport_->port(); }
  void sync() override;
  bool dispatch() override;
  void project_loaded() override {
    for (auto& item : external_sessions_) item.second->project_ids.clear();
  }
  void subscriptions(std::map<std::string, size_t>& counts) const override;
  void event(const std::string& name, const Json& data) override;
  void service_event(uint64_t handle, const std::string& service, int window, const std::string& name, const Json& data) override;
  void flush() override;
private:
  struct ExternalSession {
    struct Subscription { std::string event, service; uint64_t handle = 0; };
    uint64_t id = 0, sequence = 0;
    std::string identity;
    std::shared_ptr<ExternalConnection> connection;
    std::shared_ptr<ExternalNative> native;
    std::map<std::string, std::string> project_ids;
    std::map<std::string, Subscription> subscriptions;
    std::map<std::string, Json> events;
    std::map<std::string, std::string> consumers;
  };
  Runtime& runtime_;
  const Host& host_;
  ServiceRegistry& services_;
  StreamHub& streams_;
  NativeMonitorManager& monitors_;
  const uint64_t& project_epoch_;
  const uint64_t& jsfx_service_;
  std::unique_ptr<ExternalTransport> external_transport_;
  ExternalSettings external_settings_;
  std::map<uint64_t, std::shared_ptr<ExternalSession>> external_sessions_;
  uint64_t next_external_ = 0, external_cursor_ = 0;
  void disconnect();
  static const std::string& external_event_source(const std::string& name);
  static Json external_event_data(ExternalSession& session, const std::string& name, Json data);
};

void ExternalClients::configure(const ExternalSettings& settings) {
  if (!settings.enabled) {
    external_transport_.reset();
    disconnect();
    return;
  }
  if (settings == external_settings_) return;
  if (!external_transport_ || settings.port != external_settings_.port) {
    auto replacement = std::make_unique<ExternalTransport>(settings.port);
    replacement->set_lan(settings.allow_lan);
    replacement->set_http(settings.allow_http, settings.token);
    external_transport_ = std::move(replacement);
    disconnect();
  } else {
    external_transport_->set_lan(settings.allow_lan);
    external_transport_->set_http(settings.allow_http, settings.token);
    if (settings.token != external_settings_.token) {
      for (auto& connection : external_transport_->connections()) connection->close();
      disconnect();
    } else sync(); // Changing LAN access preserves local sessions.
  }
  external_settings_ = settings;
}
void ExternalClients::disconnect() {
  for (auto& item : external_sessions_) {
    item.second->connection->close(); services_.cancel_external(item.first); streams_.detach_external(item.first);
  }
  external_sessions_.clear();
}
void ExternalClients::subscriptions(std::map<std::string, size_t>& counts) const {
  for (const auto& item : external_sessions_) if (item.second->connection->alive && item.second->connection->authenticated)
    for (const auto& subscription : item.second->subscriptions)
      if (subscription.second.service.empty()) ++counts[external_event_source(subscription.second.event)];
}
void ExternalClients::sync() {
  for (auto it = external_sessions_.begin(); it != external_sessions_.end();) {
    if (it->second->connection->alive && !it->second->connection->closing) { ++it; continue; }
    services_.cancel_external(it->first); streams_.detach_external(it->first);
    it = external_sessions_.erase(it);
  }
  for (auto& connection : external_transport_->connections()) {
    if (!connection->alive || connection->closing) continue;
    bool found = false;
    for (const auto& item : external_sessions_) if (item.second->connection == connection) { found = true; break; }
    if (found) continue;
    auto session = std::make_shared<ExternalSession>();
    session->id = ++next_external_; session->identity = external_token(); session->connection = connection;
    external_sessions_.emplace(session->id, std::move(session));
  }
}
const std::string& ExternalClients::external_event_source(const std::string& name) {
  static const std::string native_selection = "trackSelectionChanged";
  return name == track_selection_event ? native_selection : runtime_event_source(name);
}

Json ExternalClients::external_event_data(ExternalSession& session, const std::string& event, Json data) {
  if (external_event_source(event) == "projectChanged" && data.contains("projects")) {
    const auto active = data.value("activeProject", "");
    data["activeProject"] = "";
    std::map<std::string, std::string> live_ids;
    for (auto& project : data["projects"]) {
      const auto id = project.at("id").get<std::string>();
      const auto previous = session.project_ids.find(id);
      const auto opaque = previous == session.project_ids.end()
        ? session.identity + ":p" + std::to_string(++session.sequence) : previous->second;
      live_ids.emplace(id, opaque);
      project["id"] = opaque;
      if (id == active) data["activeProject"] = opaque;
    }
    session.project_ids.swap(live_ids);
  }
  return data;
}
void ExternalClients::event(const std::string& event, const Json& data) {
  for (auto& item : external_sessions_) {
    auto& session = *item.second;
    for (const auto& subscription : session.subscriptions)
      if (subscription.second.service.empty() && external_event_source(subscription.second.event) == event)
        session.events[subscription.first] = data;
  }
}
void ExternalClients::flush() {
  for (auto& item : external_sessions_) {
    auto& session = *item.second;
    for (auto& event : session.events) {
      const auto subscription = session.subscriptions.find(event.first);
      if (subscription == session.subscriptions.end()) continue;
      try {
        session.connection->send({{"type", "event"}, {"subscriptionId", event.first}, {"event", subscription->second.event},
          {"data", external_event_data(session, subscription->second.event, std::move(event.second))}});
      } catch (...) { session.connection->close(); }
    }
    session.events.clear();
  }
}
void ExternalClients::service_event(uint64_t handle, const std::string& service, int window, const std::string& event, const Json& data) {
  if (window) return; // Existing positive Window IDs remain window-only targets.
  for (auto& item : external_sessions_) {
    auto& session = *item.second;
    for (auto it = session.subscriptions.begin(); it != session.subscriptions.end();) {
      const auto& subscription = it->second;
      if (subscription.handle != handle || (event != "unloaded" && subscription.event != event)) { ++it; continue; }
      session.connection->send({{"type", "event"}, {"subscriptionId", it->first}, {"service", service}, {"event", event}, {"data", data}});
      if (event == "unloaded") it = session.subscriptions.erase(it); else ++it;
    }
  }
}
bool ExternalClients::dispatch() {
  for (size_t n = 0; n < external_sessions_.size(); ++n) {
    auto it = external_sessions_.upper_bound(external_cursor_);
    if (it == external_sessions_.end()) it = external_sessions_.begin();
    external_cursor_ = it->first;
    auto session = it->second;
    ExternalConnection::Request request;
    if (!session->connection->take(request, [this](const Json& data) {
      if (data.value("type", Json()) != "request" || data.value("method", Json()) != "service.send" ||
          !data.contains("params") || !data["params"].is_object()) return false;
      const auto& params = data["params"];
      return params.contains("service") && params["service"].is_string() && params.contains("method") && params["method"].is_string() &&
        services_.is_input(params["service"].get<std::string>(), params["method"].get<std::string>());
    })) continue;
    const auto module = shared_from_this();
    const auto id = request.data.at("id");
    auto respond = [weak = std::weak_ptr<ExternalSession>(session), id](Json value) {
      if (auto target = weak.lock()) {
        value["type"] = "response"; value["id"] = id; target->connection->send(std::move(value));
      }
    };
    bool close = false;
    try {
      const auto& data = request.data;
      if (data.value("type", Json()) != "request" || !data.contains("method") || !data["method"].is_string() || !data.contains("params"))
        throw Error("INVALID_REQUEST", "Expected request type, id, method and params");
      const auto method = data.at("method").get<std::string>(); const auto& params = data.at("params");
      if (session->connection->http) {
        if (method == "auth.authenticate") throw Error("INVALID_REQUEST", "HTTP uses Bearer authentication");
        if (!session->connection->persistent_http &&
            (method == "events.subscribe" || method == "service.subscribe" || method == "stream.open"))
          throw Error("SESSION_REQUIRED", "Create an HTTP session first");
      }
      if (method == "auth.authenticate") {
        close = true;
        shape(params, {"token", "protocolVersion"});
        if (!params["protocolVersion"].is_number_integer() || params["protocolVersion"] != 1)
          throw Error("PROTOCOL_MISMATCH", "External Protocol version 1 is required");
        if (!params["token"].is_string() || !token_matches(params["token"].get_ref<const std::string&>(), external_settings_.token))
          throw Error("AUTH_FAILED", "Invalid access token");
        session->connection->authenticated = true; close = false;
        respond({{"result", {{"authenticated", true}, {"protocolVersion", 1}}}});
        return true;
      }
      if (!request.authenticated) throw Error("AUTH_REQUIRED", "Authenticate before calling this method");
      if (Clock::now() - request.received > std::chrono::seconds(25)) throw Error("REQUEST_EXPIRED", "Request expired before native execution");
      Json result;
      if (method == "system.getInfo") {
        shape(params, {});
        result = {{"version", REAWEB_VERSION}, {"protocolVersion", 1}, {"reaperVersion", host_version(host_)}, {"projectEpoch", project_epoch_}};
      } else if (method == "system.getCapabilities") {
        shape(params, {});
        result = {{"protocolVersion", 1}, {"methods", methods},
          {"services", services_.info()}, {"events", external_events()}, {"stream", streams_.info()},
          {"limits", {{"messageBytes", message_limit},
            {"connections", ExternalTransport::connection_limit}, {"pendingRequests", ExternalTransport::pending_limit},
            {"subscriptions", 256}, {"servicePayloadBytes", host_message_limit}, {"serviceTimeoutMs", 30000},
            {"streamConsumers", 64}, {"streamTicketMs", 10000}, {"authenticationTimeoutMs", 5000}}}};
        result["http"] = external_settings_.allow_http;
        result["fullApi"] = true;
        for (const auto& op : ExternalNative::methods()) result["methods"].push_back(op);
      } else if (method.compare(0, 7, "native.") == 0) {
        // SDK calls may open a modal dialog and re-enter Preferences. Pin both owners
        // until the task returns, but revoke access immediately when either is detached.
        if (!session->native) session->native = std::make_shared<ExternalNative>(runtime_, session->id, session->identity);
        auto native = session->native;
        result = native->invoke(method, params, [&] {
          return !session->connection->alive || session->connection->closing || session->native != native;
        });
      } else if (method == "service.invoke" || method == "service.send") {
        shape(params, {"service", "method"}, {"payload"});
        const auto service = name(params, "service"), operation = name(params, "method");
        services_.call_external(service, operation, params.value("payload", Json()), session->id,
          method == "service.invoke" ? ServiceRegistry::Reply(respond) : ServiceRegistry::Reply());
        if (method == "service.invoke") return true;
        result = {{"accepted", true}};
      } else if (method == "events.subscribe" || method == "service.subscribe") {
        const bool service = method == "service.subscribe";
        if (service) shape(params, {"service", "event"}); else shape(params, {"event"});
        const auto event = name(params, "event"), service_name = service ? name(params, "service") : "";
        if (jsfx_service_ && service_name == "jsfx") throw Error("FX_UNBOUND", "JSFX events require a bound Hosted WebView");
        uint64_t handle = service ? services_.lookup(service_name) : 0;
        const auto& source = service ? event : external_event_source(event);
        const auto& names = external_events();
        if (!service && (std::find(names.begin(), names.end(), event) == names.end() || !monitors_.contains(source)))
          throw Error("INVALID_ARGUMENT", "Unknown Native Event");
        if (session->subscriptions.size() >= 256) throw Error("QUEUE_LIMIT", "Too many subscriptions");
        const auto subscription = session->identity + ":s" + std::to_string(++session->sequence);
        session->subscriptions.emplace(subscription, ExternalSession::Subscription{event, service_name, handle});
        if (!service) { const auto snapshot = monitors_.snapshot(source); if (!snapshot.is_null() &&
          (source != "projectChanged" || snapshot.at("projectEpoch") == project_epoch_)) session->events[subscription] = snapshot; }
        result = {{"subscriptionId", subscription}};
      } else if (method == "events.unsubscribe" || method == "service.unsubscribe") {
        shape(params, {"subscriptionId"}); const auto subscription = identifier(params, "subscriptionId");
        auto found = session->subscriptions.find(subscription);
        if (found == session->subscriptions.end() || found->second.service.empty() != (method == "events.unsubscribe"))
          throw Error("INVALID_ARGUMENT", "Subscription does not belong to this session or method");
        session->subscriptions.erase(found); session->events.erase(subscription); result = true;
      } else if (method == "stream.open") {
        shape(params, {"name"});
        if (session->consumers.size() >= 64) throw Error("QUEUE_LIMIT", "Too many stream consumers");
        auto info = streams_.attach_external(name(params, "name"), session->id);
        const auto consumer = session->identity + ":c" + std::to_string(++session->sequence);
        const auto ticket = info.at("token").get<std::string>();
        std::string endpoint;
        try {
          endpoint = external_transport_->stream_endpoint(session->connection, ticket, info.at("url").get<std::string>());
        } catch (...) { streams_.detach_external(session->id, ticket); throw; }
        session->consumers.emplace(consumer, ticket); info.erase("token"); info.erase("url");
        result = {{"consumerId", consumer}, {"endpoint", endpoint}, {"ticket", ticket}, {"info", info}};
      } else if (method == "stream.close") {
        shape(params, {"consumerId"}); const auto consumer = identifier(params, "consumerId");
        const auto found = session->consumers.find(consumer);
        if (found == session->consumers.end()) throw Error("INVALID_ARGUMENT", "Consumer does not belong to this session");
        external_transport_->revoke_stream(found->second);
        streams_.detach_external(session->id, found->second); session->consumers.erase(found); result = true;
      } else throw Error("UNKNOWN_METHOD", "Unknown External Protocol method");
      respond({{"result", std::move(result)}});
    } catch (const Error& error) {
      Json value{{"code", error.code}, {"message", error.what()}};
      if (!error.details.is_null()) value["details"] = error.details;
      session->connection->send({{"type", "response"}, {"id", id}, {"error", value}}, close);
    } catch (const std::exception&) {
      session->connection->send({{"type", "response"}, {"id", id}, {"error", {{"code", "INVALID_ARGUMENT"}, {"message", "Invalid request parameters"}}}}, close);
    }
    return true;
  }
  return false;
}
}

void Runtime::configure_external(const ExternalSettings& settings) {
  check_thread();
  if (!settings.enabled) {
    if (auto module = std::move(external_)) module->configure(settings);
    return;
  }
  if (settings.token.size() != 64 || !settings.port)
    throw Error("INVALID_ARGUMENT", "External Client requires a port and a 256-bit access token");
  if (external_) external_->configure(settings);
  else external_ = std::make_shared<ExternalClients>(*this, host_, services_, streams_, monitors_,
      project_epoch_, jsfx_service_, settings);
}
}
