#include "runtime/native_api.hpp"
#include <reaper_plugin.h>
#include <array>
#include <iostream>
#include <cstring>
#include <ctime>
#include <thread>

class ReaProject;
struct _REAPER_KbdSectionInfo;
using namespace reaweb;
namespace {
int count(ReaProject*) { return 3; }
int sent_notes = 0;
int sysex_packets = 0;
int confirmation=2;
int executed=0;
std::string expected_command="program --version";
int expected_timeout=-2;
int script_changes=0;
bool legacy_timestamp=true;
int undo_notices=0;
int cursor_context=-1;
const auto script_path=fs::canonical(fs::path(__FILE__).parent_path()/"fixtures"/"native_bridge.lua");
_REAPER_KbdSectionInfo* section_from_id(int id) {
  static char main_section;
  return id==0 ? reinterpret_cast<_REAPER_KbdSectionInfo*>(&main_section) : nullptr;
}
int mock_script(bool add,int section,const char* file,bool commit) {
  if (section!=0 || commit==add || fs::u8path(file)!=script_path) throw std::runtime_error("Unexpected script registration arguments");
  ++script_changes;
  return add ? 41001 : 1;
}
int confirm_program(const char*,const char*,int) { return confirmation; }
const char* mock_process(const char* command,int timeout) {
  if (timeout!=expected_timeout || command!=expected_command) throw std::runtime_error("Unexpected SDK command line or timeout");
  ++executed;
  return "0\ntest";
}
int render_targets(ReaProject*,const char* path,const char*,char* targets,int capacity) {
  const char files[]="first.wav\0second.wav\0";
  if (path) throw std::runtime_error("Expected null SDK render path");
  if (targets && capacity>=static_cast<int>(sizeof(files))) std::memcpy(targets,files,sizeof(files));
  return sizeof(files);
}
int output_count() { return 1; }
void send_note(int output, const char* data, int size) {
  if (output==0 && size==5 && static_cast<unsigned char>(data[0])==0xf0 && static_cast<unsigned char>(data[4])==0xf7) { ++sysex_packets; return; }
  if (output != 0 || size != 3 || static_cast<unsigned char>(data[0]) != 0x90 || data[1] != 60 || data[2] != 64)
    throw std::runtime_error("Incorrect native MIDI payload");
  ++sent_notes;
}
int pattern(ReaProject*, double, char*, int) { return 4; }
void undo_notice(ReaProject*,const char* name,int flags,int track) {
  if (std::string_view(name)!="SDK snapshot" || flags!=1 || track!=3)
    throw std::runtime_error("Unexpected undo notification arguments");
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  ++undo_notices;
}
void signature(ReaProject*, double, int* num, int* den, double* tempo) { *num=4; *den=4; *tempo=120; }
void check(bool result) { if (!result) throw std::runtime_error("Native Bridge assertion failed"); }

class EditorTestSource : public PCM_source {
public:
  int status=0;
  bool refuse_close=false;
  int close_requests=0;
  bool refuse_attach=false;
  int attach_requests=0;
  int editor_index=0;
  std::string filename;
  PCM_source* Duplicate() override { return nullptr; }
  bool IsAvailable() override { return true; }
  const char* GetType() override { return "MIDI"; }
  const char* GetFileName() override { return filename.c_str(); }
  bool SetFileName(const char*) override { return false; }
  int GetNumChannels() override { return 1; }
  double GetSampleRate() override { return 0; }
  double GetLength() override { return 1; }
  int PropertiesWindow(HWND) override { return 0; }
  void GetSamples(PCM_source_transfer_t*) override {}
  void GetPeakInfo(PCM_source_peaktransfer_t*) override {}
  void SaveState(ProjectStateContext*) override {}
  int LoadState(const char*,ProjectStateContext*) override { return 0; }
  void Peaks_Clear(bool) override {}
  int PeaksBuild_Begin() override { return 0; }
  int PeaksBuild_Run() override { return 0; }
  void PeaksBuild_Finish() override {}
  int Extended(int operation,void* mode,void*,void*) override {
    if (operation==PCM_SOURCE_EXT_SETASSECONDARYSOURCE) {
      ++attach_requests;
      if (refuse_attach) return 0;
      status=2;
      editor_index=0;
      return 1;
    }
    if (operation!=PCM_SOURCE_EXT_ISOPENEDITOR) throw std::runtime_error("Unexpected editor operation");
    if (reinterpret_cast<intptr_t>(mode)==1) {
      ++close_requests;
      if (refuse_close) return 0;
      status=0;
      return 2;
    }
    return status;
  }
};

std::array<EditorTestSource,3> test_sources;
std::array<char,3> test_takes;
char test_editor;
std::array<HWND,2> move_editors{};
MediaItem_Take* test_take(size_t index) {return reinterpret_cast<MediaItem_Take*>(&test_takes[index]);}
PCM_source* test_take_source(MediaItem_Take* take) {
  for (size_t i=0;i<test_sources.size();++i)
    if (test_take(i)==take) return &test_sources[i];
  return nullptr;
}

Host editor_test_host() {
  Host host;
  host.native_function=[](const char* name) -> void* {
    const std::string_view key=name;
    if (key=="MIDIEditor_GetActive")
      return reinterpret_cast<void*>(+[](){return move_editors[0] ? move_editors[0] : reinterpret_cast<HWND>(&test_editor);});
    if (key=="MIDIEditor_GetTake")
      return reinterpret_cast<void*>(+[](HWND editor){return test_take(move_editors[1] && editor==move_editors[1] ? 2 : 0);});
    if (key=="MIDIEditor_EnumTakes")
      return reinterpret_cast<void*>(+[](HWND editor,int index,bool) -> MediaItem_Take* {
        if (move_editors[0]) {
          const int owner=editor==move_editors[1] ? 1 : 0;
          if (index==0) return test_take(owner ? 2 : 0);
          return index==1 && test_sources[1].status==2 && test_sources[1].editor_index==owner ? test_take(1) : nullptr;
        }
        for (size_t i=0;i<test_sources.size();++i)
          if (test_sources[i].status && index--==0) return test_take(i);
        return nullptr;
      });
    if (key=="GetMediaItemTake_Source") return reinterpret_cast<void*>(test_take_source);
    if (key=="GetProjectStateChangeCount") return reinterpret_cast<void*>(+[](ReaProject*){return 0;});
    if (key=="ValidatePtr2")
      return reinterpret_cast<void*>(+[](ReaProject*,void* take,const char*){return test_take_source(static_cast<MediaItem_Take*>(take))!=nullptr;});
    if (key=="GetSetMediaItemTakeInfo_String")
      return reinterpret_cast<void*>(+[](MediaItem_Take*,const char*,char* output,bool){std::memcpy(output,"test-guid",10); return true;});
    return nullptr;
  };
  return host;
}

void test_secondary_clear() {
  auto host=editor_test_host();
  for (bool script:{false,true}) {
    test_sources[0].status=1;
    test_sources[1].status=test_sources[2].status=2;
    test_sources[0].close_requests=test_sources[1].close_requests=test_sources[2].close_requests=0;
    test_sources[2].refuse_close=true;
    NativeHandles handles;
    handles.objects["take"]={test_take(0),"MediaItem_Take*","test-guid"};
    handles.objects["source"]={&test_sources[0],"PCM_source*","source","take"};
    NativeTask task{host,handles,nullptr,23,[]{return false;}};
    const Json args=Json::array({Json{{"handle","source"}},"Extended",PCM_SOURCE_EXT_SETSECONDARYSOURCELIST,Json::array(),true});
    const auto clear=[&] {
      return script ? native_run(task,"return globalThis.method(...input)",args) : task.call("method",args,false);
    };
    const auto partial=clear();
    check(partial["returnValue"]==0 && partial["out"]==Json({{"closed",1},{"remaining",1}}));
    check(test_sources[0].close_requests==0 && test_sources[1].close_requests==1 && test_sources[2].close_requests==1);
    test_sources[2].refuse_close=false;
    const auto retry=clear();
    check(retry["returnValue"]==1 && retry["out"]==Json({{"closed",1},{"remaining",0}}));
    const auto empty=clear();
    check(empty["returnValue"]==1 && empty["out"]==Json({{"closed",0},{"remaining",0}}));
    check(test_sources[0].status==1 && test_sources[0].close_requests==0 && test_sources[1].close_requests==1 && test_sources[2].close_requests==2);
  }
}

void test_secondary_move() {
#ifdef _WIN32
  struct Windows {
    HINSTANCE instance=GetModuleHandleW(nullptr);
    const wchar_t* name=L"REAPERmidieditorwnd";
    ATOM registered=0;
    ~Windows() {
      for (auto window:move_editors) if (window) DestroyWindow(window);
      if (registered) UnregisterClassW(name,instance);
      move_editors={};
    }
  } windows;
  WNDCLASSW windowClass{};
  windowClass.hInstance=windows.instance;
  windowClass.lpszClassName=windows.name;
  windowClass.lpfnWndProc=DefWindowProcW;
  windows.registered=RegisterClassW(&windowClass);
  check(windows.registered!=0);
  for (auto& window:move_editors) {
    window=CreateWindowExW(0,windows.name,L"MIDI ownership fixture",WS_POPUP,0,0,1,1,nullptr,nullptr,windows.instance,nullptr);
    check(window!=nullptr);
  }
#else
  static std::array<char,2> windows;
  move_editors={reinterpret_cast<HWND>(&windows[0]),reinterpret_cast<HWND>(&windows[1])};
  IsWindow=[](HWND window) { return window==move_editors[0] || window==move_editors[1]; };
  GetWindowLong=[](HWND window,int index) -> LONG_PTR {
    return index==DWL_DLGPROC && IsWindow(window) ? 1 : 0;
  };
  EnumWindows=[](BOOL (*visit)(HWND,LPARAM),LPARAM context) {
    return visit(move_editors[0],context);
  };
  EnumChildWindows=[](HWND window,BOOL (*visit)(HWND,LPARAM),LPARAM context) -> BOOL {
    return window==move_editors[0] ? visit(move_editors[1],context) : TRUE;
  };
#endif
  auto host=editor_test_host();
  for (bool script:{false,true}) {
    auto& moving=test_sources[1];
    moving.status=2;
    moving.editor_index=1;
    moving.close_requests=moving.attach_requests=0;
    moving.refuse_attach=true;
    NativeHandles handles;
    handles.objects["take"]={test_take(0),"MediaItem_Take*","test-guid"};
    handles.objects["target"]={&test_sources[0],"PCM_source*","target","take"};
    handles.objects["second-take"]={test_take(1),"MediaItem_Take*","test-guid"};
    handles.objects["source"]={&moving,"PCM_source*","source","second-take"};
    NativeTask task{host,handles,nullptr,23,[]{return false;}};
    const Json args=Json::array({Json{{"handle","source"}},"Extended",PCM_SOURCE_EXT_SETASSECONDARYSOURCE,
                                Json{{"handle","target"}},Json{{"move",true}}});
    const auto move=[&]{
      return script ? native_run(task,"return globalThis.method(...input)",args) : task.call("method",args,false);
    };
    const auto failed=move();
    check(failed["returnValue"]==0 && failed["out"]==Json({{"detached",true},{"attached",false}}));
    check(moving.status==0 && moving.close_requests==1 && moving.attach_requests==1);
    moving.refuse_attach=false;
    const auto retry=move();
    check(retry["returnValue"]==1 && retry["out"]==Json({{"detached",false},{"attached",true}}));
    const auto repeated=move();
    check(repeated==retry && moving.close_requests==1 && moving.attach_requests==2);
  }
}

struct ManagedMidiFixture {
  bool item=false, take=false, refuse_attach=false;
  bool hide_membership=false;
  unsigned deletions=0, destructions=0;
  EditorTestSource* source=nullptr;
  GUID item_guid{1}, take_guid{2};
  ReaProject* project() { return reinterpret_cast<ReaProject*>(this); }
  MediaTrack* track() { return reinterpret_cast<MediaTrack*>(&item); }
  MediaItem* media_item() { return reinterpret_cast<MediaItem*>(&take); }
  MediaItem_Take* media_take() { return reinterpret_cast<MediaItem_Take*>(&source); }
} managed_midi;

void test_managed_midi() {
  const auto verify=[](bool condition,const char* stage) {
    if (!condition) throw std::runtime_error(stage);
  };
  auto host=editor_test_host();
  host.track_guid=[](void*) { return Guid{42}; };
  const auto editor_functions=host.native_function;
  host.native_function=[editor_functions](const char* name) -> void* {
    const std::string_view key=name;
    if (key=="ValidatePtr2") return reinterpret_cast<void*>(+[](ReaProject*,void* ptr,const char* type) {
      const std::string_view kind=type;
      const auto& fixture=managed_midi;
      if (kind=="ReaProject*") return ptr==managed_midi.project();
      if (kind=="MediaTrack*") return ptr==managed_midi.track();
      if (kind=="MediaItem*") return fixture.item && ptr==managed_midi.media_item();
      return ptr==test_take(0) || (fixture.take && ptr==managed_midi.media_take());
    });
    if (key=="PCM_Source_CreateFromFileEx") return reinterpret_cast<void*>(+[](const char* path,bool) -> PCM_source* {
      auto* source=new EditorTestSource;
      source->filename=path;
      source->refuse_attach=managed_midi.refuse_attach;
      source->refuse_close=managed_midi.hide_membership;
      return source;
    });
    if (key=="PCM_Source_Destroy") return reinterpret_cast<void*>(+[](PCM_source* source) {
      ++managed_midi.destructions;
      delete source;
    });
    if (key=="AddMediaItemToTrack") return reinterpret_cast<void*>(+[](MediaTrack*) {
      managed_midi.item=true;
      return managed_midi.media_item();
    });
    if (key=="AddTakeToMediaItem") return reinterpret_cast<void*>(+[](MediaItem*) {
      managed_midi.take=true;
      return managed_midi.media_take();
    });
    if (key=="GetSetMediaItemInfo") return reinterpret_cast<void*>(+[](MediaItem*,const char*,void*) -> void* {
      return &managed_midi.item_guid;
    });
    if (key=="GetSetMediaItemTakeInfo") return reinterpret_cast<void*>(+[](MediaItem_Take*,const char* op,void* value) -> void* {
      if (std::string_view(op)=="GUID") return &managed_midi.take_guid;
      managed_midi.source=static_cast<EditorTestSource*>(value);
      return value;
    });
    if (key=="GetMediaItemTake_Item") return reinterpret_cast<void*>(+[](MediaItem_Take*) { return managed_midi.media_item(); });
    if (key=="GetMediaItemTake_Source") return reinterpret_cast<void*>(+[](MediaItem_Take* take) -> PCM_source* {
      return take==test_take(0) ? &test_sources[0] : managed_midi.source;
    });
    if (key=="GetMediaSourceParent") return reinterpret_cast<void*>(+[](PCM_source*) -> PCM_source* { return nullptr; });
    if (key=="GetMediaItemTrack") return reinterpret_cast<void*>(+[](MediaItem*) { return managed_midi.track(); });
    if (key=="CountTakes") return reinterpret_cast<void*>(+[](MediaItem*) { return managed_midi.take ? 1 : 0; });
    if (key=="MIDIEditor_EnumTakes") return reinterpret_cast<void*>(+[](HWND,int index,bool) -> MediaItem_Take* {
      if (index==0) return test_take(0);
      return index==1 && !managed_midi.hide_membership && managed_midi.source && managed_midi.source->status==2
        ? managed_midi.media_take() : nullptr;
    });
    if (key=="DeleteTrackMediaItem") return reinterpret_cast<void*>(+[](MediaTrack*,MediaItem*) {
      auto& fixture=managed_midi;
      check(fixture.item && (!fixture.source || fixture.source->status==0));
      ++fixture.deletions;
      if (fixture.source) {
        ++fixture.destructions;
        delete fixture.source;
        fixture.source=nullptr;
      }
      fixture.item=fixture.take=false;
      return true;
    });
    if (key=="SetMediaItemPosition" || key=="SetMediaItemLength")
      return reinterpret_cast<void*>(+[](MediaItem*,double,bool){ return true; });
    if (key=="UpdateItemInProject") return reinterpret_cast<void*>(+[](MediaItem*) {});
    return editor_functions(name);
  };

  test_sources[0].status=1;
  for (const bool script:{false,true}) {
    managed_midi=ManagedMidiFixture{};
    NativeHandles handles;
    NativeTask task{host,handles,managed_midi.project(),native_host_files|23,[]{return false;}};
    std::shared_ptr<NativeMidiAttachment> pending;
    task.defer_midi_cleanup=[&](auto attachment) { pending=std::move(attachment); };
    const auto args=Json::array({task.handle(managed_midi.track(),"MediaTrack*"),"AttachMidiFile",
      script_path.u8string(),task.handle(test_take(0),"MediaItem_Take*")});
    const auto invoke=[&](const char* name,const Json& arguments) {
      return script ? native_run(task,std::string("return globalThis.")+name+"(...input)",arguments)
        : task.call(name,arguments,false);
    };
    managed_midi.refuse_attach=true;
    try { invoke("method",args); verify(false,"Rejected attach returned normally"); }
    catch (const Error& error) { if (error.code!="NATIVE_UNAVAILABLE") throw; }
    verify(!managed_midi.item && !managed_midi.source && managed_midi.deletions==1 && managed_midi.destructions==1,
      "Rejected attachment did not delete the item and destroy the source exactly once");
    managed_midi.refuse_attach=false;
    const auto handle=Json::array({invoke("method",args)});
    managed_midi.source->refuse_close=true;
    try { invoke("release",handle); verify(false,"Rejected detach returned normally"); }
    catch (const Error& error) { if (error.code!="RESOURCE_BUSY") throw; }
    verify(invoke("read",handle).at("attached")==true && managed_midi.item &&
      managed_midi.source->close_requests==1 && managed_midi.deletions==1,
      "Detach refusal did not retain the attachment");
    managed_midi.source->refuse_close=false;
    invoke("release",handle);
    invoke("release",handle);
    verify(invoke("read",handle).at("attached")==false && !managed_midi.item && !managed_midi.source &&
      managed_midi.deletions==2 && managed_midi.destructions==2,"Release retry or repeated release failed");
    managed_midi.hide_membership=true;
    try { invoke("method",args); verify(false,"Unverified attachment returned normally"); }
    catch (const Error& error) { if (error.code!="NATIVE_UNAVAILABLE") throw; }
    verify(pending && managed_midi.item && managed_midi.deletions==2 && !pending->release(),
      "Unverified attachment was not kept for cleanup");
    managed_midi.source->refuse_close=false;
    verify(pending->release() && !managed_midi.item && !managed_midi.source &&
      managed_midi.deletions==3 && managed_midi.destructions==3,"Deferred cleanup did not finish");
  }
}

void test_midi_clef_output() {
  struct ClefSource final : EditorTestSource {
    bool wide=false;
    int queries=0;
    int Extended(int operation,void* selector,void* first,void* second) override {
      check(operation==PCM_SOURCE_EXT_GETNOTATIONSETTINGS && reinterpret_cast<intptr_t>(selector)==2);
      ++queries;
      static_cast<unsigned char*>(first)[0]=0;
      static_cast<unsigned char*>(second)[0]=0xa5;
      if (wide) static_cast<unsigned char*>(second)[1]=0;
      return 1;
    }
  };
  auto source=std::make_shared<ClefSource>();
  auto host=editor_test_host();
  NativeHandles handles;
  handles.objects["clef"]={source.get(),"PCM_source*","clef"};
  handles.resources["clef"]=source;
  NativeTask task{host,handles,nullptr,5,[]{return false;}};
  const auto args=Json::array({Json{{"handle","clef"}},"Extended",PCM_SOURCE_EXT_GETNOTATIONSETTINGS,2});
  for (const bool script:{false,true}) {
    const auto read=[&] { return script ? native_run(task,"return globalThis.method(...input)",args)
      : task.call("method",args,false); };
    source->queries=0;
    const auto value=read();
    check(value.at("returnValue")==1 && value.at("out")==Json({{"clef1",0},{"clef2",0xa5}}) &&
      source->queries==2);
    source->wide=true;
    try { read(); check(false); }
    catch (const Error& error) { check(error.code=="NATIVE_RESULT"); }
    source->wide=false;
  }
}

void test_midi_save_gate() {
  static int saves=0;
  Host host;
  host.native_function=[](const char* name) -> void* {
    if (std::string_view(name)!="Main_SaveProjectEx") return nullptr;
    return reinterpret_cast<void*>(+[](ReaProject*,const char*,int options) { check(options==8); ++saves; });
  };
  for (const bool script:{false,true}) {
    saves=0;
    NativeHandles handles;
    NativeTask task{host,handles,nullptr,native_host_files|1047,[]{return false;}};
    auto attachment=std::make_shared<NativeMidiAttachment>();
    attachment->project=task.project;
    handles.midi_attachments["save"]=attachment;
    bool can_release=false;
    attachment->release_for_save=[&]{return can_release;};
    const auto args=Json::array({0,(script_path.parent_path()/"test-save.rpp").u8string(),8,
      Json{{"releaseMidiAttachments",true}}});
    const auto save=[&] { return script ? native_run(task,"return globalThis.Main_SaveProjectEx(...input)",args)
      : task.call("Main_SaveProjectEx",args,false); };
    try { save(); check(false); }
    catch (const Error& error) { check(error.code=="RESOURCE_BUSY"); }
    check(saves==0 && handles.midi_attachments.at("save")==attachment);
    can_release=true;
    check(save().is_null() && saves==1 && !handles.midi_attachments.at("save"));
  }
}
}
int main(int argc,char** argv) {
  if (argc==2 && std::string_view(argv[1])=="--secondary-clear") {
    try { test_secondary_clear(); return 0; }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
  }
  if (argc==2 && std::string_view(argv[1])=="--secondary-move") {
    try { test_secondary_move(); return 0; }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
  }
  if (argc==2 && std::string_view(argv[1])=="--managed-midi") {
    try { test_managed_midi(); return 0; }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
  }
  if (argc==2 && std::string_view(argv[1])=="--midi-save-contracts") {
    try { test_midi_save_gate(); test_midi_clef_output(); return 0; }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
  }
  Host host;
  host.native_function = [](const char* name) -> void* {
    if (std::string_view(name)=="TimeMap2_timeToBeats")
      return reinterpret_cast<void*>(+[](ReaProject*,double time,int* measure,int* cml,double* beats,int* denom) {
        if (measure) *measure=2;
        if (cml) *cml=4;
        if (beats) *beats=time*2;
        if (denom) *denom=4;
        return static_cast<double>((!measure)+2*(!cml)+4*(!beats)+8*(!denom));
      });
    if (std::string(name)=="GetAppVersion") return reinterpret_cast<void*>(+[](){return legacy_timestamp ? "7.86/x64" : "7.87/x64";});
    if (std::string(name)=="Undo_OnStateChangeEx2") return reinterpret_cast<void*>(undo_notice);
    if (std::string_view(name)=="SetCursorContext")
      return reinterpret_cast<void*>(+[](int mode, TrackEnvelope* envelope) {
        if (envelope) throw std::runtime_error("Expected no envelope");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        cursor_context=mode;
      });
    if (std::string_view(name)=="GetSetEnvelopeInfo_String")
      return reinterpret_cast<void*>(+[](TrackEnvelope*,const char*,char*,bool) { return false; });
    if (std::string_view(name)=="ValidatePtr2")
      return reinterpret_cast<void*>(+[](ReaProject*,void*,const char*) { return false; });
    if (std::string(name)=="Undo_GetEntryTime") {
      if (legacy_timestamp) return reinterpret_cast<void*>(+[](ReaProject*,int i)->std::time_t {return 1795798200+i;});
      return reinterpret_cast<void*>(+[](ReaProject*,int i)->double {return 1795798200.5+i;});
    }
    if (std::string(name) == "ShowMessageBox") return reinterpret_cast<void*>(confirm_program);
    if (std::string(name) == "SectionFromUniqueID") return reinterpret_cast<void*>(section_from_id);
    if (std::string_view(name)=="GetPreferredDiskWriteMode")
      return reinterpret_cast<void*>(+[](int* mode,int* counts,int* size) {
        *mode=2;
        counts[0]=5;
        counts[1]=17;
        *size=65536;
      });
    if (std::string_view(name)=="kbd_RunCommandThroughHooks")
      return reinterpret_cast<void*>(+[](_REAPER_KbdSectionInfo* section,const int* command,
                                         const int* value,const int* hardware,const int* relative,HWND window) {
        check(section==section_from_id(0) && command && *command==40000 && *value==66 &&
              *hardware==27 && *relative==2 && !window);
        *const_cast<int*>(command)=40001;
        return true;
      });
    if (std::string(name) == "AddRemoveReaScript") return reinterpret_cast<void*>(mock_script);
    if (std::string(name) == "ExecProcess") return reinterpret_cast<void*>(mock_process);
    if (std::string(name)=="GetSetProjectInfo_String") return reinterpret_cast<void*>(+[](ReaProject*,const char*,char*,bool)->bool { throw std::runtime_error("Unexpected statistics dispatch"); });
    if (std::string(name)=="realloc_cmd_register_buf") return reinterpret_cast<void*>(+[](char**,int*) {return -1;});
    if (std::string(name)=="realloc_cmd_clear") return reinterpret_cast<void*>(+[](int){});
    if (std::string(name) == "ResolveRenderPattern") return reinterpret_cast<void*>(render_targets);
    if (std::string(name) == "GetNumMIDIOutputs") return reinterpret_cast<void*>(output_count);
    if (std::string(name) == "SendMIDIMessageToHardware") return reinterpret_cast<void*>(send_note);
    if (std::string(name) == "TimeMap_GetMetronomePattern") return reinterpret_cast<void*>(pattern);
    if (std::string(name) == "TimeMap_GetTimeSigAtTime") return reinterpret_cast<void*>(signature);
    return std::string(name) == "CountTracks" ? reinterpret_cast<void*>(count) : nullptr;
  };
  NativeHandles handles;
  NativeTask task{host, handles, nullptr, 5, [] { return false; }};
  auto run = [&](const std::string& src) { task.calls = 0; return native_run(task, src, Json{{"x", 2}}); };
  check(task.call("Undo_GetEntryTime",Json::array({0,1}),false)==1795798201);
  legacy_timestamp=false;
  check(run("return Undo_GetEntryTime(0,1)")==1795798201.5);
  auto rejects = [&](const std::string& src, const std::string& expected) {
    try { (void)run(src); }
    catch (const Error& e) {
      if (e.code != expected) throw std::runtime_error(src + ": expected " + expected + ", got " + e.code + " (" + e.what() + ")");
      return;
    }
    throw std::runtime_error("Accepted invalid native job: " + src);
  };
  try {
    const Json disk_mode={{"returnValue",nullptr},{"out",{{"mode",2},{"nb",5},{"nbMax",17},{"bs",65536}}}};
    check(task.call("GetPreferredDiskWriteMode",Json::array({nullptr,nullptr,nullptr}),false)==disk_mode);
    check(run("const result=GetPreferredDiskWriteMode(null,null,null); return result")==disk_mode);
    rejects("return Undo_OnStateChangeEx2(0,'SDK snapshot',1,3)","PERMISSION_DENIED");
    task.access=7;
    check(run("Undo_OnStateChangeEx2(0,'SDK snapshot',1,3);return 17")==17 && undo_notices==1);
    rejects("Undo_OnStateChangeEx2(0,'SDK snapshot',1,3);while(true){}","NATIVE_TIMEOUT");
    check(undo_notices==2);
    check(run("return SetCursorContext(1,null)").is_null() && cursor_context==1);
    check(run("SetCursorContext(0,null);return 17")==17 && cursor_context==0);
    rejects("return GetSetProjectInfo_String(0,'RENDER_STATS','42437',false)","PERMISSION_DENIED");
    task.access=279;
    const auto section=task.call("SectionFromUniqueID",Json::array({0}),false);
    const Json remapped={{"returnValue",true},{"out",{{"actionCommandID",40001}}}};
    check(task.call("kbd_RunCommandThroughHooks",Json::array({section,Json{{"value",40000}},66,27,2,nullptr}),false)==remapped);
    check(run("const section=SectionFromUniqueID(0); return kbd_RunCommandThroughHooks(section,{value:40000},66,27,2,null)")==remapped);
    check(task.call("kbd_RunCommandThroughHooks",Json::array({section,40000,66,27,2,nullptr}),false)==true);
    auto needed=task.call("ResolveRenderPattern",Json::array({0,nullptr,"$track",nullptr,0}),false);
    check(needed["returnValue"]==22 && needed["out"]["targets"].is_null());
    check(run("return ResolveRenderPattern(0,null,'$track',null,22).out.targets")==Json::array({"first.wav","second.wav"}));
    const auto script=script_path.u8string();
    rejects("ExecProcess(123,500)","INVALID_ARGUMENT");
    check(run("return ExecProcess('program --version',-2)").is_null() && executed==0);
    check(task.call("AddRemoveReaScript",Json::array({true,0,script,false}),false)==0 && script_changes==0);
    confirmation=6;
    check(task.call("AddRemoveReaScript",Json::array({true,0,script,false}),false)==41001);
    check(run("return AddRemoveReaScript(false,0,"+Json(script).dump()+",true)")==1 && script_changes==2);
    check(run("return ExecProcess('program --version',-2)")=="0\ntest" && executed==1);
    expected_command=R"cmd("tool path" --label "two words")cmd";
    for (int timeout : {0,-1,250}) {
      expected_timeout=timeout;
      check(task.call("ExecProcess",Json::array({expected_command,timeout}),false)=="0\ntest");
    }
    for (int grant : {7, 133}) {
      task.access = grant;
      rejects("SendMIDIMessageToHardware(0,[144,60,64],3)", "PERMISSION_DENIED");
    }
    task.access = 135;
    rejects("SendMIDIMessageToHardware(0,[240,0,247],3)", "INVALID_ARGUMENT");
    rejects("SendMIDIMessageToHardware(1,[144,60,64],3)", "INVALID_ARGUMENT");
    check(sent_notes == 0);
    check(run("SendMIDIMessageToHardware(0,[144,60,64],3);return null").is_null() && sent_notes == 1);
    task.access |= native_midi_messages;
    check(run("SendMIDIMessageToHardware(0,[240,125,65,66,247],5);return null").is_null() && sysex_packets==1);
    task.access = 5;
    check(task.describe("CountTracks")["available"] == true);
    check(task.describe("GetTrack")["reason"] == "HOST_UNAVAILABLE");
    check(task.describe("Main_OnCommand")["reason"] == "PERMISSION_DENIED");
    check(run("return CountTracks(0);") == 3 && task.calls == 1 && task.init_ms == 0);
    check(run("return CountTracks(null)") == 3 && task.calls == 1 && task.init_ms == 0);
    auto omitted=run("const skip={omit:true}; return TimeMap2_timeToBeats(0,0.75,null,skip,null,skip)");
    check(omitted.at("returnValue")==10 && omitted.at("out")==Json{{"measuresOutOptional",2},
      {"cmlOutOptional",nullptr},{"fullbeatsOutOptional",1.5},{"cdenomOutOptional",nullptr}});
    check(run("return CountTracks(-0.0);") == 3 && task.calls == 1 && task.init_ms == 0);
    task.calls = 0;
    check(native_run(task, "return CountTracks(input);", 0) == 3 && task.calls == 1 && task.init_ms == 0);
    task.calls = 0;
    check(native_run(task, "return CountTracks(...input);", Json::array({0})) == 3 && task.calls == 1 && task.init_ms == 0);
    check(run("return /* comment */ CountTracks(0);") == 3 && task.calls == 1 && task.init_ms > 0);
    check(run("return String(3);") == "3" && task.calls == 0 && task.init_ms > 0);
    check(run("const CountTracks = () => 42; return CountTracks(0);") == 42 &&
          task.calls == 0 && task.init_ms > 0);
    check(run("return typeof r;") == "undefined" && task.calls == 0);
    rejects("return\nr.CountTracks(0);", "NATIVE_DATA");
    check(task.calls == 0 && task.init_ms > 0);
    rejects("return CountTracks(0); invalid !", "NATIVE_JS_ERROR");
    check(task.calls == 0 && task.init_ms > 0);
    task.access = 1;
    rejects("return CountTracks(0);", "PERMISSION_DENIED");
    task.access = 5;
    check(run("let a=[]; for(let i=0;i<CountTracks(0);i++) a.push(i*input.x); return {a};") ==
          Json{{"a", {0, 2, 4}}});
    check(run("return TimeMap_GetMetronomePattern(0,0,'EXTENDED',64).returnValue") == 4);
    rejects("return TimeMap_GetMetronomePattern(0,0,'SET:ABCD',64)", "PERMISSION_DENIED");
    rejects("while(true){}", "NATIVE_TIMEOUT");
    rejects("return {fn(){}}", "NATIVE_DATA");
    rejects("Main_OnCommand(1,0)", "PERMISSION_DENIED");
    rejects("return NoSuchSDKFunction()", "NATIVE_JS_ERROR");
    check(task.calls == 0 && task.init_ms > 0);
    rejects("try { const s='0123456789'.repeat(1500000);return s.normalize() } catch {} return 1", "NATIVE_JS_ERROR");
    rejects("try { function f(){f()} f() } catch {} return 1", "NATIVE_JS_ERROR");
    rejects("const a={}; a.x=a; return a", "NATIVE_DATA");
    rejects("return (async()=>42)()", "NATIVE_DATA");
    rejects("return 'a'.repeat(270000)", "NATIVE_DATA_LIMIT");
    rejects("function f(){return f()} return f()", "NATIVE_JS_ERROR");
    rejects("try { CountTracks(true) } catch {} return 0", "INVALID_ARGUMENT");
    try {
      (void)run("try { for(let i=0;i<2049;i++)CountTracks(0) } catch {} return 0");
      throw std::runtime_error("Call budget was catchable");
    } catch (const Error& e) {
      check(e.code == "NATIVE_CALL_LIMIT" || e.code == "NATIVE_TIMEOUT");
      check(task.calls <= 2048);
    }
    check(run("globalThis.test=1; return null").is_null());
    check(run("return typeof test") == "undefined");
    check(run("return [typeof fetch,typeof setTimeout,typeof std,typeof os]") ==
          Json::array({"undefined","undefined","undefined","undefined"}));
    task.cancelled = [] { return true; };
    rejects("return 42", "NATIVE_CANCELLED");
    std::cout << "Native Bridge checks passed\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
