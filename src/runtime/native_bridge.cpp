#ifndef _WIN32
#define SWELL_PROVIDED_BY_APP
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <reaper_plugin.h>
#define REAPERAPI_FUNCNAME(x) sdk_##x
#include <reaper_plugin_functions.h>
#include "runtime/native_api.hpp"
#include "runtime/jsfx_transfer.hpp"
#include "runtime/runtime.hpp"
#include <algorithm>

namespace reaweb {
bool Runtime::grant_native(const std::string& path, int access) {
  check_thread();
  return native_bridge_.grant(*this, path, access);
}

bool Runtime::handle_project_save_action(int command) {
  check_thread();
  return native_bridge_.save_action(*this, command);
}

void Runtime::NativeBridge::release_midi_for_save(Runtime& runtime, void* project, const std::function<void()>& check) {
  if (runtime.undo_owner_ || has_undo()) throw Error("UNDO_BUSY", "Finish the managed Undo gesture before saving");
  for (auto& entry : runtime.sessions_) {
    check();
    if (auto& owner = entry.second->native.handles) owner->release_midi_for_save(project);
  }
  for (auto* client : detached_) {
    check();
    if (auto& owner = client->native.handles) owner->release_midi_for_save(project);
  }
  for (auto it = midi_cleanup_.begin(); it != midi_cleanup_.end();) {
    check();
    if ((*it)->project != project) { ++it; continue; }
    if (!(*it)->release_for_save())
      throw Error("RESOURCE_BUSY", "The project still contains a managed MIDI item awaiting cleanup");
    it = midi_cleanup_.erase(it);
  }
}

bool Runtime::NativeBridge::save_action(Runtime& runtime, int command) {
  constexpr int save=40026, save_as=40022;
  if (command!=save && command!=save_as) return false;
  if (handling_save_action_) return true;
  auto& host=runtime.host_;
  if (!host.current_project || !host.native_function) return false;
  const auto project=static_cast<ReaProject*>(host.current_project());
  if (!project) return false;
  const auto in_project=[&](const auto& attachment) { return attachment && attachment->project==project; };
  const bool pending=std::any_of(midi_cleanup_.begin(),midi_cleanup_.end(),in_project);
  const bool live=std::any_of(runtime.sessions_.begin(),runtime.sessions_.end(),[&](const auto& entry) {
    const auto& handles=entry.second->native.handles;
    return handles && std::any_of(handles->midi_attachments.begin(),handles->midi_attachments.end(),
      [&](const auto& item) { return in_project(item.second); });
  });
  const bool detached_live = std::any_of(detached_.begin(), detached_.end(), [&](auto* owner) {
    const auto& handles = owner->native.handles;
    return handles && std::any_of(handles->midi_attachments.begin(), handles->midi_attachments.end(),
      [&](const auto& item) { return in_project(item.second); });
  });
  if (!live && !pending && !detached_live) return false;
  handling_save_action_=true;
  struct Reset { bool& value; ~Reset() { value=false; } } reset{handling_save_action_};
  const auto notify=reinterpret_cast<decltype(sdk_ShowMessageBox)>(host.native_function("ShowMessageBox"));
  constexpr const char* title="ReaWebAPI project save";
  try {
    const auto enumerate=reinterpret_cast<decltype(sdk_EnumProjects)>(host.native_function("EnumProjects"));
    if (!enumerate) throw Error("HOST_UNAVAILABLE", "Project filename lookup is unavailable");
    const auto generation=host.project_generation ? host.project_generation() : 0;
    const auto check=[&] {
      if (host.current_project()!=project || (host.project_generation && host.project_generation()!=generation))
        throw Error("PROJECT_CHANGED", "The project changed before saving");
    };
    std::array<char,32768> name{};
    if (enumerate(-1,name.data(),static_cast<int>(name.size()))!=project)
      throw Error("PROJECT_CHANGED", "The project changed before saving");
    name.back()=0;
    const auto current=fs::u8path(name.data());
    std::error_code error;
    const auto status=fs::status(current,error);
    constexpr auto write_bits=fs::perms::owner_write|fs::perms::group_write|fs::perms::others_write;
    const auto project_info=reinterpret_cast<decltype(sdk_GetSetProjectInfo)>(host.native_function("GetSetProjectInfo"));
    if (command==save && current.is_absolute() && fs::is_regular_file(status) &&
        (status.permissions()&write_bits)!=fs::perms::none && project_info &&
        project_info(project,"READONLY",0,false)==0) {
      release_midi_for_save(runtime,project,check);
      check();
      return false;
    }
    const auto prompt=reinterpret_cast<decltype(sdk_GetUserInputs)>(host.native_function("GetUserInputs"));
    const auto save_file=reinterpret_cast<decltype(sdk_Main_SaveProjectEx)>(host.native_function("Main_SaveProjectEx"));
    if (!prompt || !notify || !save_file) throw Error("HOST_UNAVAILABLE", "Project Save As is unavailable");
    if (current.empty()) {
      const auto get_path=reinterpret_cast<decltype(sdk_GetProjectPathEx)>(host.native_function("GetProjectPathEx"));
      if (get_path) get_path(project,name.data(),static_cast<int>(name.size()));
      name.back()=0;
      const auto default_path=(fs::u8path(name.data())/"Untitled.rpp").u8string();
      if (default_path.size()<name.size()) std::copy(default_path.c_str(),default_path.c_str()+default_path.size()+1,name.begin());
    }
    if (!prompt("Save project as (ReaWebAPI)",1,"Project file path,extrawidth=440",name.data(),static_cast<int>(name.size())))
      return true;
    check();
    name.back()=0;
    auto target=fs::u8path(name.data());
    if (!target.has_extension()) target.replace_extension(".rpp");
    if (!target.is_absolute() || target.filename().empty() || !fs::is_directory(target.parent_path(),error))
      throw Error("INVALID_PATH", "Choose an absolute project filename in an existing directory");
    error.clear();
    const auto existing=fs::status(target,error);
    if (error && error!=std::errc::no_such_file_or_directory)
      throw Error("FILE_IO", "Cannot check the destination project file");
    if (fs::exists(existing)) {
      if (!fs::is_regular_file(existing) || (existing.permissions()&write_bits)==fs::perms::none)
        throw Error("INVALID_PATH", "The destination is not a writable project file");
      const auto message="Replace the existing project file?\n\n"+target.u8string();
      if (notify(message.c_str(),title,4)!=6) return true;
    }
    check();
    release_midi_for_save(runtime,project,check);
    check();
    save_file(project,target.u8string().c_str(),8);
  } catch (const std::exception& error) {
    if (notify) notify(error.what(),title,0);
  }
  return true;
}

bool Runtime::NativeBridge::grant(Runtime& runtime, const std::string& path, int access) {
  if (access < 0 || (access & ~all_access) || (access && !(access & 1)))
    throw Error("INVALID_ARGUMENT", "Unknown native grant or missing read access");
  const auto entry = resolve_html(runtime.resource_ / "Scripts", path);
  const auto existing = grants_.find(entry);
  const int previous = existing == grants_.end() ? all_access : existing->second;
  if (access == all_access) grants_.erase(entry);
  else grants_[entry] = access;
  const int removed = previous & ~access;
  for (auto& item : runtime.sessions_) {
    auto& session = *item.second;
    if (session.entry == entry && (session.native.limit & removed)) {
      clear_handles(runtime,session);
    }
  }
  return true;
}

void Runtime::NativeBridge::open_session(Session& session, int limit) {
  session.native.limit = session.app->resources ? limit : 0;
  if (session.native.limit) session.native.key = external_token();
}

int Runtime::NativeBridge::access(const Session& session) const {
  const auto grant = grants_.find(session.entry);
  return session.native.limit & (grant == grants_.end() ? all_access : grant->second);
}

std::string Runtime::NativeBridge::script_prefix(const Session& session) const {
  return "const reawebNativeKey = " + Json(session.native.key).dump() + "; ";
}

void Runtime::NativeBridge::clear_handles(Runtime& runtime, NativeOwner& session) {
  finish_undo(runtime,session.id);
  if (auto& handles = session.native.handles; handles && !handles->midi_attachments.empty()) {
    handles->finish_edits();
    for (auto& entry : handles->midi_attachments) {
      auto& attachment = entry.second;
      if (attachment && !attachment->release()) midi_cleanup_.push_back(std::move(attachment));
      else attachment.reset();
    }
  }
  session.native.handles.reset();
}

void Runtime::NativeBridge::project_changed(Runtime& runtime) {
  for (auto& item : runtime.sessions_) clear_handles(runtime,*item.second);
  for (auto* owner : detached_) clear_handles(runtime,*owner);
}

bool Runtime::NativeBridge::protects_project(int session,void* project) const {
  const auto found=undo_levels_.find(project);
  return found!=undo_levels_.end() && found->second.owner!=session;
}

void Runtime::NativeBridge::finish_undo_project(Runtime& runtime,void* project) {
  const auto found=undo_levels_.find(project);
  if (found==undo_levels_.end()) return;
  const auto depth=found->second.depth;
  undo_levels_.erase(found);
  for (unsigned i=0;i<depth;++i) runtime.end_undo_level(project,"Native API",-1);
  if (runtime.host_.update_arrange) runtime.host_.update_arrange();
}

void Runtime::NativeBridge::finish_undo(Runtime& runtime,int owner) {
  for (;;) {
    const auto found=std::find_if(undo_levels_.begin(),undo_levels_.end(),
      [owner](const auto& item){ return item.second.owner==owner; });
    if (found==undo_levels_.end()) break;
    finish_undo_project(runtime,found->first);
  }
}

void Runtime::NativeBridge::tick(Runtime& runtime) {
  const auto now=Clock::now();
  for (;;) {
    const auto expired=std::find_if(undo_levels_.begin(),undo_levels_.end(),
      [now](const auto& item){ return now>=item.second.deadline; });
    if (expired==undo_levels_.end()) break;
    finish_undo_project(runtime,expired->first);
  }
  if (!runtime.undo_owner_ && !has_undo()) retry_midi_cleanup();
  tick_native_registrations(runtime.host_);
  tick_native_source_auditions();
}

void Runtime::NativeBridge::retry_midi_cleanup() {
  if (midi_cleanup_.empty() || Clock::now() < next_midi_cleanup_) return;
  next_midi_cleanup_ = Clock::now() + std::chrono::milliseconds(250);
  for (std::size_t remaining = std::min<std::size_t>(8, midi_cleanup_.size()); remaining; --remaining) {
    auto attachment = std::move(midi_cleanup_.front());
    midi_cleanup_.pop_front();
    if (!attachment->release()) midi_cleanup_.push_back(std::move(attachment));
  }
}

Json Runtime::NativeBridge::dispatch(Runtime& runtime, Session& session, const Work& work) {
  const bool measured = session.diagnostic_performance;
  const auto start = measured ? Clock::now() : Clock::time_point{};
  Json metrics;
  if (measured) metrics["queueMs"] = std::chrono::duration<double, std::milli>(start - work.received).count();
  Json value;
  try {
    value = request(runtime, session, work, metrics);
  } catch (...) {
    if (session.native.handles) session.native.handles->finish_edits();
    finish_undo(runtime,session.id);
    throw;
  }
  Json response{{"id", work.data.at("id")}, {"document", work.data.at("document")},
    {"result", std::move(value)}};
  if (measured) {
    metrics["mainMs"] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    response["nativeMetrics"] = std::move(metrics);
  }
  if (work.project != runtime.project_epoch_ || work.data.value("project",runtime.project_epoch_) != runtime.project_epoch_)
    response["projectEpoch"] = runtime.project_epoch_;
  return response;
}

Json Runtime::NativeBridge::request(Runtime& runtime, Session& session, const Work& work, Json& metrics) {
  const auto& data = work.data;
  const auto& args = data.at("args");
  auto& state = session.native;
  const int permissions = access(session);
  const bool granted = session.app->resources && !state.key.empty() &&
    data.value("nativeKey", std::string()) == state.key && permissions;
  if (!granted) {
    if (args.size() == 2 && args[0] == "has") return false;
    throw Error("PERMISSION_DENIED", "Native access is disabled for this window");
  }
  if (args.size() < 2 || !args[0].is_string() || !args[1].is_string())
    throw Error("INVALID_ARGUMENT", "Expected a Native Bridge operation and name or source");
  const bool stale_project = work.project != runtime.project_epoch_ || data.value("project", runtime.project_epoch_) != runtime.project_epoch_;
  auto revoked = [&] {
    return session.closing || session.failed || !session.ready || session.window->closed() ||
      session.generation != work.generation || access(session) != permissions || !session.lifecycle_action.empty();
  };
  return execute(runtime, session, permissions, stale_project, args.is_array() && args.size()==3 && args[0]=="run",
                 revoked, [&](NativeTask& task) -> Json {
    task.own_window = [&]() -> void* { return session.jsfx ? nullptr : session.window->native_handle(); };
    task.dock_window = [&](bool docked, const std::function<void(void*)>& add, bool show) {
      runtime.set_docked(session.id, docked, add, show);
    };
    task.notify_interaction = [&] {
      session.window->evaluate("window.__reawebReceive(" +
        Json{{"id", data.at("id")}, {"document", session.document}, {"started", true}}.dump() + ");");
    };
    const auto& name = args[1].get_ref<const std::string&>();
    if (args[0] == "run" && args.size() == 3) {
      auto result = native_run(task, name, args[2]);
      if (!metrics.is_null()) {
        metrics["calls"] = task.calls;
        metrics["initMs"] = task.init_ms;
      }
      if (stale_project && !task.calls) throw Error("PROJECT_CHANGED", "The current project changed");
      return result;
    }
    if (name.size() > 128) throw Error("INVALID_ARGUMENT", "Invalid SDK name");
    if (args[0] == "has" && args.size() == 2) return task.describe(name)["available"];
    if (args[0] == "describe" && args.size() == 2) return task.describe(name);
    if (args[0] == "call" && args.size() == 3 && (name == "read" || name == "release")) {
      try {
        auto result = task.call(name, args[2], false);
        if (!metrics.is_null()) metrics["calls"] = task.calls;
        return result;
      } catch (const Error& error) {
        throw Error(error.code, error.what(), {{"phase", "call"}, {"api", name},
          {"calls", task.calls}, {"execution", task.calls ? "partial" : "none"}});
      }
    }
    throw Error("INVALID_ARGUMENT", "Unknown Native Bridge operation or invalid arguments");
  });
}

Json Runtime::NativeBridge::execute(Runtime& runtime, NativeOwner& session, int permissions, bool stale_project,
    bool context_query, const std::function<bool()>& revoked, const std::function<Json(NativeTask&)>& invoke) {
  auto& state = session.native;
  auto epoch = runtime.project_epoch_;
  auto& host = runtime.host_;
  decltype(sdk_GetCurrentProjectInLoadSave) load_save_context = nullptr;
  ReaProject* loading_or_saving = nullptr;
  if (stale_project) {
    // A live context query discovers the new project without relying on an old project handle.
    if (context_query && (permissions&4) && host.native_function) {
      load_save_context=reinterpret_cast<decltype(load_save_context)>(host.native_function("GetCurrentProjectInLoadSave"));
      if (load_save_context) loading_or_saving=load_save_context();
    }
    if (!loading_or_saving) throw Error("PROJECT_CHANGED", "The current project changed");
  }
  if (runtime.undo_owner_)
    throw Error("UNDO_BUSY", "A managed Undo gesture is active");
  if (!state.handles) {
    state.handles = std::make_shared<NativeHandles>();
    state.handles->app_root = session.entry.parent_path();
    const auto entry = session.entry.u8string();
    state.handles->state_namespace = "ReaWebNative_" + JsfxTransfer::sha256({entry.begin(), entry.end()});
  }
  auto handles = state.handles;
  auto expected_project = runtime.project_;
  auto expected_generation = runtime.host_generation_;
  auto cancelled = [&] {
    return revoked() || state.handles != handles ||
      epoch != runtime.project_epoch_ || host.current_project() != expected_project ||
      (host.project_generation && host.project_generation() != expected_generation) ||
      (loading_or_saving && load_save_context()!=loading_or_saving);
  };

  NativeTask task{host, *handles, expected_project, permissions, cancelled};
  task.load_save_query_only=stale_project;
  task.check_undo_scope=[&](const std::string& name,void* project) {
    if (undo_levels_.empty()) return;
    if (name=="EnumProjects") return;
    if (protects_project(session.id,project)) throw Error("UNDO_BUSY","Another document owns this project's Undo block");
    const bool project_scoped = name.compare(0,5,"Undo_")==0 || name=="GetTrack" || name=="CountTracks" ||
      name=="GetMediaTrackInfo_Value" || name=="SetMediaTrackInfo_Value" || name=="GetSetMediaTrackInfo_String";
    if (!project_scoped && std::any_of(undo_levels_.begin(),undo_levels_.end(),
          [&](const auto& item){ return item.second.owner!=session.id; }))
      throw Error("UNDO_BUSY","A Native Undo block in another document requires a project-scoped operation");
  };
  task.submit_file_job=[&runtime](std::function<void()> job){return runtime.tasks().submit_file(std::move(job));};
  task.defer_midi_cleanup = [&](auto attachment) { midi_cleanup_.push_back(std::move(attachment)); };
  task.prepare_midi_save = [&] { release_midi_for_save(runtime,task.project,[&] { task.check(); }); };
  task.select_project = [&](void* target, const std::function<void()>& select) {
    if (!target || target != expected_project) {
      if (runtime.undo_owner_ || has_undo()) throw Error("UNDO_BUSY", "Finish the managed Undo gesture before switching projects");
      handles->finish_edits();
      task.check();
    }
    select();
    auto current = host.current_project();
    if (target && current != target) throw Error("PROJECT_SWITCH_FAILED", "The host did not select the requested project");
    const auto generation = host.project_generation ? host.project_generation() : expected_generation;
    const bool switched = current != expected_project || generation != expected_generation;
    expected_project = current;
    expected_generation = generation;
    if (switched && target) {
      runtime.observe(Clock::now());
      epoch=runtime.project_epoch_;
      handles->registrations.clear();
      handles->resources.clear();
      handles->objects.clear();
      handles->tokens.clear();
      handles->midi_attachments.clear();
      handles->encoder_configs.clear();
      state.handles=handles;
      task.project=current;
      ++task.project_selections;
      return false;
    }
    return switched;
  };
  task.undo_block = [&](bool begin, const std::string& label, int flags) {
    const bool active_form=task.api=="Undo_BeginBlock" || task.api=="Undo_EndBlock";
    if (begin) {
      if (!host.begin_undo || !host.end_undo) throw Error("UNDO_UNAVAILABLE","Undo groups are unavailable");
      const auto [level,created]=undo_levels_.try_emplace(task.project,UndoScope{session.id,0,Clock::now()+std::chrono::seconds(30)});
      if (level->second.owner!=session.id) throw Error("UNDO_BUSY","Another document owns this project's Undo block");
      if (level->second.depth>=INT32_MAX) throw Error("HANDLE_LIMIT","Native Undo nesting exceeds the SDK counter range");
      try { runtime.begin_undo_level(task.project,active_form); }
      catch (...) { if (created) undo_levels_.erase(level); throw; }
      ++level->second.depth;
    } else {
      const auto level=undo_levels_.find(task.project);
      if (level==undo_levels_.end()) {
        const bool owns_other=std::any_of(undo_levels_.begin(),undo_levels_.end(),
          [&](const auto& item){ return item.second.owner==session.id; });
        if (!owns_other) throw Error("STALE_UNDO","This document owns no SDK undo block");
        throw Error("UNDO_SCOPE","Undo blocks must end in the project where they began");
      }
      if (level->second.owner!=session.id) throw Error("UNDO_BUSY","Another document owns this project's Undo block");
      const bool finished=!--level->second.depth;
      if (finished) undo_levels_.erase(level);
      runtime.end_undo_level(task.project,label,flags,active_form);
      if (finished && runtime.host_.update_arrange) runtime.host_.update_arrange();
    }
  };
  if (cancelled()) throw Error("NATIVE_CANCELLED", "Request cancelled before execution");
  Json result;
  try { result = invoke(task); }
  catch (...) {
    if (task.project_switched) runtime.observe(Clock::now());
    throw;
  }
  if (task.project_switched) runtime.observe(Clock::now());
  return result;
}
}
