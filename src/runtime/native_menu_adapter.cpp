#include "runtime/native_api.hpp"
#include "runtime/external_settings.hpp"
#ifndef _WIN32
#define SWELL_PROVIDED_BY_APP
#endif
#define NOMINMAX
#include <reaper_plugin.h>
#define REAPERAPI_MINIMAL
#define REAPERAPI_WANT_DuplicateCustomizableMenu
#define REAPERAPI_WANT_get_midi_config_var
#define REAPERAPI_FUNCNAME(x) sdk_##x
#include <reaper_plugin_functions.h>

namespace reaweb {
Json native_menu_snapshot(NativeTask& task, const Json& handle) {
  const auto menu=task.resolve(handle,"HMENU");
  if (!task.host.popup_item_count || !task.host.popup_item)
    throw Error("HOST_UNAVAILABLE","Popup menu inspection is unavailable");
  size_t remaining=1024;
  const auto snapshot=[&](auto&& self,void* current,int depth) -> Json {
    const int count=task.host.popup_item_count(current);
    if (count<0) throw Error("INVALID_HANDLE","Menu is no longer available");
    if (depth>16 || static_cast<size_t>(count)>remaining)
      throw Error("NATIVE_RESULT","Menu snapshot exceeds the supported size");
    remaining-=count;
    auto items=Json::array();
    for (int index=0;index<count;++index) {
      task.check();
      unsigned int command=0;
      void* submenu=nullptr;
      if (!task.host.popup_item(current,index,command,submenu))
        throw Error("NATIVE_RESULT","Could not read a menu item");
      if (submenu) items.push_back(Json{{"children",self(self,submenu,depth+1)}});
      else items.push_back(Json{{"command",command}});
    }
    return items;
  };
  return snapshot(snapshot,menu,0);
}

Json native_menu_adapter(NativeTask& task, const Json& args, const Json&, void* address) {
  task.check();
  if (!args.is_array() || args.size() != 2)
    throw Error("INVALID_ARGUMENT", "Expected two SDK arguments");
  if (task.api == "get_midi_config_var") {
    if (!args[0].is_string() || !args[1].is_null())
      throw Error("INVALID_ARGUMENT", "Expected a MIDI setting name and null output placeholder");
    const auto& name = args[0].get_ref<const std::string&>();
    if (name.size() > 4096 || name.find('\0') != name.npos)
      throw Error("INVALID_ARGUMENT", "Invalid MIDI setting name");
    int size = -1;
    ++task.calls;
    auto query = reinterpret_cast<decltype(sdk_get_midi_config_var)>(address);
    auto result = query(name.c_str(), &size);
    task.check();
    if (result || size != 0)
      throw Error("NATIVE_RESULT", "The host returned an undocumented MIDI configuration layout");
    return Json{{"returnValue", nullptr}, {"out", {{"szOut", size}}}};
  }
  if (task.api != "DuplicateCustomizableMenu")
    throw Error("UNKNOWN_API", "Unknown SDK operation");

  auto source = task.resolve(args[0], "HMENU");
  std::shared_ptr<void> destination;
  const bool create = args[1].is_null();
  if (create) {
    if (!task.host.create_popup || !task.host.destroy_popup)
      throw Error("HOST_UNAVAILABLE", "Popup menu management is unavailable");
    if (task.handles.resources.size() >= 16 || task.handles.objects.size() >= 4096)
      throw Error("HANDLE_LIMIT", "Document menu resource limit reached");
    const auto destroy = task.host.destroy_popup;
    auto menu = task.host.create_popup();
    if (!menu) throw Error("MENU_UNAVAILABLE", "Could not create a destination menu");
    destination = std::shared_ptr<void>(menu, destroy);
  } else {
    auto menu = task.resolve(args[1], "HMENU");
    auto owned = task.handles.resources.find(args[1].at("handle").get_ref<const std::string&>());
    if (owned == task.handles.resources.end() || owned->second.get() != menu)
      throw Error("INVALID_HANDLE", "Destination must be a document-owned menu");
    destination = owned->second;
    if (source == menu)
      throw Error("INVALID_ARGUMENT", "Source and destination menus must differ");
  }
  ++task.calls;
  const auto copy = reinterpret_cast<decltype(sdk_DuplicateCustomizableMenu)>(address);
  const bool copied = copy(source, destination.get());
  task.check();
  Json output = args[1];
  if (create && copied) {
    const auto token = external_token();
    output = Json{{"handle",token}};
    auto resource = task.handles.resources.emplace(token,destination);
    try {
      task.handles.objects.emplace(token,NativeHandles::Object{destination.get(),"HMENU",token,{},0,0,0,{}});
    } catch (...) {
      task.handles.resources.erase(resource.first);
      throw;
    }
  }
  return Json{{"returnValue", copied}, {"out", {{"destmenu", std::move(output)}}}};
}
}
