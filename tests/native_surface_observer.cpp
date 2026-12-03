#include <reaper_plugin.h>
#include <lice/lice.h>
#include <wingui/virtwnd-skin.h>
#include "reaweb_pcm_sink.h"
#include "reaweb_pcm_source.h"
#include "reaweb_midi_endpoint.h"
#include "reaweb_native_objects.h"
#include <chrono>
#include <set>
#include <thread>
#ifdef _WIN32
#include "runtime/native_api.hpp"
#include <audioclient.h>
#include <commctrl.h>
#include <dshow.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <restartmanager.h>
#include <processsnapshot.h>
#include <psapi.h>
#include <wrl/client.h>
#include <fstream>
#else
#include <dlfcn.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <cstring>
#include <iomanip>
#include <utility>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class joystick_device;
class AudioAccessor;
class LICE_IBitmap;
class LICE_IFont;
class ProjectMarker;

#ifndef _WIN32
void start_sdk_ui_observer(const char* app, HWND (*main_window)(), HWND (*midi_editor)(),
                           void (*osc_input)(const char*,const double*));
void stop_sdk_ui_observer();
#ifdef __APPLE__
void focus_sdk_window(HWND window);
bool observe_dock_invalidations(const std::vector<HWND>& views);
void stop_dock_invalidations();
unsigned dock_invalidation_count();
unsigned dock_metal_draw_count();
#endif
#endif

namespace {
struct HostLayout {
  std::uintptr_t clearEntry, dirtyEntry, peakGeneration, trackDirty, focusEntry, lastFocus;
};

// Read-only offsets for the exact host binaries checked by native_sdk_reaper.py.
#if defined(_WIN32) && defined(_M_X64)
constexpr HostLayout hostLayout{0x718268,0x74bca4,0xf52f14,0x894a,0,0};
#elif defined(__APPLE__) && defined(__aarch64__)
constexpr HostLayout hostLayout{0x312198,0x2f2014,0xc0ea08,0x8baa,0x6ff95c,0xbf8c18};
#elif defined(__linux__) && defined(__x86_64__)
constexpr HostLayout hostLayout{0x18a210,0x1cf7a0,0xede364,0x8982,0x634550,0xeef790};
#else
constexpr HostLayout hostLayout{};
#endif

template<typename T>
bool readHost(std::uintptr_t address,T& result) {
#ifdef _WIN32
  return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),&result,sizeof(result),nullptr)!=0;
#elif defined(__APPLE__)
  mach_vm_size_t count=0;
  return mach_vm_read_overwrite(mach_task_self(),address,sizeof(result),reinterpret_cast<mach_vm_address_t>(&result),
    &count)==KERN_SUCCESS && count==sizeof(result);
#else
  iovec local{&result,sizeof(result)}, remote{reinterpret_cast<void*>(address),sizeof(result)};
  return process_vm_readv(getpid(),&local,1,&remote,1,0)==sizeof(result);
#endif
}

constexpr double paired_rex_signal=.8125;
MediaTrack* paired_rex_signal_track=nullptr;
std::function<void()> paired_rex_action;

struct Surface : IReaperControlSurface {
  Surface(FILE* output, std::string app) : log(output, std::fclose), touch_request(std::move(app)+"/sdk-touch.txt") {}
  const char* GetTypeString() override { return "SDKFOCUS"; }
  const char* GetDescString() override { return "SDK acceptance observer"; }
  const char* GetConfigString() override { return ""; }
  void SetTrackListChange() override { record("tracks",1); }
  void SetSurfaceVolume(MediaTrack* track,double value) override {
    if (track==paired_rex_signal_track && value==paired_rex_signal && paired_rex_action) {paired_rex_action();return;}
    record("volume",value);
  }
  void SetSurfacePan(MediaTrack*,double value) override { record("pan",value); }
  void SetSurfaceMute(MediaTrack*,bool value) override { record("mute",value); }
  void SetSurfaceSelected(MediaTrack*,bool value) override { record("selected",value); }
  void SetSurfaceSolo(MediaTrack*,bool value) override { record("solo",value); }
  void SetSurfaceRecArm(MediaTrack*,bool value) override { record("arm",value); }
  void SetPlayState(bool play,bool paused,bool recording) override {
    record("playstate",int(play) | int(paused)<<1 | int(recording)<<2);
  }
  void SetRepeatState(bool value) override { record("repeat",value); }
  void SetAutoMode(int mode) override { record("automation",mode); }
  void ResetCachedVolPanStates() override { record("reset",1); }
  void OnTrackSelection(MediaTrack*) override { record("trackselection",1); }
  bool GetTouchState(MediaTrack*,int parameter) override {
    if (parameter!=0) return false;
    if (auto request=std::fopen(touch_request.c_str(),"r")) {
      const bool touched=std::fgetc(request)=='1';
      std::fclose(request);
      record("touchquery",touched);
      return touched;
    }
    return false;
  }

  void record(const char* property,double value) {
    std::fprintf(log.get(),"%s %.8f\n",property,value);
    std::fflush(log.get());
  }
  std::unique_ptr<FILE, decltype(&std::fclose)> log;
  std::string touch_request;
};

std::unique_ptr<Surface> surface;
int (*registration)(const char*,void*) = nullptr;
int fixture_command = 0;
bool fixture_toggle = false;
gaccel_register_t fixture_action{};
unsigned updateHookCount=0;
bool updateHookRegistered=false;

bool fixtureEncoderRegistered=false;
constexpr char sinkTag[]={'f','s','w','r'};
unsigned fixtureSinks=0, fixtureSources=0, destroyedSinks=0;
unsigned fixtureProfileCalls=0;
std::string fixtureWave;
PCM_source* (*openFixtureSource)(const char*)=nullptr;
void* (*fixtureGetFunc)(const char*)=nullptr;

class FixtureSink final : public PCM_sink {
public:
  explicit FixtureSink(const char* path,int configByte=-1,int writeDelay=0)
    : path(path ? path : ""),configByte(configByte),writeDelay(writeDelay) { ++fixtureSinks; }
  ~FixtureSink() override {
    if (finished) log_metadata("destroyed");
    ++destroyedSinks;
  }
  void GetOutputInfoString(char* text,int capacity) override {
    if (capacity>0) {
      if (configByte<0) std::snprintf(text,capacity,"SDK fixture encoder");
      else std::snprintf(text,capacity,"SDK fixture encoder config %d",configByte);
    }
  }
  const char* GetFileName() override { return path.c_str(); }
  int GetNumChannels() override { return 1; }
  double GetLength() override { return 0; }
  INT64 GetFileSize() override { return 0; }
  bool WantMIDI() override { return true; }
  void WriteMIDI(MIDI_eventlist* events,int,double rate) override {
    int cursor=0;
    const auto* event=events->EnumItems(&cursor);
    if (!event) return;
    if (auto file=std::fopen(path.c_str(),"ab")) {
      if (quant && quant->doquant) {
        const int grid=static_cast<int>(quant->quantamt*rate/2.0);
        const int offset=grid ? event->frame_offset/grid*grid : event->frame_offset;
        std::fprintf(file,"quant %d %d %d %d %d %d %d\n",offset,static_cast<signed char>(quant->movemode),
          quant->sizemode,quant->quantstrength,quant->swingamt,quant->range_min,quant->range_max);
      } else std::fprintf(file,"raw %d\n",event->frame_offset);
      std::fclose(file);
    }
  }
  void WriteDoubles(ReaSample** samples,int frames,int channels,int offset,int spacing) override {
    if (!writeDelay) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(writeDelay));
    if (auto file=std::fopen(path.c_str(),"ab")) {
      std::fprintf(file,"%d %d %.3f %.3f\n",frames,channels,samples[0][offset],samples[0][offset+spacing*(frames-1)]);
      std::fclose(file);
    }
  }
  int Extended(int operation,void* out,void* data,void* source_hint) override {
    if (operation==PCM_SINK_EXT_GIVE_TRACK_HINT) {
      const auto get=reinterpret_cast<bool(*)(MediaTrack*,char*,int)>(fixtureGetFunc("GetTrackName"));
      char name[128]{};
      if (!get || !out || !get(static_cast<MediaTrack*>(out),name,sizeof(name)) || data) return 0;
      auto source=static_cast<PCM_source*>(source_hint);
      if (auto file=std::fopen(path.c_str(),"ab")) {
        std::fprintf(file,"%s|%d\n",name,source ? source->GetNumChannels() : 0);
        std::fclose(file);
        return 37;
      }
      return 0;
    }
    if (operation==PCM_SINK_EXT_DONE) {
      finished=true;
      metadata=static_cast<char**>(data);
      log_metadata(out && IsWindow(static_cast<HWND>(out)) ? "finished window" : "finished null");
      return 1;
    }
    if (operation==PCM_SINK_EXT_SETQUANT) {
      quant=static_cast<midi_quantize_mode_t*>(out);
      return 1;
    }
    if (operation!=PCM_SINK_EXT_CREATESOURCE || !out || !openFixtureSource) return 0;
    auto source=openFixtureSource(fixtureWave.c_str());
    *static_cast<PCM_source**>(out)=source;
    if (source) ++fixtureSources;
    return source!=nullptr;
  }
private:
  void log_metadata(const char* operation) const {
    if (auto file=std::fopen(path.c_str(),"ab")) {
      std::fputs(operation,file);
      for (auto entry=metadata; entry && *entry; ++entry) std::fprintf(file,"|%s",*entry);
      std::fputc('\n',file);
      std::fclose(file);
    }
  }
  std::string path;
  int configByte;
  int writeDelay;
  const midi_quantize_mode_t* quant=nullptr;
  char** metadata=nullptr;
  bool finished=false;
};

#ifdef _WIN32
bool auditRenderDiagnostic(const char* path);
#endif

pcmsink_register_t fixtureEncoder{
  [](const char** desc) {
    if (desc) *desc="ReaWeb SDK derived source fixture";
    unsigned int tag;
    std::memcpy(&tag,sinkTag,sizeof(tag));
    return tag;
  },
  [](const void* cfg,int size) -> const char* {
    return cfg && size>=4 && !std::memcmp(cfg,sinkTag,4) ? "rwfixture" : nullptr;
  },
  [](const void*,int,HWND) -> HWND { return nullptr; },
  [](const char* path,void* cfg,int size,int channels,int rate,bool peaks) -> PCM_sink* {
    if (!cfg || size<4 || std::memcmp(cfg,sinkTag,4)) return nullptr;
    if (size==6 && static_cast<const unsigned char*>(cfg)[5]==29) {
      ++fixtureProfileCalls;
      const auto create=reinterpret_cast<PCM_sink*(*)(const char*,const char*,int,int,int,bool)>(fixtureGetFunc("PCM_Sink_Create"));
      return create && path ? create(path,"evaw",4,channels,rate,peaks) : nullptr;
    }
#ifdef _WIN32
    if (auditRenderDiagnostic(path)) return nullptr;
#endif
    auto sink=new FixtureSink(path,size>4 ? static_cast<const unsigned char*>(cfg)[4] : -1);
    const std::string_view filename=path ? path : "";
    if (filename.find("track-hint-source-") != filename.npos || filename.find("track-hint-only-") != filename.npos) {
      const auto declare=reinterpret_cast<ReaWeb_DeclareSinkTrackHintFn>(fixtureGetFunc("ReaWeb_DeclareSinkTrackHint"));
      if (declare) {
        const int contract=filename.find("track-hint-source-")!=filename.npos ?
          REAWEB_SINK_TRACK_HINT_SYNC_SOURCE_V1 : REAWEB_SINK_TRACK_HINT_SYNC_V1;
        declare(static_cast<PCM_sink*>(sink),contract);
      }
    }
    return sink;
  }
};

#ifdef _WIN32
constexpr char namedSection[]="ReaWeb SDK Named Section";
KbdSectionInfo namedActions{};
KbdCmd namedAction{};
unsigned namedBridgeMenus=0, namedReferenceMenus=0;
unsigned auditContextMenuCalls=0;

void observeNamedMenu(const char* id,void* menu,int flag) {
  if (!id || flag!=0) return;
  if (std::strstr(id,"_namedsection")) ++namedBridgeMenus;
  if (std::strstr(id,"sdk_fixture_named_direct_")) ++namedReferenceMenus;
  if (menu && std::strstr(id,"audit-context-")) {
    if (AppendMenuA(static_cast<HMENU>(menu),MF_STRING,40001,"SDK context menu command"))
      ++auditContextMenuCalls;
  }
}

UINT customizeMenuCommand(HMENU menu,int depth=0) {
  if (!menu || depth>8) return 0;
  for (int i=0,count=GetMenuItemCount(menu);i<count;++i) {
    if (auto child=GetSubMenu(menu,i)) {
      if (auto command=customizeMenuCommand(child,depth+1)) return command;
      continue;
    }
    char label[256]{};
    GetMenuStringA(menu,i,label,sizeof(label),MF_BYPOSITION);
    std::string name;
    for (unsigned char c:label) if (c && c!='&') name+=static_cast<char>(std::tolower(c));
    if (name.find("menu")==name.npos || name.find("toolbar")==name.npos ||
        (name.find("customiz")==name.npos && name.find("edit")==name.npos)) continue;
    const auto id=GetMenuItemID(menu,i);
    if (id && id!=UINT(-1)) return id;
  }
  return 0;
}
constexpr char renderFixtureTag[]="w14r";
#ifdef _WIN32
LRESULT CALLBACK renderFixtureConfigProc(HWND window,UINT message,WPARAM size,LPARAM data) {
  if (message==WM_USER+1024) {
    if (size) *reinterpret_cast<int*>(size)=4;
    if (data) std::memcpy(reinterpret_cast<void*>(data),renderFixtureTag,4);
    return 0;
  }
  return DefWindowProcW(window,message,size,data);
}
#endif
pcmsink_register_ext_t renderFixtureEncoder{
  {
    [](const char** description) {
      if (description) *description="SDK41 render diagnostic fixture";
      return REAPER_FOURCC('r','4','1','w');
    },
    [](const void* cfg,int size) -> const char* {
      return cfg && size>=4 && !std::memcmp(cfg,renderFixtureTag,4) ? "rwdiagnostic" : nullptr;
    },
    [](const void* cfg,int size,HWND parent) -> HWND {
#ifdef _WIN32
      if (!cfg || size<4 || std::memcmp(cfg,renderFixtureTag,4)) return nullptr;
      const auto module=GetModuleHandleW(nullptr);
      const auto window=CreateWindowExW(0,L"STATIC",L"",parent ? WS_CHILD : WS_POPUP,
        0,0,1,1,parent,nullptr,module,nullptr);
      if (window) SetWindowLongPtrW(window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&renderFixtureConfigProc));
      return window;
#else
      return nullptr;
#endif
    },
    [](const char* path,void* cfg,int size,int,int,bool) -> PCM_sink* {
      if (cfg && size>=4 && !std::memcmp(cfg,renderFixtureTag,4)) auditRenderDiagnostic(path);
      return nullptr;
    },
  },
  [](int call,void* config,void* configSize,void* output) {
    if (!config || reinterpret_cast<INT_PTR>(configSize)<4 || std::memcmp(config,renderFixtureTag,4)) return 0;
    if (call==PCMSINKEXT_GETFORMATDESC && output) {
      constexpr char description[]="Regression fixture audio";
      std::memcpy(output,description,sizeof(description));
      return 1;
    }
    if (call==PCMSINKEXT_GETFORMATSTREAMDESC && output) {
      *static_cast<int*>(output)=2;
      return 1;
    }
    if (call==PCMSINKEXT_GETFORMATBITDEPTH) return 16;
    return 0;
  },
  {}
};
constexpr char fixturePeakType[]="REAWEB_PEAK_TEXT";
constexpr char fixtureMirrorPeakType[]="REAWEB_PEAK_MAX_ONLY";
constexpr char fixtureSyncContextType[]="REAWEB_SYNC_CONTEXT";
constexpr char fixtureSliceType[]="REAWEB_OWNED_SLICES";
unsigned syncContextFactories=0, syncContextReads=0;
unsigned fixtureParentsDestroyed=0,fixtureSlicesCreated=0,fixtureSlicesDestroyed=0;
void* (*fixtureHostFunction)(const char*)=nullptr;
class FixturePeakSource : public PCM_source {
public:
  explicit FixturePeakSource(bool maximaOnly=false) : maximaOnly(maximaOnly) {}
private:
  const bool maximaOnly;
  PCM_source* Duplicate() override { return new FixturePeakSource(maximaOnly); }
  bool IsAvailable() override { return true; }
  const char* GetType() override { return maximaOnly ? fixtureMirrorPeakType : fixturePeakType; }
  bool SetFileName(const char*) override { return false; }
  int GetNumChannels() override { return 1; }
  double GetSampleRate() override { return 48000; }
  double GetLength() override { return 1; }
  int PropertiesWindow(HWND) override { return 0; }
  void GetSamples(PCM_source_transfer_t* block) override { block->samples_out=0; }
  void GetPeakInfo(PCM_source_peaktransfer_t* block) override {
    if (block->nchpeaks!=1 || !block->peaks || block->numpeak_points<8) return;
    if (maximaOnly) {
      if (block->start_time>=1) return;
      constexpr ReaSample maxima[]{.125,.75,.5,.25,1,.375,.625,.25};
      std::copy_n(maxima,8,block->peaks);
      if (block->start_time>=.5) block->peaks[0]=-.125;
      block->peaks_out=8;
      return;
    }
    block->peaks_out=8;
    std::fill_n(block->peaks,8,0.25);
    if (block->extra_requested_data_type2==PEAKINFO_EXTRADATA_MIDITEXT && block->extra_requested_data2) {
      std::memcpy(block->extra_requested_data2,"Second!\0",8);
      block->extra_requested_data_out2=8;
    }
  }
  void SaveState(ProjectStateContext*) override {}
  int LoadState(const char*,ProjectStateContext*) override { return 0; }
  void Peaks_Clear(bool) override {}
  int PeaksBuild_Begin() override { return 0; }
  int PeaksBuild_Run() override { return 0; }
  void PeaksBuild_Finish() override {}
protected:
  int Extended(int operation,void* output,void* size,void* extra) override {
    if (operation==PCM_SOURCE_EXT_ENUMSLICES && output) {
      if (extra) *static_cast<double*>(extra)=120;
      if (!size) return 2;
      const auto index=*static_cast<int*>(output);
      auto& slice=*static_cast<REAPER_slice*>(size);
      if (index<0 || index>=2 || !(slice.flag&1)) return 0;
      slice.m_beatSnapOffset=index*.25;
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_SETITEMCONTEXT) {
      if (bool(output)!=bool(size)) return 0;
      contextItem=static_cast<MediaItem*>(output);
      contextTake=static_cast<MediaItem_Take*>(size);
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_GETITEMCONTEXT) {
      if (output) *static_cast<MediaItem**>(output)=contextItem;
      if (size) *static_cast<MediaItem_Take**>(size)=contextTake;
      return contextItem ? 1 : 0;
    }
    if (operation==PCM_SOURCE_EXT_ISOPENEDITOR) {
      if (size) *static_cast<int*>(size)=editorStatus ? 5 : 0;
      const int status=editorStatus;
      if (reinterpret_cast<intptr_t>(output)==1) editorStatus=0;
      return status;
    }
    if (operation==PCM_SOURCE_EXT_GETSUGGESTEDTEXT && output) {
      static const char label[]="Fixture suggested source label";
      *static_cast<char**>(output)=const_cast<char*>(label);
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_GETNOTATIONSETTINGS && reinterpret_cast<intptr_t>(output)==1 && size) {
      *static_cast<int*>(size)=-2;
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_GETNOTATIONSETTINGS && reinterpret_cast<intptr_t>(output)==2 && size && extra) {
      *static_cast<unsigned char*>(size)=0;
      *static_cast<unsigned char*>(extra)=0xa5;
      return 1;
    }
    if (operation!=PCM_SOURCE_EXT_GETLAPPING || !output) return 0;
    const auto capacity=reinterpret_cast<intptr_t>(size);
    constexpr ReaSample data[]={-.5,.25,.75,-.125};
    if (capacity<1) return 0;
    const auto count=std::min<intptr_t>(std::size(data),capacity);
    std::copy_n(data,count,static_cast<ReaSample*>(output));
    return static_cast<int>(count);
  }
  int editorStatus=2;
  MediaItem* contextItem=nullptr;
  MediaItem_Take* contextTake=nullptr;
};
class FixtureSyncContextSource final : public FixturePeakSource {
  PCM_source* Duplicate() override { return new FixtureSyncContextSource; }
  const char* GetType() override { return fixtureSyncContextType; }
  int Extended(int operation,void* item,void* take,void* extra) override {
    if (operation==PCM_SOURCE_EXT_GETITEMCONTEXT) return 0;
    if (operation!=PCM_SOURCE_EXT_SETITEMCONTEXT) return FixturePeakSource::Extended(operation,item,take,extra);
    const auto owner=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(fixtureHostFunction("GetMediaItemTake_Item"));
    if (!item || !take || extra || !owner || owner(static_cast<MediaItem_Take*>(take))!=item) return 0;
    ++syncContextReads;
    return 1;
  }
};
class FixtureSliceDecoder final : public FixturePeakSource {
public:
  explicit FixtureSliceDecoder(int index) : index_(index) { ++fixtureSlicesCreated; }
  ~FixtureSliceDecoder() override { ++fixtureSlicesDestroyed; }
private:
  const char* GetType() override { return "REAWEB_SLICE_DECODER"; }
  PCM_source* Duplicate() override { return new FixtureSliceDecoder(index_); }
  void GetSamples(PCM_source_transfer_t* block) override {
    if (block->nch!=1 || block->samplerate!=48000 || !block->samples) return;
    block->samples_out=block->length;
    std::fill_n(block->samples,block->length,0.125+0.25*index_);
  }
  int index_;
};
class FixtureOwnedSlices final : public FixturePeakSource {
public:
  ~FixtureOwnedSlices() override { ++fixtureParentsDestroyed; }
private:
  const char* GetType() override { return fixtureSliceType; }
  PCM_source* Duplicate() override { return new FixtureOwnedSlices; }
  int Extended(int operation,void* index,void* result,void* bpm) override {
    if (operation!=PCM_SOURCE_EXT_ENUMSLICES || !index) return 0;
    if (bpm) *static_cast<double*>(bpm)=120;
    if (!result) return 2;
    auto& slice=*static_cast<REAPER_slice*>(result);
    const auto i=*static_cast<int*>(index);
    if (i<0 || i>=2) return 0;
    slice.m_beatSnapOffset=i*.25;
    if (!(slice.flag&1)) slice.m_sliceSrc=new FixtureSliceDecoder(i);
    return 1;
  }
};

struct SliceClockEvidence {
  struct Block { double time,absolute,bpm; };
  std::atomic<unsigned> blocks{},positions{},stops{},endPlay{},slices{};
  std::atomic<double> requested{120};
  std::array<Block,256> samples{};
};

struct FixtureVoiceState { std::atomic<unsigned> mask{3}; };

class FixtureVoicePair final : public FixturePeakSource {
public:
  explicit FixtureVoicePair(std::shared_ptr<FixtureVoiceState> state) : state(std::move(state)) {}
private:
  std::shared_ptr<FixtureVoiceState> state;
  PCM_source* Duplicate() override { return new FixtureVoicePair(state); }
  const char* GetType() override { return "REAWEB_VOICE_FIXTURE"; }
  int GetNumChannels() override { return 2; }
  double GetLength() override { return 6; }
  void GetSamples(PCM_source_transfer_t* block) override {
    const auto active=state->mask.load(std::memory_order_acquire);
    for (int frame=0;frame<block->length;++frame) {
      const auto sample=.05*std::sin(2764.601535159018*(block->time_s+frame/block->samplerate));
      for (int channel=0;channel<block->nch;++channel)
        block->samples[frame*block->nch+channel]=channel<2 && (active&(1u<<channel)) ? sample : 0;
    }
    block->samples_out=block->length;
  }
};

class FixtureClockSlices final : public FixturePeakSource {
public:
  explicit FixtureClockSlices(std::shared_ptr<SliceClockEvidence> clock) : clock_(std::move(clock)) {}
  PCM_source* Duplicate() override { return new FixtureClockSlices(clock_); }
  const char* GetType() override { return "REAWEB_CLOCK_SLICES"; }
  double GetLength() override { return 4; }
  double GetLengthBeats() override { return 8; }
  void GetSamples(PCM_source_transfer_t* block) override {
    const auto slot=clock_->blocks.fetch_add(1,std::memory_order_relaxed);
    if (slot<clock_->samples.size()) clock_->samples[slot]={block->time_s,block->absolute_time_s,block->force_bpm};
    if (!block->samples || block->nch<=0 || block->samplerate<=0 || block->length<=0) return;
    for (int frame=0;frame<block->length;++frame) {
      const auto t=block->time_s+frame/block->samplerate;
      const auto phase=t/.5-std::floor(t/.5);
      const ReaSample sample=phase<.04 ? .125*std::sin(t*2*3.141592653589793*600) : 0;
      std::fill_n(block->samples+static_cast<std::size_t>(frame)*block->nch,block->nch,sample);
    }
    block->samples_out=block->length;
  }
  int Extended(int operation,void* first,void* second,void* third) override {
    if (operation==PCM_SOURCE_EXT_SETPREVIEWTEMPO && first) {
      clock_->requested.store(*static_cast<double*>(first));
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS) {
      if (first) ++clock_->positions;
      else ++clock_->stops;
      return 1;
    }
    if (operation==PCM_SOURCE_EXT_ENDPLAYNOTIFY) { ++clock_->endPlay; return 1; }
    if (operation==PCM_SOURCE_EXT_GETSOURCETEMPO) {
      if (first) *static_cast<double*>(first)=120;
      if (third) *static_cast<double*>(third)=clock_->requested.load();
      return 1;
    }
    if (operation!=PCM_SOURCE_EXT_ENUMSLICES || !first) return 0;
    ++clock_->slices;
    if (third) *static_cast<double*>(third)=120;
    if (!second) return 2;
    const auto index=*static_cast<int*>(first);
    if (index<0 || index>=2) return 0;
    auto& slice=*static_cast<REAPER_slice*>(second);
    slice.m_beatSnapOffset=index*.5;
    if (!(slice.flag&1)) slice.m_sliceSrc=new FixtureSliceDecoder(index);
    return 1;
  }
private:
  std::shared_ptr<SliceClockEvidence> clock_;
};

std::shared_ptr<SliceClockEvidence> fixtureSliceClock;
uint64_t fixturePcmRevision=1;
bool fixturePcmAba=false;
bool fixturePcmTailAba=false;
std::atomic<int> fixturePcmLiveDecoders{};
std::string fixturePeakSnapshotPath;
class FixtureWavePath final : public FixturePeakSource {
public:
  const char* GetType() override {return "WAVE";}
  const char* GetFileName() override {return fixturePeakSnapshotPath.c_str();}
  int GetNumChannels() override {return 8;}
  double GetLength() override {return 24;}
};
class FixtureRevisionedPcm final : public FixturePeakSource {
public:
  static constexpr int short_frames=1149731;
  explicit FixtureRevisionedPcm(bool long_source=false,bool short_tail=false,bool triple=false,bool decoder=false)
    : long_source(long_source),short_tail(short_tail),triple(triple),decoder(decoder) {
    if (decoder) ++fixturePcmLiveDecoders;
  }
  ~FixtureRevisionedPcm() override {if (decoder) --fixturePcmLiveDecoders;}
  PCM_source* Duplicate() override {return new FixtureRevisionedPcm(long_source,short_tail,triple,true);}
  const char* GetType() override {
    return triple ? "REAWEB_SEGMENTED_THREE_PCM" : short_tail ? "REAWEB_SEGMENTED_TAIL_PCM" :
      long_source ? "REAWEB_SEGMENTED_PCM" : "REAWEB_REVISIONED_PCM";
  }
  double GetLength() override {return triple ? 46 : long_source ? 24 : 2;}
  int GetNumChannels() override {return long_source ? 8 : 1;}
  void GetSamples(PCM_source_transfer_t* block) override {
    if (block->nch!=GetNumChannels() || !block->samples) return;
    if (long_source) {
      const auto start=static_cast<int>(std::llround(block->time_s*48000));
      const int count=short_tail ? std::clamp(short_frames-start,0,block->length) : block->length;
      const bool final_read=short_tail && count>0 && start+count==short_frames;
      const bool tail_aba=final_read && std::exchange(fixturePcmTailAba,false);
      const bool aba=std::exchange(fixturePcmAba,false) || tail_aba;
      constexpr int seam=(8*1024*1024)/8;
      for (int i=0;i<count;++i) {
        if (aba && i==count/2) ++fixturePcmRevision;
        const auto frame=start+i;
        for (int ch=0;ch<8;++ch) {
          const auto wave=(frame%48000<24000 ? -.015 : .02)*(ch+1);
          const auto pulse=frame==seam-1 || (triple && frame==2*seam-1) ? -.97 :
            frame==seam || (triple && frame==2*seam) ? .99 : 0.;
          block->samples[i*8+ch]=pulse!=0 ? pulse : wave+(fixturePcmRevision%2 ? 0. : .2);
        }
      }
      if (aba) ++fixturePcmRevision;
      block->samples_out=count;
      return;
    }
    const auto value=[] {return fixturePcmRevision%2 ? -.25 : .5;};
    if (fixturePcmAba && block->length>=2) {
      fixturePcmAba=false;
      const int split=block->length/2;
      std::fill_n(block->samples,split,value());
      ++fixturePcmRevision;
      std::fill_n(block->samples+split,block->length-split,value());
      ++fixturePcmRevision;
    } else std::fill_n(block->samples,block->length,value());
    block->samples_out=block->length;
  }
  int Extended(int selector,void* p,void* b,void* c) override {
    if (selector==PCM_SOURCE_EXT_GETHASH && p) {
      *static_cast<uint64_t*>(p)=fixturePcmRevision%2;
      return 1;
    }
    if (selector==REAWEB_SOURCE_EXT_CONTENT_REVISION && p) {
      *static_cast<uint64_t*>(p)=fixturePcmRevision;
      return 1;
    }
    return FixturePeakSource::Extended(selector,p,b,c);
  }
private:
  const bool long_source,short_tail,triple,decoder;
};
#ifdef _WIN32
std::uint32_t fixtureAuditionQueries=0;
std::uint32_t fixtureAuditionAcknowledged=0;
std::uint32_t fixtureAuditionDestroyed=0;
std::atomic<std::uint64_t> fixtureAuditionFinished{};
std::atomic<int> fixtureAuditionHeldPitch{-1};
bool fixtureAuditionQueryHeld=false;
struct FixturePrivateBytes {
  std::atomic<bool> stop{false};
  std::thread sampler;
  std::size_t first=0,peak=0,last=0,samples=0;
  static std::size_t current() {
    PROCESS_MEMORY_COUNTERS_EX data{};
    data.cb=sizeof(data);
    return K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&data),data.cb)
      ? data.PrivateUsage : 0;
  }
  bool start() {
    if (sampler.joinable() || !(first=current())) return false;
    stop=false;
    peak=first;
    samples=0;
    sampler=std::thread([this] {
      while (!stop.load(std::memory_order_relaxed)) {
        if (const auto bytes=current()) {peak=std::max(peak,bytes);++samples;}
        Sleep(1);
      }
    });
    return true;
  }
  void finish() {
    stop=true;
    if (sampler.joinable()) sampler.join();
    last=current();
    peak=std::max(peak,last);
  }
  ~FixturePrivateBytes() {finish();}
} fixturePrivateBytes;
class FixtureMidiPreview : public FixturePeakSource {
public:
  explicit FixtureMidiPreview(bool retains=false,bool completes=false) : retains(retains),completes(completes) {
    InitializeCriticalSection(&preview.cs);
  }
  ~FixtureMidiPreview() override {
    stop();
    if (completes) ++fixtureAuditionDestroyed;
    DeleteCriticalSection(&preview.cs);
  }
  PCM_source* Duplicate() override {return new FixtureMidiPreview(retains,completes);}
  const char* GetType() override {return completes ? "REAWEB_SHOW_COMPLETE" : retains ? "REAWEB_SHOW_RETAIN" : "REAWEB_SHOW_COPY";}
  double GetLength() override {return 8;}
  void GetSamples(PCM_source_transfer_t* block) override {
    if (block->nch<1 || !block->samples || block->samplerate<=0) return;
    if (completes && block->time_s>=.60 && audition_pitch!=fixtureAuditionHeldPitch.load(std::memory_order_relaxed) &&
        retained.exchange(nullptr)) {
      completed.store(generation,std::memory_order_release);
      fixtureAuditionFinished.store(generation,std::memory_order_release);
    }
    const auto pitch=retains && block->time_s>=.18 ? first_pitch(retained.load()) : -1;
    const auto hz=retains ? (pitch>=0 ? 440*std::pow(2.,(pitch-69)/12.) : 0) : frequency;
    for (int i=0;i<block->length;++i) {
      const double t=block->time_s+i/block->samplerate;
      const auto value=.15*std::sin(6.283185307179586*hz*t);
      std::fill_n(block->samples+i*block->nch,block->nch,value);
    }
    block->samples_out=block->length;
  }
  int Extended(int operation,void* input,void* arg2,void* arg3) override {
    if (completes && operation==REAWEB_SOURCE_EXT_AUDITION_COMPLETION && input) {
      ++fixtureAuditionQueries;
      if (fixtureAuditionQueryHeld) return 0;
      *static_cast<uint64_t*>(input)=completed.load(std::memory_order_acquire);
      if (*static_cast<uint64_t*>(input)==generation && generation!=0) ++fixtureAuditionAcknowledged;
      return *static_cast<uint64_t*>(input)>0;
    }
    if (operation!=PCM_SOURCE_EXT_SHOWMIDIPREVIEW) return FixturePeakSource::Extended(operation,input,arg2,arg3);
    if (!input && playing && retains && defer_stop) {defer_stop=false;return 0;}
    stop();
    if (!input) return 1;
    auto* list=static_cast<MIDI_eventlist*>(input);
    if (retains) {
      if (completes && !arg2) return 0;
      if (completes) generation=*static_cast<const uint64_t*>(arg2);
      audition_pitch=first_pitch(list);
      retained=list;
      defer_stop=true;
      return start();
    }
    const auto pitch=first_pitch(list);
    if (pitch<0) return 0;
    frequency=440*std::pow(2.,(pitch-69)/12.);
    return start();
  }
private:
  static int first_pitch(MIDI_eventlist* list) {
    if (!list) return -1;
    for (int cursor=0;cursor<list->GetSize();) {
      const auto* event=list->EnumItems(&cursor);
      if (!event) break;
      if (event->size==3 && (event->midi_message[0]&0xf0)==0x90 && event->midi_message[2]>0)
        return event->midi_message[1];
    }
    return -1;
  }
  int start() {
    const auto current=reinterpret_cast<ReaProject*(*)(int,char*,int)>(fixtureHostFunction("EnumProjects"));
    const auto track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(fixtureHostFunction("GetTrack"));
    const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(fixtureHostFunction("PlayTrackPreview2Ex"));
    project=current ? current(-1,nullptr,0) : nullptr;
    if (!project || !track || !play) return 0;
    preview.preview_track=track(project,1);
    if (!preview.preview_track) return 0;
    preview.src=this;
    preview.m_out_chan=-1;
    preview.curpos=0;
    preview.volume=1;
    playing=play(project,&preview,0,0)>0;
    return playing;
  }
  void stop() {
    if (!playing) return;
    const auto fn=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(fixtureHostFunction("StopTrackPreview2"));
    if (fn) fn(project,&preview);
    playing=false;
    retained=nullptr;
  }
  preview_register_t preview{};
  ReaProject* project=nullptr;
  double frequency=440;
  bool playing=false;
  const bool retains;
  const bool completes;
  bool defer_stop=false;
  int audition_pitch=-1;
  std::atomic<MIDI_eventlist*> retained{nullptr};
  std::atomic<uint64_t> completed{0};
  uint64_t generation=0;
};
std::unique_ptr<MIDI_eventlist,void(*)(MIDI_eventlist*)> directRetainedEvents{nullptr,nullptr};
std::unique_ptr<FixtureMidiPreview> directMidiPreview;
#endif
pcmsrc_register_t fixturePeakSource{
  [](const char* type,int priority) -> PCM_source* {
    if (priority!=0 || !type) return nullptr;
    if (!std::strcmp(type,fixturePeakType)) return new FixturePeakSource;
    if (!std::strcmp(type,fixtureMirrorPeakType)) return new FixturePeakSource(true);
    if (!std::strcmp(type,"REAWEB_REVISIONED_PCM")) return new FixtureRevisionedPcm;
    if (!std::strcmp(type,"REAWEB_SEGMENTED_PCM")) return new FixtureRevisionedPcm(true);
    if (!std::strcmp(type,"REAWEB_SEGMENTED_TAIL_PCM")) return new FixtureRevisionedPcm(true,true);
    if (!std::strcmp(type,"REAWEB_SEGMENTED_THREE_PCM")) return new FixtureRevisionedPcm(true,false,true);
    if (!std::strcmp(type,"REAWEB_WAVE_PATH")) return new FixtureWavePath;
#ifdef _WIN32
    if (!std::strcmp(type,"REAWEB_SHOW_COPY") || !std::strcmp(type,"REAWEB_SHOW_UNDECLARED") ||
        !std::strcmp(type,"REAWEB_SHOW_RETAIN") || !std::strcmp(type,"REAWEB_SHOW_COMPLETE")) {
      const bool complete=!std::strcmp(type,"REAWEB_SHOW_COMPLETE");
      const bool retain=complete || !std::strcmp(type,"REAWEB_SHOW_RETAIN");
      auto* source=new FixtureMidiPreview(retain,complete);
      if (std::strcmp(type,"REAWEB_SHOW_UNDECLARED") && fixtureHostFunction) {
        const auto declare=reinterpret_cast<ReaWeb_DeclareSourceMidiPreviewFn>(fixtureHostFunction("ReaWeb_DeclareSourceMidiPreview"));
        if (declare) declare(source,complete ? REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1 :
          retain ? REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1 : REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1);
      }
      return source;
    }
#endif
    if (!std::strcmp(type,fixtureSliceType) || !std::strcmp(type,"REAWEB_UNDECLARED_SLICES")) {
      auto* source=new FixtureOwnedSlices;
      if (!std::strcmp(type,fixtureSliceType) && fixtureHostFunction) {
        const auto declare=reinterpret_cast<ReaWeb_DeclareSourceSlicesFn>(fixtureHostFunction("ReaWeb_DeclareSourceSlices"));
        if (declare) declare(source,REAWEB_SOURCE_SLICES_OWNED_V1);
      }
      return source;
    }
    if (std::strcmp(type,fixtureSyncContextType) || !fixtureHostFunction) return nullptr;
    auto* source=new FixtureSyncContextSource;
    if (++syncContextFactories%2==1) {
      const auto declare=reinterpret_cast<ReaWeb_DeclareSourceItemContextFn>(
        fixtureHostFunction("ReaWeb_DeclareSourceItemContext"));
      if (declare) declare(source,REAWEB_SOURCE_ITEM_CONTEXT_SYNC_V1);
    }
    return source;
  },
  [](const char*,int) -> PCM_source* { return nullptr; },
  [](int,const char**) -> const char* { return nullptr; }
};
bool renderFixtureRegistered=false, namedSectionRegistered=false, fixturePeakRegistered=false;
bool saveTraceRegistered=false;
std::string saveTraceDirectory;
std::string auditSaveGate;
std::string auditScriptGate;
std::string auditDiagnosticDirectory;
UINT_PTR auditContextTimer=0;
std::function<void()> auditContextWork;

bool scheduleAuditContext(std::function<void()> work,UINT delay=15) {
  if (auditContextTimer) return false;
  auditContextWork=std::move(work);
  auditContextTimer=SetTimer(nullptr,0,delay,[](HWND,UINT,UINT_PTR timer,DWORD) {
    KillTimer(nullptr,timer);
    auditContextTimer=0;
    auto scheduled=std::exchange(auditContextWork,{});
    scheduled();
  });
  if (!auditContextTimer) auditContextWork={};
  return auditContextTimer!=0;
}

bool pumpAuditContext(const std::string& base,const char* ready) {
  std::ofstream(base+"-ready.txt",std::ios::trunc) << ready;
  const auto deadline=GetTickCount64()+4500;
  while (GetTickCount64()<deadline) {
    if (std::ifstream(base+"-done.txt")) return true;
    MSG msg{};
    if (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
      if (msg.message==WM_QUIT) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return false;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    } else MsgWaitForMultipleObjectsEx(0,nullptr,15,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
  }
  return false;
}
void auditScriptDiagnostic() {
  if (auditScriptGate.empty()) return;
  const auto gate=std::exchange(auditScriptGate,{});
  std::ofstream(gate+"-hook.txt",std::ios::trunc) << "script callback";
  if (gate.find("-direct")!=gate.npos) {
    if (const auto error=reinterpret_cast<void(*)(const char*)>(fixtureHostFunction("ReaScriptError")))
      error("SDK audit native script diagnostic");
  } else {
    const bool completed=pumpAuditContext(gate,"active");
    std::ofstream(gate+"-closed.txt",std::ios::trunc) << completed;
  }
}
void* auditScriptVararg(void**,int count) {
  if (!count) auditScriptDiagnostic();
  return nullptr;
}
char auditScriptDefinition[]="void\0\0\0Runs the isolated SDK script diagnostic callback.";
bool auditRenderDiagnostic(const char* path) {
  if (!path || auditDiagnosticDirectory.empty()) return false;
  const std::string_view filename(path);
  const auto position=filename.rfind("sdk-audit-render-");
  if (position==filename.npos) return false;
  const auto name=filename.substr(position);
  const auto gate=auditDiagnosticDirectory+std::string(name.substr(0,name.find('.')));
  std::ofstream(gate+"-sink.txt",std::ios::trunc) << "creating";
  if (name.find("-direct")!=name.npos) {
    using Error=void(*)(const char*);
    if (const auto error=reinterpret_cast<Error>(fixtureGetFunc("SetRenderLastError"))) {
      error("SDK audit native render diagnostic");
      std::ofstream(gate+"-setter.txt",std::ios::trunc) << "called";
    }
  } else {
    const auto main=reinterpret_cast<HWND(*)()>(fixtureGetFunc("GetMainHwnd"));
    const bool onMain=main && GetWindowThreadProcessId(main(),nullptr)==GetCurrentThreadId();
    const bool completed=onMain && pumpAuditContext(gate,"active");
    if (!onMain) std::ofstream(gate+"-ready.txt",std::ios::trunc) << "render worker";
    std::ofstream(gate+"-closed.txt",std::ios::trunc) << completed;
  }
  return true;
}
void traceSave(const char* event,int value,INT64 size=0) {
  char stage[32]{};
  const auto marker=std::fopen((saveTraceDirectory+"sdk-save-stage.txt").c_str(),"r");
  if (!marker) return;
  const bool read=std::fscanf(marker,"%31s",stage)==1;
  std::fclose(marker);
  if (!read) return;
  if (const auto log=std::fopen((saveTraceDirectory+"sdk-save-trace.txt").c_str(),"a")) {
    std::fprintf(log,"%s %s %d %lld\n",stage,event,value,static_cast<long long>(size));
    std::fclose(log);
  }
}
bool traceSaveAction(int command,int) {
  if (command==40026 || command==40022) traceSave("pre",command);
  return false;
}
void traceSavePostAction(int command,int) {
  if (command==40026 || command==40022) traceSave("post",command);
}
std::string auditLoadGate;
project_config_extension_t saveTraceConfig{
  [](const char* line,ProjectStateContext*,bool undo,project_config_extension_t*) {
    if (undo || auditLoadGate.empty() || std::strcmp(line+std::strspn(line," \t"),"REAWEB_SDK_AUDIT_LOAD 1")) return false;
    const auto gate=std::exchange(auditLoadGate,{});
    const auto current=reinterpret_cast<ReaProject*(*)()>(fixtureHostFunction("GetCurrentProjectInLoadSave"));
    const auto project=current ? current() : nullptr;
    const bool completed=pumpAuditContext(gate,project ? "active" : "missing");
    std::ofstream(gate+"-closed.txt",std::ios::trunc) << completed;
    return true;
  },
  [](ProjectStateContext* context,bool undo,project_config_extension_t*) {
    traceSave("config",undo ? 1 : 0,context->GetOutputSize());
    if (!undo && !auditSaveGate.empty()) {
      const auto gate=std::exchange(auditSaveGate,{});
      using Current=ReaProject*(*)();
      const auto current=reinterpret_cast<Current>(fixtureHostFunction("GetCurrentProjectInLoadSave"));
      const bool completed=pumpAuditContext(gate,current && current() ? "active" : "missing");
      std::ofstream(gate+"-closed.txt",std::ios::trunc) << completed;
    }
    if (!undo) context->AddLine("REAWEB_SDK_SAVE_TRACE 1");
  },
  nullptr,nullptr
};
UINT_PTR saveDialogTimer=0;
HHOOK editorMessageHook=nullptr;
HHOOK editorQueueHook=nullptr;
HWND editorMessageTarget=nullptr;
std::array<UINT,128> editorMessages{};
std::size_t editorMessageCount=0;
LRESULT CALLBACK captureEditorMessage(int code,WPARAM mode,LPARAM data) {
  if (code>=0 && editorMessageTarget && editorMessageCount<editorMessages.size()) {
    const auto& message=*reinterpret_cast<CWPRETSTRUCT*>(data);
    if (message.hwnd==editorMessageTarget || IsChild(editorMessageTarget,message.hwnd)) {
      switch (message.message) {
        case WM_ACTIVATE: case WM_MOUSEACTIVATE: case WM_SETFOCUS:
        case WM_KILLFOCUS: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
          editorMessages[editorMessageCount++]=message.message;
      }
    }
  }
  return CallNextHookEx(editorMessageHook,code,mode,data);
}
LRESULT CALLBACK captureEditorQueue(int code,WPARAM mode,LPARAM data) {
  if (code>=0 && mode==PM_REMOVE && editorMessageTarget && editorMessageCount<editorMessages.size()) {
    const auto& message=*reinterpret_cast<MSG*>(data);
    if ((message.message==WM_LBUTTONDOWN || message.message==WM_LBUTTONUP) &&
        (message.hwnd==editorMessageTarget || IsChild(editorMessageTarget,message.hwnd)))
      editorMessages[editorMessageCount++]=message.message;
  }
  return CallNextHookEx(editorQueueHook,code,mode,data);
}
void stopEditorMessages() {
  if (editorMessageHook) UnhookWindowsHookEx(editorMessageHook);
  if (editorQueueHook) UnhookWindowsHookEx(editorQueueHook);
  editorMessageHook=nullptr;
  editorQueueHook=nullptr;
  editorMessageTarget=nullptr;
}
void CALLBACK fillSaveAs(HWND,UINT,UINT_PTR timer,DWORD) {
  const auto fill=[](HWND window,LPARAM) -> BOOL {
    wchar_t title[256]{}, kind[32]{};
    GetClassNameW(window,kind,32);
    GetWindowTextW(window,title,256);
    if (!IsWindowVisible(window) || std::wcscmp(kind,L"#32770")) return TRUE;
    if (const auto log=std::fopen((saveTraceDirectory+"sdk-save-dialog.txt").c_str(),"w")) {
      std::fprintf(log,"%ls\n",title);
      std::fclose(log);
    }
    std::wstring label(title);
    std::transform(label.begin(),label.end(),label.begin(),[](wchar_t c){return std::towlower(c);});
    if (label!=L"save project") return TRUE;
    const auto accept=GetDlgItem(window,IDOK);
    if (!accept || !IsWindowEnabled(accept)) return TRUE;
    HWND edit=nullptr;
    EnumChildWindows(window,[](HWND child,LPARAM data) -> BOOL {
      wchar_t kind[32]{};
      GetClassNameW(child,kind,32);
      if (std::wcscmp(kind,L"Edit") || !IsWindowVisible(child) || !IsWindowEnabled(child)) return TRUE;
      auto& result=*reinterpret_cast<HWND*>(data);
      if (!result || GetDlgCtrlID(child)==0x480) result=child;
      return GetDlgCtrlID(child)!=0x480;
    },reinterpret_cast<LPARAM>(&edit));
    if (!edit) return TRUE;
    auto path=saveTraceDirectory+"sdk-save-as.rpp";
    std::replace(path.begin(),path.end(),'/','\\');
    const auto length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.c_str(),-1,nullptr,0);
    if (!length) return TRUE;
    std::wstring filename(length,L'\0');
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.c_str(),-1,filename.data(),length) ||
        !SetWindowTextW(edit,filename.c_str())) return TRUE;
    PostMessageW(accept,BM_CLICK,0,0);
    return FALSE;
  };
  if (!EnumThreadWindows(GetCurrentThreadId(),fill,0)) {
    KillTimer(nullptr,timer);
    saveDialogTimer=0;
  }
}

bool allocated_image(const void* data) {
  const auto count=GetProcessHeaps(0,nullptr);
  std::vector<HANDLE> heaps(count);
  if (!count || GetProcessHeaps(count,heaps.data())!=count) return false;
  const auto address=reinterpret_cast<uintptr_t>(data);
  for (const auto heap:heaps) {
    if (!HeapLock(heap)) continue;
    PROCESS_HEAP_ENTRY entry{};
    bool found=false;
    while (HeapWalk(heap,&entry)) {
      const auto start=reinterpret_cast<uintptr_t>(entry.lpData);
      if ((entry.wFlags&PROCESS_HEAP_ENTRY_BUSY) && start && address>=start && address-start<entry.cbData) {
        found=true;
        break;
      }
    }
    HeapUnlock(heap);
    if (found) return true;
  }
  return false;
}

HWND dockedDocument(HWND main) {
  HWND document=nullptr;
  if (main) EnumChildWindows(main,[](HWND window,LPARAM data) -> BOOL {
    char kind[64]{};
    GetClassNameA(window,kind,sizeof(kind));
    if (std::strcmp(kind,"ReaWebAPI.Window")) return TRUE;
    *reinterpret_cast<HWND*>(data)=window;
    return FALSE;
  },reinterpret_cast<LPARAM>(&document));
  return document;
}
#endif

void observeUpdate() { ++updateHookCount; }

struct MidiPreviewTrace {
  struct Block {
    double sourceTime{}, absoluteTime{}, bpm{}, rate{};
    int channels{}, frames{}, midiBytes{}, beforeBytes{}, samplesOut{};
  };
  std::atomic<unsigned> count{};
  std::atomic<unsigned> show{}, positions{}, stopped{}, tempo{};
  struct Recorded {
    double latency{}, time{}, itemTime{}, rate{}, playRate{};
    int frames{}, mode{}, events{};
    std::array<std::array<int,4>,16> midi{};
    std::array<unsigned,192> active{};
    bool hasActive{};
    double cutoff{};
  };
  std::atomic<unsigned> recorded{};
  std::atomic<unsigned> rejectWrite{}, acceptedWrites{};
  std::array<Recorded,64> writes{};
  std::atomic<double> firstPosition{}, lastPosition{};
  std::array<Block,512> blocks{};
};

#if defined(_WIN32) && defined(_M_X64)
struct StockMidiSelectorTrace {
  struct Thread {
    DWORD id{};
    std::array<DWORD64,3> priorAddresses{};
    DWORD64 priorControl{};
    std::atomic<DWORD> hits{},selectorHits{},instanceHits{},nullHits{};

    void reset() { hits=0; selectorHits=0; instanceHits=0; nullHits=0; }
    std::string counts() const {
      return std::to_string(hits.load())+" "+std::to_string(selectorHits.load())+" "+
        std::to_string(instanceHits.load())+" "+std::to_string(nullHits.load());
    }
  };
  static inline std::atomic<StockMidiSelectorTrace*> current{};
  void* handler{};
  PCM_source* source{};
  DWORD64 address{};
  std::array<DWORD64,3> listAddresses{};
  MIDI_eventlist* list{};
  Thread editor,render;
  std::atomic<DWORD> audioThread{},writes{},rejected{};
  DWORD failAt{};
  bool rawWrite=false;
  bool previewRestart=false;
  DWORD64 previewStopAddress{};
  struct PreviewCall {double position; LONGLONG clock; bool start;};
  std::array<PreviewCall,32> previewCalls{};
  std::size_t previewCallCount{};
  preview_register_t* firstPreview=nullptr;
  PCM_source* firstPreviewSource=nullptr;
  audio_hook_register_t audioHook{};
  bool audioRegistered=false;

  static int rejectNativeWrite(PCM_source*,int,void*,void*,void*) { return 0; }
  static int rejectPreviewRestart(ReaProject*,preview_register_t*,int,double) { return 0; }

  static bool alterRawWrite(MediaItem_Take* take,const char* bytes,int size) {
    auto* trace=current.load();
    std::vector<char> altered(bytes,bytes+size);
    for (int at=0;at+9<=size;) {
      std::uint32_t length=0;
      std::memcpy(&length,bytes+at+5,4);
      at+=9;
      if (length>static_cast<unsigned>(size-at)) break;
      if (length==3 && (bytes[at]&0xf0)==0x90 && bytes[at+2]) {
        altered[at+2]=bytes[at+2]==1 ? 2 : 1;
        return reinterpret_cast<bool(*)(MediaItem_Take*,const char*,int)>(trace->address)(take,altered.data(),size);
      }
      at+=static_cast<int>(length);
    }
    return false;
  }

  static void listen(bool post,int,double,audio_hook_register_t* reg) {
    if (post) static_cast<StockMidiSelectorTrace*>(reg->userdata1)->audioThread.store(GetCurrentThreadId());
  }

  static LONG CALLBACK observe(EXCEPTION_POINTERS* event) {
    auto* trace=current.load();
    auto* regs=event->ContextRecord;
    if (!trace || event->ExceptionRecord->ExceptionCode!=EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    const auto watched=trace->list ? trace->listAddresses :
      std::array<DWORD64,3>{trace->address,trace->previewRestart ? trace->previewStopAddress : 0,0};
    std::size_t slot=0;
    for (;slot<watched.size();++slot) if (regs->Rip==watched[slot] && (regs->Dr6&(1ull<<slot))) break;
    if (slot==watched.size()) return EXCEPTION_CONTINUE_SEARCH;
    const auto id=GetCurrentThreadId();
    auto* thread=id==trace->editor.id ? &trace->editor : id==trace->render.id ? &trace->render : nullptr;
    if (!thread) return EXCEPTION_CONTINUE_SEARCH;
    regs->Dr6&=~(1ull<<slot);
    regs->EFlags|=0x10000;
    if (trace->list) {
      if (regs->Rcx==reinterpret_cast<DWORD64>(trace->list)) {
        if (slot==0) ++thread->hits;
        if (slot==1) ++thread->selectorHits;
        if (slot==2) ++thread->instanceHits;
      }
      return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (trace->previewRestart) {
      auto* preview=reinterpret_cast<preview_register_t*>(regs->Rdx);
      if (!preview || (slot && preview!=trace->firstPreview)) return EXCEPTION_CONTINUE_EXECUTION;
      if (!trace->firstPreview) {
        trace->firstPreview=preview;
        trace->firstPreviewSource=preview->src;
      }
      if (trace->previewStopAddress && preview==trace->firstPreview && trace->previewCallCount<trace->previewCalls.size()) {
        double position=-1;
        if (TryEnterCriticalSection(&preview->cs)) {
          position=preview->curpos;
          LeaveCriticalSection(&preview->cs);
        }
        LARGE_INTEGER time{};
        QueryPerformanceCounter(&time);
        trace->previewCalls[trace->previewCallCount++]={position,time.QuadPart,slot==0};
      }
      if (slot) return EXCEPTION_CONTINUE_EXECUTION;
      ++thread->hits;
      if (trace->firstPreview==preview) ++thread->selectorHits;
      if (trace->firstPreviewSource==preview->src) ++thread->instanceHits;
      if (++trace->writes==trace->failAt) {
        ++trace->rejected;
        regs->Rip=reinterpret_cast<DWORD64>(&rejectPreviewRestart);
      }
      return EXCEPTION_CONTINUE_EXECUTION;
    }
    ++thread->hits;
    const bool same=regs->Rcx==reinterpret_cast<DWORD64>(trace->source);
    if (!trace->rawWrite && regs->Rdx==PCM_SOURCE_EXT_SHOWMIDIPREVIEW) {
      ++thread->selectorHits;
      if (same) ++thread->instanceHits;
      if (!regs->R8) ++thread->nullHits;
    }
    if (same && trace->failAt && (trace->rawWrite || regs->Rdx==PCM_SOURCE_EXT_ADDMIDIEVENTS)) {
      if (++trace->writes==trace->failAt) {
        ++trace->rejected;
        regs->Rip=trace->rawWrite ? reinterpret_cast<DWORD64>(&alterRawWrite) : reinterpret_cast<DWORD64>(&rejectNativeWrite);
      }
    }
    return EXCEPTION_CONTINUE_EXECUTION;
  }

  bool configure(Thread& thread,bool enable) {
    const auto target=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_SET_CONTEXT,FALSE,thread.id);
    if (!target) return false;
    bool changed=false;
    std::thread worker([&] {
      if (SuspendThread(target)==DWORD(-1)) return;
      CONTEXT context{};
      context.ContextFlags=CONTEXT_DEBUG_REGISTERS;
      if (GetThreadContext(target,&context)) {
        const bool pair=previewRestart && previewStopAddress;
        const DWORD64 mask=list ? 0x3f : pair ? 0xf : 3;
        if (enable && !(context.Dr7&mask)) {
          thread.priorAddresses={context.Dr0,context.Dr1,context.Dr2};
          thread.priorControl=context.Dr7;
          if (list) {
            context.Dr0=listAddresses[0];
            context.Dr1=listAddresses[1];
            context.Dr2=listAddresses[2];
            context.Dr7=(context.Dr7&~DWORD64{0xfff003f})|0x15;
          } else if (pair) {
            context.Dr0=address;
            context.Dr1=previewStopAddress;
            context.Dr7=(context.Dr7&~DWORD64{0xff000f})|5;
          } else {
            context.Dr0=address;
            context.Dr7=(context.Dr7&~DWORD64{0xf0003})|1;
          }
          changed=SetThreadContext(target,&context)!=0;
        } else if (!enable) {
          context.Dr0=thread.priorAddresses[0];
          context.Dr1=thread.priorAddresses[1];
          context.Dr2=thread.priorAddresses[2];
          context.Dr7=thread.priorControl;
          changed=SetThreadContext(target,&context)!=0;
        }
      }
      ResumeThread(target);
    });
    worker.join();
    CloseHandle(target);
    return changed;
  }

  bool start(PCM_source* target,bool withRender=false,DWORD rejectAt=0,DWORD64 rawAddress=0) {
    if (current.load() || !target) return false;
    source=target;
    list=nullptr;
    previewRestart=false;
    // MSVC x64 uses one destructor slot. Extended follows PeaksBuild_Finish in the SDK virtual table.
    rawWrite=rawAddress!=0;
    address=rawWrite ? rawAddress : (*reinterpret_cast<const DWORD64* const*>(target))[24];
    return address && arm(withRender,rejectAt);
  }

  bool startList(MIDI_eventlist* target,void* destroy) {
    if (current.load() || !target || !destroy) return false;
    const auto table=*reinterpret_cast<const DWORD64* const*>(target);
    list=target;
    previewRestart=false;
    listAddresses={table[1],table[3],reinterpret_cast<DWORD64>(destroy)};
    return arm(true,0);
  }

  bool startPreview(DWORD64 function,DWORD rejectAt,DWORD64 stopFunction=0) {
    if (current.load() || !function) return false;
    list=nullptr;
    address=function;
    previewRestart=true;
    previewStopAddress=stopFunction;
    previewCallCount=0;
    firstPreview=nullptr;
    firstPreviewSource=nullptr;
    return arm(false,rejectAt);
  }

  bool arm(bool withRender,DWORD rejectAt) {
    editor.id=GetCurrentThreadId();
    render.id=withRender ? audioThread.load() : 0;
    if (withRender && (!render.id || render.id==editor.id)) return false;
    editor.reset();
    render.reset();
    writes=0;
    rejected=0;
    failAt=rejectAt;
    handler=AddVectoredExceptionHandler(1,observe);
    if (!handler) return false;
    current=this;
    if (configure(editor,true)) {
      if (!render.id || configure(render,true)) return true;
      configure(editor,false);
    }
    current=nullptr;
    RemoveVectoredExceptionHandler(handler);
    handler=nullptr;
    return false;
  }

  bool stop() {
    if (current.load()!=this || !configure(editor,false) || (render.id && !configure(render,false))) return false;
    current=nullptr;
    RemoveVectoredExceptionHandler(handler);
    handler=nullptr;
    return true;
  }

};
#endif

class MidiFixtureSource final : public PCM_source {
public:
  MidiFixtureSource(std::unique_ptr<PCM_source> source,std::shared_ptr<std::atomic<unsigned>> count,
                    std::shared_ptr<MidiPreviewTrace> trace={})
    : source_(std::move(source)), count_(std::move(count)), trace_(std::move(trace)) {}
  PCM_source* Duplicate() override {
    std::unique_ptr<PCM_source> copy(source_->Duplicate());
    return copy ? new MidiFixtureSource(std::move(copy),count_,trace_) : nullptr;
  }
  bool IsAvailable() override { return source_->IsAvailable(); }
  void SetAvailable(bool available) override { source_->SetAvailable(available); }
  const char* GetType() override { return source_->GetType(); }
  const char* GetFileName() override {
    const auto path=source_->GetFileName();
    return path || trace_ ? path : "";
  }
  bool SetFileName(const char* path) override { return source_->SetFileName(path); }
  int GetNumChannels() override { return source_->GetNumChannels(); }
  double GetSampleRate() override { return source_->GetSampleRate(); }
  double GetLength() override { return source_->GetLength(); }
  double GetLengthBeats() override { return source_->GetLengthBeats(); }
  double GetPreferredPosition() override { return source_->GetPreferredPosition(); }
  int PropertiesWindow(HWND parent) override { return source_->PropertiesWindow(parent); }
  void GetSamples(PCM_source_transfer_t* block) override {
    if (!trace_) { source_->GetSamples(block); return; }
    const auto index=trace_->count.fetch_add(1,std::memory_order_relaxed);
    const auto before=block->midi_events ? block->midi_events->GetSize() : -1;
    auto values=MidiPreviewTrace::Block{block->time_s,block->absolute_time_s,block->force_bpm,block->samplerate,
      block->nch,block->length,-1,before,0};
    source_->GetSamples(block);
    values.midiBytes=block->midi_events ? block->midi_events->GetSize() : -1;
    values.samplesOut=block->samples_out;
    if (index<trace_->blocks.size()) trace_->blocks[index]=values;
  }
  void GetPeakInfo(PCM_source_peaktransfer_t* block) override { source_->GetPeakInfo(block); }
  void SaveState(ProjectStateContext* ctx) override { source_->SaveState(ctx); }
  int LoadState(const char* line,ProjectStateContext* ctx) override { return source_->LoadState(line,ctx); }
  void Peaks_Clear(bool file) override { source_->Peaks_Clear(file); }
  int PeaksBuild_Begin() override { return source_->PeaksBuild_Begin(); }
  int PeaksBuild_Run() override { return source_->PeaksBuild_Run(); }
  void PeaksBuild_Finish() override { source_->PeaksBuild_Finish(); }
  int Extended(int call,void* first,void* second,void* third) override {
    if (trace_) {
      if (call==PCM_SOURCE_EXT_SHOWMIDIPREVIEW) ++trace_->show;
      if (call==PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS) {
        if (first) {
          const auto position=*static_cast<double*>(first);
          if (trace_->positions.fetch_add(1,std::memory_order_relaxed)==0) trace_->firstPosition.store(position);
          trace_->lastPosition.store(position);
        } else ++trace_->stopped;
      }
      if (call==PCM_SOURCE_EXT_SETPREVIEWTEMPO) ++trace_->tempo;
      if (call==PCM_SOURCE_EXT_ADDMIDIEVENTS && first) {
        const auto& input=*static_cast<const midi_realtime_write_struct_t*>(first);
        const auto index=trace_->recorded.fetch_add(1,std::memory_order_relaxed);
        if (index<trace_->writes.size()) {
          auto& capture=trace_->writes[index];
          capture={input.latency,input.global_time,input.global_item_time,input.srate,input.item_playrate,input.length,input.overwritemode};
          capture.cutoff=input.do_not_quantize_past_sec;
          capture.hasActive=input.overwrite_actives!=nullptr;
          if (capture.hasActive) std::copy_n(input.overwrite_actives,capture.active.size(),capture.active.begin());
          if (input.events) for (int cursor=0;capture.events<static_cast<int>(capture.midi.size());) {
            auto* event=input.events->EnumItems(&cursor);
            if (!event) break;
            if (event->size==3) capture.midi[capture.events++]={event->frame_offset,event->midi_message[0],event->midi_message[1],event->midi_message[2]};
          }
        }
        if (trace_->rejectWrite.load(std::memory_order_relaxed)==index+1) return 0;
      }
    }
    const auto result=source_->Extended(call,first,second,third);
    if (trace_ && result>0 && call==PCM_SOURCE_EXT_ADDMIDIEVENTS) ++trace_->acceptedWrites;
    if (count_ && call==PCM_SOURCE_EXT_REFRESH_EDITORS) count_->fetch_add(1,std::memory_order_relaxed);
    return result;
  }
private:
  std::unique_ptr<PCM_source> source_;
  std::shared_ptr<std::atomic<unsigned>> count_;
  std::shared_ptr<MidiPreviewTrace> trace_;
};

class WindowObserver {
public:
  using Window = HWND(*)();
  using AddDock = void(*)(HWND,const char*,int,bool);
  using GetDock = int(*)(HWND,bool*);
  using ContextMenu = HMENU(*)(int);
  using ActionSection = KbdSectionInfo*(*)(int);
  using ProcessMenu = void(*)(HMENU,KbdSectionInfo*);
  using GetFunc = void*(*)(const char*);
  WindowObserver(std::string path,Window main,Window midi,AddDock add,GetDock get,ContextMenu menu,
                 ActionSection section,ProcessMenu process,GetFunc getFunc,std::uintptr_t observedBase)
      : request(path+"/sdk-observe-window.txt"), reply(path+"/sdk-window-events.txt"), temporary(reply+".tmp"),
        menuReply(path+"/sdk-menu-items.txt"), mainWindow(main), midiWindow(midi), addDock(add), getDock(get),
        contextMenu(menu), actionSection(section), processMenu(process), sdkFunction(getFunc),
        observedHostBase(observedBase) {}

  ~WindowObserver() {
    unwatch();
    unregisterFocusWindows();
#ifdef _WIN32
    closePublishedDockWindow();
    closePublishedFont();
    releaseAuditItemGesture();
    stopAuditPreview();
    stopAuditPreviewMeter();
    if (auditScreensetInstalled) removeAuditScreenset();
    if (secondaryListHandler) RemoveVectoredExceptionHandler(secondaryListHandler);
    if (moveFixtureLock!=INVALID_HANDLE_VALUE) CloseHandle(moveFixtureLock);
    if (const auto base=guardedSecondaryList.exchange(0))
      VirtualFree(reinterpret_cast<void*>(base),0,MEM_RELEASE);
#else
    stopPortableAuditPreview();
#endif
    if (const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        publish && surface)
      publish(REAWEB_NATIVE_CONTROL_SURFACE,"sdk-audit-native-surface",static_cast<IReaperControlSurface*>(surface.get()),0);
#ifdef __APPLE__
    stop_dock_invalidations();
#endif
  }

  void tick() {
#ifdef _WIN32
    if (auto replay=std::exchange(pendingSliceReplay,{})) replay();
    tickSliceHandoff();
    tickSliceDense();
    tickSliceStall();
#endif
    char command[384]{};
    if (auto file=std::fopen(request.c_str(),"r")) {
      std::fgets(command,sizeof(command),file);
      std::fclose(file);
    }
    if (target!=command) {
      unwatch();
      target=command;
      paint=layout=0;
      renderProjectObserved=false;
      if (target.rfind("focus-main ",0)==0 && mainWindow)
        if (HWND window=mainWindow()) focusWindow(window);
#ifndef _WIN32
      if (target.rfind("focus-fixture-fx ",0)==0) {
        EnumWindows([](HWND window,LPARAM) -> BOOL {
          char title[512]{};
          GetWindowText(window,title,sizeof(title));
          if (IsWindowVisible(window) && std::strstr(title,"SDK case tone")) {
            focusWindow(window);
            return FALSE;
          }
          return TRUE;
        },0);
      }
#endif
      if (target.rfind("focus-midi ",0)==0 && midiWindow)
        if (HWND editor=midiWindow()) focusWindow(editor);
      if (target.rfind("focus-fx ",0)==0)
        if (HWND window=fixtureFxWindow()) focusWindow(window);
      if (target.rfind("focus-register ",0)==0) registerFocusWindows();
      if (target.rfind("focus-unregister ",0)==0) unregisterFocusWindows();
      if (target.rfind("probe-",0)==0) {
        modeProbeResult.clear();
        runPortableModeProbe();
#ifdef _WIN32
        if (modeProbeResult.empty()) runModeProbe();
#endif
      }
#ifdef __APPLE__
      if (target.rfind("dock-invalidate setup ",0)==0) prepareDockMonitor();
      if (target.rfind("dock-invalidate stop ",0)==0) {
        stop_dock_invalidations();
        dockMonitor=false;
      }
      if (target.rfind("focus-context ",0)==0 && observedHostBase) {
        const auto offset=target.rfind("focus-context track ",0)==0 ? 0xc15e60 : 0xc15e50;
        HWND area=nullptr;
        if (readHost(observedHostBase+offset,area) && area) focusWindow(area);
      }
#endif
      if (target.rfind("dock-midi ",0)==0 && addDock && getDock && midiWindow) {
        bool floating=false;
        if (HWND editor=midiWindow(); editor && getDock(editor,&floating)<0)
          addDock(editor,"SDK fixture MIDI editor",0,true);
      }
      if (target.rfind("dock-activate-midi ",0)==0 && sdkFunction && midiWindow)
        if (const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate")))
          if (const auto editor=midiWindow()) activate(editor);
      if (target.rfind("menu ",0)==0 && contextMenu) {
#ifdef _WIN32
        const bool prepareFixture=target.rfind("menu fixture prepare ",0)==0;
        if ((prepareFixture || target.rfind("menu fixture remove ",0)==0) && fixture_command>0) {
          if (auto menu=contextMenu(0)) {
            DeleteMenu(menu,fixture_command,MF_BYCOMMAND);
            if (prepareFixture)
              InsertMenuA(menu,0,MF_BYPOSITION|MF_STRING,fixture_command,"SDK acceptance toggle");
          }
        }
#endif
        const bool prepareActions=target.rfind("menu actions prepare ",0)==0;
        if ((prepareActions || target.rfind("menu actions remove ",0)==0) && fixture_command>0) {
          constexpr UINT actionsPlaceholder=2998;
          if (auto menu=contextMenu(0)) {
            if (menu==actionsFixtureMenu) {
              DeleteMenu(menu,fixture_command,MF_BYCOMMAND);
              DeleteMenu(menu,actionsPlaceholder,MF_BYCOMMAND);
            }
            actionsFixtureMenu=nullptr;
            if (prepareActions && !hasMenuCommand(menu,actionsPlaceholder) &&
                !hasMenuCommand(menu,fixture_command) &&
                appendMenuCommand(menu,actionsPlaceholder,"SDK actions placeholder")) {
              if (appendMenuCommand(menu,fixture_command,"SDK stale generated action"))
                actionsFixtureMenu=menu;
              else DeleteMenu(menu,actionsPlaceholder,MF_BYCOMMAND);
            }
          }
        }
        int role=-1;
        if (std::sscanf(command,"menu reference %d",&role)==1 &&
            role>=0 && role<4 && actionSection && processMenu) {
          auto menu=contextMenu(role);
          auto section=actionSection(0);
          if (menu && section) processMenu(menu,section);
        }
        snapshotMenu();
      }
      HWND window=target.rfind("main ",0)==0 && mainWindow ? mainWindow() :
        (target.rfind("midi ",0)==0 || target.rfind("reference midi ",0)==0) && midiWindow ? midiWindow() : nullptr;
#ifdef _WIN32
      if (target.rfind("dock-own-watch ",0)==0 || target.rfind("reference dock-own-refresh ",0)==0) {
        const auto document=dockedDocument(mainWindow ? mainWindow() : nullptr);
        if (document) window=GetParent(document);
      }
#endif
      if (window) {
        watch(window);
        EnumChildWindows(window,walk,reinterpret_cast<LPARAM>(this));
      }
      if (target.rfind("reference ",0)==0) referenceCalled=runReference();
      if (target.rfind("midi-callback setup ",0)==0) prepareMidiSource();
      if (target.rfind("midi-callback remove ",0)==0) restoreMidiSource();
    }
    if (target.empty()) return;
    if (auto file=std::fopen(temporary.c_str(),"w")) {
      std::fprintf(file,"%s\n%zu %u %u\n",target.c_str(),windows.size(),paint,layout);
      if (target.rfind("reference ",0)==0)
        std::fprintf(file,"%s\n",referenceCalled?"called":"unavailable");
      if (target.rfind("probe-",0)==0 && !modeProbeResult.empty())
        std::fprintf(file,"%s\n",modeProbeResult.c_str());
      if (target.rfind("state sink-lifetime ",0)==0)
        std::fprintf(file,"%u %u %u\n",fixtureSinks,fixtureSources,destroyedSinks);
#ifdef _WIN32
      if (target.rfind("state named-menus ",0)==0)
        std::fprintf(file,"%u %u\n",namedBridgeMenus,namedReferenceMenus);
#endif
      if (target.rfind("dock-midi ",0)==0 || target.rfind("dock-activate-midi ",0)==0) {
        auto editor=midiWindow ? midiWindow() : nullptr;
        bool floating=false;
        std::fprintf(file,"%s\n",editor && getDock && getDock(editor,&floating)>=0 ? "docked" : "unavailable");
      }
      if (target.rfind("render-project ",0)==0) {
        const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        renderProjectObserved=renderProjectObserved || (enumerate && enumerate(0x40000000,nullptr,0));
        std::fprintf(file,"%s\n",renderProjectObserved ? "active project" : enumerate ? "no active project" : "unavailable");
      }
      if (target.rfind("state peak ",0)==0) {
        std::uint32_t generation=0;
        if (observedHostBase && readHost(observedHostBase+hostLayout.peakGeneration,generation))
          std::fprintf(file,"%u\n",generation);
        else std::fputs("unavailable\n",file);
      }
      if (target.rfind("state dirty ",0)==0) {
        const int first=dirtyState(0),second=dirtyState(1);
        std::fprintf(file,"%d %d\n",first,second);
      }
      if (target.rfind("midi-callback ",0)==0) {
        if (midiRefreshCount) std::fprintf(file,"%u\n",midiRefreshCount->load(std::memory_order_relaxed));
        else std::fputs("unavailable\n",file);
      }
      if (target.rfind("state last-focus ",0)==0) {
        HWND stored=nullptr;
        const bool available=registeredFocus && observedHostBase && hostLayout.lastFocus &&
          readHost(observedHostBase+hostLayout.lastFocus,stored);
        std::fprintf(file,"%s\n",available ? stored==registeredFx ? "fx" : stored==registeredMidi ? "midi" : "other" : "unavailable");
      }
      if (target.rfind("state update-hook ",0)==0) {
        if (updateHookRegistered) std::fprintf(file,"%u\n",updateHookCount);
        else std::fputs("unavailable\n",file);
      }
      if (target.rfind("state focused-fx ",0)==0 || target.rfind("state focused-fx2 ",0)==0) {
        const char* name=target.rfind("state focused-fx2 ",0)==0 ? "GetFocusedFX2" : "GetFocusedFX";
        const auto query=reinterpret_cast<int(*)(int*,int*,int*)>(sdkFunction(name));
        int track=0,item=0,fx=0;
        const auto result=query ? query(&track,&item,&fx) : -1;
        std::fprintf(file,"%d %d %d %d\n",result,track,item,fx);
      }
      if (target.rfind("state audio-input ",0)==0) {
        const auto count=reinterpret_cast<int(*)()>(sdkFunction("GetNumAudioInputs"));
        const auto query=reinterpret_cast<const char*(*)(int)>(sdkFunction("GetInputChannelName"));
        if (count && query) {
          const auto name=query(0);
          std::fprintf(file,"%d %s\n",count(),name && *name ? name : "<empty>");
        } else std::fputs("unavailable\n",file);
      }
      if (target.rfind("state joystick ",0)==0) snapshotJoystick(file);
      if (target.rfind("state joystick-modes ",0)==0) snapshotJoystickModes(file);
      if (target.rfind("focus-register ",0)==0 || target.rfind("focus-unregister ",0)==0)
        std::fprintf(file,"%s\n",registeredFocus ? "registered" : "unregistered");
#ifdef __APPLE__
      if (target.rfind("dock-invalidate ",0)==0) {
        if (dockMonitor) std::fprintf(file,"%u %u\n",dock_invalidation_count(),dock_metal_draw_count());
        else std::fputs("unavailable\n",file);
      }
      if (target.rfind("focus-context ",0)==0) {
        const auto context=reinterpret_cast<int(*)()>(sdkFunction("GetCursorContext"));
        std::fprintf(file,"%d\n",context ? context() : -2);
      }
#endif
      const auto focus=GetFocus();
      const auto midi=midiWindow ? midiWindow() : nullptr;
      const auto main=mainWindow ? mainWindow() : nullptr;
      if (target.rfind("focus-main ",0)==0 || target.rfind("focus-midi ",0)==0 ||
          target.rfind("focus-fx ",0)==0 || target.rfind("screenset ",0)==0) {
        const auto fx=fixtureFxWindow();
        std::fprintf(file,"%s\n",focus && fx && (focus==fx || IsChild(fx,focus)) ? "fx" :
          focus && midi && (focus==midi || IsChild(midi,focus)) ? "midi" :
          focus && main && (focus==main || IsChild(main,focus)) ? "main" : "other");
      }
#ifdef _WIN32
      if (target.rfind("midi-list ",0)==0) {
        int rows=-1;
        if (midi) EnumChildWindows(midi,countListRows,reinterpret_cast<LPARAM>(&rows));
        std::fprintf(file,"%d\n",rows);
      }
#endif
      std::fclose(file);
#ifdef _WIN32
      MoveFileExA(temporary.c_str(),reply.c_str(),MOVEFILE_REPLACE_EXISTING);
#else
      std::rename(temporary.c_str(),reply.c_str());
#endif
    }
  }

private:
  void snapshotJoystickModes(FILE* output) const {
    const auto list=reinterpret_cast<const char*(*)(int,const char**)>(sdkFunction("joystick_enum"));
    if (!list) return;
    const char* name=nullptr;
    const auto enumerated=list(0,&name);
    const std::string id=enumerated ? enumerated : "";
    const auto withoutName=list(0,nullptr);
    std::ostringstream result;
    result.precision(17);
    result << "{\"id\":" << std::quoted(id) << ",\"omitted\":"
           << std::quoted(withoutName ? withoutName : "");
    if (!id.empty() && target.rfind("state joystick-modes enum ",0)!=0) {
      const auto create=reinterpret_cast<joystick_device*(*)(const GUID*)>(sdkFunction("joystick_create"));
      const auto destroy=reinterpret_cast<void(*)(joystick_device*)>(sdkFunction("joystick_destroy"));
      const auto update=reinterpret_cast<bool(*)(joystick_device*)>(sdkFunction("joystick_update"));
      const auto info=reinterpret_cast<int(*)(joystick_device*,int*,int*)>(sdkFunction("joystick_getinfo"));
      const auto axis=reinterpret_cast<double(*)(joystick_device*,int)>(sdkFunction("joystick_getaxis"));
      const auto toGuid=reinterpret_cast<void(*)(const char*,GUID*)>(sdkFunction("stringToGuid"));
      if (create && destroy && update && info && axis && toGuid) {
        GUID guid{};
        toGuid(id.c_str(),&guid);
        std::unique_ptr<joystick_device,decltype(destroy)> device(create(&guid),destroy);
        const bool sampleAxes=target.rfind("state joystick-modes axes ",0)==0;
        bool ready=device && update(device.get());
        if (ready && sampleAxes) {
          // The first poll immediately after opening can precede the initial hardware report.
          std::this_thread::sleep_for(std::chrono::milliseconds(70));
          ready=update(device.get());
        }
        if (ready) {
          const auto live=device.get();
          int axes=0,povs=0;
          const int buttons=info(live,&axes,&povs);
          result << ",\"counts\":[" << buttons << ',' << axes << ',' << povs << ']';
          if (target.rfind("state joystick-modes info ",0)==0) {
            int axesOnly=0,povsOnly=0;
            const int noPovs=info(live,&axesOnly,nullptr);
            const int noAxes=info(live,nullptr,&povsOnly);
            const int noOutputs=info(live,nullptr,nullptr);
            result << ",\"variants\":[[" << noPovs << ',' << axesOnly << ",null],["
                   << noAxes << ",null," << povsOnly << "],[" << noOutputs << ",null,null]]";
          } else if (axes>0) {
            result << ",\"ends\":[" << axis(live,0) << ',' << axis(live,axes-1) << ']';
          }
        }
      }
    }
    result << '}';
    std::fputs(result.str().c_str(),output);
  }

  void snapshotJoystick(FILE* output) const {
    const auto list=reinterpret_cast<const char*(*)(int,const char**)>(sdkFunction("joystick_enum"));
    const auto create=reinterpret_cast<joystick_device*(*)(const GUID*)>(sdkFunction("joystick_create"));
    const auto destroy=reinterpret_cast<void(*)(joystick_device*)>(sdkFunction("joystick_destroy"));
    const auto update=reinterpret_cast<bool(*)(joystick_device*)>(sdkFunction("joystick_update"));
    const auto info=reinterpret_cast<int(*)(joystick_device*,int*,int*)>(sdkFunction("joystick_getinfo"));
    const auto getPov=reinterpret_cast<double(*)(joystick_device*,int)>(sdkFunction("joystick_getpov"));
    const auto toGuid=reinterpret_cast<void(*)(const char*,GUID*)>(sdkFunction("stringToGuid"));
    if (!list || !create || !destroy || !update || !info || !getPov || !toGuid) {
      std::fputs("unavailable\n",output);
      return;
    }
    bool enumerated=false;
    for (int i=0;i<32;++i) {
      const char* name=nullptr;
      const auto id=list(i,&name);
      if (!id) break;
      enumerated=true;
      if (!name || std::strcmp(name,"ReaWeb SDK Test Joystick")) continue;
      GUID guid{};
      toGuid(id,&guid);
      std::unique_ptr<joystick_device,decltype(destroy)> device(create(&guid),destroy);
      int axes=0,povs=0;
      if (!device || !update(device.get())) break;
      const auto buttons=info(device.get(),&axes,&povs);
      std::fprintf(output,"%d %d %d %.12g\n",axes,povs,buttons,getPov(device.get(),0));
      return;
    }
    std::fputs(enumerated?"fixture missing\n":"no devices\n",output);
  }

#ifdef __APPLE__
  void prepareDockMonitor() {
    if (!observedHostBase || reinterpret_cast<std::uintptr_t>(sdkFunction("DockWindowRefresh"))!=observedHostBase+0x6f59ac) return;
    std::vector<HWND> buttons;
    for (unsigned i=0;i<16;++i) {
      std::uintptr_t docker=0;
      HWND dialog=nullptr;
      if (readHost(observedHostBase+0xbf88a0+i*sizeof(docker),docker) && docker &&
          readHost(docker+0x120,dialog) && dialog)
        if (const auto button=GetDlgItem(dialog,1160)) buttons.push_back(button);
    }
    dockMonitor=observe_dock_invalidations(buttons);
  }

  bool dockMonitor=false;
#endif
  static void focusWindow(HWND window) {
#ifdef __APPLE__
    focus_sdk_window(window);
#else
    SetForegroundWindow(window);
    SetFocus(window);
#endif
  }

  static LRESULT screensetWindow(int action,const char*,void* window,void* query,int) {
    return action==SCREENSET_ACTION_GETHWND && (!query || query==window) ? reinterpret_cast<LRESULT>(window) : 0;
  }

#ifdef _WIN32
  struct AuditScreenset {
    char id[32]="ReaWebSDKStateControl";
    unsigned char value=41;
    int saves=0,loads=0;

    static LRESULT callback(int action,const char*,void* context,void* data,int size) {
      auto& state=*static_cast<AuditScreenset*>(context);
      if (action==SCREENSET_ACTION_WANT_STATE_SIZE) return 1;
      if (action==SCREENSET_ACTION_SAVE_STATE && data && size>=1) {
        *static_cast<unsigned char*>(data)=state.value;
        ++state.saves;
        return 1;
      }
      if (action==SCREENSET_ACTION_LOAD_STATE && data && size==1) {
        state.value=*static_cast<unsigned char*>(data);
        ++state.loads;
      }
      return 0;
    }
  } auditScreenset;
  bool auditScreensetInstalled=false;

  void removeAuditScreenset() {
    if (const auto remove=reinterpret_cast<void(*)(void*)>(sdkFunction("screenset_unregisterByParam"))) {
      remove(&auditScreenset);
      auditScreensetInstalled=false;
    }
  }
#endif

  void registerFocusWindows() {
    if (registeredFocus || !observedHostBase || !hostLayout.lastFocus) return;
    const auto add=reinterpret_cast<void(*)(char*,screensetNewCallbackFunc,void*)>(sdkFunction("screenset_registerNew"));
    registeredFx=fixtureFxWindow();
    registeredMidi=midiWindow ? midiWindow() : nullptr;
    if (!add || !registeredFx || !registeredMidi || registeredFx==registeredMidi) return;
    add(focusFxId,screensetWindow,registeredFx);
    add(focusMidiId,screensetWindow,registeredMidi);
    registeredFocus=true;
  }

  void unregisterFocusWindows() {
    if (!registeredFocus) return;
    if (const auto remove=reinterpret_cast<void(*)(char*)>(sdkFunction("screenset_unregister"))) {
      remove(focusFxId);
      remove(focusMidiId);
    }
    registeredFocus=false;
  }

  int dirtyState(int index) const {
    if (!observedHostBase || !sdkFunction) return -1;
    const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
    const auto track=getTrack ? getTrack(nullptr,index) : nullptr;
    if (!track) return -1;
    const auto address=reinterpret_cast<std::uintptr_t>(track)+hostLayout.trackDirty;
    unsigned char dirty=0;
    return readHost(address,dirty) ? dirty : -1;
  }
  MediaTrack* fixtureTrack(int index) const {
    if (!sdkFunction) return nullptr;
    const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
    return getTrack ? getTrack(nullptr,index) : nullptr;
  }
  MediaItem_Take* fixtureTake(int trackIndex=0) const {
    if (!sdkFunction) return nullptr;
    const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
    const auto getTake=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
    if (!getItem || !getTake) return nullptr;
    const auto track=fixtureTrack(trackIndex);
    const auto item=track ? getItem(track,0) : nullptr;
    return item ? getTake(item) : nullptr;
  }
  void prepareMidiSource(int trackIndex=0,std::shared_ptr<MidiPreviewTrace> trace={}) {
    if (midiRefreshCount) return;
    const auto take=fixtureTake(trackIndex);
    if (!take) return;
    const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto installSource=reinterpret_cast<bool(*)(MediaItem_Take*,PCM_source*)>(sdkFunction("SetMediaItemTake_Source"));
    if (!getSource || !installSource) return;
    const auto previous=getSource(take);
    if (!previous || !previous->GetType() || std::strncmp(previous->GetType(),"MIDI",4)) return;
    std::unique_ptr<PCM_source> duplicate(previous->Duplicate());
    if (!duplicate) return;
    auto count=std::make_shared<std::atomic<unsigned>>(0);
    auto source=std::make_unique<MidiFixtureSource>(std::move(duplicate),count,std::move(trace));
    if (!installSource(take,source.get())) return;
    observedMidiSource=source.release();
    observedMidiTrack=trackIndex;
    originalMidiSource.reset(previous);
    midiRefreshCount=std::move(count);
  }
  void restoreMidiSource() {
    if (!originalMidiSource) return;
    const auto take=fixtureTake(observedMidiTrack);
    const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto installSource=reinterpret_cast<bool(*)(MediaItem_Take*,PCM_source*)>(sdkFunction("SetMediaItemTake_Source"));
    if (!take || !getSource || !installSource || getSource(take)!=observedMidiSource ||
        !installSource(take,originalMidiSource.get())) return;
    originalMidiSource.release();
    delete observedMidiSource;
    observedMidiSource=nullptr;
    midiRefreshCount.reset();
  }
  HWND fixtureFxWindow() const {
    if (!sdkFunction) return nullptr;
    const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
    const auto getWindow=reinterpret_cast<HWND(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetFloatingWindow"));
    if (getTrack && getWindow)
      if (const auto track=getTrack(nullptr,0)) return getWindow(track,0);
    return nullptr;
  }

  bool runReference() const {
    if (!sdkFunction) return false;
    if (target.rfind("reference timeline ",0)==0) {
      const auto update=reinterpret_cast<void(*)()>(sdkFunction("UpdateTimeline"));
      if (!update) return false;
      update();
      return true;
    }
    if (target.rfind("reference dock-refresh ",0)==0) {
      const auto refresh=reinterpret_cast<void(*)()>(sdkFunction("DockWindowRefresh"));
      if (!refresh) return false;
      refresh();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("reference dock-own-refresh ",0)==0) {
      const auto document=dockedDocument(mainWindow ? mainWindow() : nullptr);
      const auto refresh=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowRefreshForHWND"));
      bool floating=false;
      if (!document || !refresh || !getDock || getDock(document,&floating)<0) return false;
      refresh(document);
      return true;
    }
#endif
    if (target.rfind("reference clear ",0)==0) {
      const auto clear=reinterpret_cast<void(*)()>(sdkFunction("ClearPeakCache"));
      if (!clear) return false;
      clear();
      return true;
    }
    const bool dirtyTargetTrack=target.rfind("reference dirty-track ",0)==0;
    const bool dirtyTargetItem=target.rfind("reference dirty-item ",0)==0;
    const bool dirtyControlTrack=target.rfind("reference dirty-reference-track ",0)==0;
    const bool dirtyControlItem=target.rfind("reference dirty-reference-item ",0)==0;
    if (dirtyTargetTrack || dirtyTargetItem || dirtyControlTrack || dirtyControlItem) {
      const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      const auto mark=reinterpret_cast<void(*)(MediaTrack*,MediaItem*)>(sdkFunction("MarkTrackItemsDirty"));
      if (!getTrack || !getItem || !mark) return false;
      const auto track=getTrack(nullptr,dirtyControlTrack || dirtyControlItem ? 1 : 0);
      if (!track) return false;
      if (dirtyTargetTrack || dirtyControlTrack) mark(track,nullptr);
      else if (const auto item=getItem(track,0)) mark(nullptr,item);
      else return false;
      return true;
    }
    if (target.rfind("reference midi ",0)==0) {
      const auto editor=midiWindow ? midiWindow() : nullptr;
      const auto getTake=reinterpret_cast<MediaItem_Take*(*)(HWND)>(sdkFunction("MIDIEditor_GetTake"));
      const auto refresh=reinterpret_cast<void(*)(MediaItem_Take*)>(sdkFunction("MIDI_RefreshEditors"));
      if (!editor || !getTake || !refresh) return false;
      const auto take=getTake(editor);
      if (!take) return false;
      refresh(take);
      return true;
    }
    if (target.rfind("reference midi-callback ",0)==0) {
      const auto take=fixtureTake();
      const auto refresh=reinterpret_cast<void(*)(MediaItem_Take*)>(sdkFunction("MIDI_RefreshEditors"));
      if (!take || !refresh || !midiRefreshCount) return false;
      refresh(take);
      return true;
    }
    const bool refFx=target.rfind("reference focus-fx ",0)==0, refMidi=target.rfind("reference focus-midi ",0)==0;
    if (refFx || refMidi) {
      const auto window=refFx ? fixtureFxWindow() : midiWindow ? midiWindow() : nullptr;
      const auto update=reinterpret_cast<void(*)(HWND)>(sdkFunction("screenset_updateLastFocus"));
      if (!window || !update) return false;
      update(window);
      return true;
    }
    return false;
  }

#ifdef _WIN32
  static LONG CALLBACK observeSecondaryListAccess(EXCEPTION_POINTERS* exception) {
    const auto record=exception->ExceptionRecord;
    if (record->ExceptionCode!=EXCEPTION_GUARD_PAGE || record->NumberParameters<2)
      return EXCEPTION_CONTINUE_SEARCH;
    const auto base=guardedSecondaryList.load();
    const auto address=record->ExceptionInformation[1];
    if (!base || address<base || address-base>=secondaryListPageSize) return EXCEPTION_CONTINUE_SEARCH;
    ++secondaryListAccesses;
    return EXCEPTION_CONTINUE_EXECUTION;
  }

  void probeMidiSecondaryList(std::string_view command) {
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
    const auto enumTakes=reinterpret_cast<MediaItem_Take*(*)(HWND,int,bool)>(sdkFunction("MIDIEditor_EnumTakes"));
    const auto valid=reinterpret_cast<bool(*)(ReaProject*,void*,const char*)>(sdkFunction("ValidatePtr2"));
    if (!get || !active || !enumTakes || !valid) return;
    const std::array<MediaItem_Take*,3> takes={fixtureTake(1),fixtureTake(2),fixtureTake(3)};
    std::array<PCM_source*,3> sources{};
    for (size_t i=0;i<takes.size();++i)
      if (takes[i]) sources[i]=get(takes[i]);
    if (!sources[0]) return;

    int result=-1;
    if (command=="guard-status" || command=="guard-check") {
      const auto base=guardedSecondaryList.load();
      if (!base) return;
      const auto accesses=secondaryListAccesses.load();
      if (command=="guard-check") {
        const auto volatile* data=reinterpret_cast<PCM_source* volatile*>(base);
        (void)*data;
      }
      modeProbeResult=std::to_string(accesses)+" "+std::to_string(secondaryListAccesses.load());
      return;
    } else if (command=="guard-attach") {
      if (!sources[1] || !sources[2] || secondaryListHandler) return;
      SYSTEM_INFO info{};
      GetSystemInfo(&info);
      secondaryListPageSize=info.dwPageSize;
      auto* list=static_cast<PCM_source**>(VirtualAlloc(nullptr,secondaryListPageSize,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
      if (!list) return;
      guardedSecondaryList=reinterpret_cast<std::uintptr_t>(list);
      secondaryListHandler=AddVectoredExceptionHandler(1,observeSecondaryListAccess);
      if (!secondaryListHandler) return;
      list[0]=sources[1];
      list[1]=sources[2];
      result=sources[0]->Extended(PCM_SOURCE_EXT_SETSECONDARYSOURCELIST,list,reinterpret_cast<void*>(2),
                                  reinterpret_cast<void*>(1));
      DWORD previous=0;
      if (!VirtualProtect(list,secondaryListPageSize,PAGE_READWRITE|PAGE_GUARD,&previous)) return;
    } else if (command.rfind("list ",0)==0) {
      int receiver=0, mask=0, close=0, nullList=0;
      if (std::sscanf(std::string(command).c_str(),"list %d %d %d %d",&receiver,&mask,&close,&nullList)!=4 ||
          receiver<0 || receiver>=3 || !sources[receiver] || mask<0 || mask>3 ||
          ((mask&1) && !sources[1]) || ((mask&2) && !sources[2]) || secondaryListsUsed==secondaryLists.size())
        return;
      // Keep every submitted array alive through the host's editor lifetime.
      auto& list=secondaryLists[secondaryListsUsed++];
      intptr_t count=0;
      for (int i=1;i<3;++i)
        if (mask&(1<<(i-1))) list[count++]=sources[i];
      result=sources[receiver]->Extended(PCM_SOURCE_EXT_SETSECONDARYSOURCELIST,
        nullList ? nullptr : list.data(),reinterpret_cast<void*>(count),
        reinterpret_cast<void*>(static_cast<intptr_t>(close)));
    } else if ((command=="attach-b" || command=="attach-c" || command=="detach-b" || command=="detach-c")) {
      const auto source=sources[command.back()=='b' ? 1 : 2];
      if (!source) return;
      result=command.rfind("attach",0)==0 ?
        source->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,sources[0],nullptr,nullptr) :
        source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
    }

    modeProbeResult=std::to_string(result);
    for (auto* source:sources) {
      const auto status=source ? source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr) : -1;
      modeProbeResult+=" "+std::to_string(status);
    }
    modeProbeResult+=" |";
    if (const auto editor=active()) {
      for (int i=0;i<32;++i) {
        auto* take=enumTakes(editor,i,false);
        if (!take) break;
        const auto match=std::find(takes.begin(),takes.end(),take);
        const auto index=valid(nullptr,take,"MediaItem_Take*") ? (match==takes.end() ? 0 : match-takes.begin()+1) : -1;
        modeProbeResult+=" "+std::to_string(index);
      }
    }
    for (auto* source:sources) {
      modeProbeResult+=" |";
      if (!source) continue;
      for (const bool second:{false,true}) {
        std::array<ReaSample,32> peaks{};
        std::array<std::uint32_t,16> data;
        data.fill(0xa5a5a5a5u);
        PCM_source_peaktransfer_t block{};
        block.peakrate=32;
        block.samplerate=48000;
        block.nchpeaks=1;
        block.numpeak_points=static_cast<int>(peaks.size());
        block.peaks=peaks.data();
        if (second) {
          block.extra_requested_data_type2=PEAKINFO_EXTRADATA_MIDITEXT;
          block.extra_requested_data2=data.data();
        } else {
          block.extra_requested_data_type=PEAKINFO_EXTRADATA_MIDITEXT;
          block.extra_requested_data=data.data();
        }
        source->GetPeakInfo(&block);
        const auto bytes=reinterpret_cast<const unsigned char*>(data.data());
        const auto written=std::count_if(bytes,bytes+sizeof(data),[](auto byte){return byte!=0xa5;});
        const auto count=second ? block.extra_requested_data_out2 : block.extra_requested_data_out;
        const auto extent=std::find_if(std::make_reverse_iterator(bytes+sizeof(data)),std::make_reverse_iterator(bytes),
          [](auto byte){return byte!=0xa5;}).base()-bytes;
        modeProbeResult+=" "+std::to_string(count)+" "+std::to_string(written)+" "+std::to_string(extent);
      }
    }
  }

  void probeMidiEditorTransfer(std::string_view command) {
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
    const auto editorTake=reinterpret_cast<MediaItem_Take*(*)(HWND)>(sdkFunction("MIDIEditor_GetTake"));
    const auto enumerate=reinterpret_cast<MediaItem_Take*(*)(HWND,int,bool)>(sdkFunction("MIDIEditor_EnumTakes"));
    const auto action=reinterpret_cast<bool(*)(HWND,int)>(sdkFunction("MIDIEditor_OnCommand"));
    const auto create=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    if (!get || !active || !editorTake || !enumerate || !action || !create || !destroy) return;
    const std::array<MediaItem_Take*,3> takes={fixtureTake(1),fixtureTake(2),fixtureTake(3)};
    if (!takes[0] || !takes[1] || !takes[2]) return;
    const std::array<PCM_source*,3> sources={get(takes[0]),get(takes[1]),get(takes[2])};
    if (!sources[0] || !sources[1] || !sources[2]) return;
    const auto live=[&](size_t index) {
      const auto window=transferEditors[index];
      return window && IsWindow(window) && editorTake(window)==takes[index] ? window : nullptr;
    };
    const auto status=[](PCM_source* source) {
      return source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    };
    if (command=="per-item") {
      const auto editor=active();
      const auto bar=editor ? GetMenu(editor) : nullptr;
      if (!bar || editorTake(editor)!=takes[0]) return;
      const auto label=[](HMENU menu,int index) {
        char text[256]{};
        GetMenuStringA(menu,index,text,sizeof(text),MF_BYPOSITION);
        std::string result(text);
        result.erase(std::remove(result.begin(),result.end(),'&'),result.end());
        return result;
      };
      modeProbeResult="menus";
      for (int i=0;i<GetMenuItemCount(bar);++i) {
        const auto top=label(bar,i);
        modeProbeResult+=" | "+top;
        if (top!="Contents" && top!="Options") continue;
        const auto menu=GetSubMenu(bar,i);
        SendMessage(editor,WM_INITMENUPOPUP,reinterpret_cast<WPARAM>(menu),i);
        for (int j=0; j<GetMenuItemCount(menu); ++j) {
          const auto title=label(menu,j);
          modeProbeResult+=" | "+title;
          if (title.rfind("One MIDI editor per",0)!=0) continue;
          const auto sub=GetSubMenu(menu,j);
          for (int k=0;k<GetMenuItemCount(sub);++k) {
            const auto option=label(sub,k);
            modeProbeResult+=" | "+option;
            if (option.find("item")==std::string::npos) continue;
            const auto id=GetMenuItemID(sub,k);
            if (id==UINT(-1)) continue;
            if (!(GetMenuState(sub,k,MF_BYPOSITION)&MF_CHECKED) && !action(editor,id)) continue;
            transferEditors[0]=editor;
            modeProbeResult="configured "+std::to_string(id)+" "+option;
            return;
          }
        }
      }
      return;
    }
    int result=-1;
    if (command=="capture-b") {
      const auto editor=active();
      if (!live(0) || !editor || editor==live(0) || editorTake(editor)!=takes[1]) return;
      transferEditors[1]=editor;
      result=1;
    } else if (command=="active-id") {
      const auto editor=active();
      result=editor && editor==live(0) ? 1 : editor && editor==live(1) ? 2 : 0;
    } else if (command.rfind("message-",0)==0) {
      const auto window=live(command.back()=='a' ? 0 : 1);
      if (!window || !IsWindowVisible(window) || GetWindowThreadProcessId(window,nullptr)!=GetCurrentThreadId()) return;
      RECT area{};
      if (!GetClientRect(window,&area)) return;
      POINT point{area.right*3/4,area.bottom/2};
      if (!ClientToScreen(window,&point)) return;
      auto receiver=WindowFromPoint(point);
      if (receiver!=window && !IsChild(window,receiver)) { result=0; }
      else if (GetWindowThreadProcessId(receiver,nullptr)==GetCurrentThreadId() && ScreenToClient(receiver,&point)) {
        POINT before{},after{};
        GetCursorPos(&before);
        const bool pair=command.rfind("message-pair-",0)==0;
        const bool sync=command.rfind("message-sync-",0)==0;
        int reply=0;
        if (!pair) reply=static_cast<int>(SendMessageW(receiver,WM_MOUSEACTIVATE,
          reinterpret_cast<WPARAM>(GetAncestor(receiver,GA_ROOT)),MAKELPARAM(HTCLIENT,WM_LBUTTONDOWN)));
        bool delivered=true;
        if (pair) {
          const LPARAM coordinates=MAKELPARAM(point.x,point.y);
          delivered=PostMessageW(receiver,WM_LBUTTONDOWN,MK_LBUTTON,coordinates) &&
            PostMessageW(receiver,WM_LBUTTONUP,0,coordinates);
        } else if (sync) {
          const LPARAM coordinates=MAKELPARAM(point.x,point.y);
          SendMessageW(receiver,WM_LBUTTONDOWN,MK_LBUTTON,coordinates);
          SendMessageW(receiver,WM_LBUTTONUP,0,coordinates);
        }
        GetCursorPos(&after);
        result=(delivered ? 1 : 0) | (before.x==after.x && before.y==after.y ? 2 : 0) | (reply<<4);
      }
    } else if (command=="read-click-messages") {
      stopEditorMessages();
      modeProbeResult=std::to_string(editorMessageCount);
      for (std::size_t i=0;i<editorMessageCount;++i) modeProbeResult+=" "+std::to_string(editorMessages[i]);
      return;
    } else if (command=="reveal-dock-a" || command=="reveal-dock-b") {
      const auto window=live(command.back()=='a' ? 0 : 1);
      const auto root=window ? GetAncestor(window,GA_ROOT) : nullptr;
      const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
      if (!root || !activate) return;
      RECT work{};
      if (!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)) return;
      RECT docks{work.left,work.top,work.left+(work.right-work.left)*3/5,work.bottom};
      EnumThreadWindows(GetCurrentThreadId(),[](HWND candidate,LPARAM data) -> BOOL {
        wchar_t kind[64]{};
        GetClassNameW(candidate,kind,64);
        const auto& docks=*reinterpret_cast<const RECT*>(data);
        if (!std::wcscmp(kind,L"ReaWebAPI.Window"))
          SetWindowPos(candidate,nullptr,docks.right+8,docks.top+40,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
        return TRUE;
      },reinterpret_cast<LPARAM>(&docks));
      SetWindowPos(root,HWND_TOP,work.left+10,work.top+10,docks.right-docks.left-24,work.bottom-work.top-32,0);
      activate(window);
      result=IsWindowVisible(window)!=FALSE;
    } else if (command=="setactive-a" || command=="setactive-b" ||
               command=="setactive-dock-a" || command=="setactive-dock-b") {
      const auto target=live(command.back()=='a' ? 0 : 1);
      if (!target) return;
      if (command.rfind("setactive-dock-",0)==0) {
        const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
        if (!activate) return;
        activate(target);
      }
      const auto root=GetAncestor(target,GA_ROOT);
      if (command.rfind("setactive-dock-",0)==0 && root)
        SetWindowPos(root,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
      DWORD foreground=0;
      GetWindowThreadProcessId(GetForegroundWindow(),&foreground);
      const bool localForeground=foreground==GetCurrentProcessId();
      if (root && localForeground && GetWindowThreadProcessId(root,nullptr)==GetCurrentThreadId()) SetActiveWindow(root);
      result=(localForeground ? 1 : 0) | (root && GetActiveWindow()==root ? 2 : 0) |
        (active()==target ? 4 : 0) | (root==target ? 8 : 0);
    } else if (command.rfind("focus-",0)==0) {
      const size_t index=command.back()=='a' ? 0 : 1;
      const auto target=live(index), peer=live(1-index);
      if (!target || !peer) return;
      const auto count=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("CountSelectedMediaItems"));
      const auto selected=reinterpret_cast<MediaItem*(*)(ReaProject*,int)>(sdkFunction("GetSelectedMediaItem"));
      if (!count || !selected) return;
      const auto selection=[&] {
        std::vector<MediaItem*> items;
        for (int i=0,n=count(nullptr);i<n;++i) items.push_back(selected(nullptr,i));
        return items;
      };
      const auto before=selection();
      if (command.rfind("focus-dock-",0)==0) {
        const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
        if (!activate) return;
        activate(target);
      }
      auto receiver=target;
      if (command.find("-child-")!=command.npos) {
        for (int i=0;i<8;++i) {
          RECT area{};
          if (!GetClientRect(receiver,&area)) break;
          const POINT center{(area.right+area.left)/2,(area.bottom+area.top)/2};
          const auto child=ChildWindowFromPointEx(receiver,center,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
          if (!child || child==receiver) break;
          receiver=child;
        }
        if (receiver==target) receiver=nullptr;
      }
      const bool sameThread=receiver && GetWindowThreadProcessId(receiver,nullptr)==GetCurrentThreadId();
      const bool visible=receiver && IsWindowVisible(receiver);
      if (sameThread && visible) SetFocus(receiver);
      const auto focused=GetFocus();
      result=(receiver && (focused==receiver || IsChild(receiver,focused)) ? 1 : 0) |
        (active()==target && live(index)==target ? 2 : 0) |
        (live(index)==target && live(1-index)==peer ? 4 : 0) | (before==selection() ? 8 : 0) |
        (sameThread ? 16 : 0) | (visible ? 32 : 0);
    } else if (command=="reopen-a" || command=="reopen-b") {
      const size_t index=command.back()=='a' ? 0 : 1;
      const auto target=live(index), peer=live(1-index);
      if (!target || !peer) return;
      const auto takeItem=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
      const auto countSelected=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("CountSelectedMediaItems"));
      const auto selectedItem=reinterpret_cast<MediaItem*(*)(ReaProject*,int)>(sdkFunction("GetSelectedMediaItem"));
      const auto selectAll=reinterpret_cast<void(*)(ReaProject*,bool)>(sdkFunction("SelectAllMediaItems"));
      const auto select=reinterpret_cast<void(*)(MediaItem*,bool)>(sdkFunction("SetMediaItemSelected"));
      const auto valid=reinterpret_cast<bool(*)(ReaProject*,void*,const char*)>(sdkFunction("ValidatePtr2"));
      const auto mainAction=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      if (!takeItem || !countSelected || !selectedItem || !selectAll || !select || !valid || !mainAction) return;
      std::vector<MediaItem*> selection;
      const int count=countSelected(nullptr);
      for (int i=0;i<count;++i) selection.push_back(selectedItem(nullptr,i));
      const auto item=takeItem(takes[index]);
      if (!item) return;
      selectAll(nullptr,false);
      select(item,true);
      mainAction(40153,0);
      const auto opened=active();
      selectAll(nullptr,false);
      for (const auto prior:selection) if (prior && valid(nullptr,prior,"MediaItem*")) select(prior,true);
      std::vector<MediaItem*> restored;
      for (int i=0;i<countSelected(nullptr);++i) restored.push_back(selectedItem(nullptr,i));
      result=(opened==target ? 1 : 0) | (active()==target ? 2 : 0) |
        (live(index)==target && live(1-index)==peer ? 4 : 0) | (restored==selection ? 8 : 0);
    } else if (command=="prepare-click" && live(0) && live(1)) {
      RECT work{};
      SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
      const int width=(work.right-work.left)/2-16;
      const int height=(work.bottom-work.top)*3/4;
      result=width>300 && height>260;
      for (int i=0;result && i<2;++i)
        result=SetWindowPos(live(i),HWND_TOP,work.left+8+i*(width+16),work.top+30,width,height,SWP_NOACTIVATE)!=FALSE;
    } else if (command=="click-a" || command=="click-b" || command.rfind("trace-click-",0)==0) {
      const auto window=live(command.back()=='a' ? 0 : 1);
      if (!window) return;
      if (command.rfind("trace-click-dock-",0)==0) {
        const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
        if (!activate) return;
        activate(window);
        const auto root=GetAncestor(window,GA_ROOT);
        if (root) SetWindowPos(root,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
      }
      RECT client{};
      if (!GetClientRect(window,&client)) return;
      POINT point{client.right*3/4,client.bottom/2};
      if (!ClientToScreen(window,&point)) return;
      auto hit=WindowFromPoint(point);
      if (command.rfind("trace-click-dock-",0)==0 && hit!=window && !IsChild(window,hit)) {
        for (int x : {6,5,4,3,2}) {
          POINT candidate{client.right*x/8,client.bottom/2};
          if (!ClientToScreen(window,&candidate)) continue;
          const auto child=WindowFromPoint(candidate);
          if (child==window || IsChild(window,child)) { point=candidate; hit=child; break; }
        }
      }
      if (hit!=window && !IsChild(window,hit)) {
        if (command.rfind("trace-click-dock-",0)==0) {
          wchar_t kind[128]{};
          GetClassNameW(hit,kind,128);
          RECT area{};
          GetWindowRect(window,&area);
          if (const auto diagnostic=std::fopen((request.substr(0,request.find_last_of("/\\")+1)+"sdk-dock-hit.txt").c_str(),"a")) {
            std::fprintf(diagnostic,"%ld %ld %ld %ld at %ld %ld: %ls (visible %d)\n",
              area.left,area.top,area.right,area.bottom,point.x,point.y,kind,IsWindowVisible(window));
            std::fclose(diagnostic);
          }
        }
        result=-2;
      } else if (SetCursorPos(point.x,point.y)) {
        if (command.rfind("trace-click-",0)==0) {
          stopEditorMessages();
          editorMessageTarget=window;
          editorMessageCount=0;
          editorMessageHook=SetWindowsHookExW(WH_CALLWNDPROCRET,&captureEditorMessage,nullptr,GetCurrentThreadId());
          editorQueueHook=SetWindowsHookExW(WH_GETMESSAGE,&captureEditorQueue,nullptr,GetCurrentThreadId());
          if (!editorMessageHook || !editorQueueHook) { stopEditorMessages(); return; }
        }
        INPUT input[2]{};
        input[0].type=input[1].type=INPUT_MOUSE;
        input[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
        input[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
        result=static_cast<int>(SendInput(2,input,sizeof(INPUT)));
      }
    } else if (command=="activation-actions") {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto actions=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      if (!section || !actions) return;
      modeProbeResult="actions";
      for (int id:{0,32060}) {
        auto* group=section(id);
        if (!group) continue;
        for (int i=0;i<16000;++i) {
          const char* name=nullptr;
          const auto actionId=actions(group,i,&name);
          if (!actionId || !name) break;
          std::string label(name);
          std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
          if ((label.find("focus")!=std::string::npos && (id==32060 || label.find("midi")!=std::string::npos)) ||
              (id==32060 && (label.find("edit cursor")!=std::string::npos || label.find("dock")!=std::string::npos)))
            modeProbeResult+=" | "+std::to_string(id)+" "+std::to_string(actionId)+" "+label;
        }
      }
      return;
    } else if (command=="open-a" || command=="open-b") {
      const size_t index=command.back()=='a' ? 0 : 1;
      if (!live(index) || !mainWindow) return;
      result=sources[index]->Extended(PCM_SOURCE_EXT_OPENEDITOR,mainWindow(),nullptr,nullptr);
    } else if (command=="dock-activate-a" || command=="dock-activate-b") {
      const size_t index=command.back()=='a' ? 0 : 1;
      const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
      if (!activate || !live(index)) return;
      activate(live(index));
      result=active()==live(index);
    } else if (command=="dock-state-a" || command=="dock-state-b") {
      const size_t index=command.back()=='a' ? 0 : 1;
      if (!getDock || !live(index)) return;
      bool floating=false;
      result=getDock(live(index),&floating);
    } else if (command.rfind("editor-action ",0)==0) {
      int index=0, actionId=0;
      if (std::sscanf(std::string(command).c_str(),"editor-action %d %d",&index,&actionId)!=2 ||
          index<0 || index>=2 || !live(index)) return;
      result=action(live(index),actionId);
    } else if (command=="attach-a" || command=="attach-b") {
      const size_t index=command.back()=='a' ? 0 : 1;
      if (!live(index)) return;
      result=sources[2]->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,sources[index],nullptr,nullptr);
    } else if (command=="detach-c") {
      result=sources[2]->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
    } else if (command=="close-a" || command=="close-b") {
      if (const auto editor=live(command.back()=='a' ? 0 : 1)) result=action(editor,2);
    } else if (command=="independent-a") {
      if (!live(0)) return;
      if (!independentMidiSource) independentMidiSource=create("MIDI");
      if (!independentMidiSource || status(independentMidiSource)!=0) return;
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,sources[0],nullptr,nullptr);
    } else if (command=="independent-detach" && independentMidiSource) {
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
    } else if (command=="independent-destroy" && independentMidiSource && !live(0) && !live(1)) {
      if (status(independentMidiSource)!=0) return;
      destroy(independentMidiSource);
      independentMidiSource=nullptr;
      result=1;
    }
    modeProbeResult=std::to_string(result);
    for (auto* source:sources) modeProbeResult+=" "+std::to_string(status(source));
    modeProbeResult+=" "+std::to_string(independentMidiSource ? status(independentMidiSource) : -1);
    for (size_t index=0;index<transferEditors.size();++index) {
      modeProbeResult+=" |";
      if (const auto editor=live(index)) for (int i=0;i<32;++i) {
        const auto take=enumerate(editor,i,false);
        if (!take) break;
        const auto match=std::find(takes.begin(),takes.end(),take);
        modeProbeResult+=" "+std::to_string(match!=takes.end() ? match-takes.begin()+1 : 0);
      }
    }
  }

  void probeIndependentMidiFile(std::string_view command) {
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<PCM_source*(*)(const char*,bool)>(sdkFunction("PCM_Source_CreateFromFileEx"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    if (!get || !create || !destroy) return;
    const auto take=fixtureTake(1);
    auto* primary=take ? get(take) : nullptr;
    if (!primary) return;
    const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-independent.mid";
    const auto status=[](PCM_source* source) {
      return source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    };
    int result=-1;
    const bool temporary=command.rfind("take-",0)==0;
    auto* tempTake=temporary ? fixtureTake(2) : nullptr;
    auto* tempTrack=temporary ? fixtureTrack(2) : nullptr;
    const auto obtainItem=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
    auto* tempItem=tempTake && obtainItem ? obtainItem(tempTake) : nullptr;
    if (temporary && (!tempTake || !tempTrack || !tempItem)) return;
    auto* source=temporary ? get(tempTake) : independentMidiSource;
    const auto check_file=[&] {
      const auto file=CreateFileA(path.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
      if (file==INVALID_HANDLE_VALUE) return 0;
      CloseHandle(file);
      return 1;
    };
    if (command=="create" || command=="create-memory") {
      if (independentMidiSource) return;
      if (command=="create") independentMidiSource=create(path.c_str(),true);
      else {
        const auto createType=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
        if (!createType) return;
        independentMidiSource=createType("MIDI");
      }
      result=independentMidiSource!=nullptr;
      source=independentMidiSource;
    } else if (command=="open-independent" && independentMidiSource && mainWindow) {
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_OPENEDITOR,mainWindow(),nullptr,nullptr);
    } else if (command=="attach" && independentMidiSource && status(primary)==1) {
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,primary,nullptr,nullptr);
    } else if (command=="attach-implicit" && independentMidiSource && status(primary)==1) {
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,nullptr,nullptr,nullptr);
    } else if (command=="detach" && independentMidiSource) {
      result=independentMidiSource->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
    } else if (command=="destroy" && independentMidiSource && status(primary)==0 && status(independentMidiSource)==0) {
      destroy(independentMidiSource);
      independentMidiSource=nullptr;
      source=nullptr;
      result=check_file();
    } else if (command=="take-adopt") {
      const auto set=reinterpret_cast<void*(*)(MediaItem_Take*,const char*,void*)>(sdkFunction("GetSetMediaItemTakeInfo"));
      if (!set || (source && (!source->GetType() || std::strcmp(source->GetType(),"EMPTY")))) return;
      auto* incoming=create(path.c_str(),true);
      if (!incoming) return;
      auto* previous=source;
      set(tempTake,"P_SOURCE",incoming);
      source=get(tempTake);
      if (source==incoming) {
        if (previous) destroy(previous);
        result=1;
      } else {
        destroy(incoming);
        result=0;
      }
    } else if (command=="take-context" && source) {
      result=source->Extended(PCM_SOURCE_EXT_SETITEMCONTEXT,tempItem,tempTake,nullptr);
    } else if (command=="take-attach" && source && status(primary)==1) {
      result=source->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,primary,nullptr,nullptr);
    } else if (command=="take-detach" && source) {
      result=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
    } else if (command=="take-delete" && source && status(source)==0) {
      const auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      if (!remove || !remove(tempTrack,tempItem)) return;
      source=nullptr;
      result=check_file();
    }
    modeProbeResult=std::to_string(result)+" "+std::to_string(status(primary));
    if (!source) return;
    MediaItem* owner=nullptr;
    MediaItem_Take* ownerTake=nullptr;
    MediaTrack* ownerTrack=nullptr;
    source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&owner,&ownerTake,&ownerTrack);
    const char* filename=source->GetFileName();
    const char* type=source->GetType();
    const int context=owner || ownerTake || ownerTrack ?
      (temporary && (owner!=tempItem || ownerTake!=tempTake || ownerTrack!=tempTrack) ? -1 : 1) : 0;
    modeProbeResult+=" "+std::to_string(status(source))+" "+std::to_string(source->IsAvailable())+
      " "+std::to_string(filename && *filename)+" "+std::to_string(context);
    for (const bool second:{false,true}) {
      std::array<ReaSample,32> peaks{};
      std::array<unsigned char,64> data;
      data.fill(0xa5);
      PCM_source_peaktransfer_t block{};
      block.peakrate=32;
      block.samplerate=48000;
      block.nchpeaks=1;
      block.numpeak_points=static_cast<int>(peaks.size());
      block.peaks=peaks.data();
      if (second) {
        block.extra_requested_data_type2=PEAKINFO_EXTRADATA_MIDITEXT;
        block.extra_requested_data2=data.data();
      } else {
        block.extra_requested_data_type=PEAKINFO_EXTRADATA_MIDITEXT;
        block.extra_requested_data=data.data();
      }
      source->GetPeakInfo(&block);
      const int points=second ? block.extra_requested_data_out2 : block.extra_requested_data_out;
      const auto changed=std::count_if(data.begin(),data.end(),[](auto byte){return byte!=0xa5;});
      modeProbeResult+=" "+std::to_string(points)+" "+std::to_string(changed);
    }
    if (temporary) {
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto enumerate=reinterpret_cast<MediaItem_Take*(*)(HWND,int,bool)>(sdkFunction("MIDIEditor_EnumTakes"));
      bool member=false;
      if (const auto editor=active ? active() : nullptr; editor && enumerate) {
        for (int i=0;i<32;++i) {
          const auto entry=enumerate(editor,i,false);
          if (!entry || (member=entry==tempTake)) break;
        }
      }
      modeProbeResult+=" "+std::to_string(member);
    }
    modeProbeResult+=" | "+std::string(type ? type : "");
  }

  void probeMediaFileRelease(std::string_view arguments) {
    const auto separator=arguments.find(' ');
    if (separator==arguments.npos) return;
    const auto format=arguments.substr(0,separator);
    const auto step=arguments.substr(separator+1);
    if (format!="wav" && format!="aiff") return;
    namespace fs=std::filesystem;
    const auto app=fs::u8path(request).parent_path();
    const auto old=app/("sdk-relocate."+std::string(format));
    const auto replacement=app/("sdk-direct-copy."+std::string(format));
    const auto saved=app/"sdk-direct-relocation.rpp";
    const auto localHandles=[&] {
      const auto process=GetCurrentProcess();
      const auto file=CreateFileW(old.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                  nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
      if (file==INVALID_HANDLE_VALUE) return 0;
      FILE_ID_INFO expected{};
      const bool identified=GetFileInformationByHandleEx(file,FileIdInfo,&expected,sizeof(expected))!=FALSE;
      CloseHandle(file);
      if (!identified) return -1;
      HPSS snapshot=nullptr;
      if (PssCaptureSnapshot(process,PSS_CAPTURE_HANDLES,0,&snapshot)!=ERROR_SUCCESS) return -1;
      HPSSWALK marker=nullptr;
      int matches=-1;
      if (PssWalkMarkerCreate(nullptr,&marker)==ERROR_SUCCESS) {
        DWORD status=0;
        matches=0;
        PSS_HANDLE_ENTRY entry{};
        while ((status=PssWalkSnapshot(snapshot,PSS_WALK_HANDLES,marker,&entry,sizeof(entry)))==ERROR_SUCCESS) {
          HANDLE candidate=nullptr;
          if (!DuplicateHandle(process,entry.Handle,process,&candidate,0,FALSE,DUPLICATE_SAME_ACCESS)) continue;
          FILE_ID_INFO observed{};
          if (GetFileType(candidate)==FILE_TYPE_DISK &&
              GetFileInformationByHandleEx(candidate,FileIdInfo,&observed,sizeof(observed)) &&
              observed.VolumeSerialNumber==expected.VolumeSerialNumber &&
              !std::memcmp(&observed.FileId,&expected.FileId,sizeof(expected.FileId))) ++matches;
          CloseHandle(candidate);
        }
        if (status!=ERROR_NO_MORE_ITEMS) matches=-1;
        PssWalkMarkerFree(marker);
      }
      PssFreeSnapshot(process,snapshot);
      return matches;
    };
    const auto state=[&] {
      const auto file=CreateFileW(old.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                  nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
      const auto error=file==INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
      if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
      std::string result=std::to_string(error);
      DWORD session=0, reboot=0;
      wchar_t key[CCH_RM_SESSION_KEY+1]{};
      auto rm=RmStartSession(&session,0,key);
      std::vector<RM_PROCESS_INFO> processes;
      UINT needed=0, count=0;
      if (rm==ERROR_SUCCESS) {
        LPCWSTR path=old.c_str();
        rm=RmRegisterResources(session,1,&path,0,nullptr,0,nullptr);
        if (rm==ERROR_SUCCESS) rm=RmGetList(session,&needed,&count,nullptr,&reboot);
        for (int attempt=0;rm==ERROR_MORE_DATA && attempt<3 && needed<1024;++attempt) {
          count=needed;
          processes.resize(count);
          rm=RmGetList(session,&needed,&count,processes.data(),&reboot);
        }
        RmEndSession(session);
      }
      result+=","+std::to_string(rm)+","+std::to_string(GetCurrentProcessId())+","+std::to_string(localHandles());
      if (rm==ERROR_SUCCESS) for (UINT i=0;i<count;++i) {
        const auto pid=processes[i].Process.dwProcessId;
        result+=","+std::to_string(pid);
        if (const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid)) {
          wchar_t image[1024]{};
          DWORD length=static_cast<DWORD>(std::size(image));
          if (QueryFullProcessImageNameW(process,0,image,&length)) result+=":"+fs::path(image).filename().u8string();
          CloseHandle(process);
        }
      }
      return result;
    };
    if (step=="snapshot") { modeProbeResult=state(); return; }
    if (step=="hold") {
      if (moveFixtureLock!=INVALID_HANDLE_VALUE) return;
      moveFixtureLock=CreateFileW(old.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                  nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
      if (moveFixtureLock!=INVALID_HANDLE_VALUE) modeProbeResult=state();
      return;
    }
    if (step=="release") {
      if (moveFixtureLock==INVALID_HANDLE_VALUE) return;
      CloseHandle(moveFixtureLock);
      moveFixtureLock=INVALID_HANDLE_VALUE;
      modeProbeResult=state();
      return;
    }
    if (step=="clear-backup") {
      const auto file=app/"sdk-relocated-move.rpp-bak";
      modeProbeResult=DeleteFileW(file.c_str()) ? "1" : "0";
      return;
    }
    if (step=="reduce") {
      const auto reduce=reinterpret_cast<int(*)(int)>(sdkFunction("reduce_open_files"));
      if (!reduce) return;
      const auto before=state();
      const auto closed=reduce(2);
      modeProbeResult=before+"|"+std::to_string(closed)+"|"+state();
      return;
    }
    if (step=="delete") {
      if (!fs::is_regular_file(saved) || !fs::is_regular_file(replacement)) return;
      const auto before=state();
      const bool removed=DeleteFileW(old.c_str())!=FALSE;
      const auto error=removed ? ERROR_SUCCESS : GetLastError();
      modeProbeResult=before+"|"+std::to_string(error)+"|"+state();
      return;
    }
    if (step!="relink") return;
    const auto sourceOf=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto set=reinterpret_cast<void*(*)(MediaItem_Take*,const char*,void*)>(sdkFunction("GetSetMediaItemTakeInfo"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto save=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Main_SaveProjectEx"));
    if (!sourceOf || !set || !destroy || !save) return;
    const std::array<MediaItem_Take*,2> takes={fixtureTake(1),fixtureTake(2)};
    std::array<PCM_source*,2> previous{};
    std::error_code error;
    if (!fs::copy_file(old,replacement,error) || error) return;
    using Source=std::unique_ptr<PCM_source,decltype(destroy)>;
    std::array<Source,2> copies={Source(nullptr,destroy),Source(nullptr,destroy)};
    for (std::size_t i=0;i<takes.size();++i) {
      previous[i]=takes[i] ? sourceOf(takes[i]) : nullptr;
      if (!previous[i] || !previous[i]->GetFileName() || !fs::equivalent(old,fs::u8path(previous[i]->GetFileName()),error) || error) return;
      auto* duplicate=previous[i]->Duplicate();
      if (!duplicate || duplicate==previous[i]) return;
      copies[i].reset(duplicate);
      if (!copies[i]->SetFileName(replacement.u8string().c_str()) || !copies[i]->IsAvailable()) return;
    }
    if (previous[0]==previous[1]) return;
    for (std::size_t i=0;i<takes.size();++i) {
      set(takes[i],"P_SOURCE",copies[i].get());
      if (sourceOf(takes[i])!=copies[i].get()) {
        for (std::size_t j=0;j<i;++j) set(takes[j],"P_SOURCE",previous[j]);
        return;
      }
    }
    for (auto& copy:copies) copy.release();
    save(nullptr,saved.u8string().c_str(),8);
    auto phases=state();
    for (auto* source:previous) source->SetAvailable(false);
    phases+="|"+state();
    for (auto* source:previous) source->Extended(PCM_SOURCE_EXT_ENDPLAYNOTIFY,nullptr,nullptr,nullptr);
    phases+="|"+state();
    for (auto* source:previous) destroy(source);
    modeProbeResult=phases+"|"+state();
  }

  void probePopulatedStandaloneMidi() {
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto createEvents=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroyEvents=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto take=fixtureTake(1);
    if (!get || !destroy || !createEvents || !destroyEvents || !take || !mainWindow) return;
    auto* original=get(take);
    if (!original) return;
    std::unique_ptr<PCM_source,decltype(destroy)> source(original->Duplicate(),destroy);
    if (!source || source.get()==original || (source->GetFileName() && *source->GetFileName()) ||
        !source->GetType() || std::strcmp(source->GetType(),"MIDI")) return;
    MediaItem* item=nullptr;
    MediaItem_Take* owner=nullptr;
    MediaTrack* track=nullptr;
    source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&item,&owner,&track);
    if (item || owner || track) return;
    std::unique_ptr<MIDI_eventlist,decltype(destroyEvents)> events(createEvents(),destroyEvents);
    if (!events) return;
    PCM_source_transfer_t block{};
    block.samplerate=48000;
    block.length=48000;
    std::vector<ReaSample> samples(block.length);
    block.nch=1;
    block.samples=samples.data();
    block.midi_events=events.get();
    block.force_bpm=120;
    source->GetSamples(&block);
    int count=0, position=0;
    while (events->EnumItems(&position)) ++count;
    const int opened=source->Extended(PCM_SOURCE_EXT_OPENEDITOR,mainWindow(),nullptr,nullptr);
    const int status=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    const int closed=status ? source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr) : 0;
    const int remaining=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    if (remaining) independentMidiSource=source.release();
    modeProbeResult=std::to_string(count)+" "+std::to_string(opened)+" "+std::to_string(status)+" "+
      std::to_string(closed)+" "+std::to_string(remaining);
  }

  void probeNewStandaloneMidi(bool loadState) {
    const auto create=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto createEvents=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroyEvents=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!create || !destroy || !createEvents || !destroyEvents || !mainWindow) return;
    std::unique_ptr<PCM_source,decltype(destroy)> source(create("MIDI"),destroy);
    std::unique_ptr<MIDI_eventlist,decltype(destroyEvents)> input(createEvents(),destroyEvents), output(createEvents(),destroyEvents);
    if (!source || !input || !output || (source->GetFileName() && *source->GetFileName())) return;
    MediaItem* item=nullptr;
    MediaItem_Take* take=nullptr;
    MediaTrack* track=nullptr;
    source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&item,&take,&track);
    if (item || take || track) return;
    int sized=0, written=0;
    if (loadState) {
      struct State : ProjectStateContext {
        std::array<const char*,5> lines{"HASDATA 1 960 QN","E 192 90 43 60","E 384 80 43 00","E 1344 b0 7b 00",">"};
        std::size_t next=0;
        int flags=PROJSTATECTX_SAVE_LOAD;
        void AddLine(const char*,...) override {}
        int GetLine(char* buffer,int length) override {
          if (next==lines.size() || length<1 || std::strlen(lines[next])>=static_cast<std::size_t>(length)) return -1;
          std::strcpy(buffer,lines[next++]);
          return 0;
        }
        INT64 GetOutputSize() override { return 0; }
        int GetTempFlag() override { return flags; }
        void SetTempFlag(int value) override { flags=value; }
      } state;
      written=source->LoadState("<SOURCE MIDI",&state);
      sized=static_cast<int>(state.next);
    } else {
      double start=0, end=4;
      sized=source->Extended(PCM_SOURCE_EXT_SETSIZE,&start,&end,reinterpret_cast<void*>(1));
      MIDI_event_t event{};
      event.frame_offset=4800;
      event.size=3;
      event.midi_message[0]=0x90;
      event.midi_message[1]=67;
      event.midi_message[2]=96;
      input->AddItem(&event);
      event.frame_offset=14400;
      event.midi_message[0]=0x80;
      event.midi_message[2]=0;
      input->AddItem(&event);
      midi_realtime_write_struct_t write{};
      write.srate=48000;
      write.length=48000;
      write.overwritemode=-1;
      write.events=input.get();
      write.item_playrate=1;
      written=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
    }
    source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&item,&take,&track);
    if (item || take || track) return;
    PCM_source_transfer_t block{};
    block.samplerate=48000;
    block.length=48000;
    block.nch=1;
    std::vector<ReaSample> samples(block.length);
    block.samples=samples.data();
    block.midi_events=output.get();
    block.force_bpm=120;
    source->GetSamples(&block);
    int position=0, noteOn=0, noteOff=0;
    while (const auto* entry=output->EnumItems(&position)) {
      if (entry->size!=3 || entry->midi_message[1]!=67) continue;
      noteOn+=entry->is_note_on();
      noteOff+=entry->is_note_off();
    }
    const char* editor=nullptr;
    int previouslyOpen=0;
    const int description=source->Extended(PCM_SOURCE_EXT_GETEDITORSTRING,nullptr,&editor,&previouslyOpen);
    const bool hasDescription=editor && *editor;
    const int opened=source->Extended(PCM_SOURCE_EXT_OPENEDITOR,mainWindow(),nullptr,nullptr);
    const int status=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    const int closed=status ? source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr) : 0;
    const int remaining=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
    if (remaining) independentMidiSource=source.release();
    modeProbeResult=std::to_string(sized)+" "+std::to_string(written)+" "+std::to_string(noteOn)+" "+
      std::to_string(noteOff)+" "+std::to_string(description)+" "+std::to_string(hasDescription)+" "+
      std::to_string(previouslyOpen)+" "+std::to_string(opened)+" "+std::to_string(status)+" "+
      std::to_string(closed)+" "+std::to_string(remaining);
  }

  void probeSourceOperations() {
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto count=reinterpret_cast<int(*)(MediaItem_Take*,int*,int*,int*)>(sdkFunction("MIDI_CountEvts"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroyEvents=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto makeSource=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    if (!take || !get || !count || !create || !destroyEvents || !makeSource || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroyEvents)> events(create(),destroyEvents);
    std::unique_ptr<PCM_source,decltype(destroy)> slices(makeSource(fixturePeakType),destroy);
    if (!source || !events || !slices) return;
    std::vector<ReaSample> samples(48000);
    PCM_source_transfer_t block{};
    block.samplerate=48000;
    block.nch=1;
    block.length=static_cast<int>(samples.size());
    block.samples=samples.data();
    block.midi_events=events.get();
    block.force_bpm=120;
    const auto opaque=[](int flags){return reinterpret_cast<void*>(static_cast<intptr_t>(flags));};
    for (int flags:std::array<int,3>{RAWMIDI_NOTESONLY,RAWMIDI_UNFILTERED,RAWMIDI_CHANNELFILTER|(1<<4)}) {
      events->Empty();
      const auto status=source->Extended(PCM_SOURCE_EXT_GETRAWMIDIEVENTS,&block,opaque(flags),nullptr);
      int cursor=0, size=0;
      for (auto* entry=events->EnumItems(&cursor); entry; entry=events->EnumItems(&cursor)) ++size;
      if (modeProbeResult=="unavailable") modeProbeResult.clear();
      modeProbeResult+=std::to_string(status)+" "+std::to_string(size)+" ";
    }
    const auto output=request.substr(0,request.find_last_of("/\\")+1)+"sdk-source-direct.mid";
    const int exported=source->Extended(PCM_SOURCE_EXT_EXPORTTOFILE,const_cast<char*>(output.c_str()),nullptr,nullptr);
    int index=1;
    double bpm=0;
    REAPER_slice slice{};
    const auto slice_count=slices->Extended(PCM_SOURCE_EXT_ENUMSLICES,&index,nullptr,&bpm);
    slice.flag=1;
    const auto got_slice=slices->Extended(PCM_SOURCE_EXT_ENUMSLICES,&index,&slice,&bpm);
    int notes_before=0,notes_after=0,notes_added=0;
    count(take,&notes_before,nullptr,nullptr);
    double min_length=.125;
    bool deleted=false;
    const auto removed=source->Extended(PCM_SOURCE_EXT_DELETEMIDINOTES,&min_length,nullptr,&deleted);
    count(take,&notes_after,nullptr,nullptr);
    events->Empty();
    MIDI_event_t event{};
    event.size=3;
    event.frame_offset=4800;
    event.midi_message[0]=0x90; event.midi_message[1]=67; event.midi_message[2]=96;
    events->AddItem(&event);
    event.frame_offset=14400; event.midi_message[0]=0x80; event.midi_message[2]=0;
    events->AddItem(&event);
    midi_realtime_write_struct_t write{};
    write.srate=48000;
    write.length=48000;
    write.overwritemode=-1;
    write.events=events.get();
    write.item_playrate=1;
    const int added=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
    count(take,&notes_added,nullptr,nullptr);
    double begin=0, end=8;
    const auto before=source->GetLengthBeats();
    const int resized=source->Extended(PCM_SOURCE_EXT_SETSIZE,&begin,&end,opaque(1));
    const auto after=source->GetLengthBeats();
    std::unique_ptr<PCM_source,decltype(destroy)> preview(source->Duplicate(),destroy);
    double tempo=90,source_tempo=0,preview_tempo=0;
    int signature=0;
    int tempo_result=0,preview_available=0,tempo_get=0;
    if (preview && preview.get()!=source) {
      tempo_result=preview->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&tempo,nullptr,nullptr);
      tempo_get=preview->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&source_tempo,&signature,&preview_tempo);
      preview_available=preview->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,nullptr,nullptr,nullptr);
    } else if (preview.get()==source) preview.release();
    const auto end_play=source->Extended(PCM_SOURCE_EXT_ENDPLAYNOTIFY,nullptr,nullptr,nullptr);
    for (double v:{double(exported),double(slice_count),double(got_slice),bpm,slice.m_beatSnapOffset,
                   double(notes_before),double(removed),double(deleted),double(notes_after),double(added),double(notes_added),
                   before,double(resized),begin,end,after,double(tempo_result),double(tempo_get),preview_tempo,
                   double(preview_available),double(end_play)}) modeProbeResult+=std::to_string(v)+" ";
  }

  void probeMidiWriteModes() {
    int mode=0, quantize=0, controller=0;
    if (std::sscanf(target.c_str(),"probe-midi-write-mode %d %d %d",&mode,&quantize,&controller)<2) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!take || !get || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    MIDI_event_t event{};
    event.size=3;
    event.frame_offset=7200;
    event.midi_message[0]=controller ? 0xb0 : 0x90;
    event.midi_message[1]=controller ? 11 : 67;
    event.midi_message[2]=96;
    events->AddItem(&event);
    event.frame_offset=14400;
    event.midi_message[0]=controller ? 0xb0 : 0x80;
    event.midi_message[2]=controller ? 48 : 0;
    events->AddItem(&event);
    std::array<unsigned int,48*4> actives{};
    midi_realtime_write_struct_t write{};
    write.global_time=.5;
    write.srate=48000;
    write.length=48000;
    write.overwritemode=mode;
    write.events=events.get();
    write.item_playrate=1;
    if (mode>0) write.overwrite_actives=actives.data();
    midi_quantize_mode_t quant{};
    quant.doquant=true;
    quant.quantamt=.5;
    quant.quantstrength=100;
    quant.range_max=100;
    const int status=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,quantize ? &quant : nullptr,nullptr);
    modeProbeResult=std::to_string(status)+" "+std::to_string(std::count_if(actives.begin(),actives.end(),[](auto value) { return value!=0; }));
  }

  void probeMidiQuantization() {
    int mode=0,strength=0,swing=0,lower=0,upper=0,size=0,direction=0;
    if (std::sscanf(target.c_str(),"probe-midi-quant %d %d %d %d %d %d %d",
                    &mode,&strength,&swing,&lower,&upper,&size,&direction)!=7) return;
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto take=fixtureTake(1);
    if (!take || !get || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    const std::array<std::array<int,3>,10> input{{{600,0x90,70},{775,0x80,70},{840,0x90,71},{1050,0x80,71},
      {1075,0x90,72},{1115,0x90,74},{1120,0x80,74},{1265,0x80,72},{1300,0x90,73},{1443,0x80,73}}};
    for (const auto& [ppq,status,pitch]:input) {
      MIDI_event_t event{};
      event.size=3;
      event.frame_offset=ppq*25;
      event.midi_message[0]=static_cast<unsigned char>(status);
      event.midi_message[1]=static_cast<unsigned char>(pitch);
      event.midi_message[2]=status==0x90 ? 96 : 0;
      events->AddItem(&event);
    }
    std::array<unsigned int,48*4> active{};
    midi_realtime_write_struct_t write{};
    write.srate=48000;
    write.length=48000;
    write.overwritemode=mode;
    write.events=events.get();
    write.item_playrate=1;
    if (mode>0) write.overwrite_actives=active.data();
    const midi_quantize_mode_t quant{strength>0,static_cast<char>(direction),static_cast<char>(size),
      static_cast<char>(strength),.5,static_cast<char>(swing),static_cast<char>(lower),static_cast<char>(upper)};
    auto options=quant;
    const auto result=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,quant.doquant ? &options : nullptr,nullptr);
    modeProbeResult=std::to_string(result);
  }

  void probeMidiCrossBlock() {
    int mode=0,retain=0;
    if (std::sscanf(target.c_str(),"probe-midi-cross %d %d",&mode,&retain)!=2) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!take || !get || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    std::array<unsigned int,48*4> active{};
    midi_realtime_write_struct_t write{};
    write.srate=48000;
    write.length=24000;
    write.overwritemode=mode;
    write.events=events.get();
    write.item_playrate=1;
    write.overwrite_actives=active.data();
    const auto add=[&](int frame,unsigned char status,unsigned char pitch,unsigned char velocity) {
      MIDI_event_t event{};
      event.size=3;
      event.frame_offset=frame;
      event.midi_message[0]=status;
      event.midi_message[1]=pitch;
      event.midi_message[2]=velocity;
      events->AddItem(&event);
    };
    add(12000,0x90,70,96);
    add(16000,0xb0,11,81);
    const int first=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
    const auto count=[&] { return std::count_if(active.begin(),active.end(),[](auto bits) { return bits!=0; }); };
    const auto firstActive=count();
    if (!retain) active.fill(0);
    if (retain==2) {
      active[70/32]|=1u<<(70%32);
      active[16*4+11/32]|=1u<<(11%32);
    }
    const auto nextActive=count();
    events->Empty();
    add(12000,0x80,70,0);
    write.global_time=.5;
    const int second=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
    modeProbeResult=std::to_string(first)+" "+std::to_string(firstActive)+" "+
      std::to_string(second)+" "+std::to_string(count())+" "+std::to_string(nextActive);
  }

  void probeMidiWriteTiming() {
    int rate=0,quantize=0,boundary=0,mode=0;
    double start=0,latency=0,cutoff=0;
    if (std::sscanf(target.c_str(),"probe-midi-timing %d %lf %lf %lf %d %d %d",
        &rate,&start,&latency,&cutoff,&quantize,&boundary,&mode)<6) return;
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto take=fixtureTake(1);
    if (!take || !get || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    const std::array<std::array<int,4>,3> input{{{boundary ? 10 : 150,0x90,70,96},
      {200,0xb0,11,81},{300,0x80,70,0}}};
    for (const auto& [ms,status,key,velocity]:input) {
      MIDI_event_t event{};
      event.size=3;
      event.frame_offset=rate*ms/1000;
      event.midi_message[0]=static_cast<unsigned char>(status);
      event.midi_message[1]=static_cast<unsigned char>(key);
      event.midi_message[2]=static_cast<unsigned char>(velocity);
      events->AddItem(&event);
    }
    midi_realtime_write_struct_t write{};
    write.global_time=start;
    write.srate=rate;
    write.length=rate;
    write.overwritemode=mode;
    write.events=events.get();
    write.item_playrate=1;
    write.latency=latency;
    write.do_not_quantize_past_sec=cutoff;
    std::array<unsigned int,48*4> active{};
    if (mode>0) write.overwrite_actives=active.data();
    midi_quantize_mode_t quant{true,1,0,100,.5,0,0,100};
    modeProbeResult=std::to_string(source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,quantize ? &quant : nullptr,nullptr));
  }

  void prepareMidiWriteFixture() {
    double position=0;
    if (std::sscanf(target.c_str(),"probe-midi-write-fixture %lf",&position)!=1) return;
    const auto create=reinterpret_cast<MediaItem*(*)(MediaTrack*,double,double,const bool*)>(sdkFunction("CreateNewMIDIItemInProj"));
    const auto get=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
    const auto count=reinterpret_cast<int(*)(MediaTrack*)>(sdkFunction("CountTrackMediaItems"));
    const auto note=reinterpret_cast<bool(*)(MediaItem_Take*,bool,bool,double,double,int,int,int,const bool*)>(sdkFunction("MIDI_InsertNote"));
    const auto cc=reinterpret_cast<bool(*)(MediaItem_Take*,bool,bool,double,int,int,int,int)>(sdkFunction("MIDI_InsertCC"));
    const auto undo=reinterpret_cast<void(*)(ReaProject*,const char*,int,int)>(sdkFunction("Undo_OnStateChangeEx2"));
    auto* track=fixtureTrack(1);
    if (!track || !create || !get || !count || !note || !cc || !undo || count(track)) return;
    auto* item=create(track,position,position+4,nullptr);
    auto* take=item ? get(item) : nullptr;
    if (!take || !note(take,false,false,990,1150,1,63,96,nullptr) ||
        !cc(take,false,false,1100,0xb0,0,11,23) || !cc(take,false,false,2304,0xb0,0,11,42)) return;
    undo(nullptr,"SDK staged MIDI fixture",-1,-1);
    modeProbeResult="1";
  }

  void probeMidiTakeTiming() {
    int corrected=0;
    double start=0,cycleOrigin=0;
    int blockFrames=24000;
    if (std::sscanf(target.c_str(),"probe-midi-take-time %d %lf %d %lf",&corrected,&start,&blockFrames,&cycleOrigin)<2 ||
        blockFrames<2 || blockFrames>24000) return;
    const auto take=fixtureTake(1);
    const auto sourceOf=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto itemOf=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
    const auto itemValue=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
    const auto value=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
    const auto toPpq=reinterpret_cast<double(*)(MediaItem_Take*,double)>(sdkFunction("MIDI_GetPPQPosFromProjTime"));
    const auto fromPpq=reinterpret_cast<double(*)(MediaItem_Take*,double)>(sdkFunction("MIDI_GetProjTimeFromPPQPos"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!take || !sourceOf || !itemOf || !itemValue || !value || !toPpq || !fromPpq || !create || !destroy) return;
    auto* source=sourceOf(take);
    auto* item=itemOf(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !item || !events) return;
    std::array<unsigned int,48*4> active{};
    midi_realtime_write_struct_t write{};
    write.global_time=start;
    write.global_item_time=corrected ? fromPpq(take,cycleOrigin) : itemValue(item,"D_POSITION");
    write.srate=48000;
    write.length=blockFrames;
    write.overwritemode=65537;
    write.events=events.get();
    write.item_playrate=value(take,"D_PLAYRATE");
    write.overwrite_actives=active.data();
    MIDI_event_t event{};
    event.size=3;
    const int eventFrame=blockFrames/2;
    event.frame_offset=eventFrame;
    event.midi_message[0]=0x90; event.midi_message[1]=70; event.midi_message[2]=96;
    events->AddItem(&event);
    const auto put=[&](double position,unsigned char status,unsigned char velocity) {
      int result=1;
      const int split=corrected==2 && position<1 && position+blockFrames/48000.>1 ? static_cast<int>((1-position)*48000+.5) :
        corrected==3 ? 480 : blockFrames;
      for (int offset=0;offset<blockFrames;) {
        events->Empty();
        write.global_time=position+offset/48000.;
        write.length=corrected==3 ? std::min(split,blockFrames-offset) : (offset==0 ? split : blockFrames)-offset;
        if (eventFrame>=offset && eventFrame<offset+write.length) {
          event.frame_offset=eventFrame-offset;
          event.midi_message[0]=status;
          event.midi_message[2]=velocity;
          events->AddItem(&event);
        }
        result&=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
        if (eventFrame>=offset && eventFrame<offset+write.length) {
          if (status==0x90) active[70/32]|=1u<<(70%32);
          else active[70/32]&=~(1u<<(70%32));
        }
        offset+=write.length;
      }
      return result;
    };
    const auto first=put(start,0x90,96);
    const auto second=put(start+blockFrames/48000.,0x80,0);
    modeProbeResult=std::to_string(first)+" "+std::to_string(second)+" "+std::to_string(write.global_item_time)+" "+
      std::to_string(toPpq(take,start+eventFrame/48000.))+" "+
      std::to_string(toPpq(take,start+(blockFrames+eventFrame)/48000.));
  }

  void probeMidiCycleEvents() {
    std::istringstream args(target);
    std::string command;
    double time=0,origin=0;
    int frames=0,count=0;
    if (!(args>>command>>time>>origin>>frames>>count) || frames<1 || count<0 || count>8) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto value=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!take || !get || !value || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    for (int i=0;i<count;++i) {
      int offset=0,status=0,key=0,velocity=0;
      if (!(args>>offset>>status>>key>>velocity) || offset<0 || offset>=frames ||
          status<0x80 || status>0xff || key<0 || key>127 || velocity<0 || velocity>127) return;
      MIDI_event_t event{};
      event.frame_offset=offset;
      event.size=3;
      event.midi_message[0]=static_cast<unsigned char>(status);
      event.midi_message[1]=static_cast<unsigned char>(key);
      event.midi_message[2]=static_cast<unsigned char>(velocity);
      events->AddItem(&event);
    }
    std::array<unsigned,192> active{};
    midi_realtime_write_struct_t write{};
    write.global_time=time;
    write.global_item_time=origin;
    write.srate=48000;
    write.length=frames;
    write.overwritemode=65537;
    write.item_playrate=value(take,"D_PLAYRATE");
    write.events=events.get();
    write.overwrite_actives=active.data();
    modeProbeResult=std::to_string(source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr));
  }

  void probeMidiEmbed() {
    const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
    const auto text=reinterpret_cast<const char*(*)(int,KbdSectionInfo*)>(sdkFunction("kbd_getTextFromCmd"));
    const auto action=reinterpret_cast<void(*)(int,int,ReaProject*)>(sdkFunction("Main_OnCommandEx"));
    if (!section || !text || !action) return;
    const int id=40684;
    const auto label=text(id,section(0));
    if (!label || !*label) { modeProbeResult="no conversion action"; return; }
    action(id,0,nullptr);
    modeProbeResult=std::to_string(id)+" "+label;
  }

  void probeStagedMidiOverlap() {
    int sustained=0;
    if (std::sscanf(target.c_str(),"probe-midi-overlap %d",&sustained)!=1) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    if (!take || !get || !create || !destroy) return;
    auto* source=get(take);
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
    if (!source || !events) return;
    if (sustained>=2) {
      const auto insert=reinterpret_cast<bool(*)(MediaItem_Take*,bool,bool,double,double,int,int,int,const bool*)>(
        sdkFunction("MIDI_InsertNote"));
      const auto raw=reinterpret_cast<bool(*)(MediaItem_Take*,const char*,int)>(sdkFunction("MIDI_SetAllEvts"));
      if (!insert || !raw) return;
      if (sustained==2) {
        const auto a=insert(take,false,false,240,720,0,70,96,nullptr);
        const auto b=insert(take,false,false,480,1440,0,70,67,nullptr);
        modeProbeResult=std::to_string(a && b);
      } else {
        std::vector<char> events;
        const auto put=[&](std::int32_t offset,int status,int key,int value) {
          const std::uint32_t length=3;
          const auto start=events.size();
          events.resize(start+12);
          std::memcpy(events.data()+start,&offset,sizeof(offset));
          std::memcpy(events.data()+start+5,&length,sizeof(length));
          events[start+9]=static_cast<char>(status);
          events[start+10]=static_cast<char>(key);
          events[start+11]=static_cast<char>(value);
        };
        put(240,0x90,70,96);
        put(240,0x90,70,67);
        put(240,0x80,70,0);
        put(720,0x80,70,0);
        if (sustained==3) put(6240,0xb0,123,0);
        modeProbeResult=std::to_string(raw(take,events.data(),static_cast<int>(events.size())));
      }
      return;
    }
    std::array<unsigned,192> active{};
    midi_realtime_write_struct_t write{};
    write.srate=48000;
    write.length=24000;
    write.overwritemode=65537;
    write.item_playrate=1;
    write.events=events.get();
    write.overwrite_actives=active.data();
    const std::array<std::array<std::array<int,3>,3>,3> blocks{{
      {{{6000,144,96},{12000,144,67},{18000,128,0}}},
      {{{12000,128,0},{0,0,0},{0,0,0}}},
      {{{8000,144,101},{16000,128,0},{0,0,0}}},
    }};
    modeProbeResult.clear();
    for (const auto& block:blocks) {
      events->Empty();
      for (const auto& [frame,status,velocity]:block) if (status) {
        MIDI_event_t event{};
        event.frame_offset=frame;
        event.size=3;
        event.midi_message[0]=static_cast<unsigned char>(status);
        event.midi_message[1]=70;
        event.midi_message[2]=static_cast<unsigned char>(velocity);
        events->AddItem(&event);
      }
      const auto status=source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr);
      if (!modeProbeResult.empty()) modeProbeResult+=" ";
      modeProbeResult+=std::to_string(status);
      write.global_time+=.5;
      active[70/32]=(write.global_time==.5 && sustained) ? 1u<<(70%32) : 0u;
    }
  }

  void refreshMidiPool() {
    const auto itemOf=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
    const auto update=reinterpret_cast<void(*)(MediaItem*)>(sdkFunction("UpdateItemInProject"));
    const auto sort=reinterpret_cast<void(*)(MediaItem_Take*)>(sdkFunction("MIDI_Sort"));
    const auto mark=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("MarkProjectDirty"));
    if (!itemOf || !update || !sort || !mark) return;
    for (int index:{1,2}) {
      const auto member=fixtureTake(index);
      if (!member) return;
      sort(member);
      update(itemOf(member));
    }
    mark(nullptr);
    modeProbeResult="1";
  }

  void probePooledSize() {
    int flags=0, record=0;
    double end=0;
    if (std::sscanf(target.c_str(),"probe-midi-size %d %lf %d",&flags,&end,&record)<2) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto beginUndo=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("Undo_BeginBlock2"));
    const auto endUndo=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Undo_EndBlock2"));
    const auto itemOf=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
    const auto update=reinterpret_cast<void(*)(MediaItem*)>(sdkFunction("UpdateItemInProject"));
    const auto sort=reinterpret_cast<void(*)(MediaItem_Take*)>(sdkFunction("MIDI_Sort"));
    const auto mark=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("MarkProjectDirty"));
    if (!take || !get || !beginUndo || !endUndo || !itemOf || !update || !sort || !mark) return;
    auto* source=get(take);
    if (!source) return;
    double start=0;
    if (record) beginUndo(nullptr);
    const int status=source->Extended(PCM_SOURCE_EXT_SETSIZE,&start,&end,reinterpret_cast<void*>(static_cast<intptr_t>(flags)));
    if (record) {
      if (status>0) for (int index:{1,2}) if (const auto member=fixtureTake(index)) {
        sort(member);
        update(itemOf(member));
      }
      mark(nullptr);
      endUndo(nullptr,"SDK pooled source resize",-1);
    }
    modeProbeResult=std::to_string(status)+" "+std::to_string(start)+" "+std::to_string(end);
  }

  void probeMidiSamples() {
    double first=0,last=0;
    int duplicate=0,fork=-1,rate=48000,blockFrames=480;
    const bool pressure=target.rfind("probe-midi-samples-pressure ",0)==0;
    const bool geometry=target.rfind("probe-midi-samples-geometry ",0)==0;
    const bool phased=target.rfind("probe-midi-samples-phased ",0)==0 || geometry;
    const int fields=geometry ? std::sscanf(target.c_str(),"%*s %lf %lf %d %d %d %d",&first,&last,&duplicate,&fork,&rate,&blockFrames) :
      phased ? std::sscanf(target.c_str(),"%*s %lf %lf %d %d",&first,&last,&duplicate,&fork) :
      std::sscanf(target.c_str(),"%*s %lf %lf %d",&first,&last,&duplicate);
    if (fields!=(geometry ? 6 : phased ? 4 : 3) || rate<8000 || rate>192000 || blockFrames<8 || blockFrames>2048 ||
        !(first>=0 && last>first && last<=3600 && last-first<=3)) return;
    const auto take=fixtureTake(1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto clear=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto free=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    if (!take || !get || !create || !clear || !free) return;
    auto* original=get(take);
    if (!original) return;
    auto* copy=duplicate ? original->Duplicate() : nullptr;
    if (duplicate && (!copy || copy==original)) return;
    std::unique_ptr<PCM_source,decltype(free)> owned(copy,free);
    auto* source=duplicate ? owned.get() : original;
    std::unique_ptr<MIDI_eventlist,decltype(clear)> events(create(),clear);
    if (!events) return;
    if (phased && fork>=0 && !(first*rate<fork && fork<last*rate)) return;
    std::vector<ReaSample> output(blockFrames*2);
    modeProbeResult="[";
    for (auto at=std::lround(first*rate),end=std::lround(last*rate);at<end;) {
      events->Empty();
      PCM_source_transfer_t block{};
      block.time_s=block.absolute_time_s=static_cast<double>(at)/rate;
      block.samplerate=rate;
      block.force_bpm=120;
      block.nch=2;
      block.length=static_cast<int>(std::min<long>(blockFrames,end-at));
      if (phased && at<fork) block.length=std::min(block.length,static_cast<int>(fork-at));
      block.samples=output.data();
      block.midi_events=events.get();
      source->GetSamples(&block);
      for (int cursor=0;cursor<events->GetSize();) {
        const auto* event=events->EnumItems(&cursor);
        if (!event) break;
        const bool shortMessage=pressure && event->size==2 && (event->midi_message[0]&0xf0)==0xd0;
        if ((!shortMessage && event->size!=3) || modeProbeResult.size()>48000) continue;
        if (modeProbeResult.size()>1) modeProbeResult+=",";
        modeProbeResult+="["+std::to_string(at+event->frame_offset)+","+std::to_string(event->midi_message[0])+","+
          std::to_string(event->midi_message[1])+","+std::to_string(shortMessage ? 0 : event->midi_message[2])+"]";
      }
      at+=block.length;
    }
    modeProbeResult+="]";
  }

  void probeOwnedSlices() {
    const auto make=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    if (!make || !destroy) return;
    const auto created=fixtureSlicesCreated, freed=fixtureSlicesDestroyed, parents=fixtureParentsDestroyed;
    std::unique_ptr<PCM_source,decltype(destroy)> parent(make(fixtureSliceType),destroy);
    if (!parent || std::strcmp(parent->GetType(),fixtureSliceType)) return;
    int index=1;
    double tempo=0;
    REAPER_slice first{}, second{};
    const int one=parent->Extended(PCM_SOURCE_EXT_ENUMSLICES,&index,&first,&tempo);
    const int two=parent->Extended(PCM_SOURCE_EXT_ENUMSLICES,&index,&second,&tempo);
    if (one!=1 || two!=1 || !first.m_sliceSrc || !second.m_sliceSrc || first.m_sliceSrc==second.m_sliceSrc) return;
    std::unique_ptr<PCM_source,decltype(destroy)> child(first.m_sliceSrc,destroy), duplicate(second.m_sliceSrc,destroy);
    const auto decode=[](PCM_source& source) {
      std::array<ReaSample,16> samples{};
      PCM_source_transfer_t block{};
      block.samplerate=48000;
      block.nch=1;
      block.length=static_cast<int>(samples.size());
      block.samples=samples.data();
      source.GetSamples(&block);
      return block.samples_out==static_cast<int>(samples.size()) &&
        std::all_of(samples.begin(),samples.end(),[](auto value) { return value==.375; });
    };
    const bool initial=decode(*child);
    parent.reset();
    const bool first_after=decode(*child), second_after=decode(*duplicate);
    child.reset();
    duplicate.reset();
    modeProbeResult=std::to_string(one)+" "+std::to_string(two)+" "+std::to_string(tempo)+" "+
      std::to_string(first.m_beatSnapOffset)+" "+std::to_string(initial)+" "+std::to_string(first_after)+" "+
      std::to_string(second_after)+" "+std::to_string(fixtureParentsDestroyed-parents)+" "+
      std::to_string(fixtureSlicesCreated-created)+" "+std::to_string(fixtureSlicesDestroyed-freed);
  }

  void probeMidiPreview() {
    char command[24]{};
    double tempo=0,projectStart=0;
    if (std::sscanf(target.c_str(),"probe-midi-preview %23s %lf %lf",command,&tempo,&projectStart)<1) return;
    const bool secondary=!std::strcmp(command,"match2") || !std::strcmp(command,"silence2");
    const auto take=fixtureTake(secondary ? 2 : 1);
    const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
    const auto create=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
    const auto clear=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
    const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
    const auto stop=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto projectAt=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
    const auto project=projectAt ? projectAt(-1,nullptr,0) : nullptr;
    if (!get || !create || !clear || !play || !stop || !destroy) return;
    auto* source=take ? get(take) : nullptr;
    if (!source && std::strcmp(command,"stop") && std::strcmp(command,"project-preview")) return;
    if (!std::strncmp(command,"stock-trace-",12)) {
#if defined(_WIN32) && defined(_M_X64)
      const auto reg=reinterpret_cast<int(*)(bool,audio_hook_register_t*)>(sdkFunction("Audio_RegHardwareHook"));
      if (!std::strcmp(command,"stock-trace-prime")) {
        if (!reg || stockSelectorTrace.audioRegistered) return;
        stockSelectorTrace.audioThread=0;
        stockSelectorTrace.audioHook={};
        stockSelectorTrace.audioHook.OnAudioBuffer=&StockMidiSelectorTrace::listen;
        stockSelectorTrace.audioHook.userdata1=&stockSelectorTrace;
        stockSelectorTrace.audioRegistered=reg(true,&stockSelectorTrace.audioHook)>0;
        modeProbeResult=stockSelectorTrace.audioRegistered ? "1" : "0";
      } else if (!std::strcmp(command,"stock-trace-thread")) {
        modeProbeResult=std::to_string(stockSelectorTrace.audioThread.load());
      } else if (!std::strcmp(command,"stock-trace-list") || !std::strcmp(command,"stock-trace-list-pair")) {
        if (midiObservedEvents) return;
        auto* list=create();
        if (!list) return;
        MIDI_event_t event{};
        event.size=3;
        event.midi_message[0]=144;
        event.midi_message[1]=53;
        event.midi_message[2]=96;
        list->AddItem(&event);
        if (!std::strcmp(command,"stock-trace-list-pair")) {
          event.frame_offset=9600;
          event.midi_message[0]=128;
          event.midi_message[2]=0;
          list->AddItem(&event);
        }
        if (!stockSelectorTrace.startList(list,reinterpret_cast<void*>(clear))) { clear(list); return; }
        midiObservedEvents=list;
        int cursor=0;
        const bool calibrated=list->GetSize()>0 && list->EnumItems(&cursor)!=nullptr;
        modeProbeResult=std::to_string(calibrated)+" "+stockSelectorTrace.editor.counts();
      } else if (!std::strcmp(command,"stock-trace-list-show")) {
        if (!midiObservedEvents) return;
        const auto status=source->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,midiObservedEvents,nullptr,nullptr);
        midiObservedReads={stockSelectorTrace.editor.hits.load(),stockSelectorTrace.editor.selectorHits.load()};
        modeProbeResult=std::to_string(status)+" "+
          stockSelectorTrace.editor.counts()+" "+stockSelectorTrace.render.counts();
      } else if (!std::strcmp(command,"stock-trace-list-free")) {
        if (!midiObservedEvents || source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr) ||
            stockSelectorTrace.editor.hits.load()!=midiObservedReads[0] ||
            stockSelectorTrace.editor.selectorHits.load()!=midiObservedReads[1] || stockSelectorTrace.editor.instanceHits.load() ||
            stockSelectorTrace.render.hits.load() || stockSelectorTrace.render.selectorHits.load() ||
            stockSelectorTrace.render.instanceHits.load()) return;
        clear(midiObservedEvents);
        midiObservedEvents=nullptr;
        modeProbeResult=stockSelectorTrace.editor.counts()+" "+stockSelectorTrace.render.counts();
      } else if (!std::strcmp(command,"stock-trace-start") || !std::strcmp(command,"stock-trace-dual")) {
        if (!stockSelectorTrace.start(source,command[12]=='d')) return;
        const auto status=source->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,nullptr,nullptr,nullptr);
        modeProbeResult=std::to_string(status)+" "+stockSelectorTrace.editor.counts();
      } else if (!std::strcmp(command,"stock-trace-read")) {
        modeProbeResult=stockSelectorTrace.editor.counts();
      } else if (!std::strcmp(command,"stock-trace-render")) {
        modeProbeResult=stockSelectorTrace.render.counts();
      } else if (!std::strcmp(command,"stock-trace-write")) {
        modeProbeResult=stockSelectorTrace.start(source,false,2) ? "1" : "0";
      } else if (!std::strcmp(command,"stock-trace-writes")) {
        modeProbeResult=std::to_string(stockSelectorTrace.writes.load())+" "+std::to_string(stockSelectorTrace.rejected.load());
      } else if (!std::strcmp(command,"stock-trace-stop")) {
        const bool stopped=StockMidiSelectorTrace::current.load()!=&stockSelectorTrace || stockSelectorTrace.stop();
        const bool unregistered=!stockSelectorTrace.audioRegistered || (reg && reg(false,&stockSelectorTrace.audioHook)>0);
        if (unregistered) stockSelectorTrace.audioRegistered=false;
        modeProbeResult=stopped && unregistered ? "1" : "0";
      }
#endif
    } else if (!std::strcmp(command,"trace-attach")) {
      if (midiTrackPreview || observedMidiSource) return;
      previewTrace=std::make_shared<MidiPreviewTrace>();
      prepareMidiSource(1,previewTrace);
      modeProbeResult=observedMidiSource ? "1" : "0";
    } else if (!std::strcmp(command,"trace-detach")) {
      if (midiTrackPreview || !observedMidiSource) return;
      restoreMidiSource();
      modeProbeResult=observedMidiSource ? "0" : "1";
      if (!observedMidiSource) previewTrace.reset();
    } else if (!std::strcmp(command,"trace-reject-write")) {
      if (!previewTrace || !observedMidiSource) return;
      previewTrace->rejectWrite.store(2);
      modeProbeResult="1";
    } else if (!std::strcmp(command,"trace-write-counts")) {
      if (!previewTrace || !observedMidiSource) return;
      modeProbeResult=std::to_string(previewTrace->recorded.load())+" "+std::to_string(previewTrace->acceptedWrites.load());
    } else if (!std::strcmp(command,"trace-record")) {
      if (!previewTrace) return;
      const auto count=previewTrace->recorded.load();
      modeProbeResult="{\"calls\":"+std::to_string(count)+",\"sameSource\":"+std::to_string(source==observedMidiSource)+",\"writes\":[";
      for (unsigned i=0;i<std::min<std::size_t>(count,previewTrace->writes.size());++i) {
        const auto& row=previewTrace->writes[i];
        if (i) modeProbeResult+=",";
        modeProbeResult+="{\"timing\":["+std::to_string(row.latency)+","+std::to_string(row.time)+","+
          std::to_string(row.itemTime)+","+std::to_string(row.rate)+","+std::to_string(row.playRate)+","+
          std::to_string(row.frames)+","+std::to_string(row.mode)+"],\"events\":[";
        for (int j=0;j<row.events;++j) {
          const auto& event=row.midi[j];
          if (j) modeProbeResult+=",";
          modeProbeResult+="["+std::to_string(event[0])+","+std::to_string(event[1])+","+
            std::to_string(event[2])+","+std::to_string(event[3])+"]";
        }
        modeProbeResult+="],\"cutoff\":"+std::to_string(row.cutoff)+",\"active\":";
        if (!row.hasActive) modeProbeResult+="null";
        else {
          modeProbeResult+="[";
          for (std::size_t j=0;j<row.active.size();++j) if (row.active[j]) {
            if (modeProbeResult.back()!='[') modeProbeResult+=",";
            modeProbeResult+="["+std::to_string(j)+","+std::to_string(row.active[j])+"]";
          }
          modeProbeResult+="]";
        }
        modeProbeResult+="}";
      }
      modeProbeResult+="]}";
    } else if (!std::strcmp(command,"editor-actions") || !std::strcmp(command,"record-actions")) {
      const bool editing=command[0]=='e';
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      if (!section || !enumerate) return;
      auto* group=section(editing ? 32060 : 0);
      if (!group) return;
      modeProbeResult="actions";
      for (int i=0;i<10000;++i) {
        const char* name=nullptr;
        const auto id=enumerate(group,i,&name);
        if (!id || !name) break;
        std::string label=name;
        std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if ((editing && (label.find("insert note")!=std::string::npos || label.find("preview notes")!=std::string::npos)) ||
            (!editing && label.find("record")!=std::string::npos && label.find("replace")!=std::string::npos))
          modeProbeResult+=" | "+std::to_string(id)+" "+label;
      }
    } else if (!std::strcmp(command,"record-stop")) {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      const auto action=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      if (!section || !enumerate || !action) return;
      int stopCommand=1016;
      auto* main=section(0);
      if (main) for (int i=0;i<10000;++i) {
        const char* label=nullptr;
        const auto id=enumerate(main,i,&label);
        if (!id || !label) break;
        if (!std::strcmp(label,"Transport: Stop (save all recorded media)")) { stopCommand=id; break; }
      }
      action(stopCommand,0);
      modeProbeResult=std::to_string(stopCommand);
    } else if (!std::strcmp(command,"captured-replay") || !std::strcmp(command,"replace-replay")) {
      const bool replacement=command[0]=='r';
      int variant=0;
      char replayCommand[24]{};
      if (std::sscanf(target.c_str(),"probe-midi-preview %23s %d",replayCommand,&variant)!=2 || variant<0 ||
          variant>(replacement ? 3 : 5)) return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+
        (replacement ? "sdk-replacement-blocks.txt" : "sdk-recorded-blocks.txt");
      std::unique_ptr<FILE,decltype(&std::fclose)> fixture(std::fopen(path.c_str(),"r"),&std::fclose);
      std::unique_ptr<MIDI_eventlist,decltype(clear)> events(create(),clear);
      if (!fixture || !events) return;
      int blocks=0;
      if (std::fscanf(fixture.get(),"%d",&blocks)!=1 || blocks<1 || blocks>64) return;
      for (int i=0;i<blocks;++i) {
        midi_realtime_write_struct_t write{};
        int count=0;
        if (std::fscanf(fixture.get(),"%lf %lf %lf %lf %lf %d %d %d",&write.latency,&write.global_time,
            &write.global_item_time,&write.srate,&write.item_playrate,&write.length,&write.overwritemode,&count)!=8 ||
            count<0 || count>16 || write.length<=0 || (!replacement && write.overwritemode!=0)) return;
        std::array<unsigned,192> active{};
        if (replacement) {
          int words=0;
          if (std::fscanf(fixture.get(),"%lf %d",&write.do_not_quantize_past_sec,&words)!=2 ||
              words< -1 || words>static_cast<int>(active.size())) return;
          if (words>=0) write.overwrite_actives=active.data();
          for (int n=0;n<words;++n) {
            unsigned index=0,value=0;
            if (std::fscanf(fixture.get(),"%u %u",&index,&value)!=2 || index>=active.size()) return;
            active[index]=value;
          }
        }
        events->Empty();
        for (int n=0;n<count;++n) {
          int offset=0,status=0,key=0,velocity=0;
          if (std::fscanf(fixture.get(),"%d %d %d %d",&offset,&status,&key,&velocity)!=4 ||
              offset<0 || offset>=write.length || status<128 || status>255 || key<0 || key>127 || velocity<0 || velocity>127) return;
          MIDI_event_t event{};
          if (variant==5 && offset+128>=write.length) return;
          event.size=3; event.frame_offset=offset+(variant==5 ? 128 : 0);
          event.midi_message[0]=static_cast<unsigned char>(status);
          event.midi_message[1]=static_cast<unsigned char>(key);
          event.midi_message[2]=static_cast<unsigned char>(velocity);
          events->AddItem(&event);
        }
        if (variant==4) write.global_time+=.05;
        if (variant>0 && variant<4) write.latency=variant==1 ? 0 : variant==2 ? .05 : -.05;
        write.events=events.get();
        if (source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr)<=0) return;
      }
      modeProbeResult=std::to_string(blocks);
    } else if (!std::strcmp(command,"rec-replay")) {
      double latency=0;
      int noteOn=0,controller=0,noteOff=0;
      if (std::sscanf(target.c_str(),"probe-midi-preview rec-replay %lf %d %d %d",&latency,&noteOn,&controller,&noteOff)!=4 ||
          noteOn<0 || controller<noteOn || noteOff<controller || noteOff>=96000) return;
      std::unique_ptr<MIDI_eventlist,decltype(clear)> events(create(),clear);
      if (!events) return;
      const std::array<std::array<int,4>,3> input{{{noteOn,0x90,73,96},{controller,0xb0,11,75},{noteOff,0x80,73,0}}};
      for (const auto& [frame,status,key,velocity]:input) {
        MIDI_event_t event{};
        event.frame_offset=frame; event.size=3;
        event.midi_message[0]=static_cast<unsigned char>(status);
        event.midi_message[1]=static_cast<unsigned char>(key);
        event.midi_message[2]=static_cast<unsigned char>(velocity);
        events->AddItem(&event);
      }
      midi_realtime_write_struct_t write{};
      write.srate=48000;
      write.length=96000;
      write.events=events.get();
      write.item_playrate=1;
      write.latency=latency;
      modeProbeResult=std::to_string(source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr));
    } else if (!std::strcmp(command,"trace-counts")) {
      if (!previewTrace) return;
      modeProbeResult=std::to_string(previewTrace->show.load())+" "+std::to_string(previewTrace->positions.load())+" "+
        std::to_string(previewTrace->stopped.load())+" "+std::to_string(previewTrace->tempo.load());
    } else if (!std::strncmp(command,"drag-",5)) {
#ifdef _WIN32
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto editor=active ? active() : nullptr;
      if (!editor) return;
      HWND grid=nullptr;
      EnumChildWindows(editor,[](HWND child,LPARAM data)->BOOL {
        wchar_t type[64]{};
        GetClassNameW(child,type,64);
        if (std::wcscmp(type,L"MIDIWindow") || !IsWindowVisible(child)) return TRUE;
        *reinterpret_cast<HWND*>(data)=child;
        return FALSE;
      },reinterpret_cast<LPARAM>(&grid));
      RECT rect{};
      if (!grid || !GetClientRect(grid,&rect)) return;
      if (!std::strcmp(command,"drag-front")) {
        const auto front=GetForegroundWindow();
        const auto current=GetCurrentThreadId();
        const auto foreground=GetWindowThreadProcessId(front,nullptr);
        const bool attached=foreground && foreground!=current && AttachThreadInput(current,foreground,TRUE);
        const auto root=GetAncestor(editor,GA_ROOT);
        if (root) {
          BringWindowToTop(root);
          SetForegroundWindow(root);
        }
        ShowWindow(editor,SW_SHOW);
        SetWindowPos(editor,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
        if (attached) AttachThreadInput(current,foreground,FALSE);
        const int width=rect.right,height=rect.bottom;
        const POINT point{width/3,height/2};
        POINT screen=point;
        if (!ClientToScreen(grid,&screen)) return;
        if (WindowFromPoint(screen)!=grid && root==editor) {
          RECT bounds{};
          if (SystemParametersInfoW(SPI_GETWORKAREA,0,&bounds,0)) {
            RECT editorArea{};
            GetWindowRect(editor,&editorArea);
            const auto w=editorArea.right-editorArea.left,h=editorArea.bottom-editorArea.top;
            for (auto candidate : {POINT{bounds.right-w-16,bounds.top+16},POINT{bounds.left+12,bounds.bottom-h-12}}) {
              if (candidate.x<bounds.left || candidate.y<bounds.top) continue;
              if (!SetWindowPos(editor,HWND_TOPMOST,candidate.x,candidate.y,0,0,SWP_NOSIZE|SWP_SHOWWINDOW)) continue;
              screen=point;
              if (ClientToScreen(grid,&screen) && WindowFromPoint(screen)==grid) break;
            }
          }
        }
        modeProbeResult=std::to_string(point.x)+" "+std::to_string(point.y);
        return;
      }
      if (!std::strcmp(command,"drag-scan-start") || !std::strcmp(command,"drag-scan-end")) {
        int x=0,y=0;
        if (std::sscanf(target.c_str(),"%*s %*s %d %d",&x,&y)!=2 ||
            x<50 || x+50>=rect.right || y<20 || y+20>=rect.bottom) return;
        POINT point{x,y};
        if (!ClientToScreen(grid,&point) || WindowFromPoint(point)!=grid) return;
        const auto dc=GetDC(nullptr);
        if (!dc) return;
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=100;
        info.bmiHeader.biHeight=-40;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        void* pixels=nullptr;
        const auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
        const auto memory=CreateCompatibleDC(dc);
        const auto old=bitmap && memory ? SelectObject(memory,bitmap) : nullptr;
        const bool copied=old && BitBlt(memory,0,0,100,40,dc,point.x-50,point.y-20,SRCCOPY);
        if (copied) GdiFlush();
        ReleaseDC(nullptr,dc);
        if (!copied) {
          if (old) SelectObject(memory,old);
          if (memory) DeleteDC(memory);
          if (bitmap) DeleteObject(bitmap);
          return;
        }
        const bool start=!std::strcmp(command,"drag-scan-start");
        int longest=0,noteX=x,noteY=y;
        if (start) midiGridColors.fill(CLR_INVALID);
        for (int row=0;row<40;++row) {
          int run=0;
          for (int col=0;col<100;++col) {
            const auto color=static_cast<const std::uint32_t*>(pixels)[row*100+col]&0xffffff;
            auto& prior=midiGridColors[static_cast<size_t>(row*100+col)];
            if (start) prior=color;
            else if (color==CLR_INVALID || prior==CLR_INVALID || color==prior) run=0;
            else if (++run>longest) {
              longest=run;
              noteX=x+col-(run-1)/2-50;
              noteY=y+row-20;
            }
          }
        }
        SelectObject(memory,old);
        DeleteDC(memory);
        DeleteObject(bitmap);
        modeProbeResult=start ? "1" : std::to_string(longest)+" "+std::to_string(noteX)+" "+std::to_string(noteY);
        return;
      }
      POINT point{};
      int x=0,y=0;
      const bool down=!std::strcmp(command,"drag-down"), up=!std::strcmp(command,"drag-up");
      if (!up) {
        if (std::sscanf(target.c_str(),"%*s %*s %d %d",&x,&y)!=2 || x<=0 || y<=0 || x>=rect.right || y>=rect.bottom) return;
        point={x,y};
        if (!ClientToScreen(grid,&point)) return;
        if (WindowFromPoint(point)!=grid) {
          const auto covering=GetAncestor(WindowFromPoint(point),GA_ROOT);
          char name[64]{};
          DWORD owner=0;
          GetClassNameA(covering,name,64);
          GetWindowThreadProcessId(covering,&owner);
          if (owner==GetCurrentProcessId() && !std::strcmp(name,"ReaWebAPI.Window"))
            SetWindowPos(covering,HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
          SetWindowPos(editor,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
          SetForegroundWindow(editor);
        }
        if (WindowFromPoint(point)!=grid) {
          char hit[96]{},root[96]{};
          const auto receiver=WindowFromPoint(point);
          GetClassNameA(receiver,hit,96);
          GetClassNameA(GetAncestor(receiver,GA_ROOT),root,96);
          modeProbeResult=std::string("blocked ")+hit+" "+root+" "+std::to_string(point.x)+" "+std::to_string(point.y);
          return;
        }
        if (!SetCursorPos(point.x,point.y)) {
          modeProbeResult="cursor "+std::to_string(GetLastError());
          return;
        }
      }
      if (down || up) {
        INPUT input{};
        input.type=INPUT_MOUSE;
        input.mi.dwFlags=down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        modeProbeResult=std::to_string(SendInput(1,&input,sizeof(input)));
        if (up) SetWindowPos(editor,HWND_NOTOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);
      } else {
        const int width=GetSystemMetrics(SM_CXVIRTUALSCREEN),height=GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width<=1 || height<=1) return;
        INPUT input{};
        input.type=INPUT_MOUSE;
        input.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK;
        input.mi.dx=MulDiv(point.x-GetSystemMetrics(SM_XVIRTUALSCREEN),65535,width-1);
        input.mi.dy=MulDiv(point.y-GetSystemMetrics(SM_YVIRTUALSCREEN),65535,height-1);
        modeProbeResult=std::to_string(SendInput(1,&input,sizeof(input)));
      }
#endif
    } else if (!std::strcmp(command,"grid-insert")) {
#ifdef _WIN32
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto editor=active ? active() : nullptr;
      if (!editor) return;
      HWND grid=nullptr;
      EnumChildWindows(editor,[](HWND child,LPARAM data)->BOOL {
        wchar_t type[64]{};
        GetClassNameW(child,type,64);
        if (std::wcscmp(type,L"MIDIWindow") || !IsWindowVisible(child)) return TRUE;
        *reinterpret_cast<HWND*>(data)=child;
        return FALSE;
      },reinterpret_cast<LPARAM>(&grid));
      RECT area{};
      if (!grid || !GetClientRect(grid,&area) || area.right<100 || area.bottom<100) return;
      const auto point=MAKELPARAM(area.right/3,area.bottom/3);
      const bool sent=PostMessageW(grid,WM_LBUTTONDOWN,MK_LBUTTON,point) &&
        PostMessageW(grid,WM_LBUTTONUP,0,point) && PostMessageW(grid,WM_LBUTTONDBLCLK,MK_LBUTTON,point) &&
        PostMessageW(grid,WM_LBUTTONUP,0,point);
      modeProbeResult=std::to_string(sent);
#endif
    } else if (!std::strcmp(command,"key-prepare") || !std::strcmp(command,"key-down") || !std::strcmp(command,"key-up")) {
#ifdef _WIN32
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto editor=active ? active() : nullptr;
      if (!editor) return;
      if (command[4]=='p') {
        ShowWindow(editor,SW_RESTORE);
        SetWindowPos(editor,HWND_TOP,90,80,660,580,0);
        SetWindowPos(editor,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
        const auto root=GetAncestor(editor,GA_ROOT);
        if (root) {
          SetWindowPos(root,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
          SetForegroundWindow(root);
        }
        modeProbeResult="editor";
        EnumChildWindows(editor,[](HWND child,LPARAM data)->BOOL {
          if (!IsWindowVisible(child)) return TRUE;
          wchar_t type[80]{};
          GetClassNameW(child,type,80);
          RECT area{};
          GetWindowRect(child,&area);
          auto& output=*reinterpret_cast<std::string*>(data);
          output+=" ";
          for (const auto letter:type) { if (!letter) break; output+=static_cast<char>(letter); }
          output+="["+std::to_string(area.left)+","+std::to_string(area.top)+","+
            std::to_string(area.right)+","+std::to_string(area.bottom)+"]";
          return TRUE;
        },reinterpret_cast<LPARAM>(&modeProbeResult));
        return;
      }
      HWND piano=nullptr;
      EnumChildWindows(editor,[](HWND child,LPARAM data)->BOOL {
        wchar_t type[80]{};
        GetClassNameW(child,type,80);
        if (std::wcscmp(type,L"MIDIPianoWindow") || !IsWindowVisible(child)) return TRUE;
        *reinterpret_cast<HWND*>(data)=child;
        return FALSE;
      },reinterpret_cast<LPARAM>(&piano));
      RECT area{};
      if (!piano || !GetClientRect(piano,&area) || area.right<40 || area.bottom<60) return;
      const POINT location{area.right*3/4,area.bottom/2};
      POINT point=location;
      if (!ClientToScreen(piano,&point)) return;
      const auto receiver=WindowFromPoint(point);
      wchar_t name[80]{};
      GetClassNameW(receiver,name,80);
      int sent=0;
      if (receiver==piano && SetCursorPos(point.x,point.y)) {
        INPUT input{};
        input.type=INPUT_MOUSE;
        input.mi.dwFlags=command[4]=='d' ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        sent=static_cast<int>(SendInput(1,&input,sizeof(input)));
      }
      const bool queued=!sent && PostMessageW(piano,command[4]=='d' ? WM_LBUTTONDOWN : WM_LBUTTONUP,
        command[4]=='d' ? MK_LBUTTON : 0,MAKELPARAM(location.x,location.y));
      if (command[4]=='u' || !sent) {
        SetWindowPos(editor,HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        const auto root=GetAncestor(editor,GA_ROOT);
        if (root) SetWindowPos(root,HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
      }
      modeProbeResult=std::to_string(sent)+" "+std::to_string(queued)+" ";
      for (const auto letter:name) { if (!letter) break; modeProbeResult+=static_cast<char>(letter); }
      modeProbeResult+=" "+std::to_string(point.x)+" "+std::to_string(point.y);
#endif
    } else if (!std::strcmp(command,"show")) {
      if (midiPreviewEvents) return;
      midiPreviewEvents=create();
      if (!midiPreviewEvents) return;
      MIDI_event_t event{};
      event.size=3;
      event.midi_message[0]=0x90;
      event.midi_message[1]=71;
      event.midi_message[2]=96;
      midiPreviewEvents->AddItem(&event);
      const auto editor=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      const auto result=source->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,midiPreviewEvents,nullptr,nullptr);
      modeProbeResult=std::to_string(result)+" "+std::to_string(editor);
    } else if (!std::strcmp(command,"silence") || !std::strcmp(command,"silence2")) {
      const int status=source->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,nullptr,nullptr,nullptr);
      modeProbeResult=std::to_string(status);
    } else if (!std::strcmp(command,"match") || !std::strcmp(command,"match2")) {
      int status=0,pitch=0,velocity=0;
      if (std::sscanf(target.c_str(),"%*s %*s %d %d %d",&status,&pitch,&velocity)!=3 ||
          ((status&0xf0)!=0x80 && (status&0xf0)!=0x90) || status<0 || status>255 ||
          pitch<0 || pitch>127 || velocity<0 || velocity>127 || midiMatchedEvents.size()>=6) return;
      auto* eventList=create();
      if (!eventList) return;
      midiMatchedEvents.push_back(eventList);
      MIDI_event_t event{};
      event.size=3;
      event.midi_message[0]=static_cast<unsigned char>(status);
      event.midi_message[1]=static_cast<unsigned char>(pitch);
      event.midi_message[2]=static_cast<unsigned char>(velocity);
      eventList->AddItem(&event);
      const int editor=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      const int reported=source->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,eventList,nullptr,nullptr);
      modeProbeResult=std::to_string(reported)+" "+std::to_string(editor);
    } else if (!std::strcmp(command,"retire-match")) {
      const int editor=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      if (editor!=0) return;
      modeProbeResult=std::to_string(midiMatchedEvents.size());
      for (auto* events:midiMatchedEvents) clear(events);
      midiMatchedEvents.clear();
    } else if (!std::strcmp(command,"retire")) {
      if (midiPreviewEvents) { clear(midiPreviewEvents); midiPreviewEvents=nullptr; }
      modeProbeResult="1";
    } else if (!std::strcmp(command,"project-preview")) {
      if (midiTrackPreview || !projectAt) return;
      int index=0;
      int transport=0;
      double position=0,bpm=0;
      if (std::sscanf(target.c_str(),"%*s %*s %d %lf %lf %d",&index,&position,&bpm,&transport)!=4) return;
      const auto trackOf=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto where=reinterpret_cast<void(*)(ReaProject*,double,bool,bool)>(sdkFunction("SetEditCurPos2"));
      const auto select=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
      const auto createFile=reinterpret_cast<PCM_source*(*)(const char*,bool)>(sdkFunction("PCM_Source_CreateFromFileEx"));
      const auto bpmOf=reinterpret_cast<double(*)(ReaProject*,double)>(sdkFunction("TimeMap2_GetDividedBpmAtTime"));
      const auto transportPlay=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnPlayButtonEx"));
      const auto transportStop=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnStopButtonEx"));
      auto* destination=projectAt(index,nullptr,0);
      if (!trackOf || !where || !select || !createFile || !bpmOf || !transportPlay || !transportStop || !destination) return;
      auto* track=trackOf(destination,1);
      if (!track) return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-recording-tempo.mid";
      std::unique_ptr<PCM_source,decltype(destroy)> decoder(createFile(path.c_str(),true),destroy);
      if (!decoder) return;
      auto p=std::make_unique<preview_register_t>();
      InitializeCriticalSection(&p->cs);
      p->src=decoder.get();
      p->m_out_chan=-1;
      p->volume=1;
      p->preview_track=track;
      select(destination);
      where(destination,position,false,false);
      if (transport) transportPlay(destination);
      const auto tempoStatus=decoder->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
      const auto started=play(destination,p.get(),0,0);
      if (started>0) {
        midiTrackPreview=p.release();
        decoder.release();
        midiTrackPreviewBorrowed=false;
        midiPreviewProject=destination;
        midiPreviewRestoreProject=project;
        midiPreviewWithTransport=transport!=0;
      } else {
        if (transport) transportStop(destination);
        DeleteCriticalSection(&p->cs);
        select(project);
      }
      modeProbeResult=std::to_string(started)+" "+std::to_string(tempoStatus)+" "+std::to_string(bpmOf(destination,position));
    } else if (!std::strcmp(command,"start") || !std::strcmp(command,"start-native") ||
               !std::strcmp(command,"follow") || !std::strcmp(command,"trace") ||
               !std::strcmp(command,"trace-take") || !std::strcmp(command,"raw-take")) {
      if (midiTrackPreview) return;
      const bool borrowed=!std::strcmp(command,"trace-take") || !std::strcmp(command,"raw-take");
      if (!std::strcmp(command,"trace-take") && (source!=observedMidiSource || !previewTrace)) return;
      auto* decoder=borrowed ? source : source->Duplicate();
      if (!decoder || (!borrowed && decoder==source)) return;
      if (!std::strcmp(command,"trace")) {
        previewTrace=std::make_shared<MidiPreviewTrace>();
        decoder=new MidiFixtureSource(std::unique_ptr<PCM_source>(decoder),nullptr,previewTrace);
      }
      auto p=std::make_unique<preview_register_t>();
      InitializeCriticalSection(&p->cs);
      p->src=decoder;
      p->m_out_chan=-1;
      p->volume=1;
      const bool native_tempo=!std::strcmp(command,"start-native");
      p->loop=native_tempo || !std::strcmp(command,"start");
      p->preview_track=fixtureTrack(1);
      const int tempoStatus=native_tempo ? 0 : decoder->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&tempo,nullptr,nullptr);
      const int started=play(!p->loop ? project : nullptr,p.get(),0,0);
      if (started>0) {
        midiTrackPreview=p.release();
        midiTrackPreviewBorrowed=borrowed;
      } else {
        if (!borrowed) destroy(decoder);
        DeleteCriticalSection(&p->cs);
      }
      modeProbeResult=std::to_string(started)+" "+std::to_string(tempoStatus);
    } else if (!std::strcmp(command,"stop")) {
      if (!midiTrackPreview) { modeProbeResult="0"; return; }
      const int status=stop(midiPreviewProject ? midiPreviewProject : !midiTrackPreview->loop ? project : nullptr,midiTrackPreview);
      if (status>0) {
        if (midiPreviewWithTransport) {
          const auto stopTransport=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnStopButtonEx"));
          if (stopTransport) stopTransport(midiPreviewProject);
          midiPreviewWithTransport=false;
        }
        if (!midiTrackPreviewBorrowed) destroy(midiTrackPreview->src);
        DeleteCriticalSection(&midiTrackPreview->cs);
        delete midiTrackPreview;
        midiTrackPreview=nullptr;
        if (midiPreviewRestoreProject) {
          const auto select=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
          if (select) select(midiPreviewRestoreProject);
        }
        midiPreviewProject=midiPreviewRestoreProject=nullptr;
      }
      modeProbeResult=std::to_string(status);
    } else if (!std::strcmp(command,"trace-read")) {
      if (!previewTrace || midiTrackPreview) return;
      const auto count=previewTrace->count.load(std::memory_order_relaxed);
      const auto limit=std::min<std::size_t>(count,previewTrace->blocks.size());
      unsigned generated=0, withMidi=0;
      modeProbeResult="{\"count\":"+std::to_string(count)+",\"blocks\":[";
      bool first=true;
      for (std::size_t i=0;i<limit;++i) {
        const auto& block=previewTrace->blocks[i];
        if (block.midiBytes>=0) ++withMidi;
        if (block.midiBytes>block.beforeBytes && block.beforeBytes>=0) ++generated;
        if (i!=0 && i+1!=limit && i%32!=0 && block.midiBytes<=block.beforeBytes) continue;
        if (!first) modeProbeResult+=",";
        first=false;
        modeProbeResult+="["+std::to_string(block.sourceTime)+","+std::to_string(block.absoluteTime)+","+
          std::to_string(block.bpm)+","+std::to_string(block.rate)+","+std::to_string(block.channels)+","+
          std::to_string(block.frames)+","+std::to_string(block.midiBytes)+","+std::to_string(block.samplesOut)+"]";
      }
      modeProbeResult+="],\"withMidi\":"+std::to_string(withMidi)+",\"generated\":"+std::to_string(generated)+
        ",\"notify\":["+std::to_string(previewTrace->positions.load())+","+std::to_string(previewTrace->stopped.load())+","+
        std::to_string(previewTrace->firstPosition.load())+","+std::to_string(previewTrace->lastPosition.load())+"]}";
      previewTrace.reset();
    } else if (!std::strncmp(command,"decode-",7)) {
      const auto mapBpm=reinterpret_cast<double(*)(ReaProject*,double)>(sdkFunction("TimeMap2_GetDividedBpmAtTime"));
      const bool borrowed=!std::strcmp(command,"decode-take") || !std::strcmp(command,"decode-take-notified");
      const bool notified=!std::strcmp(command,"decode-take-notified") || !std::strcmp(command,"decode-copy-notified");
      auto* copy=borrowed ? source : source->Duplicate();
      if (!mapBpm || !copy || (!borrowed && copy==source)) return;
      std::unique_ptr<PCM_source,decltype(destroy)> owned(borrowed ? nullptr : copy,destroy);
      std::unique_ptr<MIDI_eventlist,decltype(clear)> events(create(),clear);
      if (!events) return;
      const int accepted=copy->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&tempo,nullptr,nullptr);
      const bool manual=!std::strcmp(command,"decode-forced");
      const bool clock=borrowed || notified || manual || !std::strcmp(command,"decode-clock");
      modeProbeResult="{\"status\":"+std::to_string(accepted)+",\"notes\":[";
      bool first=true;
      constexpr int frames=480,rate=48000;
      std::array<ReaSample,frames*2> samples{};
      int positions=0;
      for (int position=0;position<3*rate;position+=frames) {
        events->Empty();
        PCM_source_transfer_t block{};
        block.time_s=static_cast<double>(position)/rate;
        block.absolute_time_s=clock ? projectStart+block.time_s : 0;
        block.force_bpm=manual ? mapBpm(project,block.absolute_time_s) : 0;
        block.samplerate=rate;
        block.length=frames;
        block.samples=samples.data();
        block.nch=2;
        block.midi_events=events.get();
        if (notified && copy->Extended(PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS,&block.time_s,nullptr,nullptr)>0) ++positions;
        copy->GetSamples(&block);
        for (int cursor=0;cursor<events->GetSize();) {
          const auto* event=events->EnumItems(&cursor);
          if (!event) break;
          if (event->size<3 || !event->is_note_on()) continue;
          if (!first) modeProbeResult+=",";
          first=false;
          modeProbeResult+="["+std::to_string(event->midi_message[1])+","+
            std::to_string(static_cast<double>(position+event->frame_offset)/rate)+"]";
        }
      }
      modeProbeResult+="]";
      if (notified) {
        const auto stopStatus=copy->Extended(PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS,nullptr,nullptr,nullptr);
        modeProbeResult+=",\"acceptedPositions\":"+std::to_string(positions)+",\"stopStatus\":"+std::to_string(stopStatus);
      }
      modeProbeResult+="}";
    }
  }

  struct ExplorerAudio {
    audio_hook_register_t hook{};
    std::array<long long,64> pulses{};
    double rate{}, peak{};
    long long frame{},last{-1000000};
    unsigned size{};
    int channels=0;
    bool registered=false;
    void sample(int offset,double amplitude) {
      peak=std::max(peak,amplitude);
      if (amplitude>.03 && frame+offset-last>rate*.14) {
        last=frame+offset;
        if (size<pulses.size()) pulses[size++]=last;
      }
    }
    std::string json() const {
      std::string out="{\"rate\":"+std::to_string(rate)+",\"frames\":"+std::to_string(frame)+
        ",\"channels\":"+std::to_string(channels)+",\"peak\":"+std::to_string(peak)+",\"pulses\":[";
      for (unsigned i=0;i<size;++i) {
        if (i) out+=",";
        out+=std::to_string(pulses[i]);
      }
      return out+"]}";
    }
    static void listen(bool post,int length,double rate,audio_hook_register_t* hook) {
      if (!post) return;
      auto& data=*static_cast<ExplorerAudio*>(hook->userdata1);
      data.rate=rate;
      data.channels=hook->output_nch;
      auto* samples=hook->output_nch>0 && hook->GetBuffer ? hook->GetBuffer(true,0) : nullptr;
      if (samples) for (int i=0;i<length;++i) data.sample(i,std::abs(samples[i]));
      data.frame+=length;
    }
  };

#ifdef _WIN32
  struct ExplorerLoopback {
    ExplorerAudio audio;
    std::atomic<bool> stopped{};
    std::atomic<HRESULT> status{E_PENDING};
    std::thread worker;
    bool broadband=false;
    ~ExplorerLoopback() { end(); }
    void start(bool wide=false) {
      if (worker.joinable()) return;
      stopped=false;
      status=E_PENDING;
      audio={};
      broadband=wide;
      worker=std::thread([this] {
        const auto ready=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if (FAILED(ready)) { status=ready; return; }
        status=record();
        CoUninitialize();
      });
    }
    void end() {
      stopped=true;
      if (worker.joinable()) worker.join();
    }
    HRESULT record() {
      using Microsoft::WRL::ComPtr;
      ComPtr<IMMDeviceEnumerator> devices;
      auto result=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices));
      if (FAILED(result)) return result;
      ComPtr<IMMDevice> endpoint;
      result=devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&endpoint);
      if (FAILED(result)) return result;
      ComPtr<IAudioClient> client;
      result=endpoint->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
      if (FAILED(result)) return result;
      WAVEFORMATEX* raw=nullptr;
      result=client->GetMixFormat(&raw);
      if (FAILED(result)) return result;
      const std::unique_ptr<WAVEFORMATEX,decltype(&CoTaskMemFree)> format(raw,CoTaskMemFree);
      auto tag=static_cast<unsigned>(raw->wFormatTag);
      if (tag==WAVE_FORMAT_EXTENSIBLE && raw->cbSize>=22)
        tag=reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(raw)->SubFormat.Data1;
      const bool floating=tag==WAVE_FORMAT_IEEE_FLOAT && raw->wBitsPerSample==32;
      if ((!floating && !(tag==WAVE_FORMAT_PCM && raw->wBitsPerSample==16)) || !raw->nChannels)
        return AUDCLNT_E_UNSUPPORTED_FORMAT;
      result=client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_LOOPBACK,2000000,0,raw,nullptr);
      if (FAILED(result)) return result;
      ComPtr<IAudioCaptureClient> capture;
      result=client->GetService(IID_PPV_ARGS(&capture));
      if (FAILED(result)) return result;
      result=client->Start();
      if (FAILED(result)) return result;
      audio.rate=raw->nSamplesPerSec;
      audio.channels=raw->nChannels;
      status=S_OK;
      const auto window=std::max<DWORD>(1,raw->nSamplesPerSec/100);
      const auto angular=2*3.141592653589793*3600/raw->nSamplesPerSec;
      unsigned sampleCount=0;
      double cosine=0,sine=0,peak=0;
      while (!stopped) {
        UINT32 packets=0;
        result=capture->GetNextPacketSize(&packets);
        if (FAILED(result)) break;
        if (!packets) { Sleep(5); continue; }
        BYTE* samples=nullptr;
        UINT32 frames=0;
        DWORD flags=0;
        result=capture->GetBuffer(&samples,&frames,&flags,nullptr,nullptr);
        if (FAILED(result)) break;
        for (UINT32 i=0;i<frames;++i) {
          double sample=0;
          if (samples && !(flags&AUDCLNT_BUFFERFLAGS_SILENT)) {
            const auto slot=static_cast<std::size_t>(i)*raw->nChannels;
            sample=floating ? static_cast<double>(reinterpret_cast<const float*>(samples)[slot]) :
              reinterpret_cast<const std::int16_t*>(samples)[slot]/32768.;
          }
          if (broadband) peak=std::max(peak,std::abs(sample));
          else {
            cosine+=sample*std::cos(sampleCount*angular);
            sine+=sample*std::sin(sampleCount*angular);
          }
          if (++sampleCount==window) {
            audio.sample(static_cast<int>(i)-static_cast<int>(window)+1,broadband ? peak : 2*std::hypot(cosine,sine)/window);
            sampleCount=0;
            cosine=sine=peak=0;
          }
        }
        audio.frame+=frames;
        result=capture->ReleaseBuffer(frames);
        if (FAILED(result)) break;
      }
      client->Stop();
      return result;
    }
  } explorerLoopback;
#endif

  void probeMediaTempo() {
#ifdef _WIN32
    char command[16]{};
    int action=0;
    if (std::sscanf(target.c_str(),"probe-media-tempo %15s %d",command,&action)<1) return;
    const auto open=reinterpret_cast<HWND(*)(const char*,bool)>(sdkFunction("OpenMediaExplorer"));
    const auto reg=reinterpret_cast<int(*)(bool,audio_hook_register_t*)>(sdkFunction("Audio_RegHardwareHook"));
    if (!std::strcmp(command,"open") || !std::strcmp(command,"play") || !std::strcmp(command,"open-midi") ||
        !std::strcmp(command,"open-rex")) {
      if (!open) return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+
        (!std::strcmp(command,"open-midi") ? "sdk-recording-tempo.mid" :
          !std::strcmp(command,"open-rex") ? "sdk-clock.rx2" : "sdk-explorer-pulses.wav");
      explorerWindow=open(path.c_str(),!std::strcmp(command,"play"));
      modeProbeResult=explorerWindow ? "1" : "0";
    } else if (!std::strcmp(command,"controls")) {
      if (!explorerWindow) return;
      modeProbeResult="controls";
      EnumChildWindows(explorerWindow,[](HWND child,LPARAM argument)->BOOL {
        if (!IsWindowVisible(child)) return TRUE;
        char type[96]{},label[256]{};
        GetClassNameA(child,type,96);
        GetWindowTextA(child,label,256);
        RECT area{};
        GetWindowRect(child,&area);
        auto& output=*reinterpret_cast<std::string*>(argument);
        output+=" | "+std::to_string(GetDlgCtrlID(child))+" "+type+" "+label+" ["+
          std::to_string(area.left)+","+std::to_string(area.top)+","+std::to_string(area.right)+","+
          std::to_string(area.bottom)+"]";
        return TRUE;
      },reinterpret_cast<LPARAM>(&modeProbeResult));
    } else if (!std::strcmp(command,"position")) {
      if (!explorerWindow) return;
      modeProbeResult="no position label";
      EnumChildWindows(explorerWindow,[](HWND child,LPARAM argument)->BOOL {
        if (GetDlgCtrlID(child)!=1016) return TRUE;
        char position[128]{};
        if (GetWindowTextA(child,position,128)<=0) return TRUE;
        *reinterpret_cast<std::string*>(argument)=position;
        return FALSE;
      },reinterpret_cast<LPARAM>(&modeProbeResult));
    } else if (!std::strcmp(command,"actions")) {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      if (!section || !enumerate) return;
      auto* group=section(32063);
      if (!group) return;
      modeProbeResult="actions";
      for (int i=0;i<10000;++i) {
        const char* name=nullptr;
        const auto id=enumerate(group,i,&name);
        if (!id || !name) break;
        std::string label=name;
        std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (label.find("tempo match")!=std::string::npos || label.find("preview: play")!=std::string::npos ||
            label.find("preview: stop")!=std::string::npos || label.find("preview through")!=std::string::npos ||
            label.find("selected track")!=std::string::npos)
          modeProbeResult+=" | "+std::to_string(id)+" "+label;
      }
    } else if (!std::strcmp(command,"action")) {
      if (!explorerWindow || !action) return;
      modeProbeResult=PostMessageW(explorerWindow,WM_COMMAND,static_cast<WPARAM>(action),0) ? "1" : "0";
    } else if (!std::strcmp(command,"loop-start") || !std::strcmp(command,"loop-wide")) {
      explorerLoopback.start(!std::strcmp(command,"loop-wide"));
      modeProbeResult="1";
    } else if (!std::strcmp(command,"loop-status")) {
      modeProbeResult=std::to_string(explorerLoopback.status.load());
    } else if (!std::strcmp(command,"loop-end")) {
      explorerLoopback.end();
      modeProbeResult="{\"status\":"+std::to_string(explorerLoopback.status.load())+",\"audio\":"+explorerLoopback.audio.json()+"}";
    } else if (!std::strcmp(command,"begin")) {
      if (!reg || explorerAudio.registered) return;
      explorerAudio={};
      explorerAudio.hook.OnAudioBuffer=&ExplorerAudio::listen;
      explorerAudio.hook.userdata1=&explorerAudio;
      explorerAudio.registered=reg(true,&explorerAudio.hook)>0;
      modeProbeResult=explorerAudio.registered ? "1" : "0";
    } else if (!std::strcmp(command,"end")) {
      if (!reg || !explorerAudio.registered) return;
      if (reg(false,&explorerAudio.hook)<=0) return;
      explorerAudio.registered=false;
      modeProbeResult=explorerAudio.json();
    }
#endif
  }

  void tickSliceHandoff() {
    if (!sliceHandoffAt || !sliceClockPreview || sliceClockPaused) return;
    const auto position=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPosition2Ex"));
    const auto heard=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPositionEx"));
    const auto tempo=reinterpret_cast<void(*)(ReaProject*,double,int*,int*,double*)>(sdkFunction("TimeMap_GetTimeSigAtTime"));
    const auto projectToQN=reinterpret_cast<double(*)(ReaProject*,double)>(sdkFunction("TimeMap2_timeToQN"));
    const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
    const auto stop=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    const auto clock=reinterpret_cast<double(*)()>(sdkFunction("time_precise"));
    if (!position || !tempo || !projectToQN || !play || !stop || !clock) {
      sliceHandoffAt=0;
      sliceHandoffResult="{\"available\":false}";
      return;
    }
    const auto at=position(sliceClockProject);
    if (at<sliceHandoffAt) return;
    const auto marker=sliceHandoffAt;
    sliceHandoffAt=0;
    auto& preview=*sliceClockPreview;
    double oldBpm=0,sourceBpm=0,newBpm=0;
    int signature=0,numerator=0,denominator=0;
    preview.src->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&oldBpm);
    tempo(sliceClockProject,at,&numerator,&denominator,&newBpm);
    const auto projectBpm=newBpm;
    if (sliceRecoveryStage==1) newBpm+=6;
    const double wall=clock(),audible=heard ? heard(sliceClockProject) : at;
    const int stopped=stop(sliceClockProject,&preview);
    if (stopped<=0 || oldBpm<=0 || newBpm<=0) {
      sliceClockPaused=stopped>0;
      sliceHandoffResult="{\"available\":false}";
      return;
    }
    sliceClockPaused=true;
    const double oldPosition=preview.curpos,qn=projectToQN(sliceClockProject,at)-sliceHandoffOriginQN;
    const int changed=preview.src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&newBpm,nullptr,nullptr);
    const double sourceQN=oldPosition*oldBpm/60;
    const double length=preview.src->GetLength(),requested=(sliceHandoffFollowSource ? sourceQN : qn)*60/newBpm;
    if (changed<=0 || length<=0 || requested<0) {
      sliceHandoffResult="{\"available\":false}";
      return;
    }
    const double resume=std::fmod(requested,length);
    preview.curpos=resume;
    const int started=play(sliceClockProject,&preview,0,0);
    sliceClockPaused=started<=0;
    sliceHandoffResult="{\"available\":true,\"stopped\":"+std::to_string(stopped)+
      ",\"changed\":"+std::to_string(changed)+",\"started\":"+std::to_string(started)+
      ",\"projectPosition\":"+std::to_string(at)+",\"marker\":"+std::to_string(marker)+
      ",\"audibleProjectPosition\":"+std::to_string(audible)+",\"sourceQN\":"+std::to_string(sourceQN)+
      ",\"qn\":"+std::to_string(qn)+",\"oldPosition\":"+std::to_string(oldPosition)+
      ",\"newPosition\":"+std::to_string(resume)+",\"oldBpm\":"+std::to_string(oldBpm)+
      ",\"newBpm\":"+std::to_string(newBpm)+",\"updateSeconds\":"+std::to_string(clock()-wall)+"}";
    if (sliceRecoveryStage==1) {
      const auto lag=qn-sourceQN;
      if (started<=0 || !(lag>.01 && lag<1 && projectBpm==83)) {
        sliceRecoveryStage=0;
        return;
      }
      sliceRecoveryFirst=sliceHandoffResult;
      sliceRecoveryStage=2;
      sliceHandoffAt=at+lag*10;
      sliceHandoffResult="pending";
    } else if (sliceRecoveryStage==2) {
      sliceHandoffResult="{\"first\":"+sliceRecoveryFirst+",\"second\":"+sliceHandoffResult+"}";
      sliceRecoveryStage=0;
    }
  }

  void tickSliceDense() {
    if (!sliceDenseRemaining || !sliceClockPreview || sliceClockPaused) return;
    const auto position=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPosition2Ex"));
    const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
    const auto stop=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    const auto readClock=[&] {
      const auto current=position(sliceClockProject);
      if (sliceDenseLoop>0 && sliceDenseLast-current>sliceDenseLoop*.5) ++sliceDenseWraps;
      sliceDenseLast=current;
      return current+sliceDenseLoop*sliceDenseWraps;
    };
    auto at=readClock();
    if (at<sliceDenseNext) return;
    if (sliceDenseStall && sliceDenseRows.size()==5) {
      Sleep(sliceDenseStall);
      at=readClock();
    }
    auto& preview=*sliceClockPreview;
    const auto target=sliceDenseRows.size()%2 ? (sliceDenseStall ? 146. : 84.) : (sliceDenseStall ? 72. : 82.);
    double sourceBpm=0,oldBpm=0;
    int signature=0;
    preview.src->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&oldBpm);
    const auto stopped=stop(sliceClockProject,&preview);
    const auto beat=oldBpm*preview.curpos/60.;
    auto bpm=target;
    const auto changed=stopped>0 && oldBpm>0 ? preview.src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr) : 0;
    const auto length=preview.src->GetLength();
    if (changed>0 && length>0) preview.curpos=std::fmod(beat*60./bpm,length);
    const auto started=changed>0 && length>0 ? play(sliceClockProject,&preview,0,0) : 0;
    sliceDenseRows.push_back({sliceDenseNext,at,beat,static_cast<double>(started),static_cast<double>(stopped),
      static_cast<double>(changed),length});
    sliceClockPaused=stopped>0 && started<=0;
    sliceDenseRemaining=started>0 ? sliceDenseRemaining-1 : 0;
    sliceDenseNext+=sliceDenseInterval;
  }

  void tickSliceStall() {
    if (!sliceStallProject) return;
    const auto position=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPosition2Ex"));
    const auto active=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
    if (!position || !active || active(-1,nullptr,0)!=sliceStallProject) {
      sliceStallProject=nullptr;
      sliceStallResult="{}";
      return;
    }
    const auto begin=position(sliceStallProject);
    if (begin<sliceStallAt) return;
    if (sliceStallUntil>0) {
      const auto deadline=GetTickCount64()+850;
      while (GetTickCount64()<deadline && position(sliceStallProject)<sliceStallUntil) Sleep(1);
    } else Sleep(sliceStallMilliseconds);
    const auto end=position(sliceStallProject);
    sliceStallResult="{\"begin\":"+std::to_string(begin)+",\"end\":"+std::to_string(end)+"}";
    sliceStallProject=nullptr;
  }

  struct SliceBlockTrace {
    struct Wave {
      std::array<ReaSample,32768> samples{};
      std::size_t used=0;
    };
    audio_hook_register_t hook{};
    ReaProject* project=nullptr;
    double (*position)(ReaProject*)=nullptr;
    preview_register_t* source_preview=nullptr;
    std::array<std::array<double,3>,256> blocks{};
    std::array<double,256> source_positions{};
    struct StereoBlock {
      std::uint32_t left=0,right=0;
      double peak=0;
    };
    std::array<StereoBlock,256> audio{};
    bool capture_stereo=false;
    unsigned post_index=0;
    std::atomic<unsigned> used{};
    std::atomic<std::uint64_t> seen{};
    std::array<Wave,2> captures{};
    static void listen(bool post,int frames,double rate,audio_hook_register_t* hook) {
      auto& trace=*static_cast<SliceBlockTrace*>(hook->userdata1);
      if (post) {
        if (!trace.capture_stereo || trace.post_index>=trace.audio.size()) return;
        auto& result=trace.audio[trace.post_index++];
        if (!hook->GetBuffer || hook->output_nch<2) return;
        const auto* l=hook->GetBuffer(true,0);
        const auto* r=hook->GetBuffer(true,1);
        if (!l || !r) return;
        result.left=result.right=2166136261u;
        for (int i=0;i<frames;++i) {
          result.peak=std::max({result.peak,std::abs(l[i]),std::abs(r[i])});
          result.left=(result.left^static_cast<std::uint32_t>(std::lround(std::clamp(l[i],-1.,1.)*32767)))*16777619u;
          result.right=(result.right^static_cast<std::uint32_t>(std::lround(std::clamp(r[i],-1.,1.)*32767)))*16777619u;
        }
        return;
      }
      trace.seen.fetch_add(1,std::memory_order_relaxed);
      const auto index=trace.used.load(std::memory_order_relaxed);
      if (index>=trace.blocks.size()) return;
      trace.blocks[index]={trace.position(trace.project),static_cast<double>(frames),rate};
      trace.source_positions[index]=-1;
#ifdef _WIN32
      if (trace.source_preview && TryEnterCriticalSection(&trace.source_preview->cs)) {
        trace.source_positions[index]=trace.source_preview->curpos;
        LeaveCriticalSection(&trace.source_preview->cs);
      }
#endif
      trace.used.store(index+1,std::memory_order_release);
    }
    std::string compare() const {
      const auto n=std::min(captures[0].used,captures[1].used);
      const auto& a=captures[0].samples;
      const auto& b=captures[1].samples;
      double aa=0,bb=0,peakA=0,peakB=0,delta=0,deltaBlock=0;
      double centreA=0,centreB=0,centreDelta=0;
      std::size_t firstA=n,firstB=n;
      std::size_t centreFrames=0;
      for (std::size_t i=0;i<n;++i) {
        const auto x=static_cast<double>(a[i]),y=static_cast<double>(b[i]);
        peakA=std::max(peakA,std::abs(x));
        peakB=std::max(peakB,std::abs(y));
        if (std::abs(x)>.03 && firstA==n) firstA=i;
        if (std::abs(y)>.03 && firstB==n) firstB=i;
        aa+=x*x;
        bb+=y*y;
        delta+=(x-y)*(x-y);
        if (i<144) deltaBlock+=(x-y)*(x-y);
        if (i+288>=n/2 && i<n/2+288) {
          centreA=std::max(centreA,std::abs(x));
          centreB=std::max(centreB,std::abs(y));
          centreDelta+=(x-y)*(x-y);
          ++centreFrames;
        }
      }
      double onsetDelta=0;
      const auto aligned=std::min({n-firstA,n-firstB,std::size_t{4096}});
      for (std::size_t i=0;i<aligned;++i) {
        const auto diff=a[firstA+i]-b[firstB+i];
        onsetDelta+=diff*diff;
      }
      const auto rms=[](double sum,std::size_t count) {return std::sqrt(sum/std::max(count,std::size_t{1}));};
      return "{\"frames\":"+std::to_string(n)+",\"seekPeak\":"+std::to_string(peakA)+
        ",\"controlPeak\":"+std::to_string(peakB)+",\"seekRms\":"+std::to_string(rms(aa,n))+
        ",\"controlRms\":"+std::to_string(rms(bb,n))+",\"firstAudibleFrames\":["+
        std::to_string(firstA)+","+std::to_string(firstB)+"],\"rmsDifference\":"+std::to_string(rms(delta,n))+
        ",\"firstBlockDifference\":"+std::to_string(rms(deltaBlock,std::min(n,std::size_t{144})))+
        ",\"centreFrames\":"+std::to_string(centreFrames)+",\"centreSeekPeak\":"+std::to_string(centreA)+
        ",\"centreControlPeak\":"+std::to_string(centreB)+
        ",\"centreRmsDifference\":"+std::to_string(rms(centreDelta,centreFrames))+
        ",\"onsetAlignedFrames\":"+std::to_string(aligned)+
        ",\"onsetAlignedRmsDifference\":"+std::to_string(rms(onsetDelta,aligned))+"}";
    }
  } sliceBlockTrace;

  void probeSliceClock() {
    char action[20]{};
    int real=0,transport=0,global=0;
    double bpm=0,position=0;
    if (std::sscanf(target.c_str(),"probe-slice-clock %19s %d %lf %lf %d %d",action,&real,&bpm,&position,&transport,&global)<1) return;
    const auto createFile=reinterpret_cast<PCM_source*(*)(const char*,bool)>(sdkFunction("PCM_Source_CreateFromFileEx"));
    const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
    const auto stop=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    const auto currentProject=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
    const auto cursor=reinterpret_cast<void(*)(ReaProject*,double,bool,bool)>(sdkFunction("SetEditCurPos2"));
    const auto onPlay=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnPlayButtonEx"));
    const auto onStop=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnStopButtonEx"));
    const auto selectProject=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
    const auto setTempo=reinterpret_cast<bool(*)(ReaProject*,int,double,int,double,double,int,int,bool)>(sdkFunction("SetTempoTimeSigMarker"));
    const auto getPosition=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPosition2Ex"));
    const auto getAudiblePosition=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPositionEx"));
    const auto globalPlay=reinterpret_cast<int(*)(preview_register_t*,int,double)>(sdkFunction("PlayPreviewEx"));
    const auto globalStop=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("StopPreview"));
    if (!createFile || !destroy || !play || !stop || !currentProject || !cursor || !onPlay || !onStop) return;
    auto* project=currentProject(-1,nullptr,0);
    if (!project) return;
    if (!std::strcmp(action,"paired-arm")) {
      if (sliceClockPreview || !sliceBlockTrace.project || bpm<=0) return;
      auto* track=fixtureTrack(2);
      auto* signal=fixtureTrack(0);
      const auto path=std::filesystem::u8path(request).parent_path()/"sdk-clock.rx2";
      std::unique_ptr<PCM_source,decltype(destroy)> input(createFile(path.u8string().c_str(),false),destroy);
      if (!track || !signal || !input) return;
      auto* independent=input->Duplicate();
      if (!independent || independent==input.get()) return;
      std::unique_ptr<PCM_source,decltype(destroy)> source(independent,destroy);
      if (std::strcmp(source->GetType(),"REX") ||
          source->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr)<=0) return;
      auto preview=std::make_unique<preview_register_t>();
      InitializeCriticalSection(&preview->cs);
      preview->src=source.release();
      preview->m_out_chan=-1;
      preview->preview_track=track;
      preview->curpos=position;
      preview->volume=1;
      preview->loop=true;
      sliceClockPreview=preview.release();
      sliceClockProject=project;
      sliceClockTransport=false;
      sliceClockGlobal=false;
      sliceClockPaused=true;
      pairedRexTrace.clear();
      paired_rex_signal_track=signal;
      paired_rex_action=[this,project,play,stop,bpm,step=0u,first=std::uint64_t{}]() mutable {
        const auto block=sliceBlockTrace.seen.load(std::memory_order_relaxed);
        if (step++%2==0) {first=block;return;}
        auto* preview=sliceClockPreview;
        if (!preview) return;
        double beat=0;
        if (step==4) {
          if (sliceClockPaused || stop(project,preview)<=0) return;
          sliceClockPaused=true;
          beat=preview->curpos*bpm/60;
          double next=89;
          if (preview->src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&next,nullptr,nullptr)<=0) return;
          preview->curpos=beat*60/next;
        }
        const auto position=preview->curpos;
        const auto status=play(project,preview,0,0);
        sliceClockPaused=status<=0;
        const auto end=sliceBlockTrace.seen.load(std::memory_order_relaxed);
        pairedRexTrace.push_back({static_cast<double>(first),static_cast<double>(end),static_cast<double>(status),position,beat});
      };
      modeProbeResult="1";
      return;
    }
    if (!std::strcmp(action,"paired-read")) {
      modeProbeResult="[";
      for (const auto& row:pairedRexTrace) {
        if (modeProbeResult.size()>1) modeProbeResult+=",";
        modeProbeResult+="["+std::to_string(row[0])+","+std::to_string(row[1])+","+std::to_string(row[2])+","+
          std::to_string(row[3])+","+std::to_string(row[4])+"]";
      }
      modeProbeResult+="]";
      return;
    }
    if (!std::strcmp(action,"paired-off")) {
      paired_rex_action={};
      paired_rex_signal_track=nullptr;
      if (!sliceClockPreview) {modeProbeResult="1";return;}
      std::strcpy(action,"stop");
    }
    if (!std::strcmp(action,"stall-arm") || !std::strcmp(action,"stall-target")) {
      if (!getPosition || sliceStallProject || real<120 || real>750 || position<=getPosition(project)) return;
      const bool until=!std::strcmp(action,"stall-target");
      if (until && (bpm<=position || bpm-position>.8)) return;
      sliceStallProject=project;
      sliceStallAt=position;
      sliceStallUntil=until ? bpm : 0;
      sliceStallMilliseconds=real;
      sliceStallResult="pending";
      modeProbeResult="1";
      return;
    }
    if (!std::strcmp(action,"stall-read")) {
      modeProbeResult=sliceStallResult;
      return;
    }
    if (!std::strcmp(action,"dense-arm") || !std::strcmp(action,"dense-stress")) {
      if (!sliceClockPreview || sliceClockPaused || project!=sliceClockProject || !getPosition ||
          real<2 || real>64 || bpm<.02 || bpm>.2 || position<=getPosition(project)) return;
      sliceDenseStall=0;
      sliceDenseLoop=0;
      sliceDenseWraps=0;
      sliceDenseLast=getPosition(project);
      if (!std::strcmp(action,"dense-stress")) {
        const auto loop=reinterpret_cast<void(*)(ReaProject*,bool,bool,double*,double*,bool)>(sdkFunction("GetSet_LoopTimeRange2"));
        double first=0,last=0;
        if (!loop || transport<50 || transport>300) return;
        loop(project,false,true,&first,&last,false);
        if (!(last-first>.3)) return;
        sliceDenseLoop=last-first;
        sliceDenseStall=transport;
      }
      sliceDenseRows.clear();
      sliceDenseRows.reserve(real);
      sliceDenseRemaining=real;
      sliceDenseInterval=bpm;
      sliceDenseNext=position;
      modeProbeResult="1";
      return;
    }
    if (!std::strcmp(action,"dense-read") || !std::strcmp(action,"dense-stress-read")) {
      if (sliceDenseRemaining) { modeProbeResult="pending"; return; }
      modeProbeResult="[";
      for (const auto& row:sliceDenseRows) {
        if (modeProbeResult.size()>1) modeProbeResult+=",";
        modeProbeResult+="[";
        for (std::size_t i=0;i<row.size();++i) {
          if (i) modeProbeResult+=",";
          modeProbeResult+=std::to_string(row[i]);
        }
        modeProbeResult+="]";
      }
      modeProbeResult+="]";
      if (!std::strcmp(action,"dense-stress-read"))
        modeProbeResult="{\"wraps\":"+std::to_string(sliceDenseWraps)+",\"rows\":"+modeProbeResult+"}";
      return;
    }
    if (!std::strcmp(action,"wave-compare")) {
      if (!sliceBlockTrace.project) modeProbeResult=sliceBlockTrace.compare();
      return;
    }
    if (!std::strcmp(action,"repeat-read")) {
      if (!getPosition || !sliceBlockTrace.project) return;
      const auto index=sliceBlockTrace.seen.load(std::memory_order_relaxed);
      const double first=getPosition(project),second=getPosition(project);
      const auto next=sliceBlockTrace.seen.load(std::memory_order_relaxed);
      modeProbeResult="["+std::to_string(first)+","+std::to_string(second)+","+
        std::to_string(index)+","+std::to_string(next)+"]";
      return;
    }
    if (!std::strcmp(action,"paused-repeat")) {
      const auto pause=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnPauseButtonEx"));
      if (!pause || !getPosition || !sliceBlockTrace.project) return;
      pause(project);
      Sleep(18);
      const auto index=sliceBlockTrace.seen.load(std::memory_order_relaxed);
      const double first=getPosition(project);
      Sleep(28);
      const auto next=sliceBlockTrace.seen.load(std::memory_order_relaxed);
      const double second=getPosition(project);
      modeProbeResult="["+std::to_string(first)+","+std::to_string(second)+","+
        std::to_string(index)+","+std::to_string(next)+"]";
      return;
    }
    if (!std::strcmp(action,"wave-read")) {
      if (real<0 || real>1) return;
      auto& wave=sliceBlockTrace.captures[real];
      const auto path=std::filesystem::u8path(request).parent_path()/("sdk-slice-wave-"+std::to_string(real)+".txt");
      std::ifstream input(path);
      int value=0;
      wave.used=0;
      while (wave.used<wave.samples.size() && input>>value)
        wave.samples[wave.used++]=static_cast<ReaSample>(value)/32767;
      modeProbeResult=std::to_string(wave.used);
      return;
    }
    const bool source_arm=!std::strcmp(action,"block-source-arm");
    const bool source_read=!std::strcmp(action,"block-source-read");
    const bool stereo_arm=!std::strcmp(action,"block-stereo-arm");
    const bool stereo_read=!std::strcmp(action,"block-stereo-read");
    if (source_arm || source_read || stereo_arm || stereo_read || !std::strcmp(action,"block-arm") || !std::strcmp(action,"block-read")) {
      const auto reg=reinterpret_cast<int(*)(bool,audio_hook_register_t*)>(sdkFunction("Audio_RegHardwareHook"));
      if (!reg || !getPosition) return;
      if (source_arm || stereo_arm || !std::strcmp(action,"block-arm")) {
        if (sliceBlockTrace.project || (source_arm && !sliceClockPreview)) return;
        sliceBlockTrace.project=project;
        sliceBlockTrace.position=getPosition;
        sliceBlockTrace.source_preview=source_arm ? sliceClockPreview : nullptr;
        sliceBlockTrace.used=0;
        sliceBlockTrace.capture_stereo=stereo_arm;
        sliceBlockTrace.post_index=0;
        if (stereo_arm) sliceBlockTrace.audio.fill({});
        sliceBlockTrace.hook.OnAudioBuffer=&SliceBlockTrace::listen;
        sliceBlockTrace.hook.userdata1=&sliceBlockTrace;
        reg(true,&sliceBlockTrace.hook);
        modeProbeResult="1";
      } else {
        if (!sliceBlockTrace.project) return;
        reg(false,&sliceBlockTrace.hook);
        sliceBlockTrace.project=nullptr;
        sliceBlockTrace.source_preview=nullptr;
        modeProbeResult="[";
        for (unsigned index=0,n=sliceBlockTrace.used.load(std::memory_order_acquire);index<n;++index) {
          const auto& row=sliceBlockTrace.blocks[index];
          if (index) modeProbeResult+=",";
          modeProbeResult+="["+std::to_string(row[0])+","+std::to_string(row[1])+","+std::to_string(row[2]);
          if (source_read) modeProbeResult+=","+std::to_string(sliceBlockTrace.source_positions[index]);
          if (stereo_read) {
            const auto& audio=sliceBlockTrace.audio[index];
            modeProbeResult+=","+std::to_string(audio.left)+","+std::to_string(audio.right)+","+std::to_string(audio.peak);
          }
          modeProbeResult+="]";
        }
        modeProbeResult+="]";
      }
      return;
    }
    const bool cursor_timing=!std::strcmp(action,"cursor-timing");
    if (cursor_timing || !std::strcmp(action,"cursor-control")) {
      if (!getPosition || real<0 || real>2 || bpm==0 || position<=std::abs(bpm) ||
          (sliceClockPreview && (sliceClockPaused || project!=sliceClockProject))) return;
      const auto deadline=GetTickCount64()+650;
      auto before=getPosition(project);
      while (before<position && GetTickCount64()<deadline) {
        Sleep(1);
        before=getPosition(project);
      }
      const auto requested=before-bpm;
      const bool issued=before>=position;
      if (cursor_timing) {
        if (!issued || !sliceBlockTrace.project || !getAudiblePosition) return;
        const auto start=std::chrono::steady_clock::now();
        const auto begin=sliceBlockTrace.seen.load(std::memory_order_relaxed);
        const auto hearing=getAudiblePosition(project);
        if (real) cursor(project,requested,false,real==2);
        modeProbeResult="["+std::to_string(before)+","+std::to_string(requested)+",[";
        double last=std::numeric_limits<double>::quiet_NaN();
        std::uint64_t last_index=0;
        bool first=true;
        for (unsigned i=0;i<55;++i) {
          const auto index=sliceBlockTrace.seen.load(std::memory_order_relaxed)-begin;
          const auto current=getPosition(project);
          if (current!=last || index!=last_index) {
            const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            modeProbeResult+=(first ? "[" : ",[")+std::to_string(ms)+","+std::to_string(index)+","+
              std::to_string(current)+","+std::to_string(getAudiblePosition(project))+"]";
            first=false;
            last=current;
            last_index=index;
          }
          Sleep(1);
        }
        modeProbeResult+="],"+std::to_string(hearing)+"]";
        return;
      }
      if (issued && real) cursor(project,requested,false,real==2);
      modeProbeResult="["+std::to_string(issued)+","+std::to_string(before)+","+std::to_string(requested)+"]";
      return;
    }
    if (!std::strcmp(action,"stop-status")) {
      if (!getPosition || !sliceClockPreview || sliceClockPaused || sliceClockGlobal || project!=sliceClockProject) return;
      const auto sourcePosition=[&] {
        EnterCriticalSection(&sliceClockPreview->cs);
        const auto value=sliceClockPreview->curpos;
        LeaveCriticalSection(&sliceClockPreview->cs);
        return value;
      };
      const auto before=sourcePosition();
      const auto projectBefore=getPosition(project);
      const auto status=stop(project,sliceClockPreview);
      if (status>0) sliceClockPaused=true;
      modeProbeResult="["+std::to_string(status)+","+std::to_string(before)+","+std::to_string(sourcePosition())+","+
        std::to_string(projectBefore)+","+std::to_string(getPosition(project))+"]";
      return;
    }
    if (!std::strcmp(action,"voice-release")) {
      if (!fixtureVoice || !sliceClockPreview || project!=sliceClockProject) return;
      const auto bit=bpm==11 && (real==7001 || real==7002) ? 1u<<(real-7001) : 0;
      const auto previous=fixtureVoice->mask.fetch_and(~bit,std::memory_order_acq_rel);
      modeProbeResult="["+std::to_string((previous&bit)!=0)+","+std::to_string(previous&~bit)+"]";
      return;
    }
    const bool fixed_jump=!std::strcmp(action,"marker-fixed-jump");
    const bool replay_jump=!std::strcmp(action,"marker-replay-jump");
    if (!std::strcmp(action,"marker-replay-read")) {modeProbeResult=sliceReplayResult;return;}
    if (fixed_jump || replay_jump || !std::strcmp(action,"marker-short-jump")) {
      const auto tempo=reinterpret_cast<double(*)(ReaProject*,double)>(sdkFunction("TimeMap2_GetDividedBpmAtTime"));
      if (!getPosition || !tempo || bpm<.002 || bpm>.025 || position<=0) return;
      const auto deadline=GetTickCount64()+650;
      auto before=getPosition(project);
      while (before<position && GetTickCount64()<deadline) {
        if (real && before>=position-.025) SwitchToThread();
        else Sleep(1);
        before=getPosition(project);
      }
      const auto after=before-bpm;
      const auto oldTempo=tempo(project,before),newTempo=tempo(project,after);
      const bool crossed=before>=position && after<position && (fixed_jump ? oldTempo==newTempo : oldTempo!=newTempo);
      if (crossed) cursor(project,after,false,true);
      if (replay_jump) {
        if (!crossed) {modeProbeResult="{\"issued\":false}";return;}
        sliceReplayResult="pending";
        pendingSliceReplay=[this,project,stop,play,before,after,oldTempo] {
          sliceReplayResult="{\"issued\":true,\"error\":\"preview-context\"}";
          if (!sliceClockPreview || project!=sliceClockProject || sliceClockPaused) return;
          auto& preview=*sliceClockPreview;
          double originalBpm=0, sourceBpm=0;
          int signature=0;
          const auto readTempo=preview.src->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&originalBpm);
          sliceReplayResult="{\"issued\":true,\"error\":\"initial-tempo\",\"status\":"+std::to_string(readTempo)+
            ",\"previewTempo\":"+std::to_string(originalBpm)+"}";
          if (readTempo<=0 || originalBpm<=0) return;
          const auto stopped=stop(project,&preview);
          sliceReplayResult="{\"issued\":true,\"error\":\"stop\",\"status\":"+std::to_string(stopped)+"}";
          if (stopped<=0) return;
          sliceClockPaused=true;
          const auto parked=preview.curpos;
          double requested=oldTempo;
          const auto changed=preview.src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&requested,nullptr,nullptr);
          double actual=0;
          preview.src->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&actual);
          const auto length=preview.src->GetLength();
          sliceReplayResult="{\"issued\":true,\"error\":\"new-tempo\",\"status\":"+std::to_string(changed)+
            ",\"previewTempo\":"+std::to_string(actual)+",\"length\":"+std::to_string(length)+"}";
          if (changed<=0 || actual<=0 || length<=0) return;
          preview.curpos=std::fmod(parked*originalBpm/actual,length);
          const auto resumed=preview.curpos;
          const auto started=play(project,&preview,0,0);
          sliceClockPaused=started<=0;
          sliceReplayResult="{\"issued\":true,\"from\":"+std::to_string(before)+",\"to\":"+std::to_string(after)+
            ",\"oldBpm\":"+std::to_string(originalBpm)+",\"newBpm\":"+std::to_string(actual)+
            ",\"parked\":"+std::to_string(parked)+",\"resumed\":"+std::to_string(resumed)+
            ",\"stopped\":"+std::to_string(stopped)+",\"changed\":"+std::to_string(changed)+
            ",\"started\":"+std::to_string(started)+"}";
        };
        modeProbeResult="{\"issued\":true}";
        return;
      }
      modeProbeResult="["+std::to_string(crossed)+","+std::to_string(before)+","+std::to_string(after)+
        ","+std::to_string(oldTempo)+","+std::to_string(newTempo)+"]";
      return;
    }
    if (!std::strcmp(action,"short-jump")) {
      if (!getPosition || std::abs(position)>.1) return;
      const auto before=getPosition(project);
      cursor(project,before+position,false,true);
      modeProbeResult="["+std::to_string(before)+","+std::to_string(before+position)+"]";
      return;
    }
    if (!std::strcmp(action,"project-jump")) {
      const auto length=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetProjectLength"));
      if (!getPosition || !length || !(position>=0 && position<length(project))) return;
      const auto before=getPosition(project);
      cursor(project,position,false,true);
      modeProbeResult="["+std::to_string(before)+","+std::to_string(position)+"]";
      return;
    }
    if (!std::strcmp(action,"project-stop")) {
      if (!getPosition) return;
      const auto before=getPosition(project);
      onStop(project);
      modeProbeResult=std::to_string(before);
      return;
    }
    if (!std::strcmp(action,"project-excursion")) {
      if (!selectProject) return;
      auto* first=currentProject(0,nullptr,0);
      auto* second=currentProject(1,nullptr,0);
      if (!first || !second || project!=first) return;
      selectProject(second);
      const bool switched=currentProject(-1,nullptr,0)==second;
      Sleep(75);
      selectProject(first);
      modeProbeResult=std::to_string(switched && currentProject(-1,nullptr,0)==first);
      return;
    }
    if (!std::strcmp(action,"stall")) {
      if (!getPosition || position<.15 || position>.5) return;
      const auto before=getPosition(project);
      Sleep(static_cast<DWORD>(std::lround(position*1000)));
      modeProbeResult=std::to_string(getPosition(project)-before);
      return;
    }
    if (!std::strcmp(action,"handoff-read")) {
      modeProbeResult=sliceHandoffResult;
      return;
    }
    const bool arm_recovery=!std::strcmp(action,"recovery-arm");
    if (arm_recovery || !std::strcmp(action,"handoff-arm") || !std::strcmp(action,"handoff-source")) {
      const auto projectToQN=reinterpret_cast<double(*)(ReaProject*,double)>(sdkFunction("TimeMap2_timeToQN"));
      if (!projectToQN || !getPosition || !sliceClockPreview || sliceClockPaused ||
          sliceClockGlobal || !sliceClockTransport || project!=sliceClockProject || position<=getPosition(project)) return;
      sliceHandoffOriginQN=projectToQN(project,bpm);
      sliceHandoffAt=position;
      sliceHandoffFollowSource=arm_recovery || !std::strcmp(action,"handoff-source");
      sliceRecoveryStage=arm_recovery ? 1 : 0;
      sliceHandoffResult="pending";
      modeProbeResult="1";
      return;
    }
    if (!std::strcmp(action,"stop") || !std::strcmp(action,"pause")) {
      if (!sliceClockPreview) return;
      sliceHandoffAt=0;
      sliceDenseRemaining=0;
      sliceRecoveryStage=0;
      const auto status=sliceClockPaused ? 1 : sliceClockGlobal && globalStop ? globalStop(sliceClockPreview) : stop(sliceClockProject,sliceClockPreview);
      if (status>0) {
        if (sliceClockTransport && !sliceClockPaused) onStop(sliceClockProject);
        if (!std::strcmp(action,"pause")) {
          sliceClockPaused=true;
          modeProbeResult=std::to_string(status);
          return;
        }
        if (selectProject && project!=sliceClockProject) selectProject(sliceClockProject);
        destroy(sliceClockPreview->src);
        DeleteCriticalSection(&sliceClockPreview->cs);
        delete sliceClockPreview;
        sliceClockPreview=nullptr;
        sliceClockPaused=false;
        sliceClockTransport=false;
        sliceClockProject=nullptr;
        fixtureVoice.reset();
      }
      modeProbeResult=std::to_string(status);
      return;
    }
    if (!std::strcmp(action,"resume")) {
      if (!sliceClockPreview || !sliceClockPaused || project!=sliceClockProject) return;
      auto& preview=*sliceClockPreview;
      preview.curpos=0;
      const auto changed=preview.src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
      cursor(project,position,false,false);
      if (sliceClockTransport) onPlay(project);
      const auto started=sliceClockGlobal && globalPlay ? globalPlay(&preview,0,0) : play(project,&preview,0,0);
      if (started>0) sliceClockPaused=false;
      else if (sliceClockTransport) onStop(project);
      modeProbeResult="["+std::to_string(changed)+","+std::to_string(started)+"]";
      return;
    }
    if (!std::strcmp(action,"edit")) {
      if (!sliceClockProject || !setTempo || !getPosition) return;
      const double before=getPosition(sliceClockProject);
      const bool changed=setTempo(sliceClockProject,real,position,-1,-1,bpm,0,0,false);
      modeProbeResult="["+std::to_string(changed)+","+std::to_string(before)+"]";
      return;
    }
    if (!std::strcmp(action,"seek") || !std::strcmp(action,"phase")) {
      if (!sliceClockProject || !sliceClockPreview || !getPosition) return;
      if (!std::strcmp(action,"seek")) cursor(sliceClockProject,position,false,true);
      EnterCriticalSection(&sliceClockPreview->cs);
      const auto played=sliceClockPreview->curpos;
      LeaveCriticalSection(&sliceClockPreview->cs);
      modeProbeResult="["+std::to_string(getPosition(sliceClockProject))+","+std::to_string(played)+"]";
      return;
    }
    if (!std::strcmp(action,"notify") || !std::strcmp(action,"notify-stop")) {
      if (!sliceClockPreview) return;
      sliceClockNotifyPosition=position;
      auto* value=!std::strcmp(action,"notify") ? &sliceClockNotifyPosition : nullptr;
      EnterCriticalSection(&sliceClockPreview->cs);
      const auto status=sliceClockPreview->src->Extended(PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS,value,nullptr,nullptr);
      const auto phase=sliceClockPreview->curpos;
      LeaveCriticalSection(&sliceClockPreview->cs);
      modeProbeResult="["+std::to_string(status)+","+std::to_string(phase)+"]";
      return;
    }
    if (!std::strcmp(action,"tab")) {
      auto* other=currentProject(real,nullptr,0);
      if (!sliceClockProject || !selectProject || !other || other==sliceClockProject || !getPosition) return;
      const double before=getPosition(sliceClockProject);
      selectProject(other);
      modeProbeResult="["+std::to_string(currentProject(-1,nullptr,0)==other)+","+std::to_string(before)+"]";
      return;
    }
    if (!std::strcmp(action,"tempo")) {
      if (!sliceClockPreview) return;
      double sourceBpm=0,previewBpm=0;
      int signature=0;
      auto* source=sliceClockPreview->src;
      const auto result=source->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&previewBpm);
      modeProbeResult="["+std::to_string(result)+","+std::to_string(sourceBpm)+","+
        std::to_string(previewBpm)+","+std::to_string(source->GetLength())+"]";
      return;
    }
    if (!std::strcmp(action,"position-override")) {
      const auto path=std::filesystem::u8path(request).parent_path()/"sdk-clock.rx2";
      std::unique_ptr<PCM_source,decltype(destroy)> source(createFile(path.u8string().c_str(),false),destroy);
      if (!source || source->GetNumChannels()!=2) return;
      source->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
      const auto measure=[&](double time) {
        constexpr int rate=48000,frames=144;
        std::array<ReaSample,frames*2> data{};
        PCM_source_transfer_t pcm{};
        pcm.force_bpm=83;pcm.samplerate=rate;pcm.nch=2;pcm.length=frames;pcm.samples=data.data();
        for (int block=8;block>=0;--block) {
          data.fill(0);
          pcm.time_s=pcm.absolute_time_s=time-static_cast<double>(block*frames)/rate;
          pcm.samples_out=0;
          source->GetSamples(&pcm);
        }
        std::uint32_t hash=2166136261u;
        double energy=0;
        for (const auto sample:data) {
          hash=(hash^static_cast<std::uint32_t>(std::lround(std::clamp(sample,-1.,1.)*32767)))*16777619u;
          energy+=sample*sample;
        }
        return "["+std::to_string(pcm.samples_out)+","+std::to_string(hash)+","+std::to_string(energy)+"]";
      };
      double tick=960,clear=-1;
      const auto baseline=measure(position);
      const auto other=measure(position+.39);
      const auto set=source->Extended(PCM_SOURCE_EXT_SET_PREVIEW_POS_OVERRIDE,&tick,nullptr,nullptr);
      const auto overridden=measure(position);
      const auto reset=source->Extended(PCM_SOURCE_EXT_SET_PREVIEW_POS_OVERRIDE,&clear,nullptr,nullptr);
      const auto restored=measure(position);
      modeProbeResult="["+std::to_string(set)+","+std::to_string(reset)+","+baseline+","+other+","+overridden+","+restored+"]";
      return;
    }
    if (!std::strcmp(action,"live-override")) {
      if (!sliceClockPreview) return;
      static double override_tick=960,clear=-1;
      EnterCriticalSection(&sliceClockPreview->cs);
      const auto set=sliceClockPreview->src->Extended(PCM_SOURCE_EXT_SET_PREVIEW_POS_OVERRIDE,&override_tick,nullptr,nullptr);
      const auto reset=sliceClockPreview->src->Extended(PCM_SOURCE_EXT_SET_PREVIEW_POS_OVERRIDE,&clear,nullptr,nullptr);
      LeaveCriticalSection(&sliceClockPreview->cs);
      modeProbeResult="["+std::to_string(set)+","+std::to_string(reset)+"]";
      return;
    }
    const bool wave_oracle=!std::strcmp(action,"wave-oracle");
    if (wave_oracle || !std::strcmp(action,"wave-reference")) {
      if (!(bpm==83 || bpm==89)) return;
      const auto dir=std::filesystem::u8path(request).parent_path();
      std::unique_ptr<PCM_source,decltype(destroy)> source(
        createFile((dir/"sdk-clock.rx2").u8string().c_str(),false),destroy);
      if (!source || source->GetNumChannels()!=2) return;
      source->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
      const auto prefix=wave_oracle ? "sdk-oracle-" : "sdk-reference-";
      std::ofstream output(dir/(prefix+std::to_string(static_cast<int>(bpm))+".pcm"),std::ios::binary);
      constexpr int rate=48000,frames=480;
      std::array<ReaSample,frames*2> samples{};
      std::array<std::int16_t,frames*2> values{};
      int count=0;
      for (int offset=0;offset<rate*(wave_oracle ? 9 : 2);offset+=frames) {
        PCM_source_transfer_t pcm{};
        pcm.time_s=pcm.absolute_time_s=static_cast<double>(offset)/rate;
        pcm.force_bpm=bpm;
        pcm.samplerate=rate;pcm.nch=2;pcm.length=frames;pcm.samples=samples.data();
        source->GetSamples(&pcm);
        if (pcm.samples_out!=frames) break;
        for (std::size_t i=0;i<values.size();++i)
          values[i]=static_cast<std::int16_t>(std::lround(std::clamp(samples[i],-1.,1.)*32767));
        output.write(reinterpret_cast<const char*>(values.data()),sizeof(values));
        count+=frames;
      }
      output.close();
      if (output) modeProbeResult=std::to_string(count);
      return;
    }
    const bool long_envelope=!std::strcmp(action,"recovery-ref");
    if (long_envelope || !std::strcmp(action,"decode") || !std::strcmp(action,"envelope")) {
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-clock.rx2";
      std::unique_ptr<PCM_source,decltype(destroy)> input(createFile(path.c_str(),false),destroy);
      if (!input) return;
      std::unique_ptr<PCM_source,decltype(destroy)> source(input->Duplicate(),destroy);
      if (!source) return;
      const int status=source->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
      constexpr int rate=48000,frames=480;
      std::array<ReaSample,frames*2> data{};
      const bool envelope=long_envelope || !std::strcmp(action,"envelope");
      std::vector<int> onsets,peaks;
      int nonzero=0,last=-rate,accepted=0;
      double peak=0;
      std::uint32_t signature=2166136261u;
      const int limit=long_envelope ? rate*9 : envelope ? rate*4 : rate*2;
      for (int frame=0;frame<limit;frame+=frames) {
        data.fill(0);
        PCM_source_transfer_t block{};
        block.time_s=static_cast<double>(frame)/rate;
        block.absolute_time_s=position+block.time_s;
        block.force_bpm=transport;
        block.samplerate=rate;
        block.nch=2;
        block.length=frames;
        block.samples=data.data();
        source->GetSamples(&block);
        accepted+=block.samples_out;
        for (int i=0;i<frames;++i) {
          const auto sample=data[2*i];
          if (std::abs(sample)>1e-5) ++nonzero;
          signature=(signature^static_cast<std::uint32_t>(std::lround(std::clamp(sample,-1.,1.)*32767)))*16777619u;
          if (std::abs(sample)>.025 && frame+i-last>rate*.12) { last=frame+i; onsets.push_back(last); }
          if (envelope) {
            peak=std::max({peak,std::abs(sample),std::abs(data[2*i+1])});
            if ((i+1)%48==0) {
              peaks.push_back(static_cast<int>(std::lround(std::min(1.,peak)*32767)));
              peak=0;
            }
          }
        }
      }
      modeProbeResult="{\"status\":"+std::to_string(status)+",\"frames\":"+std::to_string(accepted)+
        ",\"nonzero\":"+std::to_string(nonzero)+",\"signature\":"+std::to_string(signature)+",\"onsets\":[";
      for (std::size_t i=0;i<onsets.size();++i) { if(i) modeProbeResult+=","; modeProbeResult+=std::to_string(onsets[i]); }
      modeProbeResult+="]";
      if (envelope) {
        modeProbeResult+=",\"peaks\":[";
        for (std::size_t i=0;i<peaks.size();++i) {
          if (i) modeProbeResult+=",";
          modeProbeResult+=std::to_string(peaks[i]);
        }
        modeProbeResult+="]";
      }
      modeProbeResult+="}";
      return;
    }
    if (!std::strcmp(action,"read")) {
      if (!fixtureSliceClock || sliceClockPreview) return;
      const auto& measured=*fixtureSliceClock;
      const unsigned count=measured.blocks.load();
      const auto retained=std::min(count,static_cast<unsigned>(measured.samples.size()));
      unsigned clocked=0,overridden=0;
      for (unsigned i=0;i<retained;++i) {
        if (measured.samples[i].absolute!=0) ++clocked;
        if (measured.samples[i].bpm!=0) ++overridden;
      }
      modeProbeResult="{\"blocks\":"+std::to_string(count)+",\"clocked\":"+std::to_string(clocked)+
        ",\"forcedBpm\":"+std::to_string(overridden)+",\"positionNotifies\":"+std::to_string(measured.positions.load())+
        ",\"stopNotifies\":"+std::to_string(measured.stops.load())+",\"endPlay\":"+std::to_string(measured.endPlay.load())+
        ",\"sliceRequests\":"+std::to_string(measured.slices.load())+",\"samples\":[";
      if (retained) {
        for (auto index:{0u,retained/2,retained-1}) {
          if (modeProbeResult.back()!='[') modeProbeResult+=",";
          const auto& row=measured.samples[index];
          modeProbeResult+="["+std::to_string(row.time)+","+std::to_string(row.absolute)+","+std::to_string(row.bpm)+"]";
        }
      }
      modeProbeResult+="]}";
      return;
    }
    const bool preNotify=!std::strcmp(action,"start-notify");
    const bool start_with_transport_running=!std::strcmp(action,"start-project-live");
    const bool projectTempo=start_with_transport_running || !std::strcmp(action,"start-project");
    const bool denseStart=!std::strcmp(action,"dense-start");
    const bool voiceStart=!std::strcmp(action,"voice-start");
    if ((!preNotify && !projectTempo && !denseStart && !voiceStart && std::strcmp(action,"start")) || sliceClockPreview || (global && !globalPlay)) return;
    if (projectTempo) {
      const auto tempoAt=reinterpret_cast<void(*)(ReaProject*,double,int*,int*,double*)>(sdkFunction("TimeMap_GetTimeSigAtTime"));
      if (!tempoAt) return;
      int numerator=0,denominator=0;
      tempoAt(project,position,&numerator,&denominator,&bpm);
      if (bpm<=0) return;
    }
    auto* track=fixtureTrack(1);
    if (!track) return;
    const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-clock.rx2";
    fixtureSliceClock=real || voiceStart ? nullptr : std::make_shared<SliceClockEvidence>();
    fixtureVoice=voiceStart ? std::make_shared<FixtureVoiceState>() : nullptr;
    std::unique_ptr<PCM_source,decltype(destroy)> source(nullptr,destroy);
    if (voiceStart) source.reset(new FixtureVoicePair(fixtureVoice));
    else if (real) source.reset(createFile(path.c_str(),false));
    else source.reset(new FixtureClockSlices(fixtureSliceClock));
    if (denseStart && source) {
      auto* independent=source->Duplicate();
      if (!independent || independent==source.get()) return;
      source.reset(independent);
    }
    if (!source) { modeProbeResult="{\"available\":false}"; return; }
    int first=0,signature=0;
    double sliceBpm=0,sourceBpm=0,previewBpm=0;
    const auto slices=source->Extended(PCM_SOURCE_EXT_ENUMSLICES,&first,nullptr,&sliceBpm);
    const auto tempo=source->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr);
    sliceClockNotifyPosition=position;
    const auto initialized=preNotify ? source->Extended(PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS,&sliceClockNotifyPosition,nullptr,nullptr) : -1;
    const auto read=source->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&sourceBpm,&signature,&previewBpm);
    auto preview=std::make_unique<preview_register_t>();
    InitializeCriticalSection(&preview->cs);
    preview->src=source.get();
    preview->m_out_chan=global ? 0 : -1;
    preview->preview_track=global ? nullptr : track;
    preview->volume=1;
    preview->loop=true;
    if (!start_with_transport_running) {
      cursor(project,position,false,false);
      if (transport) onPlay(project);
    }
    const auto started=global ? globalPlay(preview.get(),0,0) : play(project,preview.get(),0,0);
    modeProbeResult="{\"available\":true,\"type\":\""+std::string(source->GetType())+"\",\"slices\":"+std::to_string(slices)+
      ",\"sliceBpm\":"+std::to_string(sliceBpm)+",\"tempoStatus\":"+std::to_string(tempo)+
      ",\"readStatus\":"+std::to_string(read)+",\"sourceBpm\":"+std::to_string(sourceBpm)+
      ",\"previewBpm\":"+std::to_string(previewBpm)+",\"started\":"+std::to_string(started)+
      (preNotify ? ",\"notifyStatus\":"+std::to_string(initialized) : "")+"}";
    if (started>0) {
      sliceClockPreview=preview.release();
      source.release();
      sliceClockTransport=transport!=0;
      sliceClockGlobal=global!=0;
      sliceClockProject=project;
    } else {
      if (transport) onStop(project);
      DeleteCriticalSection(&preview->cs);
    }
  }

#ifdef _WIN32
  bool stopAuditPreview() {
    if (!auditPreview) return true;
    const auto stopGlobal=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("StopPreview"));
    const auto stopTrack=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
    const auto legacy=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("StopTrackPreview"));
    const bool stopped=auditPreviewLegacy ? legacy && legacy(auditPreview) :
      (auditPreview->preview_track || auditPreviewProject) ? stopTrack && stopTrack(auditPreviewProject,auditPreview) :
      stopGlobal && stopGlobal(auditPreview);
    if (!stopped) return false;
    release(auditPreview->src);
    DeleteCriticalSection(&auditPreview->cs);
    delete std::exchange(auditPreview,nullptr);
    auditPreviewProject=nullptr;
    auditPreviewLegacy=false;
    return true;
  }
  void closePublishedDockWindow() {
    closeDockAnchor();
    if (!publishedDockWindow) return;
    if (const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject")))
      publish(REAWEB_NATIVE_DOCK_WINDOW,"sdk-audit-native-window",publishedDockWindow,0);
    if (const auto remove=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowRemove")))
      remove(publishedDockWindow);
    DestroyWindow(std::exchange(publishedDockWindow,nullptr));
  }
  void closeDockAnchor() {
    if (!publishedDockAnchor) return;
    if (const auto remove=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowRemove")))
      remove(publishedDockAnchor);
    DestroyWindow(std::exchange(publishedDockAnchor,nullptr));
  }
  void closePublishedFont() {
    if (!publishedFont) return;
    const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
    if (publish) publish(REAWEB_NATIVE_FONT,"sdk-audit-native-font",publishedFont,0);
    DeleteObject(publishedFont);
    publishedFont=nullptr;
  }
  void stopAuditPreviewMeter() {
    if (!auditPreviewMeterActive) return;
    using Register=int(*)(bool,audio_hook_register_t*);
    if (const auto reg=reinterpret_cast<Register>(sdkFunction("Audio_RegHardwareHook")))
      reg(false,&auditPreviewMeter);
    auditPreviewMeterActive=false;
  }
  void releaseAuditItemGesture() {
    if (itemEditUsingInput) {
      if (auditContextTimer) KillTimer(nullptr,auditContextTimer);
      auditContextTimer=0;
      auditContextWork={};
      INPUT release{};
      release.type=INPUT_MOUSE;
      release.mi.dwFlags=MOUSEEVENTF_LEFTUP;
      SendInput(1,&release,sizeof(release));
      POINT current{};
      if (GetCursorPos(&current) &&
          std::abs(current.x-itemEditScreenEnd.x)<3 && std::abs(current.y-itemEditScreenEnd.y)<3)
        SetCursorPos(itemEditPreviousCursor.x,itemEditPreviousCursor.y);
    } else if (itemEditWindow && IsWindow(itemEditWindow))
      PostMessageW(itemEditWindow,WM_LBUTTONUP,0,MAKELPARAM(itemEditEnd.x,itemEditEnd.y));
    itemEditUsingInput=false;
    itemEditWindow=nullptr;
    if (itemEditPage && IsWindow(itemEditPage))
      SetWindowPos(itemEditPage,nullptr,itemEditPageRect.left,itemEditPageRect.top,0,0,
                   SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    itemEditPage=nullptr;
  }
#endif

  bool probeNativeValueAdapters() {
    const auto command=std::string_view(target).substr(0,target.rfind(' '));
#ifdef _WIN32
    if (command.rfind("probe-audit-localize ",0)==0) {
      const auto localize=reinterpret_cast<const char*(*)(const char*,const char*,int)>(sdkFunction("LocalizeString"));
      char kind[16]{};
      int flags=0;
      const std::string args(command.substr(sizeof("probe-audit-localize ")-1));
      if (!localize || std::sscanf(args.c_str(),"%15s %d",kind,&flags)!=2) return true;
      const std::string_view mode=kind;
      const char* source=mode=="bad" ? "SDK number %d" : mode=="missing" ? "SDK missing" : "SDK name %s";
      const auto value=localize(source,mode=="other" ? "reaweb_sdk_audit_missing" : "reaweb_sdk_audit",flags);
      if (value) modeProbeResult=value;
      return true;
    }
    if (command.rfind("probe-audit-tempo-beats ",0)==0) {
      const auto convert=reinterpret_cast<double(*)(ReaProject*,double,const int*)>(sdkFunction("TimeMap2_beatsToTime"));
      if (!convert) return true;
      double beat=0;
      int measured=0,measure=0;
      const std::string args(command.substr(sizeof("probe-audit-tempo-beats ")-1));
      if (std::sscanf(args.c_str(),"%lf %d %d",&beat,&measured,&measure)!=3) return true;
      std::ostringstream out;
      out.precision(17);
      out << convert(nullptr,beat,measured ? &measure : nullptr);
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-set-take-marker ",0)==0) {
      const auto set=reinterpret_cast<int(*)(MediaItem_Take*,int,const char*,double*,int*)>(sdkFunction("SetTakeMarker"));
      const auto get=reinterpret_cast<double(*)(MediaItem_Take*,int,char*,int,int*)>(sdkFunction("GetTakeMarker"));
      const auto take=fixtureTake(0);
      if (!set || !get || !take) return true;
      int index=-1,mask=0;
      const std::string args(command.substr(sizeof("probe-audit-set-take-marker ")-1));
      if (std::sscanf(args.c_str(),"%d %d",&index,&mask)!=2 || mask<0 || mask>3) return true;
      double new_position=.375;
      int new_color=0x0104080C,actual_color=0;
      char name[128]{};
      const int changed=set(take,index,"SDK optional marker",mask&1 ? &new_position : nullptr,mask&2 ? &new_color : nullptr);
      const double position=get(take,changed>=0 ? changed : 0,name,sizeof(name),&actual_color);
      std::ostringstream out;
      out.precision(17);
      out << changed << ' ' << position << ' ' << actual_color << '|' << name;
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-set-stretch-marker ",0)==0) {
      const auto set=reinterpret_cast<int(*)(MediaItem_Take*,int,double,const double*)>(sdkFunction("SetTakeStretchMarker"));
      const auto get=reinterpret_cast<int(*)(MediaItem_Take*,int,double*,double*)>(sdkFunction("GetTakeStretchMarker"));
      const auto take=fixtureTake(1);
      if (!set || !get || !take) return true;
      int index=-1,with_source=0;
      double position=0,source=.21875;
      const std::string args(command.substr(sizeof("probe-audit-set-stretch-marker ")-1));
      if (std::sscanf(args.c_str(),"%d %lf %d",&index,&position,&with_source)!=3) return true;
      const int changed=set(take,index,position,with_source ? &source : nullptr);
      const auto read=get(take,changed>=0 ? changed : 0,&position,&source);
      std::ostringstream out;
      out.precision(17);
      out << changed << ' ' << read << ' ' << position << ' ' << source;
      modeProbeResult=out.str();
      return true;
    }
    if (command=="probe-audit-track-razor-write") {
      const auto property=reinterpret_cast<bool(*)(MediaTrack*,const char*,char*,bool)>(
        sdkFunction("GetSetMediaTrackInfo_String"));
      const auto track=fixtureTrack(0);
      if (!property || !track) return true;
      char input[]="1.25 1.75 \"\" 0.25 0.75";
      std::array<char,1024> result{};
      if (property(track,"P_RAZOREDITS_EXT",input,true) &&
          property(track,"P_RAZOREDITS_EXT",result.data(),false))
        modeProbeResult=result.data();
      return true;
    }
    if (command=="probe-audit-midi-editor-absent") {
      const auto mode=reinterpret_cast<int(*)(HWND)>(sdkFunction("MIDIEditor_GetMode"));
      const auto take=reinterpret_cast<MediaItem_Take*(*)(HWND)>(sdkFunction("MIDIEditor_GetTake"));
      const auto invoke=reinterpret_cast<bool(*)(HWND,int)>(sdkFunction("MIDIEditor_OnCommand"));
      if (mode && take && invoke)
        modeProbeResult=std::to_string(mode(nullptr))+" "+std::to_string(take(nullptr)!=nullptr)+" "+
          std::to_string(invoke(nullptr,0));
      return true;
    }
    if (command.rfind("probe-audit-midi-optionals ",0)==0) {
      char operation[16]{};
      int mask=0,sort=-1;
      const std::string input(command.substr(sizeof("probe-audit-midi-optionals ")-1));
      if (std::sscanf(input.c_str(),"%15s %d %d",operation,&mask,&sort)!=3 ||
          mask<0 || mask>127 || sort < -1 || sort > 1) return true;
      const auto take=fixtureTake(0);
      const auto read=reinterpret_cast<bool(*)(MediaItem_Take*,char*,int*)>(sdkFunction("MIDI_GetAllEvts"));
      if (!take || !read) return true;
      const std::string_view mode=operation;
      const bool defer=sort==1;
      const auto no_sort=sort<0 ? nullptr : &defer;
      const bool flag=true;
      const int channel=3,pitch=66,velocity=101,status=0xe0,key=11,value=96;
      const double start=180,end=275,position=270;
      const auto select=[mask](int bit,const auto& value) {return mask&bit ? &value : nullptr;};
      int result=-1;
      if (mode=="note") {
        const auto edit=reinterpret_cast<bool(*)(MediaItem_Take*,int,const bool*,const bool*,const double*,const double*,
          const int*,const int*,const int*,const bool*)>(sdkFunction("MIDI_SetNote"));
        if (!edit) return true;
        result=edit(take,0,select(1,flag),select(2,flag),select(4,start),select(8,end),select(16,channel),
                    select(32,pitch),select(64,velocity),no_sort);
      } else if (mode=="cc") {
        const auto edit=reinterpret_cast<bool(*)(MediaItem_Take*,int,const bool*,const bool*,const double*,const int*,
          const int*,const int*,const int*,const bool*)>(sdkFunction("MIDI_SetCC"));
        if (!edit) return true;
        result=edit(take,0,select(1,flag),select(2,flag),select(4,position),select(8,status),select(16,channel),
                    select(32,key),select(64,value),no_sort);
      } else if (mode=="shape") {
        const auto edit=reinterpret_cast<bool(*)(MediaItem_Take*,int,int,double,const bool*)>(sdkFunction("MIDI_SetCCShape"));
        if (!edit || mask>5) return true;
        result=edit(take,0,mask,.375,no_sort);
      } else if (mode=="insert") {
        const auto edit=reinterpret_cast<bool(*)(MediaItem_Take*,bool,bool,double,double,int,int,int,const bool*)>(
          sdkFunction("MIDI_InsertNote"));
        if (!edit) return true;
        result=edit(take,true,true,330,400,3,66,101,no_sort);
        result=edit(take,false,false,180,225,3,67,88,no_sort) && result;
      } else if (mode!="read") return true;
      std::array<char,16384> data{};
      int size=static_cast<int>(data.size());
      if (!read(take,data.data(),&size) || size<0 || size>static_cast<int>(data.size())) return true;
      uint32_t hash=2166136261u;
      for (int i=0;i<size;++i) hash=(hash^static_cast<unsigned char>(data[i]))*16777619u;
      modeProbeResult=std::to_string(result)+" "+std::to_string(size)+" "+std::to_string(hash);
      return true;
    }
    if (command=="probe-audit-load-gate call" || command=="probe-audit-load-gate run") {
      const auto open=reinterpret_cast<void(*)(const char*)>(sdkFunction("Main_openProject"));
      if (!open || !saveTraceRegistered || !auditLoadGate.empty()) return true;
      const auto gate=saveTraceDirectory+"sdk-audit-load-"+(command=="probe-audit-load-gate call" ? "call" : "run");
      if (scheduleAuditContext([gate,open] {
        auditLoadGate=gate;
        open(("noprompt:"+gate+".rpp").c_str());
        auditLoadGate.clear();
        std::ofstream(gate+"-finished.txt",std::ios::trunc) << "finished";
      })) modeProbeResult="scheduled";
      return true;
    }
    if (command.rfind("probe-audit-grid-optionals ",0)==0) {
      const auto grid=reinterpret_cast<int(*)(ReaProject*,bool,double*,int*,double*)>(sdkFunction("GetSetProjectGrid"));
      if (!grid) return true;
      const std::string input(command.substr(sizeof("probe-audit-grid-optionals ")-1));
      int set=0,mask=0,mode=0;
      double division=0,amount=0;
      if (std::sscanf(input.c_str(),"%d %d %lf %d %lf",&set,&mask,&division,&mode,&amount)!=5 ||
          set<0 || set>1 || mask<0 || mask>7) return true;
      const int flags=grid(nullptr,set!=0,mask&1 ? &division : nullptr,
                           mask&2 ? &mode : nullptr,mask&4 ? &amount : nullptr);
      std::ostringstream out;
      out.precision(17);
      out << flags << ' ' << division << ' ' << mode << ' ' << amount;
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-theme-flags ",0)==0) {
      const auto color=reinterpret_cast<int(*)(const char*,int)>(sdkFunction("GetThemeColor"));
      if (!color) return true;
      const bool missing=command=="probe-audit-theme-flags missing";
      const char* key=missing ? "reaw_sdk_no_such_color" : "col_tr1_bg";
      modeProbeResult=std::to_string(color(key,0))+" "+std::to_string(color(key,1));
      return true;
    }
    if (command=="probe-audit-exec-edge timeout" || command=="probe-audit-exec-edge missing") {
      const bool slow=command=="probe-audit-exec-edge timeout";
      const auto exec=reinterpret_cast<const char*(*)(const char*,int)>(sdkFunction("ExecProcess"));
      if (!exec) return true;
      const auto path=request.substr(0,request.find_last_of('/'));
      std::ifstream fixture(std::filesystem::u8path(path+
        (slow ? "/sdk-audit-process-timeout.txt" : "/sdk-audit-process-missing.txt")));
      std::string line;
      if (!std::getline(fixture,line) || line.empty()) return true;
      const auto start=std::chrono::steady_clock::now();
      const auto result=exec(line.c_str(),slow ? 75 : 0);
      const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
      modeProbeResult=std::to_string(ms)+"|"+(result ? "hex:" : "null");
      constexpr char hex[]="0123456789abcdef";
      if (result) for (const unsigned char byte:std::string_view(result)) {
        modeProbeResult.push_back(hex[byte>>4]);
        modeProbeResult.push_back(hex[byte&15]);
      }
      return true;
    }
    if (command=="probe-audit-save-gate call" || command=="probe-audit-save-gate run") {
      using Save=void(*)(ReaProject*,const char*,int);
      const auto save=reinterpret_cast<Save>(sdkFunction("Main_SaveProjectEx"));
      if (!save || !saveTraceRegistered) return true;
      const auto gate=saveTraceDirectory+"sdk-audit-save-"+(command=="probe-audit-save-gate call" ? "call" : "run");
      if (scheduleAuditContext([gate,save] {
        auditSaveGate=gate;
        save(nullptr,(gate+".rpp").c_str(),8);
        auditSaveGate.clear();
        std::ofstream(gate+"-saved.txt",std::ios::trunc) << "saved";
      })) modeProbeResult="scheduled";
      return true;
    }
    if (command=="probe-audit-render-section-call" || command=="probe-audit-render-section-run") {
      const auto render=reinterpret_cast<bool(*)(const char*,const char*,double,double,double)>(sdkFunction("RenderFileSection"));
      if (!render || auditDiagnosticDirectory.empty() || !fixtureEncoderRegistered) return true;
      const auto input=auditDiagnosticDirectory+"source.wav";
      const auto gate=auditDiagnosticDirectory+"sdk-audit-render-section-direct-"+
        (command=="probe-audit-render-section-call" ? "call" : "run");
      if (scheduleAuditContext([render,input,gate] {
        const bool completed=render(input.c_str(),(gate+".rwfixture").c_str(),0,1,1);
        std::ofstream(gate+"-section.txt",std::ios::trunc) << (completed ? "completed" : "failed");
      })) modeProbeResult="scheduled";
      return true;
    }
    if (command.rfind("probe-audit-sink-diagnostic ",0)==0) {
      const auto phase=command.substr(sizeof("probe-audit-sink-diagnostic ")-1);
      if (auditDiagnosticDirectory.empty() || !fixtureEncoderRegistered ||
          (phase!="direct-call" && phase!="direct-run" && phase!="bridge-call" && phase!="bridge-run")) return true;
      const auto create=reinterpret_cast<PCM_sink*(*)(const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_Create"));
      if (!create) return true;
      const auto gate=auditDiagnosticDirectory+"sdk-audit-render-sink-"+std::string(phase);
      if (scheduleAuditContext([create,gate] {
        const std::unique_ptr<PCM_sink> sink(create((gate+".rwfixture").c_str(),sinkTag,4,2,48000,false));
        std::ofstream(gate+"-factory.txt",std::ios::trunc) << (sink ? "opened" : "failed");
      })) modeProbeResult="scheduled";
      return true;
    }
    if (command.rfind("probe-audit-diagnostic ",0)==0) {
      const auto operation=command.substr(sizeof("probe-audit-diagnostic ")-1);
      if (auditDiagnosticDirectory.empty()) return true;
      const auto dispatch=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      if (!dispatch) return true;
      if (operation.rfind("script-",0)==0) {
        using Script=int(*)(bool,int,const char*,bool);
        const auto add=reinterpret_cast<Script>(sdkFunction("AddRemoveReaScript"));
        if (!add) return true;
        const auto gate=auditDiagnosticDirectory+"sdk-audit-"+std::string(operation);
        const auto path=gate+".lua";
        std::ofstream(path,std::ios::trunc)
          << "local f=assert(io.open([=[" << gate << "-entered.txt]=],'w'))\n"
          << "f:write('lua'); f:close()\n"
          << "reaper.ReaWebSDK_AuditScriptDiagnostic()\n"
          << "reaper.ReaScriptError('SDK audit Lua script diagnostic')\n";
        if (scheduleAuditContext([add,dispatch,path,gate] {
          const auto number=add(true,0,path.c_str(),true);
          std::ofstream(gate+"-action.txt",std::ios::trunc) << number;
          if (number>0) {
            auditScriptGate=gate;
            dispatch(number,0);
            auditScriptGate.clear();
            add(false,0,path.c_str(),true);
          }
          std::ofstream(gate+"-finished.txt",std::ios::trunc) << "1";
        })) modeProbeResult="scheduled";
      } else if (operation.rfind("render-",0)==0) {
        const auto pattern="sdk-audit-"+std::string(operation);
        const auto settings=reinterpret_cast<double(*)(ReaProject*,const char*,double,bool)>(sdkFunction("GetSetProjectInfo"));
        const auto strings=reinterpret_cast<bool(*)(ReaProject*,const char*,char*,bool)>(sdkFunction("GetSetProjectInfo_String"));
        const auto extension=reinterpret_cast<const char*(*)(const char*,int)>(sdkFunction("PCM_Sink_GetExtension"));
        if (!settings || !strings || !renderFixtureRegistered) return true;
        if (scheduleAuditContext([pattern,settings,strings,extension,dispatch] {
          for (const auto& pair:std::initializer_list<std::pair<const char*,double>>{
                 {"RENDER_SETTINGS",0},{"RENDER_BOUNDSFLAG",0},{"RENDER_STARTPOS",0},
                 {"RENDER_ENDPOS",.25},{"RENDER_CHANNELS",2},{"RENDER_ADDTOPROJ",0}})
            settings(nullptr,pair.first,pair.second,true);
          auto output=auditDiagnosticDirectory;
          auto name=pattern;
          char format[sizeof(renderFixtureTag)];
          std::memcpy(format,renderFixtureTag,sizeof(format));
          strings(nullptr,"RENDER_FILE",output.data(),true);
          strings(nullptr,"RENDER_PATTERN",name.data(),true);
          const bool written=strings(nullptr,"RENDER_FORMAT",format,true);
          char configured[1024]{};
          const bool read=strings(nullptr,"RENDER_FORMAT",configured,false);
          const auto recognized=extension ? extension(renderFixtureTag,4) : nullptr;
          std::ofstream(output+pattern+"-format.txt",std::ios::trunc)
            << written << ' ' << read << ' ' << configured << ' ' << (recognized ? recognized : "unrecognized");
          dispatch(42230,0);
          std::ofstream(output+pattern+"-finished.txt",std::ios::trunc) << "1";
        })) modeProbeResult="scheduled";
      }
      return true;
    }
    if (command.rfind("probe-audit-custom-popup ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-custom-popup ")-1);
      if (action=="count") {
        modeProbeResult=std::to_string(auditContextMenuCalls);
        return true;
      }
      using Add=bool(*)(const char*,const char*,const char*,bool);
      using Popup=void(*)(const char*,int,int,HWND,void*,int,int);
      using Hash=bool(*)(const char*,int,char*,int);
      const auto add=reinterpret_cast<Add>(sdkFunction("AddCustomizableMenu"));
      const auto popup=reinterpret_cast<Popup>(sdkFunction("ShowPopupMenu"));
      const auto hash=reinterpret_cast<Hash>(sdkFunction("Menu_GetHash"));
      if (!add || !popup || !hash || !mainWindow) return true;
      const char* id=action=="run" ? "sdk-audit-context-native-run" : "sdk-audit-context-native-call";
      const auto count=auditContextMenuCalls;
      const auto accepted=add(id,nullptr,nullptr,false);
      const auto duplicate=add(id,nullptr,nullptr,false);
      if (accepted) popup(id,100,120,mainWindow(),nullptr,0,0);
      char digest[128]{};
      const auto customized=hash(id,1,digest,sizeof(digest));
      std::ostringstream result;
      result << '[' << accepted << ',' << duplicate << ',' << (auditContextMenuCalls-count)
             << ",\"" << (customized ? digest : "") << "\"]";
      modeProbeResult=result.str();
      return true;
    }
    if (command.rfind("probe-audit-menu-shortcut ",0)==0) {
      const auto operation=command.substr(sizeof("probe-audit-menu-shortcut ")-1);
      const auto section=actionSection ? actionSection(0) : nullptr;
      const auto root=contextMenu ? contextMenu(0) : nullptr;
      if (!section || !root) return true;
      static HMENU submenu=nullptr;
      if (operation=="clean" || operation=="prepare") {
        if (submenu) {
          for (int i=0;i<GetMenuItemCount(root);++i) if (GetSubMenu(root,i)==submenu) {
            RemoveMenu(root,i,MF_BYPOSITION);
            break;
          }
          DestroyMenu(std::exchange(submenu,nullptr));
        }
        if (operation=="clean") {modeProbeResult="clean";return true;}
        submenu=CreatePopupMenu();
        if (!submenu || !AppendMenuA(submenu,MF_STRING,40001,"SDK insert track\tOld binding") ||
            !AppendMenuA(root,MF_POPUP,reinterpret_cast<UINT_PTR>(submenu),"SDK key fixture")) return true;
      }
      if (operation=="direct") {
        const auto refresh=reinterpret_cast<void(*)(HMENU,KbdSectionInfo*)>(sdkFunction("kbd_reprocessMenu"));
        if (!refresh) return true;
        refresh(root,section);
      }
      if (submenu) {
        char label[256]{};
        if (GetMenuStringA(submenu,0,label,sizeof(label),MF_BYPOSITION)) modeProbeResult=label;
      }
      return true;
    }
    if (command.rfind("probe-audit-preview ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-preview ")-1);
      if (action=="meter-start" && !auditPreviewMeterActive) {
        using Register=int(*)(bool,audio_hook_register_t*);
        if (const auto reg=reinterpret_cast<Register>(sdkFunction("Audio_RegHardwareHook"))) {
          auditPreviewFrames=0;
          auditPreviewPeak=0;
          auditPreviewMeter={};
          auditPreviewMeter.userdata1=this;
          auditPreviewMeter.OnAudioBuffer=[](bool post,int frames,double,audio_hook_register_t* hook) {
            if (!post) return;
            auto& self=*static_cast<WindowObserver*>(hook->userdata1);
            const auto* output=hook->GetBuffer && hook->output_nch>0 ? hook->GetBuffer(true,0) : nullptr;
            double peak=0;
            if (output) for (int i=0;i<frames;++i) peak=std::max(peak,std::abs(static_cast<double>(output[i])));
            self.auditPreviewPeak.store(peak,std::memory_order_relaxed);
            self.auditPreviewFrames.fetch_add(frames,std::memory_order_release);
          };
          const auto accepted=reg(true,&auditPreviewMeter);
          auditPreviewMeterActive=accepted>0;
          modeProbeResult=auditPreviewMeterActive ? "registered" : std::to_string(accepted);
        }
      } else if (action=="meter-read" && auditPreviewMeterActive) {
        modeProbeResult=std::to_string(auditPreviewFrames.load(std::memory_order_acquire))+" "+
          std::to_string(auditPreviewPeak.load(std::memory_order_relaxed));
      } else if (action=="meter-stop") {
        stopAuditPreviewMeter();
        modeProbeResult="stopped";
      } else if (action=="stop") {
        modeProbeResult=stopAuditPreview() ? "1" : "0";
      } else if (action=="fade-out" && auditPreview) {
        const auto fade=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,double,int)>(sdkFunction("StartPreviewFade"));
        const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        if (fade && project) modeProbeResult=std::to_string(fade(project(-1,nullptr,0),auditPreview,.15,2));
      } else if ((action=="fade-in" || action=="fade-in-long") && auditPreview) {
        const auto fade=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,double,int)>(sdkFunction("StartPreviewFade"));
        const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        if (fade && project) modeProbeResult=std::to_string(fade(project(-1,nullptr,0),auditPreview,action=="fade-in-long"?61:1.25,1));
      } else if (action=="background-play" || action=="background-stop") {
        const auto list=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        const auto track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
        const auto play=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnPlayButtonEx"));
        const auto stop=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnStopButtonEx"));
        const auto state=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("GetPlayStateEx"));
        const auto item=reinterpret_cast<MediaItem*(*)(MediaTrack*)>(sdkFunction("AddMediaItemToTrack"));
        const auto set=reinterpret_cast<bool(*)(MediaItem*,const char*,double)>(sdkFunction("SetMediaItemInfo_Value"));
        const auto locate=reinterpret_cast<void(*)(ReaProject*,double,bool,bool)>(sdkFunction("SetEditCurPos2"));
        if (!list || !track || !play || !stop || !state || !item || !set || !locate) return true;
        const auto other=list(1,nullptr,0);
        if (!other) return true;
        if (action=="background-play") {
          if (auto* owner=track(other,0)) {
            if (auto* extent=item(owner)) set(extent,"D_LENGTH",12);
          }
          locate(other,0,false,false);
          play(other);
        } else stop(other);
        modeProbeResult=std::to_string(state(other));

      } else if (action=="background-meter") {
        const auto list=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        const auto track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
        const auto meter=reinterpret_cast<double(*)(MediaTrack*,int)>(sdkFunction("Track_GetPeakInfo"));
        if (list && track && meter) {
          const auto other=list(1,nullptr,0);
          const auto dst=other ? track(other,0) : nullptr;
          if (dst) modeProbeResult=std::to_string(meter(dst,0));
        }
      } else if ((action=="background" || action=="hardware-mono" || action=="legacy-track" ||
                   action.rfind("aligned ",0)==0 || action.rfind("track-aligned ",0)==0) && !auditPreview) {
        const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
        const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
        const auto list=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        const auto playGlobal=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("PlayPreview"));
        const auto playEx=reinterpret_cast<int(*)(preview_register_t*,int,double)>(sdkFunction("PlayPreviewEx"));
        const auto playTrackEx=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
        const auto playTrack=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("PlayTrackPreview2"));
        const auto legacy=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("PlayTrackPreview"));
        if (!open || !destroy || !list || !playGlobal || !playEx || !playTrack || !legacy) return true;
        const bool background=action=="background";
        const bool alignedTrack=action.rfind("track-aligned ",0)==0;
        const auto project=background ? list(1,nullptr,0) : alignedTrack ? list(-1,nullptr,0) : nullptr;
        const auto track=alignedTrack ? fixtureTrack(1) : nullptr;
        double trackAlignment=0;
        if ((background && !project) || (alignedTrack && (!project || !track || !playTrackEx ||
            std::sscanf(std::string(action.substr(sizeof("track-aligned ")-1)).c_str(),"%lf",&trackAlignment)!=1))) return true;
        const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-audit-sustained.wav";
        auto source=open(path.c_str());
        if (!source) return true;
        auto preview=std::make_unique<preview_register_t>();
        InitializeCriticalSection(&preview->cs);
        preview->src=source;
        preview->loop=true;
        preview->volume=.125;
        preview->m_out_chan=track ? -1 : action=="hardware-mono" ? 1024 : action=="legacy-track" ? 1 : 0;
        preview->preview_track=track;
        int status=0;
        if (track) status=playTrackEx(project,preview.get(),3,trackAlignment);
        else if (background) status=playTrack(project,preview.get());
        else if (action=="legacy-track") status=legacy(preview.get());
        else if (action=="hardware-mono") status=playGlobal(preview.get());
        else {
          const std::string spec(action.substr(8));
          int flags=0;
          double alignment=0;
          if (std::sscanf(spec.c_str(),"%d %lf",&flags,&alignment)==2)
            status=playEx(preview.get(),flags,alignment);
        }
        if (status) {
          auditPreview=preview.release();
          auditPreviewProject=project;
          auditPreviewLegacy=action=="legacy-track";
        } else {
          destroy(source);
          DeleteCriticalSection(&preview->cs);
        }
        modeProbeResult=std::to_string(status);

      } else if (action=="read" && auditPreview) {
        EnterCriticalSection(&auditPreview->cs);
        const auto position=auditPreview->curpos;
        auto peak=std::max(auditPreview->peakvol[0],auditPreview->peakvol[1]);
        LeaveCriticalSection(&auditPreview->cs);
        if (const auto track=static_cast<MediaTrack*>(auditPreview->preview_track)) {
          const auto meter=reinterpret_cast<double(*)(MediaTrack*,int)>(sdkFunction("Track_GetPeakInfo"));
          if (!meter) return true;
          peak=meter(track,0);
        }
        modeProbeResult=std::to_string(position)+" "+std::to_string(peak);
      } else if ((action=="output" || action=="track" || action=="track-ex" || action=="track-ex-immediate" ||
                  action=="track-positive" || action=="track-negative" ||
                  action=="track-ex-section" ||
                  action=="track-ex-nonloop") && !auditPreview) {
        const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
        const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
        const auto playGlobal=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("PlayPreview"));
        const auto playTrack=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("PlayTrackPreview2"));
        const auto playEx=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
        if (!open || !release || !playGlobal || !playTrack || !playEx) return true;
        const auto track=action!="output" ? fixtureTrack(1) : nullptr;
        if (action!="output" && !track) return true;
        const auto path=request.substr(0,request.rfind('/'))+
          (action=="track-ex-nonloop" ? "/sdk-audit-sustained.wav" : "/source.wav");
        PCM_source* source=nullptr;
        if (action=="track-ex-section") {
          const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
          const auto getTake=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
          const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
          if (!getItem || !getTake || !getSource) return true;
          const auto srcTrack=fixtureTrack(1);
          const auto item=srcTrack ? getItem(srcTrack,0) : nullptr;
          const auto take=item ? getTake(item) : nullptr;
          const auto current=take ? getSource(take) : nullptr;
          if (!current || !current->GetType() || std::strcmp(current->GetType(),"SECTION")) return true;
          source=current->Duplicate();
          if (!source || source==current) return true;
        } else source=open(path.c_str());
        if (!source) return true;
        auto preview=std::make_unique<preview_register_t>();
        InitializeCriticalSection(&preview->cs);
        preview->src=source;
        preview->m_out_chan=track ? -1 : 0;
        preview->preview_track=track;
        preview->curpos=.125;
        preview->loop=action!="track-ex-nonloop";
        preview->volume=action=="track-negative" ? -.125 : action=="track-positive" ? .125 : .01;
        const auto status=(action=="track-ex-section" || action=="track-positive" || action=="track-negative") ? playEx(nullptr,preview.get(),0,-1) :
            action=="track-ex-immediate" ? playEx(nullptr,preview.get(),3,-4) :
            (action=="track-ex" || action=="track-ex-nonloop") ? playEx(nullptr,preview.get(),1,-1) :
            track ? playTrack(nullptr,preview.get()) : playGlobal(preview.get());
        if (status) auditPreview=preview.release();
        else {
          release(source);
          DeleteCriticalSection(&preview->cs);
        }
        modeProbeResult=std::to_string(status);
      }
      return true;
    }
#endif
    if (command.rfind("probe-audit-sink-extension ",0)==0) {
      const auto tag=command.substr(sizeof("probe-audit-sink-extension ")-1);
      const auto extension=reinterpret_cast<const char*(*)(const char*,int)>(sdkFunction("PCM_Sink_GetExtension"));
      if (extension && tag.size()==4) {
        const auto result=extension(tag.data(),static_cast<int>(tag.size()));
        modeProbeResult=result ? result : "none";
      }
      return true;
    }
    if (command.rfind("probe-audit-encoder-profile ",0)==0) {
      const auto input=command.substr(sizeof("probe-audit-encoder-profile ")-1);
      const auto split=input.find(' ');
      if (split==input.npos || !fixtureEncoderRegistered) return true;
      const auto variant=input.substr(0,split),action=input.substr(split+1);
      if (variant!="low" && variant!="wide") return true;
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!offer || !create) return true;
      static const char config[]={'f','s','w','r',73,29};
      static ReaWeb_NativeEncoderProfile low{{config,sizeof(config)},2,800,0};
      static ReaWeb_NativeEncoderProfile wide{{config,sizeof(config)},129,48000,1};
      static ReaWeb_NativeEncoderProfile overflow{{config,sizeof(config)},129,4000000,1};
      const bool isWide=variant=="wide";
      auto& profile=isWide ? wide : low;
      const std::string id="sdk-audit-encoder-profile-"+std::string(variant);
      if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ENCODER_PROFILE,id.c_str(),&profile,action=="publish"));
      else if (action=="overflow")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ENCODER_PROFILE,"sdk-audit-overflow-profile",&overflow,1));
      else if (action=="calls") modeProbeResult=std::to_string(fixtureProfileCalls);
      else if (action=="direct") {
        const auto path=fixtureWave.substr(0,fixtureWave.find_last_of("/\\")+1)+"sdk-direct-profile-"+std::string(variant)+".wav";
        const auto calls=fixtureProfileCalls;
        std::unique_ptr<PCM_sink> sink(create(nullptr,path.c_str(),config,sizeof(config),profile.channels,profile.sample_rate,profile.build_peaks!=0));
        if (!sink || fixtureProfileCalls!=calls+1 || sink->GetNumChannels()!=profile.channels) return true;
        constexpr int frames=32;
        std::vector<std::array<ReaSample,frames>> samples(profile.channels);
        std::vector<ReaSample*> planes(profile.channels);
        for (int channel=0;channel<profile.channels;++channel) {
          planes[channel]=samples[channel].data();
          for (int i=0;i<frames;++i) samples[channel][i]=(i%2 ? .25 : -.125)-channel/4096.;
        }
        for (int block=0;block<4;++block) sink->WriteDoubles(planes.data(),frames,profile.channels,0,1);
        sink.reset();
        modeProbeResult="written";
      }
      return true;
    }
    if (command.rfind("probe-audit-sink-published ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-sink-published ")-1);
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!offer || !create || !fixtureEncoderRegistered) return true;
      static const char data[]={'f','s','w','r',73,11};
      static ReaWeb_NativeEncoderConfig config{data,sizeof(data)};
      if (action=="publish" || action=="withdraw") {
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ENCODER_CONFIG,"sdk-audit-encoder",&config,action=="publish"));
      } else {
        const auto path=fixtureWave+".rwfixture";
        std::unique_ptr<PCM_sink> sink(create(nullptr,path.c_str(),config.data,config.size,1,48000,false));
        char text[100]{};
        if (sink) sink->GetOutputInfoString(text,sizeof(text));
        modeProbeResult=text;
      }
      return true;
    }
    if (command.rfind("probe-audit-command-id ",0)==0) {
      const auto input=std::string(command.substr(sizeof("probe-audit-command-id ")-1));
      const auto reg=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto sep=input.find(' ');
      if (!reg || sep==std::string::npos) return true;
      auto name=input.substr(sep+1);
      modeProbeResult=std::to_string(reg(input.substr(0,sep)=="create" ? "command_id" : "command_id_lookup",name.data()));
      return true;
    }
    const bool dotted_api=command.rfind("probe-audit-dotted-api ",0)==0;
    const bool utf8_api=command.rfind("probe-audit-utf8-api ",0)==0;
    if (dotted_api || utf8_api || command.rfind("probe-audit-external-api ",0)==0) {
      const auto action=command.substr(command.find(' ')+1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto get=reinterpret_cast<void*(*)(const char*)>(sdkFunction("plugin_getapi"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!add || !get || !publish) return true;
      static const auto fn=+[](int value){ return value+1; };
      static bool invalid_json=false;
      static ReaWeb_NativeApi api{reinterpret_cast<void*>(fn),
        +[](void*,const char* data,int size,char* result,int capacity) {
          int value=0, consumed=0;
          const std::string input(data,static_cast<size_t>(size));
          if (std::sscanf(input.c_str(),"[%d]%n",&value,&consumed)!=1 || consumed!=size || value==INT32_MAX)
            return -1;
          return invalid_json ? std::snprintf(result,capacity,"bad") :
            std::snprintf(result,capacity,"{\"value\":%d}",fn(value));
        },nullptr};
      const char* symbol=utf8_api ? "ReaWebAudit \xe6\xb5\x8b\xe8\xaf\x95" :
        dotted_api ? "ReaWebAudit.Public-Call" : "ReaWebAuditPublicCall";
      if (action=="export" || action=="drop") {
        const auto key=std::string(action=="export" ? "API_" : "-API_")+symbol;
        add(key.c_str(),api.address);
        modeProbeResult=std::to_string(get(symbol)==api.address);
      } else if (action=="publish" || action=="withdraw") {
        invalid_json=false;
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_API,"sdk-audit-callable",&api,action=="publish"));
      } else if (action=="invalid") {
        invalid_json=true;
        modeProbeResult="1";
      } else if (get(symbol)==api.address) {
        modeProbeResult=std::to_string(reinterpret_cast<int(*)(int)>(get(symbol))(41));
      }
      return true;
    }
    if (command=="probe-audit-midi-item-null") {
      const auto create=reinterpret_cast<MediaItem*(*)(MediaTrack*,double,double,const bool*)>(sdkFunction("CreateNewMIDIItemInProj"));
      const auto get=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
      const auto take=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      const auto events=reinterpret_cast<int(*)(MediaItem_Take*,int*,int*,int*)>(sdkFunction("MIDI_CountEvts"));
      const auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      const auto track=fixtureTrack(1);
      if (!create || !get || !take || !events || !remove || !track) return true;
      const auto item=create(track,1.125,1.625,nullptr);
      if (!item) return true;
      int notes=-1,ccs=-1,text=-1;
      const auto active=take(item);
      const int ok=active ? events(active,&notes,&ccs,&text) : 0;
      std::ostringstream result;
      result << get(item,"D_POSITION") << ' ' << get(item,"D_LENGTH") << ' ' << ok << ' '
             << notes << ' ' << ccs << ' ' << text;
      remove(track,item);
      modeProbeResult=result.str();
      return true;
    }
    if (command=="probe-audit-midi-input-outside") {
      const auto count=reinterpret_cast<int(*)()>(sdkFunction("GetNumMIDIInputs"));
      const auto create=reinterpret_cast<midi_Input*(*)(int)>(sdkFunction("CreateMIDIInput"));
      if (!count || !create) return true;
      const auto index=count();
      auto result=std::to_string(index);
      for (const int device:{index,-1}) {
        const auto port=create(device);
        result+=" "+std::to_string(port!=nullptr);
        if (port) port->Destroy();
      }
      modeProbeResult=std::move(result);
      return true;
    }
    if (command=="probe-audit-stretch-delete") {
      const auto create=reinterpret_cast<MediaItem*(*)(MediaTrack*)>(sdkFunction("AddMediaItemToTrack"));
      const auto takeFn=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("AddTakeToMediaItem"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto set=reinterpret_cast<bool(*)(MediaItem_Take*,PCM_source*)>(sdkFunction("SetMediaItemTake_Source"));
      const auto dispose=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto mark=reinterpret_cast<int(*)(MediaItem_Take*,int,double,const double*)>(sdkFunction("SetTakeStretchMarker"));
      const auto del=reinterpret_cast<int(*)(MediaItem_Take*,int,const int*)>(sdkFunction("DeleteTakeStretchMarkers"));
      const auto count=reinterpret_cast<int(*)(MediaItem_Take*)>(sdkFunction("GetTakeNumStretchMarkers"));
      const auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      const auto track=fixtureTrack(1);
      if (!create || !takeFn || !open || !set || !dispose || !mark || !del || !count || !remove || !track) return true;
      const auto item=create(track);
      if (!item) return true;
      const auto take=takeFn(item);
      const auto path=request.substr(0,request.rfind('/'))+"/source.wav";
      const auto source=take ? open(path.c_str()) : nullptr;
      if (!source || !set(take,source)) {
        if (source) dispose(source);
        remove(track,item);
        return true;
      }
      for (const double value:{.125,.25,.375,.5}) mark(take,-1,value,&value);
      const int initial=count(take);
      const int one=del(take,0,nullptr);
      const int left=count(take);
      const int n=2;
      const int multiple=del(take,0,&n);
      const int final=count(take);
      modeProbeResult=std::to_string(initial)+" "+std::to_string(one)+" "+std::to_string(left)+" "+
        std::to_string(multiple)+" "+std::to_string(final);
      remove(track,item);
      return true;
    }
    if (command.rfind("probe-audit-extstate-persist ",0)==0) {
      const auto where=reinterpret_cast<const char*(*)()>(sdkFunction("GetResourcePath"));
      const auto write=reinterpret_cast<void(*)(const char*,const char*,const char*,bool)>(sdkFunction("SetExtState"));
      const auto del=reinterpret_cast<void(*)(const char*,const char*,bool)>(sdkFunction("DeleteExtState"));
      const auto read=reinterpret_cast<const char*(*)(const char*,const char*)>(sdkFunction("GetExtState"));
      if (!where || !write || !del || !read) return true;
      constexpr const char* section="ReaWebAuditPersist";
      constexpr const char* key="DiskKey";
      constexpr const char* value="REAWEBSDK_PERSIST_SCRATCH";
      const auto step=command.substr(sizeof("probe-audit-extstate-persist ")-1);
      if (step=="has") {
        const auto has=reinterpret_cast<bool(*)(const char*,const char*)>(sdkFunction("HasExtState"));
        if (has) modeProbeResult=has(section,key) ? "1" : "0";
        return true;
      }
      if (step=="seed") write(section,key,value,true);
      else if (step=="volatile") del(section,key,false);
      else if (step=="persistent") del(section,key,true);
      std::ifstream input(std::filesystem::u8path(std::string(where())+"/reaper-extstate.ini"));
      const std::string on_disk{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
      const auto current=read(section,key);
      modeProbeResult=std::to_string(current && std::strcmp(current,value)==0)+" "+
        std::to_string(on_disk.find(value)!=std::string::npos);
      return true;
    }
    if (command.rfind("probe-audit-insert-envelope ",0)==0 ||
        command.rfind("probe-audit-update-envelope ",0)==0) {
      const bool updating=command.rfind("probe-audit-update-envelope ",0)==0;
      const auto env_at=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int,int,bool)>(sdkFunction("GetFXEnvelope"));
      const auto insert=reinterpret_cast<bool(*)(TrackEnvelope*,double,double,int,double,bool,bool*)>(sdkFunction("InsertEnvelopePoint"));
      const auto insert_ex=reinterpret_cast<bool(*)(TrackEnvelope*,int,double,double,int,double,bool,bool*)>(sdkFunction("InsertEnvelopePointEx"));
      const auto count=reinterpret_cast<int(*)(TrackEnvelope*,int)>(sdkFunction("CountEnvelopePointsEx"));
      const auto get=reinterpret_cast<bool(*)(TrackEnvelope*,int,int,double*,double*,int*,double*,bool*)>(sdkFunction("GetEnvelopePointEx"));
      const auto track=fixtureTrack(0);
      if (!track || !env_at || !insert || !insert_ex || !count || !get) return true;
      const auto env=env_at(track,0,0,true);
      if (!env) return true;
      const std::string args(command.substr(sizeof("probe-audit-insert-envelope ")-1));
      int extended=0,index=-1,mode=-1,mask=0;
      if (std::sscanf(args.c_str(),"%d %d %d %d",&extended,&index,&mode,&mask)<(updating ? 4 : 3) ||
          mask<0 || mask>31) return true;
      std::ostringstream result;
      result.precision(17);
      if (mode>=0) {
        bool deferred=mode==2;
        auto* no_sort=mode==0 ? nullptr : &deferred;
        if (updating) {
          const auto set=reinterpret_cast<bool(*)(TrackEnvelope*,int,double*,double*,int*,double*,bool*,bool*)>(
            sdkFunction("SetEnvelopePoint"));
          const auto set_ex=reinterpret_cast<bool(*)(TrackEnvelope*,int,int,double*,double*,int*,double*,bool*,bool*)>(
            sdkFunction("SetEnvelopePointEx"));
          if (!set || !set_ex) return true;
          double time=3.375,value=.625,tension=-.25;
          int shape=5;
          bool selected=true;
          auto* t=mask&1 ? &time : nullptr;
          auto* v=mask&2 ? &value : nullptr;
          auto* sh=mask&4 ? &shape : nullptr;
          auto* tn=mask&8 ? &tension : nullptr;
          auto* sel=mask&16 ? &selected : nullptr;
          result << int(extended ? set_ex(env,index,0,t,v,sh,tn,sel,no_sort) : set(env,0,t,v,sh,tn,sel,no_sort)) << ' ';
        } else {
          for (const double time:{3.25,2.75}) {
            const bool added=extended ? insert_ex(env,index,time,.375,5,.25,true,no_sort)
                                      : insert(env,time,.375,5,.25,true,no_sort);
            result << int(added) << ' ';
          }
        }
      }
      for (int point=0,points=count(env,index); point<points; ++point) {
        double time=0,value=0,tension=0;
        int shape=0;
        bool selected=false;
        if (get(env,index,point,&time,&value,&shape,&tension,&selected) &&
            (updating || index>=0 || (time>=2.5 && time<3.5)))
          result << time << ' ' << value << ' ' << shape << ' ' << tension << ' ' << int(selected) << ' ';
      }
      modeProbeResult=result.str();
      return true;
    }
    if (command=="probe-audit-unbound-accelerator") {
      const auto translate=reinterpret_cast<int(*)(HWND,MSG*,KbdSectionInfo*)>(sdkFunction("kbd_translateAccelerator"));
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto main=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
      if (!translate || !section || !main) return true;
      MSG msg{};
      msg.hwnd=main();
      msg.message=WM_KEYDOWN;
      msg.wParam=VK_F24;
      msg.lParam=1;
      modeProbeResult=std::to_string(translate(msg.hwnd,&msg,section(0)));
      return true;
    }
    if (command.rfind("probe-audit-project-time-offset ",0)==0) {
      const auto offsets=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto address=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto get=reinterpret_cast<double(*)(ReaProject*,bool)>(sdkFunction("GetProjectTimeOffset"));
      if (!offsets || !address || !get) return true;
      int bytes=0;
      const int index=offsets("projtimeoffs",&bytes);
      auto* field=bytes==sizeof(double) && index>=0 ? address(nullptr,index) : nullptr;
      if (!field) return true;
      double value=0;
      if (std::sscanf(std::string(command).c_str(),"probe-audit-project-time-offset set %lf",&value)==1)
        std::memcpy(field,&value,sizeof(value));
      std::memcpy(&value,field,sizeof(value));
      std::ostringstream result;
      result.precision(17);
      result << index << ' ' << value << ' ' << get(nullptr,false);
      modeProbeResult=result.str();
      return true;
    }
    if (command.rfind("probe-audit-ripple ",0)==0) {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto address=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto action=reinterpret_cast<void(*)(int,int,ReaProject*)>(sdkFunction("Main_OnCommandEx"));
      if (!offset || !address || !action) return true;
      int bytes=0;
      const int index=offset("projripedit",&bytes);
      const auto field=index>=0 && bytes==sizeof(int) ? static_cast<const int*>(address(nullptr,index)) : nullptr;
      if (!field) return true;
      int mode=-1;
      if (std::sscanf(std::string(command).c_str(),"probe-audit-ripple set %d",&mode)==1 && mode>=0 && mode<=2) {
        constexpr int commands[]={40309,40310,40311};
        action(commands[mode],0,nullptr);
      }
      modeProbeResult=std::to_string(index)+" "+std::to_string(*field);
      return true;
    }
    if (command.rfind("probe-audit-metronome-flags ",0)==0) {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto address=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !address) return true;
      int bytes=0;
      const int index=offset("projmetroen",&bytes);
      const auto ptr=bytes==sizeof(int) && index>=0 ? static_cast<int*>(address(nullptr,index)) : nullptr;
      if (!ptr) return true;
      int value=0;
      if (std::sscanf(std::string(command).c_str(),"probe-audit-metronome-flags set %d",&value)==1)
        *ptr=(*ptr&~31)|(value&31);
      modeProbeResult=std::to_string(index)+" "+std::to_string(*ptr);
      return true;
    }
    if (command=="probe-audit-project-additional-fields") {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !get) return true;
      std::ostringstream out;
      for (const auto* name:{"projgroupover","tempoenvmin","tempoenvmax"}) {
        int bytes=0;
        const int index=offset(name,&bytes);
        const auto value=index>0 && bytes==sizeof(int) ? static_cast<const int*>(get(nullptr,index)) : nullptr;
        out << (value ? index : 0) << ' ' << bytes << ' ' << (value ? *value : 0) << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-mapped-plugin ",0)==0) {
      const auto action=command.substr(sizeof("probe-mapped-plugin ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto find=reinterpret_cast<void*(*)(const char*)>(sdkFunction("plugin_getapi"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!add || !find || !publish) return true;
      auto export_fn=reinterpret_cast<void*>(+[](int x){return x+1;});
      if (action=="export") add("API_ReaWebAuditAuxiliary",export_fn);
      if (action=="drop-export") add("-API_ReaWebAuditAuxiliary",export_fn);
      if (action=="export" || action=="drop-export") {
        modeProbeResult=std::to_string(find("ReaWebAuditAuxiliary")==export_fn);
        return true;
      }
      static int observed_command=0, count=0;
      static ReaWeb_NativePostCommand hook{+[](int cmd,int) {if (cmd==observed_command) ++count;}};
      const auto callback=reinterpret_cast<void*>(hook.callback);
      if (action=="direct" || action=="publish") {
        observed_command=40042;
        count=0;
      }
      if (action=="direct") modeProbeResult=std::to_string(add("hookpostcommand",callback));
      else if (action=="drop-direct") modeProbeResult=std::to_string(add("-hookpostcommand",callback));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_POST_COMMAND,"sdk-audit-post",&hook,action=="publish"));
      else modeProbeResult=std::to_string(observed_command)+" "+std::to_string(count);
      return true;
    }
    if (command.rfind("probe-audit-post-command2 ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-post-command2 ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto main_window=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
      const auto run=reinterpret_cast<int(*)(int,int,int,int,HWND,ReaProject*)>(sdkFunction("KBD_OnMainActionEx"));
      if (!add || !publish || !projects || !main_window || !run) return true;
      static int count=0, section_id=-1, raw_value=0, raw_hw=0, raw_mode=0;
      static void* project=nullptr;
      static const auto receive=+[](void* section,int command,int val,int hw,int mode,void*,void* owner) {
        if (command!=40042) return;
        ++count;
        section_id=section ? static_cast<KbdSectionInfo*>(section)->uniqueID : -1;
        raw_value=val; raw_hw=hw; raw_mode=mode; project=owner;
      };
      static auto callback=+[](KbdSectionInfo* section,int command,int val,int hw,int mode,HWND window,ReaProject* owner) {
        receive(section,command,val,hw,mode,window,owner);
      };
      static ReaWeb_NativePostCommand2 descriptor{receive};
      if (action=="direct" || action=="publish") count=0;
      if (action=="direct") modeProbeResult=std::to_string(add("hookpostcommand2",reinterpret_cast<void*>(callback)));
      else if (action=="drop") modeProbeResult=std::to_string(add("-hookpostcommand2",reinterpret_cast<void*>(callback)));
      else if (action=="invoke-sdk") {
        modeProbeResult=std::to_string(run(40042,0,0,0,main_window(),projects(-1,nullptr,0)));
      }
#ifdef _WIN32
      else if (action=="invoke-window") {
        SendMessage(main_window(),WM_COMMAND,MAKEWPARAM(40042,0),0);
        modeProbeResult="sent";
      }
#endif
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_POST_COMMAND2,"sdk-audit-post2",&descriptor,action=="publish"));
      else {
        std::ostringstream out;
        out << count << ' ' << section_id << ' ' << raw_value << ' ' << raw_hw << ' ' << raw_mode << ' '
            << (project==projects(-1,nullptr,0));
        modeProbeResult=out.str();
      }
      return true;
    }
    if (command=="probe-audit-project-editing-fields") {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !get) return true;
      std::ostringstream out;
      for (const auto* name:{"projripedit","projtakelane","projgroupsel"}) {
        int bytes=0;
        const int index=offset(name,&bytes);
        const auto value=index>0 && bytes==sizeof(int) ? static_cast<const int*>(get(nullptr,index)) : nullptr;
        out << (value ? index : 0) << ' ' << bytes << ' ' << (value ? *value : 0) << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-published-surface ",0)==0) {
      const auto step=command.substr(sizeof("probe-audit-published-surface ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto broadcast=reinterpret_cast<void(*)(MediaTrack*,double,IReaperControlSurface*)>(sdkFunction("CSurf_SetSurfaceVolume"));
      if (!add || !publish || !broadcast) return true;
      struct ProbeSurface final : IReaperControlSurface {
        int calls=0;
        const char* GetTypeString() override {return "SDKPROBE";}
        const char* GetDescString() override {return "SDK control surface probe";}
        const char* GetConfigString() override {return "";}
        void SetSurfaceVolume(MediaTrack*,double volume) override {if (volume==.375) ++calls;}
      };
      static ProbeSurface surface;
      auto* instance=static_cast<IReaperControlSurface*>(&surface);
      if (step=="direct" || step=="drop")
        modeProbeResult=std::to_string(add(step=="direct" ? "csurf_inst" : "-csurf_inst",instance));
      else if (step=="publish" || step=="withdraw")
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_CONTROL_SURFACE,"sdk-audit-surface",instance,step=="publish"));
      else if (const auto track=fixtureTrack(0)) {
        surface.calls=0;
        broadcast(track,.375,step=="ignore" ? instance : nullptr);
        modeProbeResult=std::to_string(surface.calls);
      }
      return true;
    }
    if (command.rfind("probe-audit-front-hook2 ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-front-hook2 ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto run=reinterpret_cast<int(*)(int,int,int,int,HWND,ReaProject*)>(sdkFunction("KBD_OnMainActionEx"));
      const auto main=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
      if (!add || !offer || !run || !main) return true;
      static std::string order;
      static ReaWeb_NativeActionHook2 front{+[](void*,int id,int,int,int,void*) {if (id==40042) order+='F';return false;}};
      const auto tail=+[](KbdSectionInfo*,int id,int,int,int,HWND) {if (id!=40042) return false;order+='T';return true;};
      const auto address=reinterpret_cast<void*>(front.callback);
      if (action=="base" || action=="drop-base")
        modeProbeResult=std::to_string(add(action=="base" ? "hookcommand2" : "-hookcommand2",reinterpret_cast<void*>(tail)));
      else if (action=="front" || action=="drop-front")
        modeProbeResult=std::to_string(add(action=="front" ? "<hookcommand2" : "-hookcommand2",address));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ACTION_HOOK2,"sdk-audit-front2",&front,action=="publish"));
      else if (action=="invoke") {
        order.clear();
        run(40042,0,0,0,main(),nullptr);
        modeProbeResult=order;
      }
      return true;
    }
    if (command.rfind("probe-audit-action-hook2 ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-action-hook2 ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto run=reinterpret_cast<int(*)(int,int,int,int,HWND,ReaProject*)>(sdkFunction("KBD_OnMainActionEx"));
      const auto main=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
      if (!add || !offer || !run || !main) return true;
      static std::array<int,6> seen{};
      static bool block=true;
      static ReaWeb_NativeActionHook2 hook{+[](void* section,int id,int value,int hardware,int mode,void* window) {
        if (id!=40042) return false;
        seen={seen[0]+1,section ? static_cast<KbdSectionInfo*>(section)->uniqueID : -1,value,hardware,mode,window!=nullptr};
        return block;
      }};
      static const auto native=+[](KbdSectionInfo* section,int id,int value,int hardware,int mode,HWND window) {
        return hook.callback(section,id,value,hardware,mode,window);
      };
      if (action=="direct" || action=="publish") {seen={};block=true;}
      if (action=="direct" || action=="drop")
        modeProbeResult=std::to_string(add(action=="direct" ? "hookcommand2" : "-hookcommand2",reinterpret_cast<void*>(native)));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ACTION_HOOK2,"sdk-audit-action2",&hook,action=="publish"));
      else if (action=="invoke") {
        modeProbeResult=std::to_string(run(40042,0,0,0,main(),nullptr));
      } else {
        if (action=="allow") block=false;
        std::ostringstream out;
        for (auto value:seen) out << value << ' ';
        modeProbeResult=out.str();
      }
      return true;
    }
    if (command.rfind("probe-audit-toggle-action ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-toggle-action ")-1);
      const auto reg=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto state=reinterpret_cast<int(*)(int,int)>(sdkFunction("GetToggleCommandStateEx"));
      if (!reg || !offer || !state) return true;
      static char command_name[]="REAWEB_SDK_AUDIT_TOGGLE";
      static gaccel_register_t binding{};
      static int value=-1;
      static ReaWeb_NativeToggleAction hook{+[](int id) { return id==binding.accel.cmd ? value : -1; }};
      auto callback=reinterpret_cast<void*>(hook.callback);
      if (action=="prepare") {
        if (!binding.accel.cmd) {
          binding.accel.cmd=reg("command_id",command_name);
          binding.desc="ReaWeb SDK audit toggle";
          if (!binding.accel.cmd || reg("gaccel",&binding)<=0) return true;
        }
        value=-1;
        modeProbeResult=std::to_string(binding.accel.cmd);
      } else if (action=="direct" || action=="drop") {
        modeProbeResult=std::to_string(reg(action=="direct" ? "toggleaction" : "-toggleaction",callback));
      } else if (action=="publish" || action=="withdraw") {
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_TOGGLE_ACTION,"sdk-audit-toggle",&hook,action=="publish"));
      } else {
        if (action=="off") value=0;
        else if (action=="on") value=1;
        modeProbeResult=std::to_string(state(0,binding.accel.cmd));
      }
      return true;
    }
    if (command.rfind("probe-audit-accelerator ",0)==0) {
      const auto reg=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto shortcut=reinterpret_cast<bool(*)(KbdSectionInfo*,int,int,char*,int)>(sdkFunction("GetActionShortcutDesc"));
      const auto title=reinterpret_cast<const char*(*)(int,KbdSectionInfo*)>(sdkFunction("kbd_getTextFromCmd"));
      if (!reg || !offer || !section || !shortcut || !title) return true;
      const std::string request(command);
      char step[16]{};
      unsigned index=0;
      if (std::sscanf(request.c_str(),"probe-audit-accelerator %15s %u",step,&index)!=2 || index>2) return true;
      static char ids[][32]={"REAWEB_SDK_ACCEL_LOCAL","REAWEB_SDK_ACCEL_GLOBAL","REAWEB_SDK_ACCEL_TEXT"};
      static gaccel_register_t bindings[3]{};
      const char* keys[]={"gaccel","gaccel_global","gaccel_globaltext"};
      const char* offers[]={"sdk-accel-local","sdk-accel-global","sdk-accel-text"};
      const char* titles[]={"SDK audit local shortcut","SDK audit global shortcut","SDK audit global text shortcut"};
      auto& binding=bindings[index];
      const std::string_view operation(step);
      if (operation=="prepare") {
        if (!binding.accel.cmd) {
          binding.accel.cmd=reg("command_id",ids[index]);
          binding.accel.fVirt=FVIRTKEY|FCONTROL|FALT;
          binding.accel.key='Q'+index;
          binding.desc=titles[index];
        }
        modeProbeResult=std::to_string(binding.accel.cmd);
      } else if (operation=="direct" || operation=="drop") {
        modeProbeResult=std::to_string(reg(operation=="direct"?keys[index]:"-gaccel",&binding));
      } else if (operation=="publish" || operation=="withdraw") {
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ACCELERATOR,offers[index],&binding,operation=="publish"));
      } else {
        auto* main=section(0);
        const auto text=title(binding.accel.cmd,main);
        char key[128]{};
        const bool found=shortcut(main,binding.accel.cmd,0,key,sizeof(key));
        modeProbeResult=std::string(text?text:"") + "|" + (found?key:"");
      }
      return true;
    }
    if (command.rfind("probe-audit-front-hook ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-front-hook ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!add || !offer) return true;
      static std::string order;
      static ReaWeb_NativeActionHook front{+[](int id,int) {if (id==40042) order+='F';return false;}};
      const auto normal=+[](int id,int) {if (id!=40042) return false;order+='N';return true;};
      const auto address=reinterpret_cast<void*>(front.callback);
      if (action=="base" || action=="drop-base")
        modeProbeResult=std::to_string(add(action=="base" ? "hookcommand" : "-hookcommand",reinterpret_cast<void*>(normal)));
      else if (action=="front" || action=="drop-front")
        modeProbeResult=std::to_string(add(action=="front" ? "<hookcommand" : "-hookcommand",address));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ACTION_HOOK,"sdk-audit-front",&front,action=="publish"));
      else if (action=="clear") {order.clear();modeProbeResult="1";}
      else modeProbeResult=order;
      return true;
    }
    if (command.rfind("probe-audit-action-hook ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-action-hook ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!add || !offer) return true;
      static int seen=0;
      static bool block=true;
      static ReaWeb_NativeActionHook hook{+[](int id,int) {
        if (id!=40042) return false;
        ++seen;
        return block;
      }};
      auto callback=reinterpret_cast<void*>(hook.callback);
      if (action=="direct" || action=="publish") {seen=0;block=true;}
      if (action=="direct" || action=="drop")
        modeProbeResult=std::to_string(add(action=="direct" ? "hookcommand" : "-hookcommand",callback));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_ACTION_HOOK,"sdk-audit-action",&hook,action=="publish"));
      else {
        if (action=="allow") block=false;
        modeProbeResult=std::to_string(seen);
      }
      return true;
    }
    if (command.rfind("probe-audit-project-render ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-project-render ")-1);
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto info=reinterpret_cast<double(*)(ReaProject*,const char*,double,bool)>(sdkFunction("GetSetProjectInfo"));
      if (!get || !offset || !info) return true;
      static const char* fields[]={"projrendersrate","projrendernch","projrenderdither"};
      static const char* keys[]={"RENDER_SRATE","RENDER_CHANNELS","RENDER_DITHER"};
      static double original[3]{};
      constexpr double desired[]={96000,6,5};
      for (int i=0;i<3;++i) {
        if (action=="save") original[i]=info(nullptr,keys[i],0,false);
        if (action=="apply" || action=="restore")
          info(nullptr,keys[i],action=="apply" ? desired[i] : original[i],true);
      }
      std::ostringstream out;
      for (int i=0;i<3;++i) {
        int size=0;
        const int index=offset(fields[i],&size);
        const auto value=index>0 && size==sizeof(int) ? static_cast<const int*>(get(nullptr,index)) : nullptr;
        if (!value) return true;
        out << index << ' ' << *value << ' ' << info(nullptr,keys[i],0,false) << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-project-rate-grid ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-project-rate-grid ")-1);
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto offs=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto grid=reinterpret_cast<int(*)(ReaProject*,bool,double*,int*,double*)>(sdkFunction("GetSetProjectGrid"));
      const auto info=reinterpret_cast<double(*)(ReaProject*,const char*,double,bool)>(sdkFunction("GetSetProjectInfo"));
      if (!get || !offs || !grid || !info) return true;
      static int old_rate=0,old_mode=0;
      static double old_division=0,old_swing=0;
      if (action=="setup") {
        old_rate=int(info(nullptr,"PROJECT_SRATE_USE",0,false));
        grid(nullptr,false,&old_division,&old_mode,&old_swing);
        int mode=1;
        grid(nullptr,true,nullptr,&mode,nullptr);
      } else if (action=="apply" || action=="reset") {
        double swing=action=="apply" ? -.375 : .25;
        info(nullptr,"PROJECT_SRATE_USE",action=="apply" ? 1 : 0,true);
        grid(nullptr,true,nullptr,nullptr,&swing);
      } else if (action=="restore") {
        info(nullptr,"PROJECT_SRATE_USE",old_rate,true);
        grid(nullptr,true,&old_division,&old_mode,&old_swing);
      }
      double division=0,swing=0;
      int mode=0;
      grid(nullptr,false,&division,&mode,&swing);
      std::ostringstream out;
      out << std::setprecision(17) << info(nullptr,"PROJECT_SRATE_USE",0,false) << ' ' << division << ' ' << mode << ' ' << swing;
      for (const auto* key:{"projsrateuse","projgridswing","projmaxlen","projmaxlenuse","projrenderstems","projrendernch",
                           "projrendersrate","projfrbase","projfrdrop","defpitchcfg","projrenderdither","projvidflags","projbpm"}) {
        int bytes=0;
        const auto index=offs(key,&bytes);
        const std::string_view field=key;
        const bool real=field=="projgridswing" || field=="projmaxlen" || field=="projbpm";
        const auto address=index>0 && bytes==(real ? sizeof(double) : sizeof(int)) ? get(nullptr,index) : nullptr;
        if (!address) return true;
        out << ' ' << index << ' ' << (real ? *static_cast<const double*>(address) : *static_cast<const int*>(address));
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-project-grid-write ",0)==0) {
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto grid=reinterpret_cast<int(*)(ReaProject*,bool,double*,int*,double*)>(sdkFunction("GetSetProjectGrid"));
      if (!get || !offset || !grid) return true;
      int bytes=0;
      const int idx=offset("projgriddiv",&bytes);
      const auto ptr=idx>0 && bytes==sizeof(double) ? static_cast<double*>(get(nullptr,idx)) : nullptr;
      double value=0;
      if (!ptr) return true;
      const std::string input(command.substr(sizeof("probe-audit-project-grid-write ")-1));
      if (std::sscanf(input.c_str(),"%lf",&value)==1)
        grid(nullptr,true,&value,nullptr,nullptr);
      int swing=0;
      double division=0, amount=0;
      const int flags=grid(nullptr,false,&division,&swing,&amount);
      std::ostringstream out;
      out.precision(17);
      out << idx << ' ' << *ptr << ' ' << division << ' ' << swing << ' ' << amount << ' ' << flags;
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-native-timer ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-native-timer ")-1);
      const auto add=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto offer=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!add || !offer) return true;
      static int ticks=0;
      static ReaWeb_NativeTimer timer{+[]{++ticks;}};
      const auto callback=reinterpret_cast<void*>(timer.callback);
      if (action=="direct" || action=="publish") ticks=0;
      if (action=="direct" || action=="drop")
        modeProbeResult=std::to_string(add(action=="direct" ? "timer" : "-timer",callback));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(offer(REAWEB_NATIVE_TIMER,"sdk-audit-timer",&timer,action=="publish"));
      else modeProbeResult=std::to_string(ticks);
      return true;
    }
    if (command=="probe-audit-project-grid") {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !get) return true;
      std::ostringstream out;
      out.precision(17);
      for (const auto* field:{"projgriddiv","projsrate","projgridframe","projgridmin","projsellock"}) {
        const bool real=std::strcmp(field,"projgriddiv")==0;
        int bytes=0;
        const int index=offset(field,&bytes);
        const auto ptr=index>0 ? get(nullptr,index) : nullptr;
        if (!ptr || bytes!=(real ? sizeof(double) : sizeof(int))) return true;
        out << index << ' ' << bytes << ' ';
        if (real) out << *static_cast<const double*>(ptr);
        else out << *static_cast<const int*>(ptr);
        out << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-project-sample-rate ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-project-sample-rate ")-1);
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto info=reinterpret_cast<double(*)(ReaProject*,const char*,double,bool)>(sdkFunction("GetSetProjectInfo"));
      if (!offset || !get || !info) return true;
      int bytes=0;
      const int index=offset("projsrate",&bytes);
      int* rate=index>0 && bytes==sizeof(int) ? static_cast<int*>(get(nullptr,index)) : nullptr;
      if (!rate) return true;
      if (action=="96000" || action=="48000" || action=="0")
        info(nullptr,"PROJECT_SRATE",action=="0"?0:action=="96000"?96000:48000,true);
      modeProbeResult=std::to_string(index)+" "+std::to_string(*rate)+" "+
        std::to_string(int(info(nullptr,"PROJECT_SRATE",0,false)))+" "+std::to_string(int(info(nullptr,"PROJECT_SRATE_USE",0,false)));
      return true;
    }
    if (command=="probe-audit-project-extra") {
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !get) return true;
      std::ostringstream out;
      for (const auto* name:{"projrecmode","tempoenvtimelock"}) {
        int bytes=0;
        const int index=offset(name,&bytes);
        const auto value=index>0 && bytes==sizeof(int) ? static_cast<const int*>(get(nullptr,index)) : nullptr;
        if (!value) return true;
        out << index << ' ' << bytes << ' ' << *value << ' ';
      }
      modeProbeResult=out.str().substr(0,out.str().size()-1);
      return true;
    }
    if (command.rfind("probe-audit-project-switches ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-project-switches ")-1);
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      if (!offset || !get) return true;
      static int original[3]{};
      static bool seeded=false;
      constexpr const char* names[]={"projshowgrid","autoxfade","projmetroen"};
      std::array<int*,3> values{};
      for (size_t i=0;i<std::size(names);++i) {
        int bytes=0;
        const auto field=offset(names[i],&bytes);
        if (field<0 || bytes!=sizeof(int)) return true;
        values[i]=static_cast<int*>(get(nullptr,field));
        if (!values[i]) return true;
      }
      if (action=="seed") {
        for (size_t i=0;i<values.size();++i) { original[i]=*values[i]; *values[i]^=1; }
        seeded=true;
      } else if (action=="restore" && seeded) {
        for (size_t i=0;i<values.size();++i) *values[i]=original[i];
        seeded=false;
      }
      std::ostringstream out;
      for (size_t i=0;i<values.size();++i) out << (i ? " " : "") << *values[i];
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-project-scalars ",0)==0) {
      const auto action=command.substr(sizeof("probe-project-scalars ")-1);
      const auto offset=reinterpret_cast<int(*)(const char*,int*)>(sdkFunction("projectconfig_var_getoffs"));
      const auto get=reinterpret_cast<void*(*)(ReaProject*,int)>(sdkFunction("projectconfig_var_addr"));
      const auto current=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      if (!offset || !get || !current) return true;
      static double old_offset=0;
      static int old_measure=0;
      std::ostringstream out;
      out.precision(17);
      for (const auto* name:{"projtimemode","projtimemode2","projtimeoffs","projmeasoffs"}) {
        int size=0;
        const int index=offset(name,&size);
        const auto value=get(current(-1,nullptr,0),index);
        if (!value) return true;
        if (std::string_view(name)=="projtimeoffs" && size==sizeof(double)) {
          auto& scalar=*static_cast<double*>(value);
          if (action=="seed") { old_offset=scalar; scalar=3.25; }
          if (action=="restore") scalar=old_offset;
          out << scalar;
        } else if (size==sizeof(int)) {
          auto& scalar=*static_cast<int*>(value);
          if (std::string_view(name)=="projmeasoffs") {
            if (action=="seed") { old_measure=scalar; scalar=7; }
            if (action=="restore") scalar=old_measure;
          }
          out << scalar;
        } else return true;
        out << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (command=="probe-audit-undo-interleaved" || command=="probe-audit-undo-documents") {
      const bool documents=command=="probe-audit-undo-documents";
      const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto get=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto value=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      const auto set=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
      const auto check=reinterpret_cast<void(*)(ReaProject*,const char*,int,int)>(sdkFunction("Undo_OnStateChangeEx2"));
      const auto begin=reinterpret_cast<void(*)()>(sdkFunction("Undo_BeginBlock"));
      const auto begin2=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("Undo_BeginBlock2"));
      const auto end=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Undo_EndBlock"));
      const auto end2=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Undo_EndBlock2"));
      const auto label=reinterpret_cast<const char*(*)(ReaProject*)>(sdkFunction("Undo_CanUndo2"));
      const auto undo=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_DoUndo2"));
      const auto redo=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_DoRedo2"));
      if (!projects || !get || !value || !set || !check || !begin || !begin2 || !end || !end2 || !label || !undo || !redo)
        return true;
      auto active=projects(-1,nullptr,0), background=projects(1,nullptr,0);
      if (!active || !background || active==background || !get(active,0) || !get(background,0)) return true;
      const auto read=[&](ReaProject* p) { return value(get(p,0),"D_VOL"); };
      const auto write=[&](ReaProject* p,double v) { return set(get(p,0),"D_VOL",v); };
      const auto named=[&](ReaProject* p,const char* expected) {
        auto actual=label(p);
        return actual && !std::strcmp(actual,expected);
      };
      const auto original_a=read(active), original_b=read(background);
      const auto prior_a=read(active), prior_b=read(background);
      const double change_a=prior_a==0.375 ? 0.5 : 0.375, change_b=prior_b==0.625 ? 0.75 : 0.625;
      const int track=documents ? -1 : 0;
      const int levels=documents ? 1 : 70;
      if (!documents) {
        check(active,"SDK A baseline",1,track);
        check(background,"SDK B baseline",1,track);
      }
      begin();
      if (documents) write(active,0.4375);
      begin2(background);
      for (int i=1;i<levels;++i) begin();
      for (int i=1;i<levels;++i) begin2(background);
      write(active,documents ? 0.4375 : change_a);
      write(background,documents ? 0.6875 : change_b);
      for (int i=1;i<levels;++i) end("SDK A inner",1);
      const bool held_a=!named(active,"SDK A inner");
      end("SDK A outer",1);
      const bool named_a=named(active,"SDK A outer");
      const auto caption=label(active);
      const std::string observed_label=caption ? caption : "";
      for (int i=1;i<levels;++i) end2(background,"SDK B inner",1);
      const bool held_b=!named(background,"SDK B inner");
      end2(background,"SDK B outer",1);
      const bool named_b=named(background,"SDK B outer");
      const double expected_a=documents ? 0.4375 : change_a, expected_b=documents ? 0.6875 : change_b;
      const bool undone_a=undo(active)==1 && read(active)==prior_a && read(background)==expected_b;
      const bool undone_b=undo(background)==1 && read(background)==prior_b && read(active)==prior_a;
      const bool redone_b=redo(background)==1 && read(background)==expected_b && read(active)==prior_a;
      const bool redone_a=redo(active)==1 && read(active)==expected_a && read(background)==expected_b;
      write(active,original_a);
      write(background,original_b);
      std::ostringstream result;
      result << held_a << ' ' << named_a << ' ' << held_b << ' ' << named_b << ' ' << undone_a << ' ' << undone_b
             << ' ' << redone_b << ' ' << redone_a << ' ' << (projects(-1,nullptr,0)==active) << '\t' << observed_label;
      modeProbeResult=result.str();
      return true;
    }
    if (command=="probe-audit-undo-depth foreground" || command=="probe-audit-undo-depth background") {
      const bool background=command=="probe-audit-undo-depth background";
      const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto get=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto value=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      const auto set=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
      const auto checkpoint=reinterpret_cast<void(*)(ReaProject*,const char*,int,int)>(sdkFunction("Undo_OnStateChangeEx2"));
      const auto begin=reinterpret_cast<void(*)()>(sdkFunction("Undo_BeginBlock"));
      const auto begin2=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("Undo_BeginBlock2"));
      const auto end=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Undo_EndBlock"));
      const auto end2=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Undo_EndBlock2"));
      const auto entry=reinterpret_cast<const char*(*)(ReaProject*)>(sdkFunction("Undo_CanUndo2"));
      const auto undo=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_DoUndo2"));
      const auto redo=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_DoRedo2"));
      if (!projects || !get || !value || !set || !checkpoint || !begin || !begin2 || !end || !end2 || !entry || !undo || !redo) return true;
      const auto original=projects(-1,nullptr,0);
      const auto target=background ? projects(1,nullptr,0) : original;
      if (!target || (background && target==original)) return true;
      const auto track=get(target,0);
      if (!track) return true;
      const double prior=value(track,"D_VOL");
      checkpoint(target,"SDK audit nested baseline",1,0);
      const auto open=[&]{if (background) begin2(target); else begin();};
      const auto close=[&](const char* label){if (background) end2(target,label,1); else end(label,1);};
      const double last=prior==0.625 ? 0.75 : 0.625;
      const auto named=[&](const char* expected) {
        const auto value=entry(target);
        return value && !std::strcmp(value,expected);
      };
      open();
      set(track,"D_VOL",0.375);
      open();
      set(track,"D_VOL",last);
      close("SDK audit nested inner");
      const bool inner=named("SDK audit nested inner");
      close("SDK audit nested outer");
      const bool outer=named("SDK audit nested outer");
      const int did_undo=undo(target);
      const bool restored=std::abs(value(get(target,0),"D_VOL")-prior)<0.00001;
      const int did_redo=redo(target);
      const bool replayed=std::abs(value(get(target,0),"D_VOL")-last)<0.00001;
      set(get(target,0),"D_VOL",prior);
      modeProbeResult=std::to_string(inner)+" "+std::to_string(outer)+" "+std::to_string(did_undo)+" "+
        std::to_string(restored)+" "+std::to_string(did_redo)+" "+std::to_string(replayed)+" "+
        std::to_string(projects(-1,nullptr,0)==original);
      return true;
    }
    if (command=="probe-audit-refresh-external hold" || command=="probe-audit-refresh-external release") {
      const auto refresh=reinterpret_cast<void(*)(int)>(sdkFunction("PreventUIRefresh"));
      if (!refresh) return true;
      refresh(command=="probe-audit-refresh-external hold" ? 1 : -1);
      modeProbeResult="1";
      return true;
    }
    if (command=="probe-audit-refresh-large" || command=="probe-audit-refresh-signed-range") {
      const auto refresh=reinterpret_cast<void(*)(int)>(sdkFunction("PreventUIRefresh"));
      const auto value=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      const auto set=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
      const auto layout=reinterpret_cast<void(*)(bool)>(sdkFunction("TrackList_AdjustWindows"));
      const auto track=fixtureTrack(1);
      if (!refresh || !value || !set || !layout || !track) return true;
      const auto saved=value(track,"I_HEIGHTOVERRIDE");
      const auto original=value(track,"I_TCPH");
      const int requested=original==180 ? 160 : 180;
      const int large=command=="probe-audit-refresh-signed-range" ? 4194304 : 4096;
      refresh(large);
      refresh(17);
      set(track,"I_HEIGHTOVERRIDE",requested);
      layout(false);
      const auto suppressed=value(track,"I_TCPH");
      refresh(-large);
      layout(false);
      const auto nested=value(track,"I_TCPH");
      refresh(-17);
      layout(false);
      const auto after=value(track,"I_TCPH");
      set(track,"I_HEIGHTOVERRIDE",saved);
      layout(false);
      modeProbeResult=std::to_string(static_cast<int>(original))+" "+std::to_string(requested)+" "+
        std::to_string(static_cast<int>(suppressed))+" "+std::to_string(static_cast<int>(nested))+" "+
        std::to_string(static_cast<int>(after));
      return true;
    }
    if (command=="probe-audit-plugin-filters all" || command=="probe-audit-plugin-filters projects") {
      const auto api=command=="probe-audit-plugin-filters all" ? "plugin_getFilterList" : "plugin_getImportableProjectFilterList";
      const auto read=reinterpret_cast<const char*(*)()>(sdkFunction(api));
      const auto filters=read ? read() : nullptr;
      if (!filters) return true;
      size_t count=0;
      uint32_t digest=2166136261u;
      for (size_t i=0; i<65536;) {
        if (!filters[i]) {
          modeProbeResult=std::to_string(count)+" "+std::to_string(digest);
          break;
        }
        ++count;
        while (i<65536 && filters[i]) digest=(digest^static_cast<unsigned char>(filters[i++]))*16777619u;
        if (i==65536) break;
        digest*=16777619u;
        ++i;
      }
      return true;
    }
#ifdef _WIN32
    if (command.rfind("probe-audit-screenset ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-screenset ")-1);
      if (action=="publish" || action=="withdraw") {
        static ReaWeb_NativeScreenset descriptor{
          +[](int event,const char* id,void* user,void* data,int size)->intptr_t {
            return AuditScreenset::callback(event,id,user,data,size);
          },&auditScreenset};
        const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        if (!publish) return true;
        if (action=="publish" && !auditScreensetInstalled) auditScreenset={};
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_SCREENSET,"sdk-audit-screenset",&descriptor,action=="publish"));
        return true;
      }
      if (action=="install" && !auditScreensetInstalled) {
        const auto install=reinterpret_cast<void(*)(char*,screensetNewCallbackFunc,void*)>(sdkFunction("screenset_registerNew"));
        if (!install) return true;
        auditScreenset={};
        install(auditScreenset.id,AuditScreenset::callback,&auditScreenset);
        auditScreensetInstalled=true;
      } else if (action=="change") auditScreenset.value=99;
      else if (action=="remove" && auditScreensetInstalled) removeAuditScreenset();
      modeProbeResult=std::to_string(auditScreenset.value)+" "+std::to_string(auditScreenset.saves)+" "+
          std::to_string(auditScreenset.loads)+" "+std::to_string(auditScreensetInstalled);
      return true;
    }
#endif
    if (target.rfind("probe-audit-midi-scale ",0)==0) {
      char mode[16]{};
      int cap=0;
      if (std::sscanf(target.c_str(),"probe-audit-midi-scale %15s %d",mode,&cap)!=2 || cap<1 || cap>4096)
        return true;
      if (std::strcmp(mode,"toggle")==0 || std::strcmp(mode,"list")==0) {
        const auto get=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
        const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
        const auto section=get ? get(32060) : nullptr;
        if (!section || !enumerate) return true;
        modeProbeResult="none";
        for (int index=0;index<6000;++index) {
          const char* action=nullptr;
          const int command=enumerate(section,index,&action);
          if (command<=0) break;
          if (!action) continue;
          std::string label=action;
          std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){ return std::tolower(c); });
          const bool isToggle=(label.find("key snap")!=label.npos || label.find("snap to key")!=label.npos ||
                               label.find("snap to scale")!=label.npos) && label.find("toggle")!=label.npos;
          const bool isList=label=="mode: event list" || label=="view: event list";
          if ((std::strcmp(mode,"toggle")==0 && isToggle) || (std::strcmp(mode,"list")==0 && isList)) {
            modeProbeResult=std::to_string(command);
            break;
          }
        }
        return true;
      }
#ifdef _WIN32
      if (std::strcmp(mode,"click")==0) {
        const auto get=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
        const auto editor=get ? get() : nullptr;
        if (!editor) return true;
        struct Controls { HWND toggle=nullptr; std::string labels; } controls;
        EnumChildWindows(editor,[](HWND window,LPARAM data)->BOOL {
          auto& found=*reinterpret_cast<Controls*>(data);
          char text[128]{},type[64]{};
          if (!GetWindowTextA(window,text,sizeof(text)) || !GetClassNameA(window,type,sizeof(type))) return TRUE;
          std::string label;
          for (const unsigned char ch:std::string_view(text))
            if (ch!='&' && ch!='\n' && ch!='\r') label+=static_cast<char>(std::tolower(ch));
          if (found.labels.size()<512) found.labels+=std::string(type)+":"+label+" | ";
          if (std::strcmp(type,"Button")==0 && (label=="key snap" || label=="scale")) {
            found.toggle=window;
            return FALSE;
          }
          return TRUE;
        },reinterpret_cast<LPARAM>(&controls));
        if (controls.toggle) {
          PostMessageA(controls.toggle,BM_CLICK,0,0);
          modeProbeResult="clicked";
        } else modeProbeResult="no key-snap control "+controls.labels;
        return true;
      }
#endif
      const auto take=fixtureTake(0);
      const auto read=reinterpret_cast<bool(*)(MediaItem_Take*,int*,int*,char*,int)>(sdkFunction("MIDI_GetScale"));
      if (!take || !read) return true;
      std::array<char,4096> output{};
      int root=0,mask=0;
      const bool active=read(take,&root,&mask,output.data(),cap);
      const auto end=std::find(output.begin(),output.begin()+cap,'\0');
      if (end==output.begin()+cap) { modeProbeResult="unterminated"; return true; }
      uint32_t digest=2166136261u;
      for (auto i=output.begin();i!=end;++i) digest=(digest^static_cast<unsigned char>(*i))*16777619u;
      modeProbeResult=std::to_string(active)+" "+std::to_string(root)+" "+std::to_string(mask)+" "+
                      std::to_string(end-output.begin())+" "+std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-geometry ",0)==0) {
      char kind[16]{};
      int index=0;
      if (std::sscanf(target.c_str(),"probe-audit-geometry %15s %d",kind,&index)!=2 || index<0 || index>1) return true;
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!create || !destroy || !clear || !pixel) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bmp(create(index,640,32),destroy);
      if (!bmp) return true;
      constexpr uint32_t bg=0xff102030,color=0xffe04060;
      clear(bmp.get(),bg);
      int origin=600;
      if (std::strcmp(kind,"polygon")==0) {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(
            sdkFunction("LICE_FillConvexPolygon"));
        if (!draw) return true;
        int x[]{604,629,634,609},y[]{4,4,20,22};
        if (index) {
          origin=0;
          x[0]=-8; x[1]=18; x[2]=22; x[3]=-6;
        }
        draw(bmp.get(),x,y,4,color,.75f,0);
      } else if (std::strcmp(kind,"thick")==0) {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(
            sdkFunction("LICE_ThickFLine"));
        if (!draw) return true;
        draw(bmp.get(),604.25,5.5,634.75,22.25,color,.75f,0,index ? 5 : 1);
      } else return true;
      uint32_t digest=2166136261u;
      int changed=0;
      for (int y=0;y<32;++y) for (int x=origin;x<origin+40;++x) {
        const auto value=pixel(bmp.get(),x,y);
        digest=(digest^value)*16777619u;
        changed+=value!=bg;
      }
      modeProbeResult=std::to_string(changed)+" "+std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-save-options ",0)==0) {
      const auto save=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Main_SaveProjectEx"));
      const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      int flags=0;
      if (!save || !enumerate || std::sscanf(target.c_str(),"probe-audit-save-options %d",&flags)!=1 ||
          flags<0 || flags>15) return true;
      char original[4096]{}, after[4096]{};
      const auto project=enumerate(-1,original,sizeof(original));
      if (!project || !*original) return true;
      const auto name="sdk-03103-direct-save-"+std::to_string(flags)+(flags&1 ? ".RTrackTemplate" : ".rpp");
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+name;
      save(project,path.c_str(),flags);
      enumerate(-1,after,sizeof(after));
      const bool retargeted=std::strcmp(original,after)!=0;
      if (retargeted) save(project,original,8);
      std::ostringstream output;
      output << '[' << std::quoted(name) << ',' << retargeted << ']';
      modeProbeResult=output.str();
      return true;
    }

    if (target.rfind("probe-audit-track-template ",0)==0) {
      int flags=0;
      const auto save=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Main_SaveProjectEx"));
      if (!save || std::sscanf(target.c_str(),"probe-audit-track-template %d",&flags)!=1 ||
          flags<1 || flags>7 || !(flags&1)) return true;
      const auto name="sdk120-direct-"+std::to_string(flags)+".RTrackTemplate";
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+name;
      save(nullptr,path.c_str(),flags);
      modeProbeResult=name;
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-png-resource ",0)==0) {
      const auto load=reinterpret_cast<LICE_IBitmap*(*)(HINSTANCE,const char*,LICE_IBitmap*)>(
          sdkFunction("LICE_LoadPNGFromResource"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!load || !destroy || !width || !height || !pixel) return true;
      HINSTANCE module=nullptr;
      const bool mapped=target.rfind("probe-audit-png-resource data ",0)==0 ||
        target.rfind("probe-audit-png-resource image ",0)==0;
      const bool revokeMapped=target.rfind("probe-audit-png-resource unmap ",0)==0;
      static HINSTANCE mapping=nullptr;
      if (mapped || revokeMapped || target.rfind("probe-audit-png-resource external ",0)==0 ||
          target.rfind("probe-audit-png-resource revoke ",0)==0) {
        static int identity=0;
        const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        if (!publish || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
              reinterpret_cast<LPCWSTR>(&identity),&module)) return true;
        if (revokeMapped) {
          if (!mapping) return true;
          const bool ok=publish(REAWEB_NATIVE_RESOURCE_MODULE,"sdk-audit-png-module",mapping,0);
          const bool released=FreeLibrary(std::exchange(mapping,nullptr));
          modeProbeResult=ok && released ? "revoked" : "none";
          return true;
        }
        if (mapped) {
          wchar_t path[32768]{};
          if (!GetModuleFileNameW(module,path,32768) || mapping) return true;
          const auto copy=std::filesystem::u8path(request.substr(0,request.find_last_of('/'))+"/sdk-audit-resource.dll");
          std::error_code error;
          std::filesystem::copy_file(path,copy,std::filesystem::copy_options::overwrite_existing,error);
          if (error) return true;
          const auto flag=target.rfind("probe-audit-png-resource data ",0)==0 ? LOAD_LIBRARY_AS_DATAFILE : LOAD_LIBRARY_AS_IMAGE_RESOURCE;
          mapping=LoadLibraryExW(copy.c_str(),nullptr,flag);
          if (!mapping || !(reinterpret_cast<uintptr_t>(mapping)&3)) return true;
          module=mapping;
        }
        const bool expose=mapped || target.rfind("probe-audit-png-resource external ",0)==0;
        const bool ok=publish(REAWEB_NATIVE_RESOURCE_MODULE,"sdk-audit-png-module",module,expose);
        if (!expose || !ok) { modeProbeResult=ok ? "revoked" : "none"; return true; }
      }
      std::vector<std::string> names;
      EnumResourceNamesA(module ? module : GetModuleHandleA(nullptr),"PNG",collectPngResources,reinterpret_cast<LPARAM>(&names));
      modeProbeResult="none";
      for (const auto& name:names) {
        const auto id=name.front()=='#' ? MAKEINTRESOURCEA(std::atoi(name.c_str()+1)) : name.c_str();
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(load(module,id,nullptr),destroy);
        if (!bitmap) continue;
        const int w=width(bitmap.get()),h=height(bitmap.get());
        if (w<1 || h<1 || w>1024 || h>1024) continue;
        uint32_t digest=2166136261u;
        for (int y=0;y<std::min(h,16);++y) for (int x=0;x<std::min(w,16);++x)
          digest=(digest^pixel(bitmap.get(),x,y))*16777619u;
        modeProbeResult=name+"\t"+std::to_string(w)+" "+std::to_string(h)+" "+std::to_string(digest);
        break;
      }
      return true;
    }
#endif
    if (target.rfind("probe-audit-wide-axis-stroke ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
      if (!make || !destroy || !clear || !get || !line) return true;
      const bool clipLeft=target.find(" clip-left ")!=std::string::npos;
      const bool clipRight=target.find(" clip-right ")!=std::string::npos;
      const bool clipBoth=target.find(" clip-both ")!=std::string::npos;
      const bool clipScaled=target.find(" clip-scaled ")!=std::string::npos;
      const bool verticalEdge=target.find(" vertical-edge ")!=std::string::npos;
      const bool verticalScaled=clipScaled || target.find(" vertical-scaled ")!=std::string::npos;
      const bool horizontalEdge=target.find(" horizontal-edge ")!=std::string::npos;
      const bool horizontalAdd=target.find(" horizontal-add ")!=std::string::npos;
      const bool vertical=clipBoth || verticalEdge || verticalScaled || target.find(" vertical ")!=std::string::npos;
      constexpr int length=4128,cross=2048;
      constexpr uint32_t background=0xff102030u,stroke=0xffd08040u;
      const int divisor=verticalScaled?2:1;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(verticalScaled,
        (vertical?cross:length)/divisor,(vertical?length:cross)/divisor),destroy);
      int scale=512;
      if (!bitmap || (verticalScaled && !bitmap->Extended(LICE_EXT_SET_SCALING,&scale)) || !bitmap->getBits()) return true;
      clear(bitmap.get(),background);
      if (clipLeft) line(bitmap.get(),-34.25,.25,4119.5,.25,0x80d08040u,1.f,LICE_BLIT_MODE_COPY,8193);
      else if (clipRight) line(bitmap.get(),8.5,2046.5,4127.,2046.5,0x80d08040u,.5f,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,8193);
      else if (clipBoth) line(bitmap.get(),.25,4241.25,.25,-5.5,0x80d08040u,1.f,LICE_BLIT_MODE_COPY,8193);
      else if (verticalScaled) line(bitmap.get(),1023.25,clipScaled?2120.625:2059.75,1023.25,4.25,
        0x80d08040u,.5f,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,8193);
      else if (verticalEdge) line(bitmap.get(),.25,4119.5,.25,8.5,0x80d08040u,1.f,LICE_BLIT_MODE_COPY,8193);
      else if (horizontalAdd) line(bitmap.get(),8.5,2046.5,4119.5,2046.5,0x80d08040u,.5f,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,8193);
      else if (vertical) line(bitmap.get(),1024.25,4119.5,1024.25,8.5,stroke,.5f,LICE_BLIT_MODE_ADD,8193);
      else {
        const double y=horizontalEdge?.25:1023.5;
        line(bitmap.get(),8.5,y,4119.5,y,0x80d08040u,1.f,LICE_BLIT_MODE_COPY,8193);
      }
      std::ostringstream out;
      for (const int stripe:{0,cross/2,cross-1}) {
        uint32_t hash=2166136261u;
        int painted=0;
        for (int i=0;i<length;++i) {
          const int x=vertical?stripe:i,y=vertical?i:stripe;
          const auto color=verticalScaled ? bitmap->getBits()[(bitmap->isFlipped()?length-1-y:y)*bitmap->getRowSpan()+x]
                                          : get(bitmap.get(),x,y);
          painted+=color!=background;
          hash=(hash^color)*16777619u;
        }
        out << hash << ' ' << painted << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-graphics-edge ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!make || !destroy || !resize || !clear || !get) return true;
      const bool system=target.find(" system-")!=std::string::npos;
      if (target.find(" system-extent-")!=std::string::npos) {
        const bool creation=target.find(" system-extent-create ")!=std::string::npos;
        const int w=creation ? -11 : 12, h=-4;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(1,creation ? w : 8,creation ? h : 8),destroy);
        if (!bitmap || (!creation && !bitmap->getBits())) return true;
        const bool changed=creation || resize(bitmap.get(),w,h);
        std::ostringstream out;
        out << changed << ' ' << bitmap->getWidth() << ' ' << bitmap->getHeight() << ' ' << !bitmap->getBits();
        const bool rebuilt=resize(bitmap.get(),8,8) && bitmap->getBits();
        if (rebuilt) clear(bitmap.get(),0xffcc2266u);
        out << ' ' << rebuilt << ' ' << (rebuilt ? get(bitmap.get(),7,7) : 0);
        modeProbeResult=out.str();
        return true;
      }
      const bool negative_height=target.find("-height ")!=std::string::npos;
      const bool create_empty=target.find(" create ")!=std::string::npos || target.find(" system-create ")!=std::string::npos;
      if (negative_height || create_empty || target.find(" resize ")!=std::string::npos || target.find(" system-resize ")!=std::string::npos) {
        const bool create_height=target.find(" system-create-height ")!=std::string::npos;
        const bool creation=create_empty || create_height;
        const auto initial_width=creation ? (negative_height ? 8 : -3) : (negative_height ? 0 : 8);
        const auto initial_height=creation && negative_height ? -3 : (negative_height ? 0 : 8);
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(system,initial_width,initial_height),destroy);
        if (!bitmap) return true;
        const auto result=creation || resize(bitmap.get(),negative_height ? 8 : -3,negative_height ? -3 : 8);
        const bool empty=!bitmap->getBits();
        std::ostringstream out;
        out << result << ' ' << bitmap->getWidth() << ' ' << bitmap->getHeight() << ' ' << empty;
        const bool restored=resize(bitmap.get(),8,8) && bitmap->getBits();
        if (restored) clear(bitmap.get(),0xffcc2266u);
        out << ' ' << restored << ' ' << (restored ? get(bitmap.get(),7,7) : 0);
        modeProbeResult=out.str();
        return true;
      }
      if (target.find(" vertical-wide ")!=std::string::npos) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(0,131072,8),destroy);
        if (!line || !bitmap || !bitmap->getBits()) return true;
        clear(bitmap.get(),0xff102030u);
        line(bitmap.get(),4,1,4,6,0xffdc9118u,1,0,32768);
        uint32_t digest=2166136261u;
        for (int row=0;row<8;++row) for (int col=0;col<32;++col) digest=(digest^get(bitmap.get(),col,row))*16777619u;
        modeProbeResult=std::to_string(digest);
        return true;
      }
      if (target.find(" corner-clip ")!=std::string::npos) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(0,2048,2048),destroy);
        if (!line || !bitmap || !bitmap->getBits()) return true;
        clear(bitmap.get(),0xff102030u);
        line(bitmap.get(),-10000,10005,10005,-10000,0xffdc9118u,1,0,16384);
        uint32_t digest=2166136261u;
        for (int row=0;row<16;++row) for (int col=0;col<32;++col) digest=(digest^get(bitmap.get(),col,row))*16777619u;
        modeProbeResult=std::to_string(digest);
        return true;
      }
      if (target.find(" far-wide ")!=std::string::npos || target.find(" far-thin ")!=std::string::npos) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(0,32,16),destroy);
        if (!line || !bitmap || !bitmap->getBits()) return true;
        clear(bitmap.get(),0xff102030u);
        const bool thick=target.find(" far-wide ")!=std::string::npos;
        line(bitmap.get(),-16000000,4,16000000,4,0xffdc9118u,1,0,thick ? 3 : 1);
        uint32_t digest=2166136261u;
        for (int row=0;row<16;++row) for (int col=0;col<32;++col) digest=(digest^get(bitmap.get(),col,row))*16777619u;
        modeProbeResult=std::to_string(digest);
        return true;
      }
      const bool diagonal=target.find(" diagonal ")!=std::string::npos;
      const bool thick=diagonal || target.find(" thick ")!=std::string::npos;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(0,thick ? 2048 : 32,16),destroy);
      if (!bitmap || !bitmap->getBits()) return true;
      clear(bitmap.get(),0xff102030u);
      if (thick) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if (!line) return true;
        line(bitmap.get(),-10000,diagonal ? -1000 : 7.5,3,diagonal ? 4. : 7.5,0xffdc9118u,1,0,32768);
      } else {
        const auto polygon=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        if (!polygon) return true;
        for (const int count:{INT32_MIN,-1,0,1,2}) polygon(bitmap.get(),nullptr,nullptr,count,0xffdc9118u,1,0);
      }
      uint32_t digest=2166136261u;
      for (int row=0;row<16;++row) for (int col=0;col<32;++col) digest=(digest^get(bitmap.get(),col,row))*16777619u;
      modeProbeResult=std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-lice-handles ",0)==0) {
      char kind[16]{};
      int system=0,variant=0;
      if (std::sscanf(target.c_str(),"probe-audit-lice-handles %15s %d %d",kind,&system,&variant)!=3 ||
          system<0 || system>1 || variant<0 || variant>2) return true;
      const std::string_view type=kind;
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,uint32_t,float,int)>(sdkFunction("LICE_PutPixel"));
      const auto bits=reinterpret_cast<void*(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetBits"));
      const auto stride=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetRowSpan"));
      const auto flip=reinterpret_cast<bool(*)(LICE_IBitmap*)>(sdkFunction("LICE__IsFlipped"));
      if (!create || !destroy || !clear || !put || !bits || !stride || !flip) return true;
      if (type=="empty") {
        const auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
        const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
        const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bmp(create(system,7,5),destroy);
        if (!resize || !width || !height || !bmp) return true;
        resize(bmp.get(),variant==1 ? 7 : 0,variant==0 ? 5 : 0);
        modeProbeResult=std::to_string(bits(bmp.get())!=nullptr)+" "+std::to_string(width(bmp.get()))+
                        " "+std::to_string(height(bmp.get()));
        return true;
      }
      const bool fontTest=type=="font", dcTest=type=="dc";
      const int width=fontTest ? 96 : (variant==1 ? 128 : (variant==2 ? 129 : 7));
      const int height=fontTest || variant!=0 ? 64 : 5;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bmp(create(system,width,height),destroy);
      if (!bmp) return true;
      int status=1;
      clear(bmp.get(),0xff102030);
      if (type=="bits") {
        put(bmp.get(),1,0,0xff445566,1,0);
        put(bmp.get(),width-1,height-1,0xffaabbcc,1,0);
        put(bmp.get(),0,height-1,0xff778899,1,0);
      } else if (dcTest) {
        const auto get=reinterpret_cast<HDC(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetDC"));
        if (!get) return true;
        status=get(bmp.get())!=nullptr;
        if (status) put(bmp.get(),2,3,0xff6688aa,1,0);
#ifdef _WIN32
      } else if (fontTest) {
        const auto createFont=reinterpret_cast<LICE_IFont*(*)()>(sdkFunction("LICE_CreateFont"));
        const auto destroyFont=reinterpret_cast<void(*)(LICE_IFont*)>(sdkFunction("LICE__DestroyFont"));
        const auto set=reinterpret_cast<void(*)(LICE_IFont*,HFONT,int)>(sdkFunction("LICE__SetFromHFont"));
        const auto color=reinterpret_cast<uint32_t(*)(LICE_IFont*,uint32_t)>(sdkFunction("LICE__SetTextColor"));
        const auto draw=reinterpret_cast<int(*)(LICE_IFont*,LICE_IBitmap*,const char*,int,RECT*,unsigned)>(sdkFunction("LICE__DrawText"));
        if (!createFont || !destroyFont || !set || !color || !draw) return true;
        std::unique_ptr<LICE_IFont,decltype(destroyFont)> font(createFont(),destroyFont);
        if (!font) return true;
        LOGFONTW spec{};
        spec.lfHeight=variant==0 ? -14 : -22;
        spec.lfWeight=variant==0 ? FW_NORMAL : FW_BOLD;
        spec.lfItalic=variant!=0;
        spec.lfUnderline=variant==2;
        std::copy_n(L"Arial",6,spec.lfFaceName);
        if (variant==2) {
          const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
          closePublishedFont();
          if (!publish) return true;
          publishedFont=CreateFontIndirectW(&spec);
          if (!publishedFont || !publish(REAWEB_NATIVE_FONT,"sdk-audit-native-font",publishedFont,1)) {
            closePublishedFont();
            return true;
          }
        }
        const auto native=CreateFontIndirectW(&spec);
        if (!native) return true;
        set(font.get(),native,512|(variant==1 ? 4 : 0));
        color(font.get(),0xffffffff);
        RECT rect{2,2,94,62};
        status=draw(font.get(),bmp.get(),"SDK140",6,&rect,0);
#endif
      } else return true;
      const auto pixels=static_cast<const uint32_t*>(bits(bmp.get()));
      const int pitch=stride(bmp.get());
      const bool flipped=flip(bmp.get());
      if (!pixels || pitch<width) return true;
      uint32_t digest=2166136261u;
      int changed=0;
      for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const auto pixel=pixels[(flipped ? height-1-y : y)*pitch+x];
        digest=(digest^pixel)*16777619u;
        changed+=pixel!=0xff102030;
      }
      modeProbeResult=std::to_string(status)+" "+std::to_string(width)+" "+std::to_string(height)+" "+
                      std::to_string(changed)+" "+std::to_string(digest);
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-menu-reprocess ",0)==0) {
      char operation[16]{};
      if (!contextMenu || !actionSection || fixture_command<=0 ||
          std::sscanf(target.c_str(),"probe-audit-menu-reprocess %15s",operation)!=1) return true;
      const auto run=reinterpret_cast<void(*)(HMENU,KbdSectionInfo*)>(sdkFunction("kbd_reprocessMenu"));
      const auto menu=contextMenu(0);
      const auto section=actionSection(0);
      if (!run || !menu || !section) return true;
      constexpr UINT placeholder=2998;
      const std::string_view step=operation;
      static bool priorToggle=false;
      if (step=="clean" || step=="prepare") {
        if (actionsFixtureMenu==menu) {
          DeleteMenu(menu,fixture_command,MF_BYCOMMAND);
          DeleteMenu(menu,placeholder,MF_BYCOMMAND);
          actionsFixtureMenu=nullptr;
          fixture_toggle=priorToggle;
        }
        if (step=="prepare" && !hasMenuCommand(menu,placeholder) && !hasMenuCommand(menu,fixture_command) &&
            appendMenuCommand(menu,placeholder,"SDK140 actions")) {
          if (appendMenuCommand(menu,fixture_command,"SDK140 stale action")) {
            actionsFixtureMenu=menu;
            priorToggle=fixture_toggle;
            fixture_toggle=true;
          } else {
            DeleteMenu(menu,placeholder,MF_BYCOMMAND);
          }
        }
      }
      if (step=="direct") run(menu,section);
      const auto state=GetMenuState(menu,fixture_command,MF_BYCOMMAND);
      modeProbeResult=std::to_string(hasMenuCommand(menu,placeholder))+" "+
                      std::to_string(hasMenuCommand(menu,fixture_command))+" "+
                      std::to_string(GetMenuItemCount(menu))+" "+
                      std::to_string(state!=UINT(-1) && (state&MF_CHECKED)!=0);
      return true;
    }
#endif
    if (target.rfind("probe-audit-point ",0)==0) {
      char mode[16]{};
      int x=0,y=0,capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-point %15s %d %d %d",mode,&x,&y,&capacity)!=4 ||
          capacity<1 || capacity>256) return true;
      const auto read=reinterpret_cast<MediaTrack*(*)(int,int,char*,int)>(sdkFunction("GetThingFromPoint"));
      const auto track=fixtureTrack(0);
      if (!read || !track) return true;
      std::array<char,256> output{};
      if (std::strcmp(mode,"fx")==0) {
        RECT bounds{};
        const auto window=fixtureFxWindow();
        if (!window || !GetWindowRect(window,&bounds)) { modeProbeResult="none"; return true; }
        focusWindow(window);
        modeProbeResult=std::to_string((bounds.left+bounds.right)/2)+" "+
                        std::to_string((bounds.top+bounds.bottom)/2);
        return true;
      }
      if (std::strcmp(mode,"locate")==0) {
        RECT bounds{};
        const auto window=mainWindow ? mainWindow() : nullptr;
        if (!window || !GetWindowRect(window,&bounds)) return true;
        focusWindow(window);
        std::string panel,arrange;
        for (int row=bounds.top+36;row<bounds.bottom-35;row+=16) {
          for (int column=bounds.left+12;column<bounds.right-12;column+=24) {
            output.fill(0);
            const auto hit=read(column,row,output.data(),static_cast<int>(output.size()));
            if (panel.empty() && hit==track && std::strncmp(output.data(),"tcp",3)==0)
              panel=std::to_string(column)+" "+std::to_string(row);
            if (arrange.empty() && !hit && std::strncmp(output.data(),"arrange",7)==0)
              arrange=std::to_string(column)+" "+std::to_string(row);
            if (!panel.empty() && !arrange.empty()) break;
          }
          if (!panel.empty() && !arrange.empty()) break;
        }
        modeProbeResult=(panel.empty() ? "none" : panel)+";"+(arrange.empty() ? "none" : arrange);
        return true;
      }
      const auto hit=read(x,y,output.data(),capacity);
      const auto end=std::find(output.begin(),output.begin()+capacity,'\0');
      if (end==output.begin()+capacity) { modeProbeResult="unterminated"; return true; }
      uint32_t digest=2166136261u;
      for (auto i=output.begin();i!=end;++i) digest=(digest^static_cast<unsigned char>(*i))*16777619u;
      modeProbeResult=std::to_string(hit==track ? 1 : (hit ? 2 : 0))+" "+
                      std::to_string(end-output.begin())+" "+std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-sdk-values ",0)==0) {
      char kind[32]{}, key[96]{};
      int variant=0,capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-sdk-values %31s %d %d %95s",kind,&variant,&capacity,key)!=4 ||
          capacity<1 || capacity>2*1024*1024 || variant<0) return true;
      const std::string_view type=kind;
      if (variant>4 && type!="keyformat" && type!="editzoom") return true;
      std::vector<char> output(capacity);
      int status=1;
      if (type=="themelayout") {
        const auto get=reinterpret_cast<bool(*)(const char*,int,char*,int)>(sdkFunction("ThemeLayout_GetLayout"));
        char section[48]{};
        int index=0;
        if (!get || std::sscanf(key,"%47[^:]:%d",section,&index)!=2) return true;
        status=get(section,index,output.data(),capacity);
      } else if (type=="takefx" || type=="trackfx") {
        char method[32]{}, config[64]{};
        int index=0,param=0;
        if (std::sscanf(key,"%31[^:]:%d:%d:%63s",method,&index,&param,config)<3) return true;
        const auto inspect=[&](auto* object,const char* prefix) {
          using Owner=decltype(object);
          if (!object) return false;
          const std::string api=std::string(prefix)+method;
          const auto address=sdkFunction(api.c_str());
          if (!address) return false;
          const std::string_view operation=method;
          if (operation=="GetFloatingWindow") {
            const auto window=reinterpret_cast<HWND(*)(Owner,int)>(address)(object,index);
            modeProbeResult=window && IsWindow(window) ? "1" : "0";
          } else if (operation=="FormatParamValue" || operation=="FormatParamValueNormalized") {
            status=reinterpret_cast<bool(*)(Owner,int,int,double,char*,int)>(address)
                (object,index,param,.375,output.data(),capacity);
          } else if (operation=="GetNamedConfigParm") {
            status=reinterpret_cast<bool(*)(Owner,int,const char*,char*,int)>(address)
                (object,index,config,output.data(),capacity);
          } else if (operation=="GetFXName" || operation=="GetPreset") {
            status=reinterpret_cast<bool(*)(Owner,int,char*,int)>(address)(object,index,output.data(),capacity);
          } else if (operation=="GetUserPresetFilename") {
            reinterpret_cast<void(*)(Owner,int,char*,int)>(address)(object,index,output.data(),capacity);
          } else if (operation=="GetParamSectionName") {
            const auto section=reinterpret_cast<void(*)(Owner,int,int,char*,int)>(address);
            if (param>=0) section(object,index,param,output.data(),capacity);
            else {
              const auto count=reinterpret_cast<int(*)(Owner,int)>(sdkFunction((std::string(prefix)+"GetNumParams").c_str()));
              if (!count) return false;
              status=0;
              for (int item=0,size=std::min(count(object,index),1024); item<size; ++item) {
                output.front()='\0';
                section(object,index,item,output.data(),capacity);
                if (!output.front()) continue;
                status=item+1;
                break;
              }
            }
          } else if (operation=="GetFormattedParamValue" || operation=="GetParamIdent" || operation=="GetParamName") {
            status=reinterpret_cast<bool(*)(Owner,int,int,char*,int)>(address)(object,index,param,output.data(),capacity);
          } else return false;
          return true;
        };
        const auto master=reinterpret_cast<MediaTrack*(*)(ReaProject*)>(sdkFunction("GetMasterTrack"));
        if (!(type=="takefx" ? inspect(fixtureTake(0),"TakeFX_") :
            inspect(variant==1 && master ? master(nullptr) : fixtureTrack(1),"TrackFX_"))) return true;
        if (!modeProbeResult.empty() && std::string_view(method)=="GetFloatingWindow") return true;
      } else if (type=="metronome") {
        const auto read=reinterpret_cast<int(*)(ReaProject*,double,char*,int)>(sdkFunction("TimeMap_GetMetronomePattern"));
        if (!read) return true;
        if (std::strcmp(key,"-")!=0) std::snprintf(output.data(),output.size(),"%s",key);
        status=read(nullptr,0,output.data(),capacity);
      } else if (type=="peakex" || type=="peakex2") {
        const auto takeSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
        const auto take=fixtureTake(1);
        auto source=takeSource && take ? takeSource(take) : nullptr;
        const auto path=source ? source->GetFileName() : nullptr;
        if (!path || !*path) return true;
        if (type=="peakex") {
          const auto read=reinterpret_cast<void(*)(const char*,char*,int,bool)>(sdkFunction("GetPeakFileNameEx"));
          if (!read) return true;
          read(path,output.data(),capacity,variant!=0);
        } else {
          const auto read=reinterpret_cast<void(*)(const char*,char*,int,bool,const char*)>(sdkFunction("GetPeakFileNameEx2"));
          if (!read) return true;
          read(path,output.data(),capacity,variant!=0,key);
        }
      } else if (type=="midiprogram" || type=="midiprogramex") {
        const int program=std::atoi(key);
        if (type=="midiprogram") {
          const auto get=reinterpret_cast<bool(*)(int,int,char*,int)>(sdkFunction("EnumTrackMIDIProgramNames"));
          if (!get) return true;
          status=get(1,program,output.data(),capacity);
        } else {
          const auto get=reinterpret_cast<bool(*)(ReaProject*,MediaTrack*,int,char*,int)>(sdkFunction("EnumTrackMIDIProgramNamesEx"));
          const auto track=fixtureTrack(1);
          if (!get || !track) return true;
          status=get(nullptr,track,program,output.data(),capacity);
        }
      } else if (type=="projectname" || type=="projectpath" || type=="projectpathex") {
        const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        if (!projects) return true;
        const auto project=variant ? projects(-1,nullptr,0) : nullptr;
        if (type=="projectpath") {
          const auto read=reinterpret_cast<void(*)(char*,int)>(sdkFunction("GetProjectPath"));
          if (!read) return true;
          read(output.data(),capacity);
        } else {
          const auto read=reinterpret_cast<void(*)(ReaProject*,char*,int)>(
              sdkFunction(type=="projectname" ? "GetProjectName" : "GetProjectPathEx"));
          if (!read) return true;
          read(project,output.data(),capacity);
        }
      } else if (type=="extstate") {
        const auto read=reinterpret_cast<int(*)(ReaProject*,const char*,const char*,char*,int)>(sdkFunction("GetProjExtState"));
        if (!read) return true;
        status=read(nullptr,key,variant ? "MISSING" : "PAYLOAD",output.data(),capacity);
      } else if (type=="midihash" || type=="miditrackhash") {
        const auto read=[&](auto* object,const char* name) {
          const auto get=reinterpret_cast<bool(*)(decltype(object),bool,char*,int)>(sdkFunction(name));
          return object && get && get(object,variant!=0,output.data(),capacity);
        };
        status=type=="midihash" ? read(fixtureTake(0),"MIDI_GetHash") : read(fixtureTrack(0),"MIDI_GetTrackHash");
      } else if (type=="edittext" || type=="editstate") {
        const auto get=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
        const auto editor=get ? get() : nullptr;
        if (!editor) return true;
        if (type=="edittext") {
          const auto read=reinterpret_cast<bool(*)(HWND,const char*,char*,int)>(sdkFunction("MIDIEditor_GetSetting_str"));
          if (!read) return true;
          status=read(editor,key,output.data(),capacity);
        } else {
          const auto mode=reinterpret_cast<int(*)(HWND)>(sdkFunction("MIDIEditor_GetMode"));
          const auto setting=reinterpret_cast<int(*)(HWND,const char*)>(sdkFunction("MIDIEditor_GetSetting_int"));
          if (!mode || !setting) return true;
          modeProbeResult=std::to_string(mode(editor))+" "+std::to_string(setting(editor,key));
          return true;
        }
      } else if (type=="editzoom") {
        const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
        const auto read=reinterpret_cast<int(*)(HWND,const char*)>(sdkFunction("MIDIEditor_GetSetting_int"));
        const auto write=reinterpret_cast<bool(*)(HWND,const char*,int)>(sdkFunction("MIDIEditor_SetSetting_int"));
        const auto editor=active ? active() : nullptr;
        if (!editor || !read || !write || std::strcmp(key,"pixels_per_timebase_unit")!=0) return true;
        const int original=read(editor,key);
        const bool changed=write(editor,key,variant);
        modeProbeResult=std::to_string(changed)+" "+std::to_string(read(editor,key));
        write(editor,key,original);
        return true;

      } else if (type=="menuhash") {
        constexpr std::array<const char*,6> names{"Main file","Main edit","Track control panel context",
          "Media item context","Main toolbar","ReaWeb SDK nonexistent menu"};
        int index=0;
        const auto read=reinterpret_cast<bool(*)(const char*,int,char*,int)>(sdkFunction("Menu_GetHash"));
        if (!read || std::sscanf(key,"%d",&index)!=1 || index<0 || index>=static_cast<int>(names.size()) || variant>2)
          return true;
        status=read(names[index],variant,output.data(),capacity);
      } else if (type=="imagepath") {
        const auto read=reinterpret_cast<void(*)(const char*,char*,int)>(sdkFunction("image_resolve_fn"));
        if (!read) return true;
        std::string path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-332/"+key;
        std::replace(path.begin(),path.end(),'\\','/');
        read(path.c_str(),output.data(),capacity);
      } else if (type=="relativepath" || type=="resolvepath" || type=="resolvepath2") {
        std::string path=variant==1 ? key : request.substr(0,request.find_last_of("/\\")+1)+key;
        std::replace(path.begin(),path.end(),'\\','/');
        if (type=="resolvepath2") {
          const auto read=reinterpret_cast<void(*)(const char*,char*,int,const char*)>(sdkFunction("resolve_fn2"));
          if (!read) return true;
          read(path.c_str(),output.data(),capacity,variant==1 ? "App" : nullptr);
        } else {
          const auto read=reinterpret_cast<void(*)(const char*,char*,int)>(sdkFunction(type=="relativepath" ? "relative_fn" : "resolve_fn"));
          if (!read) return true;
          read(path.c_str(),output.data(),capacity);
        }
      } else if (type=="wildcards") {
        const auto read=reinterpret_cast<void(*)(ReaProject*,double,const char*,char*,int)>(sdkFunction("ResolveWildcards"));
        if (!read) return true;
        read(nullptr,-1,"R:$region",output.data(),capacity);
      } else if (type=="keyformat") {
        const auto read=reinterpret_cast<void(*)(ACCEL*,char*)>(sdkFunction("kbd_formatKeyName"));
        constexpr std::array<int,8> keys{0x20,0x4b,0x70,0x31,0x20,0x4b,0x70,0x31};
        constexpr std::array<int,8> flags{1,9,17,5,0,3,13,29};
        if (!read || variant>=static_cast<int>(keys.size()) || capacity<4096) return true;
        ACCEL accelerator{};
        accelerator.fVirt=static_cast<decltype(accelerator.fVirt)>(flags[variant]);
        accelerator.key=static_cast<decltype(accelerator.key)>(keys[variant]);
        read(&accelerator,output.data());
      } else if (type=="commandname") {
        const auto read=reinterpret_cast<void(*)(int,char*,KbdSectionInfo*)>(sdkFunction("kbd_getCommandName"));
        const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
        int command=0;
        if (!read || !section || capacity<4096 || std::sscanf(key,"%d",&command)!=1) return true;
        const auto owner=section(variant ? 32060 : 0);
        if (!owner) return true;
        read(command,output.data(),owner);
      } else if (type=="author") {
        const auto read=reinterpret_cast<void(*)(ReaProject*,bool,char*,int)>(sdkFunction("GetSetProjectAuthor"));
        const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        if (!read || !projects) return true;
        read(variant ? projects(-1,nullptr,0) : nullptr,false,output.data(),capacity);
      } else if (type=="projectnotes" || type=="projectinfo" || type=="midisupport") {
        if (type=="projectnotes") {
          const auto read=reinterpret_cast<void(*)(ReaProject*,bool,char*,int)>(sdkFunction("GetSetProjectNotes"));
          if (!read) return true;
          if (variant==1) {
            char fixture[]="SDK175 native control";
            read(nullptr,true,fixture,0);
          }
          read(nullptr,false,output.data(),capacity);
        } else if (type=="projectinfo") {
          const auto read=reinterpret_cast<bool(*)(ReaProject*,const char*,char*,bool)>(sdkFunction("GetSetProjectInfo_String"));
          if (!read) return true;
          const bool metadata=std::strcmp(key,"METADATA_ALBUM")==0;
          if (metadata) std::snprintf(output.data(),output.size(),"ID3:TALB");
          status=read(nullptr,metadata ? "RENDER_METADATA" : key,output.data(),false);
        } else {
          const auto read=reinterpret_cast<const char*(*)(ReaProject*,MediaTrack*,int,const char*)>(
              sdkFunction("GetSetTrackMIDISupportFile"));
          const auto track=fixtureTrack(0);
          if (!read || !track) return true;
          const auto result=read(nullptr,track,variant,nullptr);
          status=result!=nullptr;
          if (result) std::snprintf(output.data(),output.size(),"%s",result);
        }
      } else if (type=="trackstate" || type=="trackstate2" || type=="trackchunk") {
        const auto track=fixtureTrack(0);
        if (!track) return true;
        if (type=="trackstate") {
          const auto read=reinterpret_cast<bool(*)(MediaTrack*,char*,int)>(sdkFunction("GetSetTrackState"));
          if (!read) return true;
          status=read(track,output.data(),capacity);
        } else {
          const auto read=reinterpret_cast<bool(*)(MediaTrack*,char*,int,bool)>(
              sdkFunction(type=="trackstate2" ? "GetSetTrackState2" : "GetTrackStateChunk"));
          if (!read) return true;
          status=read(track,output.data(),capacity,variant!=0);
        }
      } else if (type=="markerprop" || type=="markertext") {
        const auto get=reinterpret_cast<ProjectMarker*(*)(ReaProject*,int,const char*)>(sdkFunction("GetRegionOrMarker"));
        const auto marker=get ? get(nullptr,variant,nullptr) : nullptr;
        if (!marker) return true;
        if (type=="markertext") {
          const auto read=reinterpret_cast<bool(*)(ReaProject*,ProjectMarker*,const char*,char*,bool)>(
              sdkFunction("GetSetRegionOrMarkerInfo_String"));
          if (!read) return true;
          status=read(nullptr,marker,key,output.data(),false);
        } else {
          const auto read=reinterpret_cast<void*(*)(ReaProject*,ProjectMarker*,const char*,void*)>(
              sdkFunction("GetSetRegionOrMarkerInfo"));
          if (!read) return true;
          const auto pointer=reinterpret_cast<uintptr_t>(read(nullptr,marker,key,nullptr));
          if (key[0]=='D') {
            double value{};
            if (!readHost(pointer,value)) return true;
            std::snprintf(output.data(),output.size(),"%g",value);
          } else if (key[0]=='B') {
            unsigned char value{};
            if (!readHost(pointer,value)) return true;
            std::snprintf(output.data(),output.size(),"%d",value!=0);
          } else {
            int value{};
            if (!readHost(pointer,value)) return true;
            std::snprintf(output.data(),output.size(),"%d",value);
          }
        }
      } else if (type=="sendprop" || type=="sendtext") {
        if (variant>3) return true;
        const int category=std::array<int,4>{0,-1,0x10000000,1}[variant];
        const auto track=fixtureTrack(variant==1 ? 1 : 0);
        if (!track) return true;
        if (type=="sendtext") {
          const auto read=reinterpret_cast<bool(*)(MediaTrack*,int,int,const char*,char*,bool)>(
              sdkFunction("GetSetTrackSendInfo_String"));
          if (!read) return true;
          status=read(track,category,0,key,output.data(),false);
        } else {
          const auto read=reinterpret_cast<void*(*)(MediaTrack*,int,int,const char*,void*)>(sdkFunction("GetSetTrackSendInfo"));
          if (!read) return true;
          if (std::strcmp(key,"SLOT_WRITE")==0) {
            int hint=2;
            read(track,category,0,"I_SLOT_HINT",&hint);
            modeProbeResult="written";
            return true;
          }
          const auto value=read(track,category,0,key,nullptr);
          if (!value) status=0;
          else if (key[0]=='D') std::snprintf(output.data(),output.size(),"%g",*static_cast<double*>(value));
          else if (key[0]=='B') std::snprintf(output.data(),output.size(),"%d",*static_cast<bool*>(value));
          else if (key[0]=='I') std::snprintf(output.data(),output.size(),"%d",*static_cast<int*>(value));
          else if (std::strcmp(key,"P_DESTTRACK")==0 || std::strcmp(key,"P_SRCTRACK")==0)
            std::snprintf(output.data(),output.size(),"%d",value==fixtureTrack(key[2]=='D' ? 1 : 0));
          else std::snprintf(output.data(),output.size(),"%s",static_cast<const char*>(value));
        }
      } else if (type=="takemarker") {
        const auto take=fixtureTake(0);
        const auto read=reinterpret_cast<double(*)(MediaItem_Take*,int,char*,int,int*)>(sdkFunction("GetTakeMarker"));
        if (!read || !take) return true;
        int color=0;
        const double position=read(take,0,output.data(),capacity,&color);
        const auto end=std::find(output.begin(),output.end(),'\0');
        if (end==output.end()) { modeProbeResult="unterminated"; return true; }
        uint32_t hash=2166136261u;
        for (auto i=output.begin();i!=end+1;++i) hash=(hash^static_cast<unsigned char>(*i))*16777619u;
        modeProbeResult=std::to_string(position)+" "+std::to_string(color)+" "+
                        std::to_string(end-output.begin())+" "+std::to_string(hash);
        return true;
      } else if (type=="itemstate" || type=="itemstate2" || type=="itemtext" || type=="taketext" ||
                 type=="tracktext" || type=="itemprop" || type=="trackprop" || type=="objectstate" ||
                 type=="objectstate2") {
        const auto track=fixtureTrack(0);
        const auto take=fixtureTake(0);
        const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
        const auto item=getItem && track ? getItem(track,0) : nullptr;
        if (!track || !item || !take) return true;
        if (type=="itemstate") {
          const auto read=reinterpret_cast<bool(*)(MediaItem*,char*,int)>(sdkFunction("GetSetItemState"));
          if (!read) return true;
          status=read(item,output.data(),capacity);
        } else if (type=="itemstate2") {
          const auto read=reinterpret_cast<bool(*)(MediaItem*,char*,int,bool)>(sdkFunction("GetSetItemState2"));
          if (!read) return true;
          status=read(item,output.data(),capacity,variant!=0);
        } else if (type=="objectstate" || type=="objectstate2") {
          void* object=nullptr;
          if (std::strcmp(key,"track")==0) object=track;
          else if (std::strcmp(key,"item")==0) object=item;
          else if (std::strcmp(key,"envelope")==0) {
            const auto env=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int,int,bool)>(sdkFunction("GetFXEnvelope"));
            if (env) object=env(track,0,0,false);
          }
          const auto release=reinterpret_cast<void(*)(void*)>(sdkFunction("FreeHeapPtr"));
          if (!object || !release) return true;
          char* text=nullptr;
          if (type=="objectstate") {
            const auto read=reinterpret_cast<char*(*)(void*,const char*)>(sdkFunction("GetSetObjectState"));
            if (read) text=read(object,"");
          } else {
            const auto read=reinterpret_cast<char*(*)(void*,const char*,bool)>(sdkFunction("GetSetObjectState2"));
            if (read) text=read(object,"",variant!=0);
          }
          if (!text) return true;
          const std::unique_ptr<char,decltype(release)> owned(text,release);
          const size_t bytes=std::strlen(text);
          if (bytes>=output.size()) { modeProbeResult="unterminated"; return true; }
          std::copy_n(text,bytes,output.data());
        } else if (type=="itemprop" || type=="trackprop") {
          const auto value=[&]() -> void* {
            if (type=="itemprop") {
              const auto get=reinterpret_cast<void*(*)(MediaItem*,const char*,void*)>(sdkFunction("GetSetMediaItemInfo"));
              return get ? get(item,key,nullptr) : nullptr;
            }
            const auto get=reinterpret_cast<void*(*)(MediaTrack*,const char*,void*)>(sdkFunction("GetSetMediaTrackInfo"));
            return get ? get(track,key,nullptr) : nullptr;
          }();
          const std::string_view field=key;
          if (field=="IP_ITEMNUMBER" || field=="IP_TRACKNUMBER") {
            std::snprintf(output.data(),output.size(),"%d",static_cast<int>(reinterpret_cast<intptr_t>(value)));
          } else if (value) {
            if (field=="P_TRACK") std::snprintf(output.data(),output.size(),"%d",value==track);
            else if (field=="P_PROJECT") {
              const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
              if (!projects) return true;
              std::snprintf(output.data(),output.size(),"%d",value==projects(-1,nullptr,0));
            } else if (field=="D_VOL") std::snprintf(output.data(),output.size(),"%g",*static_cast<double*>(value));
            else if (field=="F_FREEMODE_Y" || field=="F_MCP_FXSEND_SCALE")
              std::snprintf(output.data(),output.size(),"%g",*static_cast<float*>(value));
            else if (field=="B_MUTE_ACTUAL" || field=="B_PHASE" || field=="B_HEIGHTLOCK")
              std::snprintf(output.data(),output.size(),"%d",*static_cast<bool*>(value));
            else if (field=="C_LOCK" || field=="C_BEATATTACHMODE" || field.rfind("C_LANEPLAYS:",0)==0)
              std::snprintf(output.data(),output.size(),"%d",*static_cast<signed char*>(value));
            else if (field=="I_GROUPID" || field=="I_CUSTOMCOLOR")
              std::snprintf(output.data(),output.size(),"%d",*static_cast<int*>(value));
            else return true;
          } else status=0;
        } else {
          const auto read=[&](auto* object,const char* name) {
            const auto get=reinterpret_cast<bool(*)(decltype(object),const char*,char*,bool)>(sdkFunction(name));
            return get && get(object,key,output.data(),false);
          };
          if (type=="itemtext") status=read(item,"GetSetMediaItemInfo_String");
          else if (type=="taketext") status=read(take,"GetSetMediaItemTakeInfo_String");
          else {
            const auto master=reinterpret_cast<MediaTrack*(*)(ReaProject*)>(sdkFunction("GetMasterTrack"));
            auto* owner=variant==1 && master ? master(nullptr) : track;
            status=read(owner,"GetSetMediaTrackInfo_String");
          }
        }
      } else {
        const auto get=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int,int,bool)>(sdkFunction("GetFXEnvelope"));
        const auto track=fixtureTrack(0);
        const auto env=get && track ? get(track,0,0,false) : nullptr;
        if (!env) return true;
        if (type=="autoitem") {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,int,const char*,char*,bool)>(
              sdkFunction("GetSetAutomationItemInfo_String"));
          if (!read) return true;
          status=read(env,variant,key,output.data(),false);
        } else if (type=="envinfo") {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,const char*,char*,bool)>(sdkFunction("GetSetEnvelopeInfo_String"));
          if (!read) return true;
          status=read(env,key,output.data(),false);
        } else if (type=="envstate") {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,char*,int)>(sdkFunction("GetSetEnvelopeState"));
          if (!read) return true;
          status=read(env,output.data(),capacity);
        } else if (type=="envstate2") {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,char*,int,bool)>(sdkFunction("GetSetEnvelopeState2"));
          if (!read) return true;
          status=read(env,output.data(),capacity,variant!=0);
        } else return true;
      }
      const auto terminator=std::find(output.begin(),output.end(),'\0');
      if (terminator==output.end()) { modeProbeResult="unterminated"; return true; }
      uint32_t hash=2166136261u;
      for (auto byte=output.begin();byte!=terminator;++byte)
        hash=(hash^static_cast<unsigned char>(*byte))*16777619u;
      modeProbeResult=std::to_string(status)+" "+std::to_string(terminator-output.begin())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-render-pattern ",0)==0) {
      int capacity=0,withPath=0;
      if (std::sscanf(target.c_str(),"probe-audit-render-pattern %d %d",&capacity,&withPath)!=2 ||
          capacity<0 || capacity>8192) return true;
      const auto read=reinterpret_cast<int(*)(ReaProject*,const char*,const char*,char*,int)>(sdkFunction("ResolveRenderPattern"));
      if (!read) return true;
      const auto path=request.substr(0,request.find_last_of("/\\"));
      std::vector<char> output(capacity);
      const int needed=read(nullptr,withPath ? path.c_str() : nullptr,"probe-$project",capacity ? output.data() : nullptr,capacity);
      const auto end=std::adjacent_find(output.begin(),output.end(),[](char left,char right){return !left && !right;});
      if (!output.empty() && end==output.end()) { modeProbeResult="unterminated"; return true; }
      uint32_t digest=2166136261u;
      if (!output.empty()) for (auto it=output.begin();it!=end+1;++it)
        digest=(digest^static_cast<unsigned char>(*it))*16777619u;
      modeProbeResult=std::to_string(needed)+" "+std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-mouse-reset-scope",0)==0) {
      const auto write=reinterpret_cast<void(*)(const char*,int,const char*)>(sdkFunction("SetMouseModifier"));
      const auto read=reinterpret_cast<void(*)(const char*,int,char*,int)>(sdkFunction("GetMouseModifier"));
      if (!write || !read) return true;
      const auto digest=[&](const char* context,int flag) {
        char value[256]{};
        read(context,flag,value,sizeof(value));
        uint32_t hash=2166136261u;
        for (const unsigned char ch:std::string_view(value)) hash=(hash^ch)*16777619u;
        return "1 "+std::to_string(std::strlen(value))+" "+std::to_string(hash);
      };
      const char* drag="MM_CTX_ITEM";
      const char* click="MM_CTX_ITEM_CLK";
      std::ostringstream result;
      const auto snapshot=[&] {
        result << '[' << std::quoted(digest(drag,0)) << ',' << std::quoted(digest(drag,1))
               << ',' << std::quoted(digest(click,0)) << ']';
      };
      write("-1",-1,"-1");
      write(drag,0,"1 m");
      result << '[' << std::quoted(digest(drag,0));
      write("Media item left drag",0,"Move item");
      result << ',' << std::quoted(digest(drag,0));
      write(drag,1,"1 m");
      write(click,0,"_REAWEBSDKFIXTUREACTION");
      result << ',';
      snapshot();
      write(drag,-1,"-1");
      result << ',';
      snapshot();
      write("-1",-1,"-1");
      result << ',';
      snapshot();
      result << ']';
      modeProbeResult=result.str();
      return true;
    }

    if (target.rfind("probe-audit-sdk-text ",0)==0) {
      char kind[20]{};
      int index=0,capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-sdk-text %19s %d %d",kind,&index,&capacity)!=3 ||
          capacity<2 || capacity>4096 || index<0 || index>4096) return true;
      const std::string_view type=kind;
      std::array<char,4096> output{};
      int status=1;
      if (type=="sourcefile" || type=="sourcetype" || type=="parenttype" || type=="parentfile") {
        const auto takeSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
        const auto parent=reinterpret_cast<PCM_source*(*)(PCM_source*)>(sdkFunction("GetMediaSourceParent"));
        const char* name=type=="sourcetype" || type=="parenttype" ? "GetMediaSourceType" : "GetMediaSourceFileName";
        const auto read=reinterpret_cast<void(*)(PCM_source*,char*,int)>(sdkFunction(name));
        const auto take=fixtureTake(index);
        if (!take || !takeSource || !parent || !read) return true;
        auto source=takeSource(take);
        if (source && (type=="parenttype" || type=="parentfile")) source=parent(source);
        status=source!=nullptr;
        if (source) read(source,output.data(),capacity);
      } else if (type=="peakname") {
        const auto read=reinterpret_cast<void(*)(const char*,char*,int)>(sdkFunction("GetPeakFileName"));
        const auto takeSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
        const auto take=fixtureTake(index);
        if (!read || !takeSource || !take) return true;
        const auto source=takeSource(take);
        const auto path=source ? source->GetFileName() : nullptr;
        if (!path || !*path) return true;
        read(path,output.data(),capacity);
      } else if (type=="mouse" || type=="mousedrag") {
        const auto read=reinterpret_cast<void(*)(const char*,int,char*,int)>(sdkFunction("GetMouseModifier"));
        if (!read) return true;
        read(type=="mouse" ? "MM_CTX_ITEM_CLK" : "MM_CTX_ITEM",index,output.data(),capacity);
      } else {
        const char* name=type=="midiin" ? "GetMIDIInputName" : type=="midiinraw" ? "GetMIDIInputNameNoAlias" :
                         type=="midiout" ? "GetMIDIOutputName" : type=="midioutraw" ? "GetMIDIOutputNameNoAlias" : nullptr;
        if (!name) return true;
        const auto read=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction(name));
        if (!read) return true;
        status=read(index,output.data(),capacity);
      }
      const auto end=output.begin()+capacity;
      const auto terminator=std::find(output.begin(),end,'\0');
      if (terminator==end) { modeProbeResult="unterminated"; return true; }
      uint32_t hash=2166136261u;
      for (auto byte=output.begin();byte!=terminator;++byte)
        hash=(hash^static_cast<unsigned char>(*byte))*16777619u;
      modeProbeResult=std::to_string(status)+" "+std::to_string(terminator-output.begin())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-theme-colors ",0)==0) {
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto enumerate=reinterpret_cast<const char*(*)(int,int*,const char**)>(sdkFunction("EnumThemeColors"));
      const auto get=reinterpret_cast<int(*)(const char*,int)>(sdkFunction("GetThemeColor"));
      if (!structure || !enumerate || !get) return true;
      int size=0;
      if (!structure(&size)) return true;
      std::map<std::string,int> colors;
      for (int i=0;i<4096;++i) {
        int type=-1;
        const auto key=enumerate(i,&type,nullptr);
        if (!key) break;
        if (*key && (type&255)==0) colors[key]=get(key,0);
      }
      uint32_t hash=2166136261u;
      for (const auto& [name,value]:colors) {
        for (const unsigned char ch:name) hash=(hash^ch)*16777619u;
        hash*=16777619u;
        for (const unsigned char ch:std::to_string(value)) hash=(hash^ch)*16777619u;
        hash*=16777619u;
      }
      modeProbeResult=std::to_string(size)+" "+std::to_string(colors.size())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-dock-read ",0)==0) {
      const auto read=reinterpret_cast<int(*)(const char*)>(sdkFunction("GetConfigWantsDock"));
      char key[168]{};
      if (read && std::sscanf(target.c_str(),"probe-audit-dock-read %167s",key)==1)
        modeProbeResult=std::to_string(read(key));
      return true;
    }
    if (target.rfind("probe-audit-menu-role ",0)==0) {
      int role=-1;
      if (!contextMenu || std::sscanf(target.c_str(),"probe-audit-menu-role %d",&role)!=1 || role<0 || role>3)
        return true;
      const auto menu=contextMenu(role);
      modeProbeResult=std::to_string(menu!=nullptr)+" "+std::to_string(menu ? GetMenuItemCount(menu) : 0);
      return true;
    }
    if (target.rfind("probe-audit-icon-text ",0)==0) {
      const auto named=reinterpret_cast<void*(*)(const char*)>(sdkFunction("GetIconThemePointer"));
      const auto scaled=reinterpret_cast<void*(*)(const char*,int)>(sdkFunction("GetIconThemePointerForDPI"));
      if (!named || !scaled) return true;
      const char unicode[]={char(0xe8),char(0xbd),char(0xa8),char(0xe9),char(0x81),char(0x93),0};
      const std::string long_name(120,'r');
      std::ostringstream out;
      for (const auto input:{"", "toolbar save", unicode,long_name.c_str()})
        out << (named(input)!=nullptr) << ' ' << (scaled(input,384)!=nullptr) << ' ';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-icon-standalone ",0)==0) {
      char key[32]{};
      int dpi=0;
      if (std::sscanf(target.c_str(),"probe-audit-icon-standalone %31s %d",key,&dpi)!=2) return true;
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetIconThemeStruct"));
      const auto named=reinterpret_cast<void*(*)(const char*)>(sdkFunction("GetIconThemePointer"));
      const auto scaled=reinterpret_cast<void*(*)(const char*,int)>(sdkFunction("GetIconThemePointerForDPI"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!structure || !named || !scaled || !pixel) return true;
      int size=0;
      const auto raw=static_cast<const unsigned char*>(structure(&size));
      const auto base=dpi ? static_cast<const unsigned char*>(scaled(nullptr,dpi)) : raw;
      const auto entry=dpi ? scaled(key,dpi) : named(key);
      if (!base || !entry) {modeProbeResult="absent";return true;}
      struct IconPrefix {
        WDL_VirtualIconButton_SkinConfig buttons[110];
        LICE_IBitmap* fader[2];
        WDL_VirtualWnd_BGCfg backgrounds[16];
        WDL_VirtualIconButton_SkinConfig envelope_buttons[6];
        WDL_VirtualWnd_BGCfg item_backgrounds[15];
        LICE_IBitmap* scrollbar;
        LICE_IBitmap* legacy_meters[3];
        WDL_VirtualSlider_SkinConfig sliders[6];
        bool flags[4];
        int meter_dimensions[3];
        LICE_IBitmap* colormap;
        LICE_IBitmap* unused;
        WDL_VirtualIconButton_SkinConfig controls[52];
        WDL_VirtualWnd_BGCfg panels[30];
        LICE_IBitmap* knobs[4];
        LICE_IBitmap* inline_images[10];
      };
      auto offset=std::strcmp(key,"scrollbar")==0 ? offsetof(IconPrefix,scrollbar) :
        offsetof(IconPrefix,colormap);
      if (std::strcmp(key,"midi_inline_close")==0) offset=offsetof(IconPrefix,inline_images);
      if (std::strcmp(key,"midi_inline_scroll")==0) offset=offsetof(IconPrefix,inline_images)+9*sizeof(LICE_IBitmap*);
      if (size<0 || offset+sizeof(LICE_IBitmap*)>static_cast<size_t>(size)) return true;
      LICE_IBitmap* image=nullptr;
      std::memcpy(&image,base+offset,sizeof(image));
      if (!image || (entry!=image && entry!=base+offset)) {
        modeProbeResult="unconfirmed-layout";
        return true;
      }
      const int w=image->getWidth(),h=image->getHeight();
      if (w<1 || h<1 || uint64_t(w)*h>1024*1024) return true;
      uint32_t digest=2166136261u;
      for (int y=0;y<h;++y) for (int x=0;x<w;++x) digest=(digest^pixel(image,x,y))*16777619u;
      modeProbeResult=std::to_string(size)+" "+std::to_string(w)+" "+std::to_string(h)+" "+std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-icon-background ",0)==0) {
      int dpi=0;
      char name[32]{};
      if (std::sscanf(target.c_str(),"probe-audit-icon-background %31s %d",name,&dpi)!=2) return true;
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetIconThemeStruct"));
      const auto named=reinterpret_cast<void*(*)(const char*)>(sdkFunction("GetIconThemePointer"));
      const auto scaled=reinterpret_cast<void*(*)(const char*,int)>(sdkFunction("GetIconThemePointerForDPI"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!structure || !named || !scaled || !pixel) return true;
      int size=0;
      const auto raw=static_cast<const unsigned char*>(structure(&size));
      const auto base=dpi ? static_cast<const unsigned char*>(scaled(nullptr,dpi)) : raw;
      const auto entry=dpi ? scaled(name,dpi) : named(name);
      if (!base || !entry) {modeProbeResult="absent";return true;}
      static constexpr const char* keys[]={"transport_bg","tcp_bg","tcp_bgsel","mcp_bg","mcp_bgsel",
        "mcp_mainbg","mcp_mainbgsel","tcp_mainbg","tcp_mainbgsel","tcp_folderbg","tcp_folderbgsel",
        "mcp_folderbg","mcp_folderbgsel","envcp_bg","envcp_bgsel","envcp_namebg"};
      static constexpr const char* known_tail[]={"toolbar_bg","tcp_namebg","mcp_namebg","tcp_mainnamebg",
        "mcp_mainnamebg","item_bg","item_bgsel","item_loop","folder_start","folder_indent","folder_end",
        "piano_white_key","piano_white_key_sel","piano_black_key","piano_black_key_sel"};
      const auto key=std::find(std::begin(keys),std::end(keys),std::string_view(name));
      size_t offset=110*sizeof(WDL_VirtualIconButton_SkinConfig)+2*sizeof(LICE_IBitmap*);
      if (key!=std::end(keys)) offset+=(key-std::begin(keys))*sizeof(WDL_VirtualWnd_BGCfg);
      else {
        const auto later=std::find(std::begin(known_tail),std::end(known_tail),std::string_view(name));
        if (later!=std::end(known_tail)) {
          offset+=6*sizeof(WDL_VirtualIconButton_SkinConfig)+(std::size(keys)+(later-std::begin(known_tail)))*sizeof(WDL_VirtualWnd_BGCfg);
        } else {
          using Skin=WDL_VirtualIconButton_SkinConfig;
          struct PanelPrefix {
            Skin buttons[110];
            LICE_IBitmap* fader[2];
            WDL_VirtualWnd_BGCfg backgrounds[16];
            Skin envelope[6];
            WDL_VirtualWnd_BGCfg items[15];
            LICE_IBitmap* bitmaps[4];
            WDL_VirtualSlider_SkinConfig sliders[6];
            bool flags[4];
            int meter[3];
            LICE_IBitmap* colormaps[2];
            Skin controls[52];
            WDL_VirtualWnd_BGCfg panels[30];
            LICE_IBitmap* knobs[4];
            LICE_IBitmap* inline_images[10];
            WDL_VirtualWnd_BGCfg inline_bg[2];
            Skin dock[2];
            WDL_VirtualWnd_BGCfg master_sends[5];
            LICE_IBitmap* send_bitmaps[2];
            WDL_VirtualWnd_BGCfg old_items[8];
            Skin late_controls[8];
            WDL_VirtualWnd_BGCfg tabs[4];
            Skin transport_buttons[25];
            WDL_VirtualWnd_BGCfg transport_bg[2];
          };
          static constexpr std::pair<std::string_view,int> indices[]={{"tcp_fxparm_bg",0},{"mcp_fxparm_bg",1},
            {"tcp_fxparm_norm",2},{"mcp_sendlist_bg",13},{"mcp_fxlist_bg",14},{"mcp_master_fxlist_bg",15},
            {"mcp_fxlist_norm",16},{"mcp_sendlist_norm",24}};
          const auto match=std::find_if(std::begin(indices),std::end(indices),[&](auto x){return x.first==name;});
          if (match!=std::end(indices)) offset=offsetof(PanelPrefix,panels)+match->second*sizeof(WDL_VirtualWnd_BGCfg);
          else if (!std::strcmp(name,"midi_inline_scrollbar")) offset=offsetof(PanelPrefix,inline_bg);
          else if (!std::strcmp(name,"midi_inline_scrollthumb")) offset=offsetof(PanelPrefix,inline_bg)+sizeof(WDL_VirtualWnd_BGCfg);
          else if (!std::strcmp(name,"transport_bpm_bg")) offset=offsetof(PanelPrefix,transport_bg);
          else if (!std::strcmp(name,"transport_group_bg")) offset=offsetof(PanelPrefix,transport_bg)+sizeof(WDL_VirtualWnd_BGCfg);
          else return true;
        }
      }
      if (offset+sizeof(WDL_VirtualWnd_BGCfg)>static_cast<size_t>(std::max(size,0))) return true;
      WDL_VirtualWnd_BGCfg bg{};
      std::memcpy(&bg,base+offset,sizeof(bg));
      if (entry!=base+offset) {
        modeProbeResult=entry==bg.bgimage ? "bitmap-only" : "layout-mismatch";
        return true;
      }
      if (!bg.bgimage) {modeProbeResult="empty";return true;}
      const int w=bg.bgimage->getWidth(),h=bg.bgimage->getHeight();
      if (w<1 || h<1 || uint64_t(w)*h>1024*1024) return true;
      uint32_t digest=2166136261u;
      for (int y=0;y<h;++y) for (int x=0;x<w;++x) digest=(digest^pixel(bg.bgimage,x,y))*16777619u;
      std::ostringstream out;
      out << size << ' ' << w << ' ' << h << ' ' << digest;
      for (const auto* values:{bg.bgimage_lt,bg.bgimage_rb,bg.bgimage_lt_out,bg.bgimage_rb_out})
        out << ' ' << values[0] << ' ' << values[1];
      out << ' ' << static_cast<uint32_t>(bg.bgimage_noalphaflags);
      modeProbeResult=out.str();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-indexed-colors",0)==0) {
      const auto load=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto query=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      if (!load || !query) return true;
      int size=0;
      const auto base=static_cast<const char*>(load(&size));
      constexpr int first=4*sizeof(LOGFONTA);
      const int indices[]={0,39,229,238,198,2048,39};
      std::ostringstream out;
      out << size;
      for (const int index:indices) {
        out << ' ';
        if (!base || first+(index+1)*int(sizeof(int))>size || index==198) {out << "null";continue;}
        int actual=0;
        std::memcpy(&actual,base+first+index*sizeof(int),sizeof(actual));
        if (query(index,actual==INT32_MIN ? INT32_MAX : INT32_MIN)==actual) out << actual;
        else out << "null";
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-deprecated-colors",0)==0 || target.rfind("probe-audit-tail-colors",0)==0) {
      const auto load=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto color=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      if (!load || !color) return true;
      int size=0;
      const auto theme=static_cast<const char*>(load(&size));
      constexpr auto base=4*sizeof(LOGFONTA);
      const bool tail=target.rfind("probe-audit-tail-colors",0)==0;
      if (!theme || size<static_cast<int>(base+(tail ? 198 : 100)*sizeof(int))) return true;
      std::ostringstream out;
      out << size;
      const std::vector<int> indices=tail ?
        std::vector<int>{32,33,34,39,65,93,94,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,196,197} :
        std::vector<int>{26,27,30,31,43,56,57,98,99};
      for (const int index:indices) {
        int value=0;
        std::memcpy(&value,theme+base+index*sizeof(int),sizeof(int));
        out << ' ' << value << ' ' << color(index,INT32_MIN);
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-transport-font",0)==0) {
      const auto load=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      if (!load) return true;
      int size=0;
      const auto theme=static_cast<const char*>(load(&size));
      constexpr auto offset=4*sizeof(LOGFONTA)+198*sizeof(int);
      if (!theme || size<static_cast<int>(offset+sizeof(LOGFONTA))) return true;
      LOGFONTA font{};
      std::memcpy(&font,theme+offset,sizeof(font));
      std::ostringstream out;
      out << size << ' ' << font.lfHeight << ' ' << font.lfWidth << ' ' << font.lfEscapement
          << ' ' << font.lfOrientation << ' ' << font.lfWeight << ' ' << int(font.lfItalic)
          << ' ' << int(font.lfUnderline) << ' ' << int(font.lfStrikeOut) << ' ' << int(font.lfCharSet)
          << ' ' << int(font.lfOutPrecision) << ' ' << int(font.lfClipPrecision)
          << ' ' << int(font.lfQuality) << ' ' << int(font.lfPitchAndFamily);
      for (const auto c:font.lfFaceName) {
        if (!c) break;
        out << ' ' << int(static_cast<unsigned char>(c));
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-color-transport",0)==0 || target.rfind("probe-audit-color-list",0)==0) {
      const auto get=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto legacy=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      if (!get || !legacy) return true;
      int size=0;
      const auto base=static_cast<const char*>(get(&size));
      constexpr auto after_font=198+sizeof(LOGFONTA)/sizeof(int);
      constexpr auto prefix=4*sizeof(LOGFONTA);
      const bool list=target.rfind("probe-audit-color-list",0)==0;
      const int stop=static_cast<int>(after_font)+(list ? 31 : 16);
      if (!base || size<static_cast<int>(prefix+stop*sizeof(int))) return true;
      std::ostringstream out;
      out << size;
      for (int i=static_cast<int>(after_font)+(list ? 16 : 0);i<stop;++i) {
        if (list && i>static_cast<int>(after_font)+16 && i<static_cast<int>(after_font)+24) continue;
        int value=0;
        std::memcpy(&value,base+prefix+i*sizeof(int),sizeof(value));
        out << ' ' << value << ' ' << legacy(i,INT32_MIN);
      }
      modeProbeResult=out.str();
      return true;
    }
#endif
    if (target.rfind("probe-audit-icon-theme ",0)==0) {
      char kind[16]{}, key[64]{};
      int dpi=0;
      if (std::sscanf(target.c_str(),"probe-audit-icon-theme %15s %63s %d",kind,key,&dpi)!=3 || dpi<0 || dpi>8192)
        return true;
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetIconThemeStruct"));
      const auto named=reinterpret_cast<void*(*)(const char*)>(sdkFunction("GetIconThemePointer"));
      const auto scaled=reinterpret_cast<void*(*)(const char*,int)>(sdkFunction("GetIconThemePointerForDPI"));
      const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!structure || !named || !scaled || !width || !height || !pixel) return true;
      const std::string_view type=kind;
      const bool metadata=type=="button-skin" || type=="scaled-skin";
      const bool all_pixels=type=="button-pixels" || type=="scaled-pixels";
      const bool thumbnail=type=="button-thumb" || type=="scaled-thumb" || all_pixels;
      const bool scale=type=="scaled" || type=="scaled-full" || type=="scaled-index" || type=="scaled-skin" ||
        type=="scaled-thumb" || type=="scaled-pixels";
      const bool full=type=="named-full" || type=="scaled-full";
      const bool all=type=="structure" || !std::strcmp(key,"all");
      int size=0;
      auto base=static_cast<const unsigned char*>(structure(&size));
      if (scale) base=static_cast<const unsigned char*>(scaled(nullptr,dpi));
      if (!base) { modeProbeResult="absent"; return true; }
      if (type=="mixer-anchors") {
        std::ostringstream out;
        for (const auto name:{"mcp_io","mcp_folder","mcp_phase","mcp_phase_norm","mcp_fx","mcp_fx_norm",
                               "mcp_recarm","mcp_recarm_on","mcp_mute","mcp_mute_off","mcp_solo","mcp_solo_on",
                               "mcp_monitor","mcp_recmode","classic_fader_bitmap_h"}) {
          const auto entry=named(name);
          int index=-1;
          if (entry) for (int i=87;i<110 && (i+1)*sizeof(WDL_VirtualIconButton_SkinConfig)<=static_cast<size_t>(std::max(0,size));++i) {
            WDL_VirtualIconButton_SkinConfig icon{};
            const auto field=base+i*sizeof(icon);
            std::memcpy(&icon,field,sizeof(icon));
            if (entry==field || entry==icon.image) { index=i; break; }
          }
          out << name << '=' << (entry ? index : -2) << ' ';
        }
        modeProbeResult=out.str();
        return true;
      }
      if (type=="button-index" || type=="scaled-index" || metadata || thumbnail) {
        char* end=nullptr;
        const auto index=std::strtol(key,&end,10);
        if (!end || *end || index<((metadata || thumbnail) ? 0 : 7) || index>=110 ||
            static_cast<size_t>(index+1)*sizeof(WDL_VirtualIconButton_SkinConfig)>static_cast<size_t>(std::max(0,size))) return true;
        WDL_VirtualIconButton_SkinConfig button{};
        std::memcpy(&button,base+index*sizeof(button),sizeof(button));
        if (thumbnail) {
          std::ostringstream out;
          out << size;
          for (auto image:{button.image,button.olimage}) {
            if (!image) {out << " 0 0 0 0 0";continue;}
            const int w=width(image),h=height(image);
            if (w<1 || h<1 || w>65536 || h>65536) return true;
            const int pw=all_pixels ? w : std::min(32,w),ph=all_pixels ? h : std::min(32,h);
            if (uint64_t(pw)*ph>1024*1024) return true;
            uint32_t digest=2166136261u;
            for (int y=0;y<ph;++y) for (int x=0;x<pw;++x)
              digest=(digest^pixel(image,x*w/pw,y*h/ph))*16777619u;
            out << ' ' << w << ' ' << h << ' ' << pw << ' ' << ph << ' ' << digest;
          }
          modeProbeResult=out.str();
          return true;
        }
        if (metadata) {
          std::ostringstream out;
          out << size << ' ' << button.image_issingle << ' ' << static_cast<int>(static_cast<unsigned char>(button.image_ltrb_used.flags));
          for (const auto value:button.image_ltrb_main) out << ' ' << value;
          for (const auto value:button.image_ltrb_ol) out << ' ' << value;
          for (auto image:{button.image,button.olimage})
            out << ' ' << (image ? width(image) : 0) << ' ' << (image ? height(image) : 0);
          modeProbeResult=out.str();
          return true;
        }
        if (!button.image) {modeProbeResult="absent"; return true;}
        const int w=width(button.image),h=height(button.image);
        if (w<1 || h<1 || w>1024 || h>1024) return true;
        uint32_t digest=2166136261u;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) digest=(digest^pixel(button.image,x,y))*16777619u;
        modeProbeResult=std::to_string(w)+" "+std::to_string(h)+" "+std::to_string(digest);
        return true;
      }
      if (all) {
        std::ostringstream out;
        out << size;
        for (int i=0;i<7 && (i+1)*sizeof(WDL_VirtualIconButton_SkinConfig)<=static_cast<size_t>(std::max(0,size));++i) {
          WDL_VirtualIconButton_SkinConfig icon{};
          std::memcpy(&icon,base+i*sizeof(icon),sizeof(icon));
          out << ' ' << (icon.image ? width(icon.image) : 0) << ' ' << (icon.image ? height(icon.image) : 0);
        }
        modeProbeResult=out.str();
        return true;
      }
      const auto entry=scale ? scaled(key,dpi) : named(key);
      if (!entry) { modeProbeResult="absent"; return true; }
      const int fields[]={0,1,2,3,4,5,6,37,38,39,46,47,87,109};
      for (const int i:fields) {
        if ((i+1)*sizeof(WDL_VirtualIconButton_SkinConfig)>static_cast<size_t>(std::max(0,size))) break;
        WDL_VirtualIconButton_SkinConfig icon{};
        const auto field=base+i*sizeof(icon);
        std::memcpy(&icon,field,sizeof(icon));
        if (!icon.image || (entry!=field && entry!=icon.image)) continue;
        const int w=width(icon.image),h=height(icon.image);
        if (w<1 || h<1 || w>65536 || h>65536) return true;
        const int pw=full ? w : std::min(32,w),ph=full ? h : std::min(32,h);
        if (uint64_t(pw)*ph>1024*1024) return true;
        uint32_t hash=2166136261u;
        for (int y=0;y<ph;++y) for (int x=0;x<pw;++x) hash=(hash^pixel(icon.image,x*w/pw,y*h/ph))*16777619u;
        modeProbeResult=std::to_string(w)+" "+std::to_string(h)+" "+std::to_string(pw)+" "+
                        std::to_string(ph)+" "+std::to_string(hash);
        return true;
      }
      modeProbeResult="present";
      return true;
    }
    if (target.rfind("probe-audit-object-text ",0)==0) {
      char kind[16]{};
      int capacity=0,undo=0;
      if (std::sscanf(target.c_str(),"probe-audit-object-text %15s %d %d",kind,&capacity,&undo)!=3 ||
          capacity<2 || capacity>32768) return true;
      const std::string_view type=kind;
      std::vector<char> output(32768);
      int status=0;
      if (type=="envname" || type=="envchunk") {
        const auto get=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int,int,bool)>(sdkFunction("GetFXEnvelope"));
        const auto track=fixtureTrack(0);
        if (!get || !track) return true;
        const auto env=get(track,0,0,true);
        if (!env) return true;
        if (type=="envname") {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,char*,int)>(sdkFunction("GetEnvelopeName"));
          if (!read) return true;
          status=read(env,output.data(),capacity);
        } else {
          const auto read=reinterpret_cast<bool(*)(TrackEnvelope*,char*,int,bool)>(sdkFunction("GetEnvelopeStateChunk"));
          if (!read) return true;
          status=read(env,output.data(),capacity,undo!=0);
        }
      } else if (type=="itemchunk") {
        const auto get=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
        const auto read=reinterpret_cast<bool(*)(MediaItem*,char*,int,bool)>(sdkFunction("GetItemStateChunk"));
        const auto track=fixtureTrack(0);
        if (!get || !read || !track) return true;
        const auto item=get(track,0);
        if (!item) return true;
        status=read(item,output.data(),capacity,undo!=0);
      } else if (type=="metadata" || type=="metadatapic") {
        const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
        const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
        const auto read=reinterpret_cast<int(*)(PCM_source*,const char*,char*,int)>(sdkFunction("GetMediaFileMetadata"));
        const bool picture=type=="metadatapic";
        static constexpr const char* keys[]={"","INFO:INAM","REAWEB:UNAVAILABLE"};
        static constexpr const char* binary_keys[]={"","ID3:APIC","ID3:GEOB","ID3:PRIV","ID3:MCDI","ID3:UFID"};
        if (!open || !destroy || !read || undo<0 || undo>=(picture ? 6 : 3)) return true;
        const auto path=request.substr(0,request.find_last_of('/'))+(picture ? "/sdk-audit-cover.wav" : "/source.wav");
        std::unique_ptr<PCM_source,decltype(destroy)> source(open(path.c_str()),destroy);
        if (!source) return true;
        status=read(source.get(),picture ? binary_keys[undo] : keys[undo],output.data(),capacity);
      } else return true;
      const auto end=std::find(output.begin(),output.end(),char(0));
      if (end-output.begin()>=capacity) { modeProbeResult="overflow"; return true; }
      uint32_t hash=2166136261u;
      for (auto it=output.begin();it!=end;++it) hash=(hash^static_cast<unsigned char>(*it))*16777619u;
      modeProbeResult=std::to_string(status)+" "+std::to_string(end-output.begin())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-host-text ",0)==0) {
      char kind[16]{}, key[64]{};
      int capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-host-text %15s %63s %d",kind,key,&capacity)!=3 ||
          capacity<2 || capacity>512) return true;
      char output[512]{};
      bool found=false;
      const std::string_view label=kind;
      if (label=="device" || label=="ini") {
        const auto read=reinterpret_cast<bool(*)(const char*,char*,int)>(
            sdkFunction(label=="device" ? "GetAudioDeviceInfo" : "get_config_var_string"));
        if (!read) return true;
        found=read(key,output,capacity);
      } else if (label=="shortcut") {
        const auto read=reinterpret_cast<bool(*)(KbdSectionInfo*,int,int,char*,int)>(sdkFunction("GetActionShortcutDesc"));
        const auto section=actionSection ? actionSection(0) : nullptr;
        if (!read || !section) return true;
        found=read(section,40029,std::atoi(key),output,capacity);
      } else return true;
      const auto end=std::find(output,output+sizeof(output),char(0));
      if (end>=output+capacity) { modeProbeResult="overflow"; return true; }
      const std::string_view text(output,end-output);
      uint32_t hash=2166136261u;
      for (unsigned char byte:text) hash=(hash^byte)*16777619u;
      modeProbeResult=std::to_string(found)+" "+std::to_string(text.size())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-owned-chunk ",0)==0) {
      const auto release=reinterpret_cast<void(*)(void*)>(sdkFunction("FreeHeapPtr"));
      const auto track=fixtureTrack(0);
      const bool version2=target.rfind("probe-audit-owned-chunk second ",0)==0;
      if (!release || !track) return true;
      char* data=nullptr;
      if (version2) {
        const auto read=reinterpret_cast<char*(*)(void*,const char*,bool)>(sdkFunction("GetSetObjectState2"));
        if (read) data=read(track,"",false);
      } else {
        const auto read=reinterpret_cast<char*(*)(void*,const char*)>(sdkFunction("GetSetObjectState"));
        if (read) data=read(track,"");
      }
      if (!data) return true;
      const std::string_view text=data;
      uint32_t hash=2166136261u;
      for (unsigned char byte:text) hash=(hash^byte)*16777619u;
      modeProbeResult=std::to_string(text.size())+" "+std::to_string(hash);
      release(data);
      return true;
    }
    if (target.rfind("probe-audit-accessor-stereo ",0)==0) {
      const auto take=fixtureTake(1);
      const auto create=reinterpret_cast<AudioAccessor*(*)(MediaItem_Take*)>(sdkFunction("CreateTakeAudioAccessor"));
      const auto destroy=reinterpret_cast<void(*)(AudioAccessor*)>(sdkFunction("DestroyAudioAccessor"));
      const auto start=reinterpret_cast<double(*)(AudioAccessor*)>(sdkFunction("GetAudioAccessorStartTime"));
      const auto read=reinterpret_cast<int(*)(AudioAccessor*,int,int,double,int,double*)>(sdkFunction("GetAudioAccessorSamples"));
      if (!take || !create || !destroy || !start || !read) return true;
      std::unique_ptr<AudioAccessor,decltype(destroy)> accessor(create(take),destroy);
      if (!accessor) return true;
      const auto time=start(accessor.get())+.125;
      const int frames=target.rfind("probe-audit-accessor-stereo wide ",0)==0 ? 70000 : 8;
      std::vector<double> samples(frames*2);
      const auto result=read(accessor.get(),48000,2,time,frames,samples.data());
      std::ostringstream out;
      out.precision(17);
      out << result << ' ' << time;
      for (size_t i=0;i<16;++i) out << ' ' << samples[i];
      if (frames>8) out << ' ' << samples[910] << ' ' << samples[911] << ' ' << samples[samples.size()-2] << ' ' << samples.back();
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-take-peaks-wide ",0)==0) {
      const auto take=fixtureTake(1);
      const auto read=reinterpret_cast<int(*)(MediaItem_Take*,double,double,int,int,int,double*)>(sdkFunction("GetMediaItemTake_Peaks"));
      if (!take || !read) return true;
      constexpr int frames=70000;
      std::vector<double> peaks(2*frames);
      int result;
      if (target.rfind("probe-audit-take-peaks-wide source ",0)==0) {
        const auto source=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
        const auto readSource=reinterpret_cast<int(*)(PCM_source*,double,double,int,int,int,double*)>(sdkFunction("PCM_Source_GetPeaks"));
        if (!source || !readSource || !source(take)) return true;
        result=readSource(source(take),48000,.125,1,frames,0,peaks.data());
      } else result=read(take,48000,1.125,1,frames,0,peaks.data());
      std::ostringstream out;
      out.precision(17);
      out << result << ' ' << peaks[0] << ' ' << peaks[1] << ' ' << peaks[frames] << ' ' << peaks[frames+1];
      modeProbeResult=out.str();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-label-fonts ",0)==0) {
      const auto load=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto color=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      if (!load || !color) return true;
      int bytes=0;
      const auto theme=static_cast<const LOGFONTA*>(load(&bytes));
      if (!theme || bytes<static_cast<int>(4*sizeof(LOGFONTA)) ||
          color(-1,0)!=reinterpret_cast<INT_PTR>(theme) || color(-2,0)!=reinterpret_cast<INT_PTR>(theme+1)) return true;
      std::ostringstream out;
      out << bytes;
      for (int index:{2,3}) {
        const auto& font=theme[index];
        out << ' ' << font.lfHeight << ' ' << font.lfWidth << ' ' << font.lfEscapement << ' ' << font.lfOrientation
            << ' ' << font.lfWeight << ' ' << int(font.lfItalic) << ' ' << int(font.lfUnderline)
            << ' ' << int(font.lfStrikeOut) << ' ' << int(font.lfCharSet) << ' ' << int(font.lfQuality);
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-theme-prefix ",0)==0) {
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetColorThemeStruct"));
      const auto color=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      if (!structure || !color) return true;
      int bytes=0;
      struct Prefix { LOGFONTA fonts[4]; int values[198]; } snapshot{};
      const auto theme=structure(&bytes);
      if (!theme || bytes<static_cast<int>(sizeof(snapshot))) return true;
      std::memcpy(&snapshot,theme,sizeof(snapshot));
      const bool matches=snapshot.values[0]==color(0,0) && snapshot.values[1]==color(1,0) &&
                         snapshot.values[2]==color(2,0) && snapshot.values[4]==color(4,0) &&
                         snapshot.values[5]==color(5,0);
      const bool arrays=target.find(" arrays ")!=std::string::npos;
      const bool midi=target.find(" midi ")!=std::string::npos;
      const bool indexed=target.find(" indexed ")!=std::string::npos;
      const bool mixer=target.find(" mixer ")!=std::string::npos;
      const bool group=target.find(" group ")!=std::string::npos;
      const bool panel=target.find(" panel ")!=std::string::npos;
      const bool ruler=target.find(" ruler ")!=std::string::npos;
      const bool extended=target.find(" appearance ")!=std::string::npos;
      const bool early=target.find(" early ")!=std::string::npos;
      std::ostringstream out;
      out << bytes << ' ' << matches;
      if (arrays) {
        for (const int i:{24,25,28,29,35,36,37}) out << ' ' << (snapshot.values[i]==color(i,0));
      }
      if (early) {
        for (const int index:{32,33,34,39,50,55,58,62,65,93,94,97,41,42,59,60,95,96})
          out << ' ' << (snapshot.values[index]!=INT32_MIN && snapshot.values[index]==color(index,INT32_MIN))
              << ' ' << snapshot.values[index];
      } else if (ruler || extended) {
        for (int index=ruler?140:153;index<(ruler?153:198);++index)
          out << ' ' << (snapshot.values[index]!=INT32_MIN && snapshot.values[index]==color(index,INT32_MIN))
              << ' ' << snapshot.values[index];
      } else if (panel) {
        bool valid=true;
        for (int index=82;index<108;++index)
          valid=valid && snapshot.values[index]!=INT32_MIN && snapshot.values[index]==color(index,INT32_MIN);
        out << ' ' << valid;
        for (const int index:{82,83,84,85,86,87,88,89,90,91,92,101,102,105,106,107})
          out << ' ' << snapshot.values[index];
      } else if (group) {
        bool valid=true;
        for (int index=108;index<140;++index)
          valid=valid && snapshot.values[index]!=INT32_MIN && snapshot.values[index]==color(index,INT32_MIN);
        out << ' ' << valid;
        for (int index=108;index<140;++index) out << ' ' << snapshot.values[index];
      } else if (mixer) {
        out << ' ' << (snapshot.values[38]==color(38,0) && snapshot.values[40]==color(40,0) &&
                       snapshot.values[61]==color(61,0));
        for (const int index:{44,45,46,47,48,49,51,52,53,54,63,64}) out << ' ' << snapshot.values[index];
      } else if (indexed) {
        for (const int i:{38,40,61,81,100,103,104})
          out << ' ' << (snapshot.values[i]==color(i,0)) << ' ' << snapshot.values[i];
      } else if (midi) {
        bool verified=true;
        for (int i=66;i<=80;++i) verified=verified && snapshot.values[i]==color(i,0);
        out << ' ' << verified;
        for (int i=66;i<=80;++i) out << ' ' << snapshot.values[i];
      } else for (int i=0;i<(arrays ? 38 : 8);++i) out << ' ' << snapshot.values[i];
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-font-index ",0)==0) {
      const auto read=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      int index=0,fallback=0;
      if (!read || std::sscanf(target.c_str(),"probe-audit-font-index %d %d",&index,&fallback)!=2 || (index!=-1 && index!=-2)) return true;
      const auto address=read(index,fallback);
      if (address==fallback) modeProbeResult=std::to_string(fallback);
      else {
        LOGFONTA font{};
        SIZE_T copied=0;
        if (!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),&font,sizeof(font),&copied) || copied!=sizeof(font)) return true;
        std::ostringstream out;
        out << font.lfHeight << ' ' << font.lfWidth << ' ' << font.lfEscapement << ' ' << font.lfOrientation << ' ' << font.lfWeight
            << ' ' << +font.lfItalic << ' ' << +font.lfUnderline << ' ' << +font.lfStrikeOut << ' ' << +font.lfCharSet
            << ' ' << +font.lfOutPrecision << ' ' << +font.lfClipPrecision << ' ' << +font.lfQuality << ' ' << +font.lfPitchAndFamily;
        for (const auto ch:font.lfFaceName) {
          if (!ch) break;
          out << ' ' << static_cast<unsigned>(static_cast<unsigned char>(ch));
        }
        modeProbeResult=out.str();
      }
      return true;
    }
#endif
    if (target.rfind("probe-audit-color-index ",0)==0) {
      const auto read=reinterpret_cast<INT_PTR(*)(int,int)>(sdkFunction("GetColorTheme"));
      int index=-1,fallback=0;
      if (read && std::sscanf(target.c_str(),"probe-audit-color-index %d %d",&index,&fallback)==2 && index>=0)
        modeProbeResult=std::to_string(read(index,fallback));
      return true;
    }
    if (target.rfind("probe-audit-text-format ",0)==0) {
      char kind[16]{};
      int mode=-1;
      int capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-text-format %15s %d %d",kind,&capacity,&mode)<2 || capacity<2 || capacity>128)
        return true;
      const std::string_view label=kind;
      char buffer[256]{};
      if (label=="envelope") {
        const auto envelope=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int,int,bool)>(sdkFunction("GetFXEnvelope"));
        const auto format=reinterpret_cast<void(*)(TrackEnvelope*,double,char*,int)>(sdkFunction("Envelope_FormatValue"));
        const auto track=fixtureTrack(0);
        if (!envelope || !format || !track) return true;
        const auto env=envelope(track,0,0,true);
        if (!env) return true;
        format(env,.375,buffer,capacity);
      } else if (label=="time") {
        const auto format=reinterpret_cast<void(*)(double,char*,int)>(sdkFunction("format_timestr"));
        if (!format) return true;
        format(3661.375,buffer,capacity);
      } else if (label=="length") {
        const auto format=reinterpret_cast<void(*)(double,char*,int,double,int)>(sdkFunction("format_timestr_len"));
        if (!format || mode< -1 || mode>5) return true;
        format(3.25,buffer,capacity,2.125,mode);
      } else if (label=="position") {
        const auto format=reinterpret_cast<void(*)(double,char*,int,int)>(sdkFunction("format_timestr_pos"));
        if (!format || mode< -1 || mode>5) return true;
        format(61.375,buffer,capacity,mode);
      } else return true;
      const auto terminator=std::find(buffer,buffer+sizeof(buffer),char(0));
      modeProbeResult=terminator>=buffer+capacity ? "overflow" :
        std::to_string(terminator-buffer)+" "+std::string(buffer,terminator);
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-font-matrix ",0)==0) {
      const bool combine=target.rfind("probe-audit-font-matrix combine ",0)==0;
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto make=reinterpret_cast<LICE_IFont*(*)()>(sdkFunction("LICE_CreateFont"));
      const auto freeFont=reinterpret_cast<void(*)(LICE_IFont*)>(sdkFunction("LICE__DestroyFont"));
      const auto set=reinterpret_cast<void(*)(LICE_IFont*,HFONT,int)>(sdkFunction("LICE__SetFromHFont"));
      const auto color=reinterpret_cast<uint32_t(*)(LICE_IFont*,uint32_t)>(sdkFunction("LICE__SetTextColor"));
      const auto mix=reinterpret_cast<void(*)(LICE_IFont*,int,float)>(sdkFunction("LICE__SetTextCombineMode"));
      const auto draw=reinterpret_cast<int(*)(LICE_IFont*,LICE_IBitmap*,const char*,int,RECT*,unsigned)>(sdkFunction("LICE__DrawText"));
      if (!create || !destroy || !clear || !make || !freeFont || !set || !color || !mix || !draw) return true;
      std::unique_ptr<LICE_IFont,decltype(freeFont)> font(make(),freeFont);
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> pixels(create(0,64,36),destroy), scaled(create(1,64,36),destroy);
      if (!font || !pixels || !scaled) return true;
      int scale=384;
      if (!scaled->Extended(LICE_EXT_SET_SCALING,&scale)) return true;
      LOGFONTW spec{};
      spec.lfHeight=-14;
      spec.lfWeight=FW_NORMAL;
      std::copy_n(L"Arial",6,spec.lfFaceName);
      const auto native=CreateFontIndirectW(&spec);
      if (!native) return true;
      set(font.get(),native,512);
      color(font.get(),0x8040dd80u);
      constexpr uint32_t background=0xff102030u;
      const char* text="A\xc3\xa9 SDK & mix";
      std::ostringstream out;
      out << '[';
      bool first=true;
      const auto run=[&](int storage,int count,unsigned flags,int mode,float alpha) {
        auto* bitmap=storage<0 ? nullptr : storage==1 ? scaled.get() : pixels.get();
        if (bitmap) clear(bitmap,background);
        mix(font.get(),mode,alpha);
        RECT rect{2,3,39,26};
        const int height=draw(font.get(),bitmap,text,count,&rect,flags);
        uint32_t digest=2166136261u;
        int changed=0;
        if (bitmap && bitmap->getBits()) {
          const int width=storage==1 ? 96 : 64, rows=storage==1 ? 54 : 36;
          for (int y=0;y<rows;++y) {
            const auto row=bitmap->getBits()+(bitmap->isFlipped()?rows-1-y:y)*bitmap->getRowSpan();
            for (int x=0;x<width;++x) {
              digest=(digest^row[x])*16777619u;
              changed+=row[x]!=background;
            }
          }
        }
        if (!first) out << ',';
        first=false;
        out << '[' << height << ",[" << rect.left << ',' << rect.top << ',' << rect.right << ',' << rect.bottom
            << "]," << digest << ',' << changed << ']';
      };
      if (combine) {
        for (const int flags:{0,0x100,0x10000,0x20000,0x30100})
          for (int mode=0;mode<6;++mode) run(flags&0x20000 ? 1 : 0,-1,0x40000020u,mode|flags,.5f);
        run(0,-1,32,0,0.0f);
        run(0,-1,32,0,1.0f);
      } else {
        run(0,0,0,0,1);
        run(0,3,0,0,1);
        run(0,-1,32,0,1);
        run(0,-1,0x101,0,1);
        run(0,-1,0x224,0,1);
        run(0,-1,0x8020,0,1);
        run(0,-1,0xc0000020u,0,1);
        run(1,-1,32,0,1);
        run(-1,-1,0x410,0,1);
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }
#endif

    if (target.rfind("probe-audit-editor-takes ",0)==0) {
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto list=reinterpret_cast<MediaItem_Take*(*)(HWND,int,bool)>(sdkFunction("MIDIEditor_EnumTakes"));
      const auto guid=reinterpret_cast<bool(*)(MediaItem_Take*,const char*,char*,bool)>(sdkFunction("GetSetMediaItemTakeInfo_String"));
      int index=0, editable=0;
      if (!active || !list || !guid || std::sscanf(target.c_str(),"probe-audit-editor-takes %d %d",&index,&editable)!=2)
        return true;
      const auto editor=active();
      if (!editor) return true;
      const auto take=list(editor,index,editable!=0);
      char value[64]{};
      if (take) guid(take,"GUID",value,false);
      modeProbeResult=take ? value : "null";
      return true;
    }

    if (target.rfind("probe-audit-explorer-outputs ",0)==0) {
      unsigned mask=0;
      int capacity=0;
      if (std::sscanf(target.c_str(),"probe-audit-explorer-outputs %u %d",&mask,&capacity)!=2 ||
          mask>511 || capacity<1 || capacity>1024) return true;
      const auto read=reinterpret_cast<bool(*)(char*,int,int*,double*,double*,double*,double*,double*,double*,char*,int)>(
        sdkFunction("MediaExplorerGetLastPlayedFileInfo"));
      if (!read) return true;
      char filename[1024]{},extra[1024]{};
      int mode=0;
      std::array<double,6> values{};
      const auto output=[&](unsigned index,auto* ptr) { return mask&(1u<<index) ? nullptr : ptr; };
      const bool status=read(output(0,filename),mask&1 ? 0 : capacity,output(1,&mode),
        output(2,&values[0]),output(3,&values[1]),output(4,&values[2]),output(5,&values[3]),
        output(6,&values[4]),output(7,&values[5]),output(8,extra),mask&256 ? 0 : capacity);
      std::ostringstream result;
      result.precision(17);
      result << '[' << status;
      if (!(mask&1)) result << ',' << std::quoted(filename);
      if (!(mask&2)) result << ',' << mode;
      for (unsigned i=0;i<values.size();++i) if (!(mask&(4u<<i))) result << ',' << values[i];
      if (!(mask&256)) result << ',' << std::quoted(extra);
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-audit-resampler-modes ",0)==0) {
      const auto make=reinterpret_cast<REAPER_Resample_Interface*(*)()>(sdkFunction("Resampler_Create"));
      const auto modes=reinterpret_cast<const char*(*)(int)>(sdkFunction("Resample_EnumModes"));
      int mode=0;
      if (!make || !modes || std::sscanf(target.c_str(),"probe-audit-resampler-modes %d",&mode)!=1 || !modes(mode))
        return true;
      std::unique_ptr<REAPER_Resample_Interface> dsp(make());
      if (!dsp) return true;
      dsp->SetRates(48000,32000);
      const int selected=dsp->Extended(RESAMPLE_EXT_SETRSMODE,reinterpret_cast<void*>(static_cast<intptr_t>(mode)),nullptr,nullptr);
      std::ostringstream result;
      result << '[' << selected;
      for (int block=0;block<2;++block) {
        ReaSample* buffer=nullptr;
        const int frames=dsp->ResamplePrepare(96,2,&buffer);
        if (!buffer || frames<1 || frames>8192) return true;
        for (int i=0;i<frames*2;++i) buffer[i]=((i+(i&1)*17+block*381)%127-63)/128.0;
        std::array<ReaSample,192> output{};
        const int read=dsp->ResampleOut(output.data(),frames,96,2);
        if (read<0 || read>96) return true;
        uint32_t digest=2166136261u;
        for (int i=0;i<read*2;++i)
          digest=(digest^static_cast<uint32_t>(std::llround(output[i]*1e8)))*16777619u;
        result << ",[" << frames << ',' << read << ',' << digest << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-encoder-dialog ",0)==0) {
      char tag[5]{};
      if (std::sscanf(target.c_str(),"probe-audit-encoder-dialog %4s",tag)!=1 || std::strlen(tag)!=4)
        return true;
      const auto open=reinterpret_cast<HWND(*)(const char*,int,HWND)>(sdkFunction("PCM_Sink_ShowConfig"));
      if (!open || !mainWindow) return true;
      const auto parent=mainWindow();
      const auto dialog=open(tag,4,parent);
      if (!dialog) {modeProbeResult="null";return true;}
      int size=0;
      SendMessageW(dialog,WM_USER+1024,reinterpret_cast<WPARAM>(&size),0);
      if (size<4 || size>8192) {DestroyWindow(dialog);return true;}
      std::array<unsigned char,8192> bytes{};
      SendMessageW(dialog,WM_USER+1024,0,reinterpret_cast<LPARAM>(bytes.data()));
      DestroyWindow(dialog);
      std::ostringstream result;
      result << '[' << int(bytes[0]);
      for (int i=1;i<size;++i) result << ',' << int(bytes[i]);
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
#endif

    if (target.rfind("probe-audit-encoder-extension-edge ",0)==0) {
      const auto extension=reinterpret_cast<const char*(*)(const char*,int)>(sdkFunction("PCM_Sink_GetExtension"));
      if (!extension) return true;
      const auto kind=command.substr(sizeof("probe-audit-encoder-extension-edge ")-1);
      const char zero[4]{};
      const char* output=kind=="empty" ? extension(nullptr,0) : kind=="short" ? extension(zero,3) :
        kind=="zero" ? extension(zero,4) : kind=="unknown" ? extension("zzzz",4) :
        extension(kind.data(),static_cast<int>(kind.size()));
      std::ostringstream result;
      if (output) result << std::quoted(output); else result << "null";
      modeProbeResult=result.str();
      return true;
    }

#ifdef _WIN32
    if (command.rfind("probe-audit-midi-prefs ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-midi-prefs ")-1);
      if (action.rfind("view-",0)==0) {
        const auto open=reinterpret_cast<void(*)(int,const char*)>(sdkFunction("ViewPrefs"));
        if (!open) return true;
        const char* labels=action=="view-input"?"MIDI Inputs":action=="view-output"?"MIDI Outputs":"MIDI Devices";
        open(0,labels);
        modeProbeResult="open";
        return true;
      }
      std::vector<HWND> dialogs;
      EnumWindows([](HWND wnd,LPARAM data)->BOOL {
        DWORD pid=0;
        GetWindowThreadProcessId(wnd,&pid);
        if (pid!=GetCurrentProcessId() || !IsWindowVisible(wnd)) return TRUE;
        char caption[128]{},kind[32]{};
        GetWindowTextA(wnd,caption,sizeof(caption));
        GetClassNameA(wnd,kind,sizeof(kind));
        if (std::strcmp(kind,"#32770")==0 &&
            (std::strstr(caption,"Preferences") || std::strstr(caption,"Configure MIDI")))
          reinterpret_cast<std::vector<HWND>*>(data)->push_back(wnd);
        return TRUE;
      },reinterpret_cast<LPARAM>(&dialogs));
      if (action=="close") {
        for (auto dialog:dialogs) PostMessageW(dialog,WM_CLOSE,0,0);
        modeProbeResult="closed";
        return true;
      }
      struct Control { HWND window; std::string klass,text; };
      std::vector<Control> controls;
      for (auto dialog:dialogs)
        EnumChildWindows(dialog,[](HWND wnd,LPARAM data)->BOOL {
          if (!IsWindowVisible(wnd)) return TRUE;
          char klass[64]{},title[256]{};
          GetClassNameA(wnd,klass,sizeof(klass));
          GetWindowTextA(wnd,title,sizeof(title));
          reinterpret_cast<std::vector<Control>*>(data)->push_back({wnd,klass,title});
          return TRUE;
        },reinterpret_cast<LPARAM>(&controls));
      if (action=="navigate-input" || action=="navigate-output") {
        const bool input=action=="navigate-input";
        for (const auto& control:controls) if (control.klass=="SysTreeView32") {
          HTREEITEM match=nullptr,shared=nullptr;
          std::string names;
          const auto walk=[&](const auto& self,HTREEITEM item)->void {
            for (;item;item=TreeView_GetNextSibling(control.window,item)) {
              char text[128]{};
              TVITEMA entry{};
              entry.mask=TVIF_TEXT;
              entry.hItem=item;
              entry.pszText=text;
              entry.cchTextMax=sizeof(text);
              SendMessageA(control.window,TVM_GETITEMA,0,reinterpret_cast<LPARAM>(&entry));
              names+=std::string(text)+"|";
              const std::string_view label(text);
              if (label==(input?"MIDI Inputs":"MIDI Outputs")) match=item;
              if (label=="MIDI Devices") shared=item;
              self(self,TreeView_GetChild(control.window,item));
            }
          };
          walk(walk,TreeView_GetRoot(control.window));
          if (!match) match=shared;
          if (match && TreeView_SelectItem(control.window,match)) {modeProbeResult="selected";return true;}
          modeProbeResult=names.empty()?"no-midi-page":names;
          return true;
        }
        modeProbeResult="no-tree";
        return true;
      }
      if (action.rfind("device ",0)==0) {
        const auto device=action.substr(sizeof("device ")-1);
        for (const auto& control:controls) if (control.klass=="SysListView32") {
          for (int i=0,count=ListView_GetItemCount(control.window);i<count;++i) {
            bool matched=false;
            for (int col=0;col<4;++col) {
              char text[256]{};
              LVITEMA entry{};
              entry.iSubItem=col; entry.pszText=text; entry.cchTextMax=sizeof(text);
              SendMessageA(control.window,LVM_GETITEMTEXTA,i,reinterpret_cast<LPARAM>(&entry));
              if (device==text) {matched=true;break;}
            }
            if (!matched) continue;
            ListView_EnsureVisible(control.window,i,FALSE);
            RECT rect{};
            if (!ListView_GetItemRect(control.window,i,&rect,LVIR_BOUNDS)) continue;
            const auto xy=MAKELPARAM(rect.left+10,(rect.top+rect.bottom)/2);
            PostMessageW(control.window,WM_LBUTTONDOWN,MK_LBUTTON,xy);
            PostMessageW(control.window,WM_LBUTTONUP,0,xy);
            PostMessageW(control.window,WM_LBUTTONDBLCLK,MK_LBUTTON,xy);
            PostMessageW(control.window,WM_LBUTTONUP,0,xy);
            modeProbeResult="opening";
            return true;
          }
        }
        modeProbeResult="device-not-found";
        return true;
      }
      if (action=="alias-input" || action=="alias-output") {
        for (const auto dialog:dialogs) {
          char title[160]{};
          GetWindowTextA(dialog,title,sizeof(title));
          if (!std::strstr(title,"MIDI")) continue;
          for (const auto& control:controls) {
            if (control.klass!="Edit" || !IsChild(dialog,control.window) ||
                !IsWindowEnabled(control.window) || (GetWindowLongPtr(control.window,GWL_STYLE)&ES_READONLY)) continue;
            const auto value=action=="alias-input" ? L"SDK Audit Input Alias" : L"SDK Audit Output Alias";
            SetWindowTextW(control.window,value);
            const auto ok=GetDlgItem(dialog,IDOK);
            if (!ok) break;
            PostMessageW(ok,BM_CLICK,0,0);
            modeProbeResult="committed";
            return true;
          }
        }
        modeProbeResult="no-alias-dialog";
        return true;
      }
      if (action=="apply") {
        for (const auto dialog:dialogs) {
          char title[160]{};
          GetWindowTextA(dialog,title,sizeof(title));
          if (!std::strstr(title,"Preferences")) continue;
          const auto ok=GetDlgItem(dialog,IDOK);
          if (ok) PostMessageW(ok,BM_CLICK,0,0);
        }
        modeProbeResult="applied";
        return true;
      }

      if (action=="inspect") {
        std::ostringstream out;
        for (const auto& control:controls) {
          if (control.klass=="Static" || control.klass=="Button" || control.klass=="Edit" || control.klass=="SysListView32")
            out << control.klass << ':' << GetDlgCtrlID(control.window) << ':' << control.text << '|';
          if (control.klass=="SysListView32") {
            const int count=ListView_GetItemCount(control.window);
            for (int i=0;i<std::min(count,32);++i) {
              char listText[128]{};
              LVITEMA entry{};
              entry.iSubItem=0;
              entry.pszText=listText;
              entry.cchTextMax=sizeof(listText);
              SendMessageA(control.window,LVM_GETITEMTEXTA,i,reinterpret_cast<LPARAM>(&entry));
              out << i << '=' << listText << '|';
            }
          }
        }
        modeProbeResult=out.str();
        if (modeProbeResult.empty()) modeProbeResult="no-controls";
        return true;
      }
      return true;
    }
#endif

    if (target.rfind("probe-audit-take-spectrum-field ",0)==0) {
      char key[96]{};
      if (std::sscanf(target.c_str(),"probe-audit-take-spectrum-field %95s",key)!=1) return true;
      const auto take=fixtureTake(1);
      const auto read=reinterpret_cast<void*(*)(MediaItem_Take*,const char*,void*)>(sdkFunction("GetSetMediaItemTakeInfo"));
      if (!take || !read) return true;
      const auto value=read(take,key,nullptr);
      if (!value) {modeProbeResult="0";return true;}
      std::ostringstream out;
      out.precision(17);
      if (key[0]=='F') out << *static_cast<float*>(value);
      else if (key[0]=='I') out << *static_cast<int*>(value);
      else return true;
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-send-envelope ",0)==0) {
      const auto owner=fixtureTrack(0);
      const auto read=reinterpret_cast<void*(*)(MediaTrack*,int,int,const char*,void*)>(sdkFunction("GetSetTrackSendInfo"));
      const auto named=reinterpret_cast<bool(*)(TrackEnvelope*,const char*,char*,bool)>(
        sdkFunction("GetSetEnvelopeInfo_String"));
      char key[64]{};
      if (!owner || !read || !named || std::sscanf(target.c_str(),"probe-audit-send-envelope %63s",key)!=1) return true;
      if (std::strcmp(key,"end")==0) {
        modeProbeResult=read(owner,0,99,"I_DSTCHAN",nullptr) ? "present" : "null";
        return true;
      }
      const auto envelope=static_cast<TrackEnvelope*>(read(owner,0,0,key,nullptr));
      char guid[64]{};
      if (envelope) named(envelope,"GUID",guid,false);
      modeProbeResult=*guid ? guid : "null";
      return true;
    }

    if (target.rfind("probe-audit-item-lane ",0)==0) {
      const auto count=reinterpret_cast<int(*)(MediaTrack*)>(sdkFunction("CountTrackMediaItems"));
      const auto at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      const auto read=reinterpret_cast<void*(*)(MediaItem*,const char*,void*)>(sdkFunction("GetSetMediaItemInfo"));
      const auto owner=fixtureTrack(1);
      const int size=count && owner ? count(owner) : 0;
      if (!read || !at || size<1) return true;
      const auto item=at(owner,size-1);
      const auto value=[&](const char* key,auto fallback) {
        const auto p=static_cast<decltype(fallback)*>(read(item,key,nullptr));
        return p ? int(*p) : int(fallback);
      };
      std::ostringstream out;
      out << '[' << value("I_FIXEDLANE",-999) << ',' << value("C_LANEPLAYS",static_cast<signed char>(-127)) <<
             ',' << value("C_MUTE_SOLO",static_cast<signed char>(-127)) << ',' << value("B_MUTE_ACTUAL",false) <<
             ',' << value("B_MUTE",false) << ',' << value("B_FIXEDLANE_HIDDEN",false) << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-peak-file ",0)==0) {
      char name[32]{};
      int rate=0,channels=0;
      if (std::sscanf(target.c_str(),"probe-audit-peak-file %31s %d %d",name,&rate,&channels)!=3 ||
          channels<1 || channels>2 || rate<8000 || rate>192000) return true;
      const auto open=reinterpret_cast<REAPER_PeakGet_Interface*(*)(const char*,int,int)>(sdkFunction("PeakGet_Create"));
      if (!open) return true;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+name;
      const std::unique_ptr<REAPER_PeakGet_Interface> reader(open(path.c_str(),rate,channels));
      if (!reader) { modeProbeResult="null"; return true; }
      PCM_source_peaktransfer_t block{};
      ReaSample highs[8]{},lows[8]{};
      block.peaks=highs;
      block.peaks_minvals=lows;
      block.nchpeaks=channels;
      block.samplerate=rate;
      block.peakrate=20;
      block.numpeak_points=4;
      reader->GetPeakInfo(&block);
      if (block.peaks_out<0 || block.peaks_out>4) return true;
      std::ostringstream out;
      out.precision(17);
      out << '[' << reader->GetMaxPeakRes() << ',' << block.peaks_out;
      for (int i=0;i<block.peaks_out*channels;++i) out << ',' << highs[i];
      out << ']';
      modeProbeResult=out.str();
      return true;
    }

    if (target.rfind("probe-audit-stuff-output ",0)==0) {
      const auto stuff=reinterpret_cast<void(*)(int,int,int,int)>(sdkFunction("StuffMIDIMessage"));
      int output=0;
      if (!stuff || std::sscanf(target.c_str(),"probe-audit-stuff-output %d",&output)!=1 || output<0 || output>=32)
        return true;
      stuff(16+output,0x9e,71,91);
      stuff(16+output,0x8e,71,0);
      modeProbeResult="sent";
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-stock-popup ",0)==0) {
      char menu[24]{};
      int first=0,second=0;
      if (std::sscanf(target.c_str(),"probe-audit-stock-popup %23s %d %d",menu,&first,&second)!=3 || !mainWindow)
        return true;
      const auto popup=reinterpret_cast<void(*)(const char*,int,int,HWND,void*,int,int)>(sdkFunction("ShowPopupMenu"));
      if (!popup) return true;
      const std::string_view name(menu);
      auto context=name.rfind("track_",0)==0 ? static_cast<void*>(fixtureTrack(0)) : nullptr;
      popup(menu,100,120,mainWindow(),context,first,second);
      modeProbeResult="returned";
      return true;
    }

    if (command.rfind("probe-audit-prompt-section ",0)==0) {
      const auto operation=command.substr(sizeof("probe-audit-prompt-section ")-1);
      using Prompt=int(*)(int,int,int);
      const auto prompt=reinterpret_cast<Prompt>(sdkFunction("PromptForAction"));
      if (!prompt) return true;
      if (operation=="pick") {
        struct Dialog {HWND window=nullptr; std::string buttons;};
        Dialog found;
        EnumWindows([](HWND window,LPARAM value)->BOOL {
          DWORD process=0;
          GetWindowThreadProcessId(window,&process);
          if (process!=GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
          char title[256]{},kind[32]{};
          GetWindowTextA(window,title,sizeof(title));
          GetClassNameA(window,kind,sizeof(kind));
          if (std::strcmp(kind,"#32770")==0 && (std::strstr(title,"Actions") || std::strstr(title,"action"))) {
            reinterpret_cast<Dialog*>(value)->window=window;
            return FALSE;
          }
          return TRUE;
        },reinterpret_cast<LPARAM>(&found));
        if (!found.window) { modeProbeResult="no-dialog";return true; }
        EnumChildWindows(found.window,[](HWND control,LPARAM value)->BOOL {
          char title[128]{},kind[32]{};
          GetWindowTextA(control,title,sizeof(title));
          GetClassNameA(control,kind,sizeof(kind));
          if (std::strcmp(kind,"Button") || !IsWindowVisible(control)) return TRUE;
          auto& result=*reinterpret_cast<Dialog*>(value);
          result.buttons+=std::string(title)+"|";
          if (IsWindowEnabled(control) && std::strcmp(title,"Cancel") &&
              (std::strcmp(title,"Select")==0 || GetDlgCtrlID(control)==IDOK)) {
            PostMessageW(control,BM_CLICK,0,0);
            result.buttons="selected";
            return FALSE;
          }
          return TRUE;
        },reinterpret_cast<LPARAM>(&found));
        modeProbeResult=found.buttons.empty()?"no-buttons":found.buttons;
      } else {
        const int mode=operation=="open" ? 1 : operation=="poll" ? 0 : -1;
        modeProbeResult=std::to_string(prompt(mode,mode==1 ? 40954 : 0,32060));
      }
      return true;
    }
#endif
    if (target.rfind("probe-audit-null-take-source ",0)==0) {
      const auto addItem=reinterpret_cast<MediaItem*(*)(MediaTrack*)>(sdkFunction("AddMediaItemToTrack"));
      const auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      const auto addTake=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("AddTakeToMediaItem"));
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto set=reinterpret_cast<bool(*)(MediaItem_Take*,PCM_source*)>(sdkFunction("SetMediaItemTake_Source"));
      const auto track=fixtureTrack(1);
      if (!addItem || !remove || !addTake || !get || !set || !track) return true;
      auto item=addItem(track);
      auto take=item ? addTake(item) : nullptr;
      if (!take) {if (item) remove(track,item); return true;}
      const auto previous=get(take);
      const bool status=set(take,nullptr);
      const auto next=get(take);
      modeProbeResult="["+std::to_string(status)+","+std::to_string(previous==next)+","+std::to_string(next!=nullptr)+"]";
      remove(track,item);
      return true;
    }

    if (target.rfind("probe-audit-track-field ",0)==0) {
      char key[96]{};
      if (std::sscanf(target.c_str(),"probe-audit-track-field %95s",key)!=1) return true;
      const auto read=reinterpret_cast<void*(*)(MediaTrack*,const char*,void*)>(sdkFunction("GetSetMediaTrackInfo"));
      const auto envelope=reinterpret_cast<bool(*)(TrackEnvelope*,const char*,char*,bool)>(
        sdkFunction("GetSetEnvelopeInfo_String"));
      const auto track=fixtureTrack(0);
      if (!track || !read || !envelope) return true;
      auto* value=read(track,key,nullptr);
      if (!value) {modeProbeResult="null";return true;}
      const std::string_view field(key);
      std::ostringstream out;
      out.precision(17);
      if (field.rfind("P_ENV:",0)==0) {
        char guid[64]{};
        if (!envelope(static_cast<TrackEnvelope*>(value),"GUID",guid,false)) return true;
        out << std::quoted(guid);
      } else if (key[0]=='P') out << std::quoted(static_cast<const char*>(value));
      else if (key[0]=='D') out << *static_cast<double*>(value);
      else if (key[0]=='F') out << *static_cast<float*>(value);
      else if (key[0]=='I') out << *static_cast<int*>(value);
      else if (key[0]=='C') out << static_cast<int>(*static_cast<signed char*>(value));
      else if (key[0]=='B') out << int(*static_cast<bool*>(value));
      else return true;
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-ruler-actions ",0)==0) {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      if (!section || !enumerate) return true;
      const auto group=section(0);
      if (!group) return true;
      std::ostringstream out;
      out << '[';
      bool comma=false;
      for (int i=0;;++i) {
        const char* name=nullptr;
        const auto action=enumerate(group,i,&name);
        if (action<=0) break;
        if (!name) continue;
        std::string key(name);
        std::transform(key.begin(),key.end(),key.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (key.find("lane")==key.npos || (key.find("add")==key.npos && key.find("insert")==key.npos) ||
            (key.find("ruler")==key.npos && key.find("marker")==key.npos && key.find("region")==key.npos)) continue;
        if (comma) out << ',';
        out << '[' << action << ',' << std::quoted(name) << ']';
        comma=true;
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }

    if (target.rfind("probe-audit-disk-error ",0)==0) {
      int sentinel=0;
      if (std::sscanf(target.c_str(),"probe-audit-disk-error %d",&sentinel)!=1 ||
          (sentinel!=-101010110 && sentinel!=-101010111)) return true;
      const auto update=reinterpret_cast<void(*)(int,int)>(sdkFunction("update_disk_counters"));
      const auto state=reinterpret_cast<int(*)()>(sdkFunction("GetPlayState"));
      if (!update || !state || !(state()&4)) {modeProbeResult="inactive";return true;}
      update(0,sentinel);
      modeProbeResult="reported";
      return true;
    }

    if (target.rfind("probe-audit-project-string ",0)==0 || target.rfind("probe-audit-project-write ",0)==0) {
      const bool write=target.rfind("probe-audit-project-write ",0)==0;
      char key[120]{},input[120]{};
      const auto fields=target.c_str()+(write ? sizeof("probe-audit-project-write ") : sizeof("probe-audit-project-string "))-1;
      if (std::sscanf(fields,"%119s %119s",key,input)!=2) return true;
      const auto read=reinterpret_cast<bool(*)(ReaProject*,const char*,char*,bool)>(sdkFunction("GetSetProjectInfo_String"));
      if (!read) return true;
      std::vector<char> value(262144);
      if (std::strcmp(input,"-")) std::memcpy(value.data(),input,std::strlen(input));
      const bool status=read(nullptr,key,value.data(),write);
      const auto end=std::find(value.begin(),value.end(),'\0');
      if (end==value.end()) return true;
      const std::string_view result(value.data(),end-value.begin());
      if (!write && std::strcmp(key,"RENDER_TARGETS")==0) {
        const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
        const auto add=reinterpret_cast<int(*)(char**,int*)>(sdkFunction("realloc_cmd_register_buf"));
        const auto clear=reinterpret_cast<void(*)(int)>(sdkFunction("realloc_cmd_clear"));
        if (!project || !add || !clear) return true;
        std::vector<char> initial(65536);
        char* registered=initial.data();
        int capacity=static_cast<int>(initial.size());
        const int token=add(&registered,&capacity);
        if (token<0) return true;
        const bool registered_status=read(project(-1,nullptr,0),key,registered,false);
        std::string contents;
        if (registered && capacity>0 && capacity<=262144) contents.assign(registered,std::find(registered,registered+capacity,'\0'));
        clear(token);
        std::ostringstream out;
        out << '[' << int(registered_status) << ',' << std::quoted(contents) << ',' << std::quoted(std::string(result)) << ']';
        modeProbeResult=out.str();
        return true;
      }
      uint32_t digest=2166136261u;
      for (const unsigned char c:result) digest=(digest^c)*16777619u;
      modeProbeResult=std::to_string(status)+" "+std::to_string(result.size())+" "+std::to_string(digest);
      return true;
    }

    if (target.rfind("probe-audit-midi-export-config ",0)==0) {
      char mode[12]{},selected[5]{};
      if (std::sscanf(target.c_str(),"probe-audit-midi-export-config %11s %4s",mode,selected)<1 ||
          (std::strcmp(mode,"call") && std::strcmp(mode,"run"))) return true;
      const auto enumerate=reinterpret_cast<unsigned int(*)(int,const char**)>(sdkFunction("PCM_Sink_Enum"));
      const auto create=reinterpret_cast<PCM_sink*(*)(const char*,const char*,int,double,int)>(sdkFunction("PCM_Sink_CreateMIDIFile"));
      const auto createEx=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,double,int)>(sdkFunction("PCM_Sink_CreateMIDIFileEx"));
      const auto newEvents=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
      const auto freeEvents=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
      const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      if (!enumerate || !create || !createEx || !newEvents || !freeEvents || !project) return true;
      unsigned int tag=0;
      for (int i=0;i<128;++i) {
        const char* description=nullptr;
        const auto type=enumerate(i,&description);
        if (!type) break;
        if (description && std::strstr(description,"MIDI")) {tag=type;break;}
      }
      if (std::strlen(selected)==4) std::memcpy(&tag,selected,4);
      if (!tag) {modeProbeResult="no-midi-tag";return true;}
      unsigned char config[4]{};
      std::memcpy(config,&tag,sizeof(config));
      const auto directory=request.substr(0,request.find_last_of("/\\")+1);
      std::unique_ptr<MIDI_eventlist,decltype(freeEvents)> events(newEvents(),freeEvents);
      if (!events) return true;
      MIDI_event_t on{4800,3,{0x92,71,106}},off{12000,3,{0x82,71,7}};
      events->AddItem(&on);
      events->AddItem(&off);
      const auto other=project(1,nullptr,0);
      std::ostringstream out;
      out << "[[" << int(config[0]) << ',' << int(config[1]) << ',' << int(config[2]) << ',' << int(config[3]) << ']';
      for (int variant:{0,1,2}) {
        const auto name=std::string("sdk-039-native-midi-")+mode+"-"+selected+"-"+std::to_string(variant)+".mid";
        const auto file=directory+name;
        const auto data=reinterpret_cast<const char*>(config);
        const auto owner=variant==2 ? other : project(-1,nullptr,0);
        const std::unique_ptr<PCM_sink> sink(variant==0 ? create(file.c_str(),data,4,111.,672) :
          owner ? createEx(owner,file.c_str(),data,4,111.,672) : nullptr);
        if (sink) sink->WriteMIDI(events.get(),24000,48000);
        out << ",[" << (sink ? 1 : 0) << ',' << std::quoted(name) << ']';
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-insert-flags ",0)==0) {
      int mode=0;
      double start=0,end=0,pitch=0;
      if (std::sscanf(target.c_str(),"probe-audit-insert-flags %d %lf %lf %lf",&mode,&start,&end,&pitch)!=4)
        return true;
      const auto insert=reinterpret_cast<int(*)(const char*,int,double,double,double)>(sdkFunction("InsertMediaSection"));
      const auto count=reinterpret_cast<int(*)(MediaTrack*)>(sdkFunction("CountTrackMediaItems"));
      const auto at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      const auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto itemValue=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
      const auto takeValue=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
      const auto drop=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      const auto dst=fixtureTrack(1);
      if (!insert || !count || !at || !active || !getSource || !itemValue || !takeValue || !drop || !dst || count(dst)!=0)
        return true;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"source.wav";
      const int status=insert(path.c_str(),mode,start,end,pitch);
      std::ostringstream out;
      out.precision(17);
      const int items=count(dst);
      out << '[' << status << ',' << items;
      if (items==1) {
        const auto item=at(dst,0);
        const auto take=active(item);
        const auto source=take ? getSource(take) : nullptr;
        out << ',' << itemValue(item,"D_LENGTH") << ',' << itemValue(item,"B_LOOPSRC") <<
               ',' << (take ? takeValue(take,"D_STARTOFFS") : 0.) <<
               ',' << (take ? takeValue(take,"D_PITCH") : 0.) <<
               ',' << std::quoted(source && source->GetType() ? source->GetType() : "");
        drop(dst,item);
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }

#ifdef _WIN32
    if (command.rfind("probe-audit-customize-menu ",0)==0) {
      const auto mode=command.substr(sizeof("probe-audit-customize-menu ")-1);
      if (mode=="open") {
        const auto get=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
        const auto main=get ? get() : nullptr;
        const auto action=main ? customizeMenuCommand(GetMenu(main)) : 0;
        if (action && PostMessageW(main,WM_COMMAND,action,0)) modeProbeResult="opened";
        else modeProbeResult="no-action";
        return true;
      }
      HWND dialog=nullptr;
      EnumWindows([](HWND window,LPARAM found)->BOOL {
        DWORD process=0;
        GetWindowThreadProcessId(window,&process);
        if (process!=GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
        char caption[192]{};
        GetWindowTextA(window,caption,sizeof(caption));
        if (std::strstr(caption,"Customize") && (std::strstr(caption,"menu") || std::strstr(caption,"toolbar"))) {
          *reinterpret_cast<HWND*>(found)=window;
          return FALSE;
        }
        return TRUE;
      },reinterpret_cast<LPARAM>(&dialog));
      if (!dialog) {modeProbeResult="no-dialog";return true;}
      struct Controls {HWND menu=nullptr,save=nullptr,remove=nullptr,list=nullptr;
        int file=-1,entry=-1; std::vector<HWND> trees,lists; std::string labels;};
      Controls controls;
      EnumChildWindows(dialog,[](HWND child,LPARAM found)->BOOL {
        if (!IsWindowVisible(child)) return TRUE;
        auto& result=*reinterpret_cast<Controls*>(found);
        char kind[32]{},label[128]{};
        GetClassNameA(child,kind,sizeof(kind));
        GetWindowTextA(child,label,sizeof(label));
        if (!std::strcmp(kind,"ComboBox")) {
          const auto index=SendMessageA(child,CB_FINDSTRING,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>("Main file"));
          if (index>=0) {result.menu=child;result.file=static_cast<int>(index);}
        } else if (!std::strcmp(kind,"Button")) {
          result.labels+=std::string(label)+"|";
          if (!std::strcmp(label,"Apply")) result.save=child;
          if (!std::strcmp(label,"Remove")) result.remove=child;
        } else if (!std::strcmp(kind,"ListBox")) {
          const auto entry=SendMessageA(child,LB_FINDSTRING,static_cast<WPARAM>(-1),
            reinterpret_cast<LPARAM>("SDK audit insert track"));
          if (entry>=0) {result.list=child;result.entry=static_cast<int>(entry);}
        } else if (!std::strcmp(kind,WC_TREEVIEWA)) {
          result.trees.push_back(child);
        } else if (!std::strcmp(kind,WC_LISTVIEWA)) {
          result.lists.push_back(child);
        }
        return TRUE;
      },reinterpret_cast<LPARAM>(&controls));
      if (mode=="select" && controls.menu) {
        SendMessageA(controls.menu,CB_SETCURSEL,controls.file,0);
        PostMessageW(GetParent(controls.menu),WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(controls.menu),CBN_SELCHANGE),
          reinterpret_cast<LPARAM>(controls.menu));
        modeProbeResult="selected";
      } else if (mode=="remove" && controls.remove) {
        bool selected=false;
        if (controls.list) {
          SendMessageA(controls.list,LB_SETCURSEL,controls.entry,0);
          SendMessageW(GetParent(controls.list),WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(controls.list),LBN_SELCHANGE),
            reinterpret_cast<LPARAM>(controls.list));
          selected=true;
        }
        for (const auto list : controls.lists) {
          if (selected) break;
          for (int i=0,count=ListView_GetItemCount(list);i<count;++i) {
            char label[256]{};
            LVITEMA entry{};
            entry.pszText=label;entry.cchTextMax=sizeof(label);
            SendMessageA(list,LVM_GETITEMTEXTA,i,reinterpret_cast<LPARAM>(&entry));
            if (!std::strstr(label,"SDK audit insert track")) continue;
            ListView_SetItemState(list,i,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            selected=true;
            break;
          }
        }
        for (const auto tree : controls.trees) {
          if (selected) break;
          std::vector<HTREEITEM> entries{TreeView_GetRoot(tree)};
          while (!entries.empty()) {
            const auto item=entries.back(); entries.pop_back();
            if (!item) continue;
            char label[256]{};
            TVITEMA entry{};
            entry.mask=TVIF_TEXT;entry.hItem=item;entry.pszText=label;entry.cchTextMax=sizeof(label);
            SendMessageA(tree,TVM_GETITEMA,0,reinterpret_cast<LPARAM>(&entry));
            if (std::strstr(label,"SDK audit insert track")) {
              selected=TreeView_SelectItem(tree,item)!=FALSE;
              break;
            }
            entries.push_back(TreeView_GetNextSibling(tree,item));
            entries.push_back(TreeView_GetChild(tree,item));
          }
        }
        if (selected && IsWindowEnabled(controls.remove)) {
          PostMessageW(controls.remove,BM_CLICK,0,0);
          modeProbeResult="removed";
        } else modeProbeResult="fixture-entry-unavailable";
      } else if (mode=="save" && controls.save && IsWindowEnabled(controls.save)) {
        PostMessageW(controls.save,BM_CLICK,0,0);
        modeProbeResult="saved";
      } else if (mode=="close") {
        PostMessageW(dialog,WM_CLOSE,0,0);
        modeProbeResult="closed";
      } else modeProbeResult=controls.labels.empty()?"no-controls":controls.labels;
      return true;
    }
#endif
    if (target.rfind("probe-audit-default-snapshot ",0)==0) {
      const auto hash=reinterpret_cast<bool(*)(const char*,int,char*,int)>(sdkFunction("Menu_GetHash"));
      int size=0;
      if (!hash || std::sscanf(target.c_str(),"probe-audit-default-snapshot %d",&size)!=1 || size<1 || size>256)
        return true;
      char value[256]{};
      const bool status=hash("Main file",2,value,size);
      std::ostringstream out;
      out << '[' << status << ',' << std::quoted(value) << ']';
      modeProbeResult=out.str();
      return true;
    }

#ifdef _WIN32
    if (command.rfind("probe-audit-undo-preferences ",0)==0) {
      const auto stage=command.substr(sizeof("probe-audit-undo-preferences ")-1);
      if (stage=="open") {
        const auto prefs=reinterpret_cast<void(*)(int,const char*)>(sdkFunction("ViewPrefs"));
        if (prefs) {prefs(0,"Undo");modeProbeResult="opened";}
        return true;
      }
      HWND dialog=nullptr;
      EnumWindows([](HWND wnd,LPARAM result)->BOOL {
        DWORD pid=0;
        GetWindowThreadProcessId(wnd,&pid);
        if (!IsWindowVisible(wnd) || pid!=GetCurrentProcessId()) return TRUE;
        char title[128]{};
        GetWindowTextA(wnd,title,sizeof(title));
        if (!std::strstr(title,"Preferences")) return TRUE;
        *reinterpret_cast<HWND*>(result)=wnd;
        return FALSE;
      },reinterpret_cast<LPARAM>(&dialog));
      if (!dialog) {modeProbeResult="no-preferences";return true;}
      if (stage=="page") {
        const auto tree=FindWindowExA(dialog,nullptr,WC_TREEVIEWA,nullptr);
        if (!tree) {modeProbeResult="no-tree";return true;}
        std::vector<HTREEITEM> candidates{TreeView_GetRoot(tree)};
        while (!candidates.empty()) {
          const auto item=candidates.back(); candidates.pop_back();
          if (!item) continue;
          char text[128]{};
          TVITEMA entry{};
          entry.mask=TVIF_TEXT;entry.hItem=item;entry.pszText=text;entry.cchTextMax=sizeof(text);
          SendMessageA(tree,TVM_GETITEMA,0,reinterpret_cast<LPARAM>(&entry));
          if (!std::strcmp(text,"Undo")) {
            TreeView_SelectItem(tree,item);
            modeProbeResult="selected";
            return true;
          }
          candidates.push_back(TreeView_GetNextSibling(tree,item));
          candidates.push_back(TreeView_GetChild(tree,item));
        }
        modeProbeResult="no-undo-page";
        return true;
      }
      HWND toggle=nullptr;
      EnumChildWindows(dialog,[](HWND child,LPARAM result)->BOOL {
        if (!IsWindowVisible(child)) return TRUE;
        char title[192]{};
        GetWindowTextA(child,title,sizeof(title));
        if (!std::strstr(title,"multiple redo paths") && !std::strstr(title,"multiple undo")) return TRUE;
        *reinterpret_cast<HWND*>(result)=child;
        return FALSE;
      },reinterpret_cast<LPARAM>(&toggle));
      if (!toggle) {
        modeProbeResult="no-branch-toggle";
        PostMessageW(dialog,WM_CLOSE,0,0);
        return true;
      }
      if (SendMessageW(toggle,BM_GETCHECK,0,0)!=BST_CHECKED) SendMessageW(toggle,BM_CLICK,0,0);
      if (SendMessageW(toggle,BM_GETCHECK,0,0)!=BST_CHECKED) {modeProbeResult="not-checked";return true;}
      const auto ok=GetDlgItem(dialog,IDOK);
      if (ok) PostMessageW(ok,BM_CLICK,0,0);
      modeProbeResult="enabled";
      return true;
    }
#endif
    if (target.rfind("probe-audit-raw-undo-fork ",0)==0) {
      const auto begin=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("Undo_BeginBlock2"));
      const auto end=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Undo_EndBlock2"));
      const auto undo=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_DoUndo2"));
      const auto go=reinterpret_cast<void(*)(ReaProject*,int,int)>(sdkFunction("Undo_SetCurPos"));
      const auto entry=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_GetCurEntry"));
      const auto count=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_GetNumEntries"));
      const auto alt=reinterpret_cast<int(*)(ReaProject*,int)>(sdkFunction("Undo_IsEntryAltTree"));
      const auto label=reinterpret_cast<const char*(*)(ReaProject*,int)>(sdkFunction("Undo_GetEntryDesc"));
      const auto redo=reinterpret_cast<const char*(*)(ReaProject*)>(sdkFunction("Undo_CanRedo2"));
      const auto set=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
      const auto get=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      if (!begin || !end || !undo || !go || !entry || !count || !alt || !label || !redo || !set || !get) return true;
      const auto change=[&](const char* title,double volume) {
        const auto track=fixtureTrack(1);
        if (!track) return false;
        begin(nullptr);
        const bool changed=set(track,"D_VOL",volume);
        end(nullptr,title,-1);
        return changed;
      };
      if (!change("SDK41 branch start",.25)) return true;
      const int fork=entry(nullptr);
      const bool two_steps=target.rfind("probe-audit-raw-undo-fork two-steps ",0)==0;
      const bool history=two_steps || target.rfind("probe-audit-raw-undo-fork history ",0)==0;
      for (const auto& [title,volume] : std::initializer_list<std::pair<const char*,double>>{
           {"SDK41 branch A",.5},{"SDK41 branch B",.625},{"SDK41 branch C",.75}}) {
        if (!change(title,volume)) return true;
        if (two_steps) {
          const auto step=std::string(title)+" finish";
          if (!change(step.c_str(),volume-.0625) || entry(nullptr)<fork+2) {
            modeProbeResult="second-edit-not-recorded";
            return true;
          }
        }
        bool moved=true;
        if (history) go(nullptr,fork,0);
        else moved=undo(nullptr)>0;
        if (!moved || entry(nullptr)!=fork) {
          modeProbeResult="not-at-fork";
          return true;
        }
      }
      const auto current=fixtureTrack(1);
      if (!current) return true;
      std::ostringstream out;
      const auto next=redo(nullptr);
      out << '[' << fork << ',' << get(current,"D_VOL") << ',' << std::quoted(next?next:"") << ", [";
      for (int i=0,n=count(nullptr);i<n;++i) {
        if (i) out << ',';
        const auto title=label(nullptr,i);
        out << '[' << i << ',' << alt(nullptr,i) << ',' << std::quoted(title?title:"") << ']';
      }
      out << "]]";
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-undo-branch ",0)==0) {
      const auto set=reinterpret_cast<void(*)(ReaProject*,int,int)>(sdkFunction("Undo_SetCurPos"));
      const auto redo=reinterpret_cast<const char*(*)(ReaProject*)>(sdkFunction("Undo_CanRedo2"));
      const auto cur=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("Undo_GetCurEntry"));
      int index=0,direction=0;
      if (!set || !redo || !cur || std::sscanf(target.c_str(),"probe-audit-undo-branch %d %d",&index,&direction)!=2)
        return true;
      set(nullptr,index,direction);
      const auto label=redo(nullptr);
      std::ostringstream out;
      out << '[' << cur(nullptr) << ',' << std::quoted(label ? label : "") << ']';
      modeProbeResult=out.str();
      return true;
    }

    if (target.rfind("probe-audit-persist-extstate ",0)==0) {
      char mode[12]{};
      if (std::sscanf(target.c_str(),"probe-audit-persist-extstate %11s",mode)!=1 ||
          (std::strcmp(mode,"call") && std::strcmp(mode,"run"))) return true;
      const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto save=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Main_SaveProjectEx"));
      const auto open=reinterpret_cast<void(*)(const char*)>(sdkFunction("Main_openProject"));
      const auto select=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
      const auto read=reinterpret_cast<int(*)(ReaProject*,const char*,const char*,char*,int)>(sdkFunction("GetProjExtState"));
      const auto action=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      if (!enumerate || !save || !open || !select || !read || !action) return true;
      const auto front=enumerate(-1,nullptr,0), background=enumerate(1,nullptr,0);
      if (!front || !background || front==background) return true;
      const auto directory=request.substr(0,request.find_last_of("/\\")+1);
      const auto filename=std::string("sdk-039-extstate-")+mode+".rpp";
      const auto path=directory+filename;
      save(background,path.c_str(),0);
      const bool saved_while_inactive=enumerate(-1,nullptr,0)==front;
      action(40859,0);
      const auto new_tab=enumerate(-1,nullptr,0);
      if (!new_tab || new_tab==front || new_tab==background) {modeProbeResult="no-new-tab";return true;}
      open(path.c_str());
      char caption[4096]{},value[256]{},removed[256]{};
      const auto loaded=enumerate(-1,caption,sizeof(caption));
      if (!loaded) { select(front); return true; }
      const int keep=read(loaded,"REAWEB_039_PERSIST","KEEP",value,sizeof(value));
      const int gone=read(loaded,"REAWEB_039_PERSIST","REMOVE",removed,sizeof(removed));
      select(front);
      std::ostringstream out;
      out << '[' << saved_while_inactive << ',' << (enumerate(-1,nullptr,0)==front) << ',' << keep
          << ',' << std::quoted(value) << ',' << gone << ',' << std::quoted(caption) << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-sink-factory ",0)==0) {
      char codec[12]{};
      int build=0;
      if (std::sscanf(target.c_str(),"probe-audit-sink-factory %11s %d",codec,&build)!=2 ||
          (build!=0 && build!=1)) return true;
      const auto create=reinterpret_cast<PCM_sink*(*)(const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_Create"));
      if (!create) return true;
      const std::string_view format(codec);
      const char* tag=format=="default" ? nullptr : format=="flac" ? "calf" : format=="mp3" ? "l3pm" : "evaw";
      const char* extension=format=="default" ? "wav" : codec;
      const auto name=std::string("sdk-039-direct-")+codec+"-"+std::to_string(build)+"."+extension;
      const auto file=request.substr(0,request.find_last_of("/\\")+1)+name;
      int channels=0;
      {
        std::unique_ptr<PCM_sink> sink(create(file.c_str(),tag,tag ? 4 : 0,2,48000,build!=0));
        if (!sink) {modeProbeResult="null";return true;}
        channels=sink->GetNumChannels();
        std::array<ReaSample,2048> left{},right{};
        for (size_t i=0;i<left.size();++i) {
          left[i]=(int(i%64)-32)/64.;
          right[i]=0.125;
        }
        ReaSample* buffers[]={left.data(),right.data()};
        for (int i=0;i<8;++i) sink->WriteDoubles(buffers,static_cast<int>(left.size()),2,0,1);
      }
      std::ostringstream out;
      out << '[' << std::quoted(name) << ',' << channels << ']';
      modeProbeResult=out.str();
      return true;
    }

    if (target.rfind("probe-audit-inactive-project ",0)==0) {
      char action[20]{};
      int cap=0;
      if (std::sscanf(target.c_str(),"probe-audit-inactive-project %19s %d",action,&cap)!=2 ||
          cap<1 || cap>1024) return true;
      const auto projects=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto save=reinterpret_cast<void(*)(ReaProject*,const char*,int)>(sdkFunction("Main_SaveProjectEx"));
      const auto info=reinterpret_cast<bool(*)(ReaProject*,const char*,char*,bool)>(sdkFunction("GetSetProjectInfo_String"));
      const auto getName=reinterpret_cast<void(*)(ReaProject*,char*,int)>(sdkFunction("GetProjectName"));
      const auto getPath=reinterpret_cast<void(*)(ReaProject*,char*,int)>(sdkFunction("GetProjectPathEx"));
      const auto author=reinterpret_cast<void(*)(ReaProject*,bool,char*,int)>(sdkFunction("GetSetProjectAuthor"));
      const auto read=reinterpret_cast<int(*)(ReaProject*,const char*,const char*,char*,int)>(sdkFunction("GetProjExtState"));
      const auto write=reinterpret_cast<int(*)(ReaProject*,const char*,const char*,const char*)>(sdkFunction("SetProjExtState"));
      if (!projects || !save || !info || !getName || !getPath || !author || !read || !write) return true;
      const auto foreground=projects(-1,nullptr,0), other=projects(1,nullptr,0);
      if (!foreground || !other || foreground==other) return true;
      constexpr char section[]="REA_WEB_SDK_038";
      const std::string_view step(action);
      if (step=="seed") {
        const auto dir=request.substr(0,request.find_last_of("/\\")+1);
        const auto file=dir+"sdk-03103-inactive-audit.rpp";
        char recording[]="background-recording";
        info(other,"RECORD_PATH",recording,true);
        char owner[]="SDK inactive author";
        author(other,true,owner,sizeof(owner));
        write(other,section,nullptr,nullptr);
        write(foreground,section,nullptr,nullptr);
        write(foreground,section,"VALUE","foreground");
        write(other,section,"VALUE","sdk background extension state");
        save(other,file.c_str(),8);
        modeProbeResult=projects(-1,nullptr,0)==foreground ? "1" : "0";
        return true;
      }
      std::array<char,1024> output{};
      int status=1;
      if (step=="name") getName(other,output.data(),cap);
      else if (step=="path") getPath(other,output.data(),cap);
      else if (step=="author") author(other,false,output.data(),cap);
      else if (step=="set-author") {
        char value[]="SDK revised inactive author";
        author(other,true,value,sizeof(value));
        author(other,false,output.data(),cap);
      } else if (step=="state" || step=="missing" || step=="foreground" || step=="other-key") {
        status=read(step=="foreground"?foreground:other,section,step=="missing"?"MISSING":step=="other-key"?"EXTRA":"VALUE",
          output.data(),cap);
      } else if (step=="set-state") status=write(other,section,"VALUE","sdk revised background state");
      else if (step=="delete-key") status=write(other,section,"VALUE",nullptr);
      else if (step=="delete-section") status=write(other,section,nullptr,nullptr);
      else return true;
      std::ostringstream result;
      result << '[' << status << ',' << std::quoted(output.data()) << ']';
      modeProbeResult=result.str();
      return true;
    }

    if (target.rfind("probe-audit-project-name ",0)==0) {
      const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      int index=0,capacity=0;
      if (!enumerate || std::sscanf(target.c_str(),"probe-audit-project-name %d %d",&index,&capacity)!=2 ||
          capacity<0 || capacity>512) return true;
      char buffer[512]{};
      const auto current=enumerate(index,capacity ? buffer : nullptr,capacity);
      const std::string_view path(buffer,std::find(buffer,buffer+sizeof(buffer),char(0))-buffer);
      uint32_t hash=2166136261u;
      for (unsigned char byte:path) hash=(hash^byte)*16777619u;
      modeProbeResult=std::to_string(current!=nullptr)+" "+std::to_string(path.size())+" "+std::to_string(hash);
      return true;
    }
    if (target.rfind("probe-audit-project-extstate ",0)==0) {
      const auto enumerate=reinterpret_cast<bool(*)(ReaProject*,const char*,int,char*,int,char*,int)>(sdkFunction("EnumProjExtState"));
      const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      char section[80]{};
      int index=-1;
      if (!enumerate || !project || std::sscanf(target.c_str(),"probe-audit-project-extstate %79s %d",section,&index)!=2 ||
          std::strncmp(section,"SDK245_",7)) return true;
      char key[128]{};
      std::vector<char> storage(100000);
      const bool ok=enumerate(project(-1,nullptr,0),section,index,key,sizeof(key),storage.data(),static_cast<int>(storage.size()));
      const auto end=std::find(storage.begin(),storage.end(),char(0));
      uint32_t hash=2166136261u;
      for (auto it=storage.begin();it!=end;++it) hash=(hash^static_cast<unsigned char>(*it))*16777619u;
      modeProbeResult=std::to_string(ok)+" "+std::to_string(end-storage.begin())+" "+std::to_string(hash)+" "+key;
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-menu-duplicate ",0)==0) {
      const auto copy=reinterpret_cast<bool(*)(void*,void*)>(sdkFunction("DuplicateCustomizableMenu"));
      if (!copy || !contextMenu || !processMenu || !actionSection || fixture_command<=0) return true;
      const auto source=contextMenu(0);
      const auto section=actionSection(0);
      if (!source || !section) return true;
      if (command=="probe-audit-menu-duplicate id") {
        modeProbeResult=std::to_string(fixture_command);
        return true;
      }
      static HMENU fixtureSubmenu=nullptr;
      const bool detach=target.rfind("probe-audit-menu-duplicate detach ",0)==0;
      if (detach && fixtureSubmenu) {
        for (int i=0;i<GetMenuItemCount(source);++i) if (GetSubMenu(source,i)==fixtureSubmenu) {
          RemoveMenu(source,i,MF_BYPOSITION);
          break;
        }
        DestroyMenu(fixtureSubmenu);
        fixtureSubmenu=nullptr;
        modeProbeResult="detached";
      } else if (!detach && !fixtureSubmenu) {
        fixtureSubmenu=CreatePopupMenu();
        if (!fixtureSubmenu) return true;
        if (!AppendMenuA(fixtureSubmenu,MF_STRING,fixture_command,"SDK nested fixture action") ||
            !AppendMenuA(source,MF_POPUP,reinterpret_cast<UINT_PTR>(fixtureSubmenu),"SDK nested fixture submenu")) {
          DestroyMenu(fixtureSubmenu);
          fixtureSubmenu=nullptr;
          return true;
        }
        const auto destination=CreatePopupMenu();
        bool nested=false;
        if (destination && copy(source,destination)) {
          for (int i=0;i<GetMenuItemCount(destination);++i) {
            const auto submenu=GetSubMenu(destination,i);
            if (submenu && submenu!=fixtureSubmenu && hasMenuCommand(submenu,fixture_command)) nested=true;
          }
          if (nested) processMenu(destination,section);
        }
        if (destination) DestroyMenu(destination);
        modeProbeResult=nested ? "nested copy" : "copy missing nested command";
      }
      return true;
    }
#endif
    if (command=="probe-audit-source-body file" || command=="probe-audit-source-body take" ||
        command=="probe-audit-source-body missing") {
      const auto create=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      if (!create || !destroy || !get) return true;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+
          (command=="probe-audit-source-body missing" ? "sdk-nonexistent-source.wav" : "source.wav");
      std::unique_ptr<PCM_source,decltype(destroy)> file(command=="probe-audit-source-body take" ? nullptr : create(path.c_str()),destroy);
      const auto take=fixtureTake(1);
      const auto source=command=="probe-audit-source-body take" && take ? get(take) : file.get();
      if (!source) {modeProbeResult="null";return true;}
      std::ostringstream info;
      info.precision(17);
      info << source->GetType() << ' ' << source->GetNumChannels() << ' ' << source->GetSampleRate() << ' ' << source->GetLength();
      modeProbeResult=info.str();
      return true;
    }
    if (command=="probe-audit-take-spectrum state") {
      const auto take=fixtureTake(1);
      const auto get=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
      if (!take || !get) return true;
      std::ostringstream result;
      result.precision(17);
      constexpr const char* keys[]={"IP_SPECEDIT:CNT","D_SPECEDIT:0:POSITION","D_SPECEDIT:0:LENGTH",
        "F_SPECEDIT:0:GAIN","B_SPECEDIT:0:SELECTED","I_SPECEDIT:0:TOPFREQ_CNT"};
      for (const auto key:keys) result << get(take,key) << ' ';
      modeProbeResult=result.str();
      return true;
    }
    if (command=="probe-audit-hires stereo") {
      const auto create=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto hires=reinterpret_cast<void(*)(PCM_source*,PCM_source_peaktransfer_t*)>(sdkFunction("HiresPeaksFromSource"));
      if (!create || !destroy || !hires) return true;
      const auto file=request.substr(0,request.find_last_of("/\\")+1)+"sdk-hires-stereo.wav";
      std::unique_ptr<PCM_source,decltype(destroy)> source(create(file.c_str()),destroy);
      if (!source || source->GetNumChannels()!=2) return true;
      std::array<ReaSample,16> high{},low{};
      PCM_source_peaktransfer_t block{};
      block.start_time=.005;
      block.peakrate=1000;
      block.samplerate=48000;
      block.nchpeaks=2;
      block.numpeak_points=8;
      block.peaks=high.data();
      block.peaks_minvals=low.data();
      hires(source.get(),&block);
      std::ostringstream result;
      result.precision(17);
      result << block.peaks_out << ' ' << block.output_mode << ' ' << block.peaks_minvals_used;
      for (auto sample:high) result << ' ' << sample;
      for (auto sample:low) result << ' ' << sample;
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-surface-exclusion ",0)==0) {
      char event[16]{};
      const auto track=fixtureTrack(0);
      if (!surface || !track || std::sscanf(target.c_str(),"probe-surface-exclusion %15s",event)!=1) return true;
      auto* excluded=static_cast<IReaperControlSurface*>(surface.get());
      const std::string_view type=event;
      if (type=="automation") {
        const auto call=reinterpret_cast<void(*)(int,IReaperControlSurface*)>(sdkFunction("CSurf_SetAutoMode"));
        if (!call) return true;
        call(3,excluded);
      } else if (type=="playstate") {
        const auto call=reinterpret_cast<void(*)(bool,bool,bool,IReaperControlSurface*)>(sdkFunction("CSurf_SetPlayState"));
        if (!call) return true;
        call(true,true,false,excluded);
      } else if (type=="repeat") {
        const auto call=reinterpret_cast<void(*)(bool,IReaperControlSurface*)>(sdkFunction("CSurf_SetRepeatState"));
        if (!call) return true;
        call(true,excluded);
      } else {
        if (type=="pan" || type=="volume") {
          const bool pan=type=="pan";
          const auto call=reinterpret_cast<void(*)(MediaTrack*,double,IReaperControlSurface*)>(
              sdkFunction(pan ? "CSurf_SetSurfacePan" : "CSurf_SetSurfaceVolume"));
          if (!call) return true;
          call(track,pan ? .4375 : .3125,excluded);
        } else {
          static constexpr std::pair<std::string_view,const char*> events[]={
            {"mute","CSurf_SetSurfaceMute"},{"arm","CSurf_SetSurfaceRecArm"},
            {"selected","CSurf_SetSurfaceSelected"},{"solo","CSurf_SetSurfaceSolo"}};
          const auto match=std::find_if(std::begin(events),std::end(events),[&](const auto& pair){return pair.first==type;});
          if (match==std::end(events)) return true;
          const auto call=reinterpret_cast<void(*)(MediaTrack*,bool,IReaperControlSurface*)>(sdkFunction(match->second));
          if (!call) return true;
          call(track,true,excluded);
        }
      }
      modeProbeResult="called";
      return true;
    }
    if (target.rfind("probe-surface-publication ",0)==0) {
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (publish && surface) {
        const auto add=target.rfind("probe-surface-publication add ",0)==0;
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_CONTROL_SURFACE,"sdk-audit-native-surface",
          static_cast<IReaperControlSurface*>(surface.get()),add));
      }
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-font-revoke ",0)==0) {
      if (target.rfind("probe-audit-font-revoke check ",0)==0) {
        const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        if (!publish || !publishedFont) return true;
        const bool removed=publish(REAWEB_NATIVE_FONT,"sdk-audit-native-font",publishedFont,0)!=0;
        if (removed) { DeleteObject(publishedFont); publishedFont=nullptr; }
        modeProbeResult=removed ? "revoked" : "busy";
        return true;
      }
      closePublishedFont();
      modeProbeResult="revoked";
      return true;
    }
    if (target.rfind("probe-owned-audit-font ",0)==0) {
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!publish) return true;
      static HFONT offered=nullptr;
      if (target.rfind("probe-owned-audit-font offer ",0)==0) {
        LOGFONTW spec{};
        spec.lfHeight=-22;
        spec.lfWeight=FW_BOLD;
        spec.lfItalic=TRUE;
        spec.lfUnderline=TRUE;
        std::copy_n(L"Arial",6,spec.lfFaceName);
        offered=CreateFontIndirectW(&spec);
        if (!offered) return true;
        const auto added=publish(REAWEB_NATIVE_OWNED_FONT,"sdk-audit-owned-font",offered,1);
        if (!added) { DeleteObject(offered); offered=nullptr; }
        modeProbeResult=std::to_string(added);
      } else if (target.rfind("probe-owned-audit-font withdraw ",0)==0) {
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_OWNED_FONT,"sdk-audit-owned-font",offered,0));
      } else {
        GdiFlush();
        LOGFONTW probe{};
        modeProbeResult=std::to_string(GetObjectW(offered,sizeof(probe),&probe)==sizeof(probe));
      }
      return true;
    }
    if (target.rfind("probe-audit-explorer-window ",0)==0) {
      const auto open=reinterpret_cast<HWND(*)(const char*,bool)>(sdkFunction("OpenMediaExplorer"));
      if (!open || !getDock) return true;
      const auto media=request.substr(0,request.find_last_of('/'))+"/source.wav";
      const auto hwnd=open(media.c_str(),false);
      if (!hwnd || !IsWindow(hwnd)) return true;
      bool floating=false;
      modeProbeResult=std::to_string(getDock(hwnd,&floating));
      return true;
    }
    if (target.rfind("probe-published-dock ",0)==0) {
      char action[24]{};
      if (std::sscanf(target.c_str(),"probe-published-dock %23s",action)!=1) return true;
      const std::string_view operation=action;
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!publish || !getDock || !mainWindow) return true;
      static constexpr char id[]="sdk-audit-native-window";
      if (operation=="destroy") {
        closePublishedDockWindow();
        modeProbeResult="destroyed";
        return true;
      }
      if (operation=="create" && !publishedDockWindow) {
        publishedDockWindow=CreateWindowExW(0,L"STATIC",L"SDK published dock window",WS_OVERLAPPEDWINDOW,
                                            0,0,192,96,mainWindow(),nullptr,GetModuleHandleW(nullptr),nullptr);
        if (publishedDockWindow && publish(REAWEB_NATIVE_DOCK_WINDOW,id,publishedDockWindow,1))
          modeProbeResult="published";
        else closePublishedDockWindow();
        return true;
      }
      if (!publishedDockWindow) return true;
      if (operation=="add") {
        const auto add=reinterpret_cast<void(*)(HWND,const char*,int,bool)>(sdkFunction("DockWindowAdd"));
        if (!add) return true;
        add(publishedDockWindow,"SDK published dock window",2,true);
      } else if (operation=="add-ex") {
        const auto add=reinterpret_cast<void(*)(HWND,const char*,const char*,bool)>(sdkFunction("DockWindowAddEx"));
        if (!add) return true;
        add(publishedDockWindow,"SDK published dock window",id,true);
      } else if (operation=="remove") {
        const auto remove=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowRemove"));
        if (!remove) return true;
        remove(publishedDockWindow);
      } else if (operation=="anchor" && !publishedDockAnchor) {
        const auto write=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Dock_UpdateDockID"));
        const auto add=reinterpret_cast<void(*)(HWND,const char*,const char*,bool)>(sdkFunction("DockWindowAddEx"));
        if (!write || !add) return true;
        bool floating=false;
        const auto slot=getDock(publishedDockWindow,&floating);
        if (slot<0) return true;
        publishedDockAnchor=CreateWindowExW(0,L"STATIC",L"SDK dock test neighbor",WS_OVERLAPPEDWINDOW,
                                           0,0,192,96,mainWindow(),nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!publishedDockAnchor) return true;
        static constexpr char anchorId[]="sdk-audit-window-anchor";
        write(anchorId,slot);
        add(publishedDockAnchor,"SDK dock test neighbor",anchorId,true);
      } else if (operation=="activate-anchor" || operation=="activate-window") {
        const auto activate=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowActivate"));
        const auto window=operation=="activate-anchor" ? publishedDockAnchor : publishedDockWindow;
        if (!activate || !window) return true;
        activate(window);
      } else if (operation=="reset") {
        closeDockAnchor();
        SetParent(publishedDockWindow,mainWindow());
        ShowWindow(publishedDockWindow,SW_HIDE);
      }
      bool floating=false;
      const auto index=getDock(publishedDockWindow,&floating);
      std::ostringstream state;
      state << index << ' ' << !!IsWindowVisible(publishedDockWindow) << ' '
            << !!(GetWindowLongPtrW(publishedDockWindow,GWL_STYLE)&WS_VISIBLE) << ' '
            << (GetParent(publishedDockWindow)==mainWindow()) << ' '
            << !!(publishedDockAnchor && IsWindowVisible(publishedDockAnchor));
      modeProbeResult=state.str();
      return true;
    }
    if (target.rfind("probe-host-docker-set ",0)==0) {
      char id[96]{};
      int slot=-1;
      const auto write=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Dock_UpdateDockID"));
      const auto read=reinterpret_cast<int(*)(const char*)>(sdkFunction("GetConfigWantsDock"));
      if (write && read && std::sscanf(target.c_str(),"probe-host-docker-set %95s %d",id,&slot)==2) {
        write(id,slot);
        modeProbeResult=std::to_string(read(id));
      }
      return true;
    }
    if (target.rfind("probe-host-menu-duplicate ",0)==0) {
      char id[96]{};
      const auto add=reinterpret_cast<bool(*)(const char*,const char*,const char*,bool)>(sdkFunction("AddCustomizableMenu"));
      if (add && std::sscanf(target.c_str(),"probe-host-menu-duplicate %95s",id)==1) {
        static std::set<std::string> names;
        const auto name=names.emplace(id).first;
        modeProbeResult=add(name->c_str(),nullptr,nullptr,false) ? "1" : "0";
      }
      return true;
    }
    if (target.rfind("probe-host-menu-many ",0)==0) {
      char label[24]{};
      if (std::sscanf(target.c_str(),"probe-host-menu-many %23s",label)!=1) return true;
      const auto add=reinterpret_cast<bool(*)(const char*,const char*,const char*,bool)>(sdkFunction("AddCustomizableMenu"));
      if (!add) return true;
      static std::set<std::string> persistent;
      int count=0;
      for (int i=0;i<66;++i) {
        const auto id=persistent.emplace(std::string("sdk-audit-native-many-")+label+"-"+std::to_string(i)).first;
        count+=add(id->c_str(),nullptr,nullptr,false);
      }
      modeProbeResult=std::to_string(count);
      return true;
    }
    if (target.rfind("probe-docker-preference-open ",0)==0) {
      const auto write=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Dock_UpdateDockID"));
      const auto read=reinterpret_cast<int(*)(const char*)>(sdkFunction("GetConfigWantsDock"));
      const auto add=reinterpret_cast<void(*)(HWND,const char*,const char*,bool)>(sdkFunction("DockWindowAddEx"));
      const auto remove=reinterpret_cast<void(*)(HWND)>(sdkFunction("DockWindowRemove"));
      int slot=-1;
      if (!mainWindow || !getDock || !write || !read || !add || !remove ||
          std::sscanf(target.c_str(),"probe-docker-preference-open %d",&slot)!=1 || slot<0 || slot>15) return true;
      const auto window=CreateWindowExW(0,L"STATIC",L"SDK isolated Docker preference",WS_OVERLAPPEDWINDOW,
                                        0,0,192,96,mainWindow(),nullptr,GetModuleHandleW(nullptr),nullptr);
      if (!window) return true;
      static constexpr char id[]="sdk_fixture_named_dock_preference";
      const auto original=read(id);
      write(id,slot);
      add(window,"SDK reference Docker preference",id,true);
      bool floating=false;
      const auto actual=getDock(window,&floating);
      remove(window);
      DestroyWindow(window);
      write(id,original);
      modeProbeResult=std::to_string(actual);
      return true;
    }
    if (target.rfind("probe-docker-document-slot ",0)==0) {
      if (!mainWindow || !getDock) return true;
      const auto main=mainWindow();
      struct Find { DWORD process; HWND document; } state{GetCurrentProcessId(),dockedDocument(main)};
      if (!state.document) EnumWindows([](HWND window,LPARAM data) -> BOOL {
        auto& result=*reinterpret_cast<Find*>(data);
        DWORD process=0;
        GetWindowThreadProcessId(window,&process);
        if (process==result.process && (result.document=dockedDocument(window))) return FALSE;
        return TRUE;
      },reinterpret_cast<LPARAM>(&state));
      bool floating=false;
      modeProbeResult=std::to_string(state.document ? getDock(state.document,&floating) : -1);
      return true;
    }
    if (target.rfind("probe-dock-fx-window ",0)==0) {
      const auto open=reinterpret_cast<HWND(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetFloatingWindow"));
      const auto track=fixtureTrack(0);
      if (!track || !open) return true;
      const auto window=open(track,0);
      modeProbeResult=window && IsWindow(window) ? "open" : "closed";
      return true;
    }
#endif
    if (target.rfind("probe-osc-lifetime ",0)==0) {
      const auto create=reinterpret_cast<void*(*)(void*,void*)>(sdkFunction("CreateLocalOscHandler"));
      const auto destroy=reinterpret_cast<void(*)(void*)>(sdkFunction("DestroyLocalOscHandler"));
      const auto send=reinterpret_cast<void(*)(void*,const char*,int)>(sdkFunction("SendLocalOscMessage"));
      if (!create || !destroy || !send) return true;
      static std::atomic<unsigned> feedback{0};
      static void* handler=nullptr;
      static ReaWeb_NativeOscReceiver receiver{+[](void* data,const char* packet,int size) {
        constexpr char address[]="/track/1/mute";
        if (packet && size>=static_cast<int>(sizeof(address)) && !std::memcmp(packet,address,sizeof(address)))
          ++*static_cast<std::atomic<unsigned>*>(data);
      },&feedback};
      const bool expose=target.rfind("probe-osc-lifetime publish ",0)==0;
      if (expose || target.rfind("probe-osc-lifetime withdraw ",0)==0) {
        const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        if (!publish) return true;
        if (expose) feedback=0;
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_OSC_RECEIVER,"sdk-audit-osc",&receiver,expose));
        return true;
      }
      if (target.rfind("probe-osc-lifetime open ",0)==0 && !handler) {
        feedback=0;
        handler=create(receiver.user,reinterpret_cast<void*>(receiver.receive));
      } else if (target.rfind("probe-osc-lifetime close ",0)==0 && handler) {
        destroy(handler);
        handler=nullptr;
      } else if (target.rfind("probe-osc-lifetime send ",0)==0 && handler) {
        constexpr unsigned char packet[]={'/','t','r','a','c','k','/','1','/','m','u','t','e',0,0,0,',','f',0,0,0x3f,0x80,0,0};
        send(handler,reinterpret_cast<const char*>(packet),sizeof(packet));
      } else if (target.rfind("probe-osc-lifetime address-only ",0)==0 && handler) {
        constexpr char packet[]={'/','p','l','a','y',0,0,0};
        send(handler,packet,sizeof(packet));
        modeProbeResult=std::to_string(sizeof(packet));
        return true;
      } else if (target.rfind("probe-osc-lifetime nonzero-tail ",0)==0 && handler) {
        constexpr char packet[]={'/','p','l','a','y',0,0,0,',','f',0,0,63,char(128),0,0,'x','y','z',0};
        send(handler,packet,sizeof(packet));
        modeProbeResult=std::to_string(sizeof(packet));
        return true;
      } else if (target.rfind("probe-osc-lifetime zero-tail ",0)==0 && handler) {
        constexpr char packet[]={'/','p','l','a','y',0,0,0,',','f',0,0,63,char(128),0,0,0,0,0,0};
        send(handler,packet,sizeof(packet));
        modeProbeResult=std::to_string(sizeof(packet));
        return true;
      } else if (target.rfind("probe-osc-lifetime padded ",0)==0 && handler) {
        constexpr char packet[]={'/','p','l','a','y',0,17,23,',','f',0,29,63,char(128),0,0};
        send(handler,packet,sizeof(packet));
        modeProbeResult=std::to_string(sizeof(packet));
        return true;
      } else if (target.rfind("probe-osc-lifetime sized ",0)==0 && handler) {
        char kind[16]{};
        int count=0;
        if (std::sscanf(target.c_str(),"probe-osc-lifetime sized %15s %d",kind,&count)!=2 || count<1 ||
            count>(std::strcmp(kind,"args")==0?13200:320))
          return true;
        std::vector<unsigned char> packet;
        if (!std::strcmp(kind,"bundle")) {
          packet={'#','b','u','n','d','l','e',0,0,0,0,0,0,0,0,1};
          const unsigned char inner[]={0,0,0,24,'/','t','r','a','c','k','/','1','/','m','u','t','e',0,0,0,
                                       ',','f',0,0,0x3f,0x80,0,0};
          for (int i=0;i<count;++i) packet.insert(packet.end(),std::begin(inner),std::end(inner));
        } else if (!std::strcmp(kind,"args")) {
          packet={'/','t','r','a','c','k','/','1','/','m','u','t','e',0,0,0,','};
          packet.insert(packet.end(),count,'f');
          packet.resize((packet.size()+4)&~size_t(3),0);
          for (int i=0;i<count;++i) packet.insert(packet.end(),{0x3f,0x80,0,0});
        } else return true;
        send(handler,reinterpret_cast<const char*>(packet.data()),static_cast<int>(packet.size()));
        modeProbeResult=std::to_string(packet.size());
        return true;
      } else if (target.rfind("probe-osc-lifetime send-large ",0)==0 && handler) {
        const char address[]="/track/1/name\0\0";
        std::vector<char> packet(address,address+sizeof(address));
        packet.insert(packet.end(),{',','s',0,0});
        packet.insert(packet.end(),1200,'z');
        packet.insert(packet.end(),{0,0,0,0});
        send(handler,packet.data(),static_cast<int>(packet.size()));
        modeProbeResult=std::to_string(packet.size());
        return true;
      }
      modeProbeResult=std::to_string(handler!=nullptr)+" "+std::to_string(feedback.load());
      return true;
    }
    if (target.rfind("probe-midi-live-delay ",0)==0) {
      const auto create=reinterpret_cast<midi_Output*(*)(int,bool,int*)>(sdkFunction("CreateMIDIOutput"));
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputName"));
      if (!create || !name) return true;
      static midi_Output* device=nullptr;
      static int delay=0;
      int index=-1,value=0,key=0;
      if (target.rfind("probe-midi-live-delay close ",0)==0) {
        if (device) device->Destroy();
        device=nullptr;
        modeProbeResult="closed";
      } else if (!device && std::sscanf(target.c_str(),"probe-midi-live-delay open %d",&index)==1) {
        char output[128]{};
        if (!name(index,output,sizeof(output)) || std::strcmp(output,"ReaWeb SDK Private Preview")) return true;
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&delay),0);
        device=create(index,true,&delay);
        modeProbeResult=device ? "opened" : "unavailable";
      } else if (device && std::sscanf(target.c_str(),"probe-midi-live-delay send %d %d",&value,&key)==2 &&
                 value>=0 && value<=30000 && key>=0 && key<128) {
        const auto previous=InterlockedExchange(reinterpret_cast<volatile LONG*>(&delay),value);
        device->BeginBlock();
        device->Send(0xbe,static_cast<unsigned char>(key),66,128);
        device->EndBlock(512,48000,120);
        modeProbeResult=std::to_string(previous);
      }
      return true;
    }
    if (target.rfind("probe-midi-wire ",0)==0) {
      const auto create=reinterpret_cast<midi_Output*(*)(int,bool,int*)>(sdkFunction("CreateMIDIOutput"));
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputName"));
      if (!create || !name) return true;
      static midi_Output* device=nullptr;
      static int delay=125;
      int index=-1,stream=0,key=0;
      if (target.rfind("probe-midi-wire close ",0)==0) {
        if (device) device->Destroy();
        device=nullptr;
        modeProbeResult="closed";
      } else if (!device && std::sscanf(target.c_str(),"probe-midi-wire %d %d %d",&index,&stream,&key)==3 &&
                 index>=0 && key>=0 && key<128) {
        char output[128]{};
        if (!name(index,output,sizeof(output)) || std::strcmp(output,"ReaWeb SDK Private Preview")) return true;
        device=create(index,stream!=0,stream ? &delay : nullptr);
        if (device) {
          if (stream) device->BeginBlock();
          device->Send(0xbe,static_cast<unsigned char>(key),67,stream ? 128 : -1);
          if (stream) device->EndBlock(512,48000,120);
          modeProbeResult="sent";
        } else modeProbeResult="unavailable";
      }
      return true;
    }
    if (target.rfind("probe-audio-hook ",0)==0) {
      const auto registration=reinterpret_cast<int(*)(bool,audio_hook_register_t*)>(sdkFunction("Audio_RegHardwareHook"));
      if (!registration) return true;
      struct ReferenceHook {
        std::atomic<unsigned> pre{0}, post{0}, frames{0}, rate{0};
        audio_hook_register_t hook{};
        bool installed=false;
        static void sample(bool post,int frames,double rate,audio_hook_register_t* hook) {
          auto& state=*static_cast<ReferenceHook*>(hook->userdata1);
          ++(post ? state.post : state.pre);
          state.frames.store(frames);
          state.rate.store(static_cast<unsigned>(rate));
        }
      };
      static ReferenceHook state;
      const bool expose=target.rfind("probe-audio-hook publish ",0)==0;
      if (expose || target.rfind("probe-audio-hook withdraw ",0)==0) {
        const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
        if (!publish || state.installed) return true;
        if (expose) {
          state.pre=0; state.post=0; state.frames=0; state.rate=0;
          state.hook={ReferenceHook::sample,&state,nullptr,0,0,nullptr};
        }
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_AUDIO_HOOK,"sdk-audit-audio",&state.hook,expose));
        return true;
      }
      if (target.rfind("probe-audio-hook start ",0)==0 && !state.installed) {
        state.pre=0; state.post=0; state.frames=0; state.rate=0;
        state.hook={ReferenceHook::sample,&state,nullptr,0,0,nullptr};
        state.installed=registration(true,&state.hook)>0;
      } else if (target.rfind("probe-audio-hook stop ",0)==0 && state.installed) {
        if (registration(false,&state.hook)>0) state.installed=false;
      }
      modeProbeResult=std::to_string(state.installed)+" "+std::to_string(state.pre.load())+" "+
        std::to_string(state.post.load())+" "+std::to_string(state.frames.load())+" "+std::to_string(state.rate.load());
      return true;
    }
    if (target.rfind("probe-queue-menu ",0)==0) {
      const auto add=reinterpret_cast<bool(*)(const char*,const char*,const char*,bool)>(sdkFunction("AddCustomizableMenu"));
      const auto hash=reinterpret_cast<bool(*)(const char*,int,char*,int)>(sdkFunction("Menu_GetHash"));
      if (!add || !hash) return true;
      static constexpr const char* ids[]={"sdk_fixture_context_call","sdk_fixture_context_run"};
      const bool script=target.find(" run ")!=std::string::npos;
      char output[128]{};
      hash(ids[script],0,output,sizeof(output));
      const std::string before=output;
      const bool added=add(ids[script],nullptr,nullptr,false);
      hash(ids[script],0,output,sizeof(output));
      modeProbeResult=std::to_string(added)+" "+std::to_string(before!=output);
      return true;
    }
    if (target.rfind("probe-script-midi ",0)==0) {
      const auto update=reinterpret_cast<int(*)(bool,int,const char*,bool)>(sdkFunction("AddRemoveReaScript"));
      const auto describe=reinterpret_cast<int(*)(const char*)>(sdkFunction("NamedCommandLookup"));
      const auto reverse=reinterpret_cast<const char*(*)(int)>(sdkFunction("ReverseNamedCommandLookup"));
      if (!update || !describe || !reverse) return true;
      const auto path=request.substr(0,request.find_last_of('/'))+"/sdk-midi-direct.lua";
      const auto command=update(true,32060,path.c_str(),true);
      const auto* id=command>0 ? reverse(command) : nullptr;
      const std::string name=id && *id ? std::string("_")+id : std::string{};
      const bool present=!name.empty() && describe(name.c_str())==command;
      const auto removed=update(false,32060,path.c_str(),true);
      modeProbeResult=present && removed>0 ? "true" : "false";
      return true;
    }
    if (target.rfind("probe-normalization-ranges ",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto calculate=reinterpret_cast<double(*)(PCM_source*,int,double,double,double)>(sdkFunction("CalculateNormalization"));
      if (!open || !calculate) return true;
      const auto path=request.substr(0,request.find_last_of('/'))+"/sdk-normalization.wav";
      std::unique_ptr<PCM_source> source(open(path.c_str()));
      if (!source) return true;
      std::ostringstream out;
      out.precision(17);
      out << '[' << calculate(source.get(),2,-12,.125,.25) << ',' << calculate(source.get(),2,-12,.25,.375)
          << ',' << calculate(source.get(),2,-12,0,0) << ',' << calculate(source.get(),2,-12,0,.5)
          << ',' << calculate(source.get(),2,-12,.125,.125) << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-normalization-long ",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto calculate=reinterpret_cast<double(*)(PCM_source*,int,double,double,double)>(sdkFunction("CalculateNormalization"));
      if (!open || !calculate) return true;
      const char* filename="sdk-audit-long.wav";
      if (target.find(" pcm8 ")!=std::string::npos) filename="sdk-normalization-pcm8.wav";
      if (target.find(" float32 ")!=std::string::npos) filename="sdk-normalization-float32.wav";
      if (target.find(" float64 ")!=std::string::npos) filename="sdk-normalization-float64.wav";
      if (target.find(" extensible ")!=std::string::npos) filename="sdk-normalization-extensible.wav";
      const bool flac=target.find(" flac ")!=std::string::npos;
      if (flac) filename="sdk-normalization-native.flac";
      const auto path=request.substr(0,request.find_last_of('/'))+"/"+filename;
      if (flac) {
        const auto create=reinterpret_cast<PCM_sink*(*)(const char*,const void*,int,int,int,bool)>(sdkFunction("PCM_Sink_Create"));
        if (!create) return true;
        constexpr char tag[]={'c','a','l','f'};
        std::unique_ptr<PCM_sink> sink(create(path.c_str(),tag,sizeof(tag),1,48000,false));
        if (!sink) return true;
        std::vector<ReaSample> signal(48000);
        ReaSample* channel=signal.data();
        for (int second=0;second<4;++second) {
          for (int i=0;i<48000;++i) signal[i]=std::sin(i*(6.283185307179586/120))*0.125*(second+1);
          sink->WriteDoubles(&channel,48000,1,0,1);
        }
      }
      std::unique_ptr<PCM_source> source(open(path.c_str()));
      if (!source || (flac && std::strcmp(source->GetType(),"FLAC"))) return true;
      std::ostringstream out;
      out.precision(17);
      if (std::strcmp(filename,"sdk-audit-long.wav")) {
        out << '[' << source->GetLength();
        for (int mode=0;mode<6;++mode) out << ',' << calculate(source.get(),mode,-12,0,0);
        if (flac) out << ',' << calculate(source.get(),2,-12,.25,1) << ',' << calculate(source.get(),2,-12,3,3.75);
        out << ']';
        modeProbeResult=out.str();
        return true;
      }
      out << '[' << source->GetLength() << ',' << calculate(source.get(),2,-12,0,0) << ','
          << calculate(source.get(),2,-12,0,2) << ',' << calculate(source.get(),2,-12,8,10) << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-peaks-managed ",0)==0) {
      using Calculate=int(*)(PCM_source_transfer_t*,PCM_source_peaktransfer_t*);
      const bool floats=target.find("float ")!=std::string::npos;
      const auto calculate=reinterpret_cast<Calculate>(sdkFunction(floats ? "CalculatePeaksFloatSrcPtr" : "CalculatePeaks"));
      if (!calculate) return true;
      const bool wide=target.find(" wide-")!=std::string::npos;
      const int frames=wide ? 140000 : 16384;
      std::vector<double> samples(frames*2);
      std::vector<float> floatSamples(samples.size());
      for (size_t i=0;i<samples.size();i+=2) {
        if (wide && i%static_cast<size_t>(frames)>=4) continue;
        const bool negative=i%4==0;
        const bool second=i>=samples.size()/2;
        floatSamples[i]=samples[i]=negative ? -.25 : (second ? .75 : .5);
        floatSamples[i+1]=samples[i+1]=negative ? (second ? -.5 : -.75) : .125;
      }
      PCM_source_transfer_t audio{};
      audio.nch=2;
      audio.samplerate=wide ? 96000 : 48000;
      audio.length=audio.samples_out=frames;
      audio.time_s=.75;
      audio.samples=reinterpret_cast<ReaSample*>(floats ? static_cast<void*>(floatSamples.data()) : samples.data());
      PCM_source_peaktransfer_t peaks{};
      ReaSample maxima[4]{},minima[4]{};
      peaks.nchpeaks=2;
      peaks.numpeak_points=2;
      peaks.peakrate=audio.samplerate*2./frames;
      peaks.samplerate=audio.samplerate;
      peaks.start_time=audio.time_s;
      peaks.peaks=maxima;
      peaks.peaks_minvals=minima;
      const auto status=calculate(&audio,&peaks);
      std::ostringstream out;
      out << '[' << status << ',' << peaks.peaks_out << ",[";
      for (size_t i=0;i<4;++i) out << (i ? "," : "") << maxima[i];
      out << "],[";
      if (peaks.peaks_minvals_used)
        for (size_t i=0;i<4;++i) out << (i ? "," : "") << minima[i];
      out << "]]";
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-published-decoder ",0)==0) {
      struct Decoder final : ISimpleMediaDecoder {
        INT64 cursor=0;
        std::array<char,4096> filename{};
        bool opened=true;
        ISimpleMediaDecoder* Duplicate() override { return new Decoder(*this); }
        void Open(const char* file,int,int,int) override { if (file) std::snprintf(filename.data(),filename.size(),"%s",file); opened=true; }
        void Close(bool) override { opened=false; }
        const char* GetFileName() override { return filename[0] ? filename.data() : nullptr; }
        const char* GetType() override { return "RWA_NATIVE_FIXTURE"; }
        void GetInfoString(char*,int,char*,int) override {}
        bool IsOpen() override { return opened; }
        int GetNumChannels() override { return 1; }
        int GetBitsPerSample() override { return 64; }
        double GetSampleRate() override { return 48000; }
        INT64 GetLength() override { return 48000; }
        INT64 GetPosition() override { return cursor; }
        void SetPosition(INT64 value) override { cursor=std::clamp<INT64>(value,0,GetLength()); }
        int ReadSamples(ReaSample* output,int length) override {
          const auto count=static_cast<int>(std::min<INT64>(length,GetLength()-cursor));
          std::fill_n(output,count,ReaSample(.375)); cursor+=count; return count;
        }
      };
      static ReaWeb_NativeDecoderFactory factory{+[](void*) -> void* {return new(std::nothrow) Decoder;},nullptr};
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      const auto create=reinterpret_cast<PCM_source*(*)(ISimpleMediaDecoder*,const char*)>(sdkFunction("PCM_Source_CreateFromSimple"));
      const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto normalize=reinterpret_cast<double(*)(PCM_source*,int,double,double,double)>(sdkFunction("CalculateNormalization"));
      if (!publish || !create || !release || !normalize) return true;
      const bool expose=target.rfind("probe-published-decoder revoke ",0)!=0;
      if (!publish(REAWEB_NATIVE_DECODER_FACTORY,"sdk-audit-decoder",&factory,expose)) return true;
      if (!expose) {modeProbeResult="revoked"; return true;}
      std::unique_ptr<ISimpleMediaDecoder> decoder(static_cast<ISimpleMediaDecoder*>(factory.create(nullptr)));
      if (!decoder) return true;
      const auto path=request.substr(0,request.find_last_of('/'))+"/source.wav";
      const bool named=target.rfind("probe-published-decoder named ",0)==0;
      std::unique_ptr<PCM_source,decltype(release)> source(create(decoder.get(),named ? path.c_str() : nullptr),release);
      if (!source) return true;
      decoder.release();
      std::ostringstream out;
      out.precision(17);
      out << source->GetLength() << ' ' << normalize(source.get(),2,-6,0,0);
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-published-comparator ",0)==0) {
      auto sort=reinterpret_cast<void(*)(void*,size_t,size_t,int(*)(const void*,const void*),void*)>(sdkFunction("__mergesort"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      static ReaWeb_NativeComparator comparator{+[](const void* a,const void* b) {
        return int(*static_cast<const unsigned char*>(b))-int(*static_cast<const unsigned char*>(a));
      }};
      if (!sort || !publish) return true;
      const bool expose=target.rfind("probe-published-comparator register ",0)==0;
      if (!publish(REAWEB_NATIVE_COMPARATOR,"sdk-audit-descending",&comparator,expose)) return true;
      if (!expose) {modeProbeResult="revoked"; return true;}
      unsigned char values[]{2,7,1,9,2,8,0,3};
      sort(values,4,2,comparator.compare,nullptr);
      std::ostringstream out;
      for (const auto v:values) out << +v << ' ';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-mergesort-ranges ",0)==0) {
      auto sort=reinterpret_cast<void(*)(void*,size_t,size_t,int(*)(const void*,const void*),void*)>(
          sdkFunction("__mergesort"));
      if (!sort) return true;
      const auto compare=+[](const void* lhs,const void* rhs) {
        return int(*static_cast<const unsigned char*>(lhs))-int(*static_cast<const unsigned char*>(rhs));
      };
      std::array<unsigned char,26> bytes{{99,98,4,1,9,2,4,3,0,4,1,5,97,96,
          85,85,85,85,85,85,85,85,85,85,95,94}};
      auto automatic=bytes;
      sort(bytes.data()+2,5,2,compare,bytes.data()+14);
      sort(automatic.data()+2,5,2,compare,nullptr);
      constexpr size_t count=36, width=32768;
      std::vector<unsigned char> large(count*width);
      for (size_t i=0;i<count;++i) {
        large[i*width]=static_cast<unsigned char>((count-1-i)/2);
        large[(i+1)*width-1]=static_cast<unsigned char>(i+64);
      }
      sort(large.data(),count,width,compare,nullptr);
      std::ostringstream out;
      out << "[[";
      for (size_t i=0;i<bytes.size();++i) out << (i ? "," : "") << int(bytes[i]);
      out << "],[";
      for (size_t i=0;i<automatic.size();++i) out << (i ? "," : "") << int(automatic[i]);
      out << "],[";
      for (size_t i=0;i<count;++i) out << (i ? "," : "") << int(large[i*width]) << ',' << int(large[(i+1)*width-1]);
      out << "]]";
      modeProbeResult=out.str();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-item-edit-gesture ",0)==0) {
      const bool start=target.rfind("probe-item-edit-gesture start ",0)==0;
      const bool external=target.rfind("probe-item-edit-gesture external-",0)==0;
      const bool edge=target.rfind("probe-item-edit-gesture edge ",0)==0 ||
        target.rfind("probe-item-edit-gesture external-edge ",0)==0;
      const bool fade=target.rfind("probe-item-edit-gesture fade ",0)==0 ||
        target.rfind("probe-item-edit-gesture external-fade ",0)==0;
      const bool body=target.rfind("probe-item-edit-gesture body ",0)==0;
      const bool slip=target.rfind("probe-item-edit-gesture slip ",0)==0;
      const bool physical=edge || fade || body || slip || external || target.rfind("probe-item-edit-gesture real ",0)==0;
      if (!start && !physical) {
        releaseAuditItemGesture();
        modeProbeResult="released";
        return true;
      }
      auto main_window=reinterpret_cast<HWND(*)()>(sdkFunction("GetMainHwnd"));
      auto selected=reinterpret_cast<MediaItem*(*)(ReaProject*,int)>(sdkFunction("GetSelectedMediaItem"));
      auto hit=reinterpret_cast<MediaItem*(*)(int,int,bool,MediaItem_Take**)>(sdkFunction("GetItemFromPoint"));
      if (!main_window || !selected || !hit) return true;
      const auto main=main_window();
      const auto item=selected(nullptr,0);
      RECT rect{};
      if (main) {
        ShowWindow(main,SW_RESTORE);
        MoveWindow(main,24,24,1050,750,TRUE);
        EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM context) -> BOOL {
          wchar_t name[32]{};
          GetClassNameW(window,name,32);
          if (std::wcscmp(name,L"ReaWebAPI.Window")) return TRUE;
          auto& observer=*reinterpret_cast<WindowObserver*>(context);
          if (GetWindowRect(window,&observer.itemEditPageRect)) observer.itemEditPage=window;
          return FALSE;
        },reinterpret_cast<LPARAM>(this));
        if (itemEditPage)
          SetWindowPos(itemEditPage,nullptr,1000,850,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        focusWindow(main);
        RedrawWindow(main,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
      }
      if (!main || !item || !GetWindowRect(main,&rect)) return true;
      int hits=0;
      int other=0;
      MediaItem_Take* take=nullptr;
      const int rowStep=fade ? (external ? 1 : 2) : 7;
      const int columnStep=edge || fade ? (external ? 1 : 2) : 9;
      for (int y=rect.top;y<rect.bottom;y+=rowStep) {
        for (int x=rect.left;x<rect.right-78;x+=columnStep) {
          const auto found=hit(x,y,true,&take);
          if (found!=item) {
            other+=found!=nullptr;
            continue;
          }
          ++hits;
          if (fade && external) {
            if (hit(x,y-21,true,nullptr)!=item || hit(x,y-22,true,nullptr)==item) continue;
          } else if (fade ? hit(x,y-3,true,nullptr)==item : hit(x,y-10,true,nullptr)!=item) continue;
          if (body || slip || (external && !edge && !fade)) {
            if (hit(x-24,y,true,nullptr)!=item || hit(x+24,y,true,nullptr)!=item || hit(x,y+20,true,nullptr)!=item) continue;
            if (external && (hit(x,y-45,true,nullptr)!=item || hit(x,y+45,true,nullptr)!=item)) continue;
          } else if (fade) {
            const int inside=external ? 19 : 12, outside=external ? 20 : 24;
            if (hit(x+inside,y,true,nullptr)!=item || hit(x+outside,y,true,nullptr)==item) continue;
          } else if (edge) {
            if (hit(x-12,y,true,nullptr)!=item || hit(x+(external ? 1 : 3),y,true,nullptr)==item) continue;
            if (external && (hit(x,y-45,true,nullptr)!=item || hit(x,y+45,true,nullptr)!=item)) continue;
          } else if (hit(x+12,y,true,nullptr)!=item) continue;
          HWND receiver=main;
          POINT point{x,y};
          for (;;) {
            point={x,y};
            if (!ScreenToClient(receiver,&point)) return true;
            const auto child=ChildWindowFromPointEx(receiver,point,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
            if (!child || child==receiver) break;
            receiver=child;
          }
          DWORD owner=0;
          GetWindowThreadProcessId(receiver,&owner);
          if (receiver==main || owner!=GetCurrentProcessId()) continue;
          itemEditWindow=receiver;
          itemEditEnd={point.x+78,point.y};
          if (external) {
            wchar_t windowClass[64]{};
            if (GetForegroundWindow()!=main || WindowFromPoint(POINT{x,y})!=receiver ||
                !GetClassNameW(receiver,windowClass,64) || std::wcscmp(windowClass,L"REAPERTrackListWindow")) continue;
            std::ostringstream coordinates;
            coordinates << '[' << x << ',' << y << ',' << x+(fade ? -45 : 78) << ']';
            modeProbeResult=coordinates.str();
            return true;
          }
          if (physical) {
            if (GetForegroundWindow()!=main || WindowFromPoint(POINT{x,y})!=receiver ||
                (GetAsyncKeyState(VK_LBUTTON)&0x8000) || !GetCursorPos(&itemEditPreviousCursor)) {
              modeProbeResult="isolated arrange is not the foreground input target";
              return true;
            }
            itemEditScreenEnd={x+(fade ? -45 : 78),y+(fade ? 8 : 0)};
            if (slip) {
              INPUT down{};
              down.type=INPUT_MOUSE;
              down.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
              if (!SetCursorPos(x,y) || SendInput(1,&down,sizeof(down))!=1) return true;
              itemEditUsingInput=true;
              if (scheduleAuditContext([this,main] {
                const auto capture=GetCapture();
                if (GetForegroundWindow()==main && capture && GetAncestor(capture,GA_ROOT)==main &&
                    (GetAsyncKeyState(VK_LBUTTON)&0x8000)) {
                  INPUT movement{};
                  movement.type=INPUT_MOUSE;
                  movement.mi.dx=48;
                  movement.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_MOVE_NOCOALESCE;
                  SendInput(1,&movement,sizeof(movement));
                }
                if (!scheduleAuditContext([this] { releaseAuditItemGesture(); },4500)) releaseAuditItemGesture();
              },125)) modeProbeResult="posted";
              else releaseAuditItemGesture();
              return true;
            }
            if (body) {
              itemEditScreenEnd={std::min(x+160,static_cast<int>(rect.right)-16),y};
              INPUT down{};
              down.type=INPUT_MOUSE;
              down.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
              if (!SetCursorPos(x,y) || SendInput(1,&down,sizeof(down))!=1) return true;
              itemEditUsingInput=true;
              const auto end=itemEditScreenEnd;
              if (scheduleAuditContext([this,main,end] {
                const auto capture=GetCapture();
                if (GetForegroundWindow()==main && capture && GetAncestor(capture,GA_ROOT)==main &&
                    (GetAsyncKeyState(VK_LBUTTON)&0x8000) && SetCursorPos(end.x,end.y)) {
                  POINT local=end;
                  if (ScreenToClient(capture,&local))
                    PostMessageW(capture,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(local.x,local.y));
                }
                if (!scheduleAuditContext([this] { releaseAuditItemGesture(); },4500)) releaseAuditItemGesture();
              },125)) modeProbeResult="posted";
              else releaseAuditItemGesture();
              return true;
            }
            const auto mouseMove=[](POINT at) {
              INPUT movement{};
              movement.type=INPUT_MOUSE;
              movement.mi.dx=MulDiv(at.x-GetSystemMetrics(SM_XVIRTUALSCREEN),65535,GetSystemMetrics(SM_CXVIRTUALSCREEN)-1);
              movement.mi.dy=MulDiv(at.y-GetSystemMetrics(SM_YVIRTUALSCREEN),65535,GetSystemMetrics(SM_CYVIRTUALSCREEN)-1);
              movement.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK|MOUSEEVENTF_MOVE_NOCOALESCE;
              return movement;
            };
            INPUT down{};
            down.type=INPUT_MOUSE;
            down.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
            INPUT begin[]={mouseMove({x,y}),down};
            if (SendInput(2,begin,sizeof(INPUT))==2) {
              itemEditUsingInput=true;
              const auto end=itemEditScreenEnd;
              if (scheduleAuditContext([this,main,end,mouseMove] {
                if (GetForegroundWindow()==main) {
                  auto movement=mouseMove(end);
                  SendInput(1,&movement,sizeof(movement));
                }
                if (!scheduleAuditContext([this] { releaseAuditItemGesture(); },3000))
                  releaseAuditItemGesture();
              })) modeProbeResult="posted";
              else releaseAuditItemGesture();
            }
            return true;
          }
          const auto from=MAKELPARAM(point.x,point.y), to=MAKELPARAM(itemEditEnd.x,itemEditEnd.y);
          if (PostMessageW(receiver,WM_MOUSEMOVE,0,from) && PostMessageW(receiver,WM_LBUTTONDOWN,MK_LBUTTON,from) &&
              PostMessageW(receiver,WM_MOUSEMOVE,MK_LBUTTON,to)) {
            modeProbeResult="posted";
            return true;
          }
          return true;
        }
      }
      modeProbeResult="no usable arrange target ("+std::to_string(hits)+" item hits, "+
        std::to_string(other)+" other hits)";
      return true;
    }
    if (target.rfind("probe-item-edit-active ",0)==0) {
      auto read=reinterpret_cast<double(*)(PCM_source**,int*)>(sdkFunction("GetItemEditingTime2"));
      auto validate=reinterpret_cast<bool(*)(ReaProject*,void*,const char*)>(sdkFunction("ValidatePtr2"));
      if (!read || !validate) return true;
      PCM_source* source=nullptr;
      int flags=0;
      const auto time=read(&source,&flags);
      std::ostringstream result;
      result.precision(17);
      result << std::boolalpha << '[' << time << ',' << flags << ',' << (source!=nullptr) << ','
             << (source && validate(nullptr,source,"PCM_source*")) << ',' << (GetCapture()!=nullptr);
      if (target.rfind("probe-item-edit-active body ",0)==0) {
        POINT current{};
        const bool moved=GetCursorPos(&current) && current.x==itemEditScreenEnd.x && current.y==itemEditScreenEnd.y;
        result << ',' << moved << ',' << bool(GetAsyncKeyState(VK_LBUTTON)&0x8000);
      }
      if (target.rfind("probe-item-edit-active external-",0)==0) {
        PCM_source* sourceOnly=nullptr;
        int flagsOnly=0;
        const auto noFlags=read(&sourceOnly,nullptr);
        const auto noSource=read(nullptr,&flagsOnly);
        const auto neither=read(nullptr,nullptr);
        result << ",[" << noFlags << ',' << (sourceOnly==source) << ',' << noSource << ',' << flagsOnly
               << ',' << neither << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
#endif
    if (target.rfind("probe-lice-clip-representable ",0)==0) {
      auto clip=reinterpret_cast<bool(*)(int*,int*,int*,int*,int,int,int,int)>(sdkFunction("LICE_ClipLine"));
      if (!clip) return true;
      const std::array<std::array<int,8>,3> cases{{
        {5,8,6,20,0,0,-2000000000,100},
        {1000001,20,-1000001,21,0,0,-100000000,100},
        {-2147483647,-9,0,-9,0,0,32,10},
      }};
      std::ostringstream result;
      result << '[' << std::boolalpha;
      for (size_t i=0;i<cases.size();++i) {
        if (i) result << ',';
        auto [x1,y1,x2,y2,left,top,right,bottom]=cases[i];
        const bool visible=clip(&x1,&y1,&x2,&y2,left,top,right,bottom);
        result << '[' << visible << ',' << x1 << ',' << y1 << ',' << x2 << ',' << y2 << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-blit-wide ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto get=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,unsigned int,float,int)>(sdkFunction("LICE_PutPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int)>(sdkFunction("LICE_ClearRect"));
      auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,int,int,float,int)>(sdkFunction("LICE_Blit"));
      if (!create || !destroy || !get || !put || !clear || !blit) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(create(1,12,4),destroy), dest(create(0,12,4),destroy);
      if (!source || !dest) return true;
      auto src=source.get();
      auto dst=dest.get();
      clear(src,0,0,12,4,0,0xff102030);
      clear(dst,0,0,12,4,0,0xff445566);
      put(src,0,1,0xff203040,1,0);
      put(src,3,1,0xffa0b0c0,1,0);
      put(src,7,2,0x804080c0,1,0);
      blit(dst,src,-1000000,0,-1000002,0,1000008,3,1,0);
      blit(dst,src,-2200000,3,-2200001,2,2200013,1,.5f,0x10000);
      blit(dst,src,8,2,7,2,500000,1,1,0xf0);
      blit(dst,nullptr,0,0,0,0,12,4,1,0);
      blit(nullptr,src,0,0,0,0,12,4,1,0);
      blit(dst,src,0,0,0,0,0,3,1,0);
      std::ostringstream result;
      result << '[' << get(dst,1,1) << ',' << get(dst,2,1) << ',' << get(dst,5,1) << ','
             << get(dst,8,2) << ',' << get(dst,8,3) << ',' << get(dst,0,3);
      blit(src,src,1,1,0,1,500000,1,1,0);
      result << ',' << get(src,1,1) << ',' << get(src,4,1) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-blur-clipped ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto get=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,unsigned int,float,int)>(sdkFunction("LICE_PutPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int)>(sdkFunction("LICE_ClearRect"));
      auto blur=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,int,int)>(sdkFunction("LICE_Blur"));
      if (!create || !destroy || !get || !put || !clear || !blur) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(create(1,12,5),destroy), dest(create(0,12,5),destroy);
      if (!source || !dest) return true;
      auto src=source.get();
      auto dst=dest.get();
      clear(src,0,0,12,5,0,0xff080808);
      clear(dst,0,0,12,5,0,0xff010203);
      put(src,3,1,0xffa0b0c0,1,0);
      put(src,8,3,0xffe04080,1,0);
      blur(dst,src,-2,0,-2000000,0,2000010,5);
      blur(dst,nullptr,0,0,0,0,12,5);
      blur(nullptr,src,0,0,0,0,12,5);
      blur(dst,src,0,0,0,0,0,5);
      std::ostringstream result;
      result << '[' << get(dst,0,0) << ',' << get(dst,1,1) << ',' << get(dst,2,1) << ',' << get(dst,6,3)
             << ',' << get(dst,8,3);
      blur(src,src,1,-1,-800000,0,800012,5);
      result << ',' << get(src,1,0) << ',' << get(src,4,0) << ',' << get(src,8,2) << ',' << get(src,11,4) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-clip-degenerate ",0)==0) {
      auto clip=reinterpret_cast<bool(*)(int*,int*,int*,int*,int,int,int,int)>(sdkFunction("LICE_ClipLine"));
      if (!clip) return true;
      const std::array<std::array<int,8>,4> tests{{
        {799980,800015,800110,800015,800000,800000,800000,800060},
        {-900010,-900020,-899900,-899895,-900000,-900000,-899930,-900000},
        {999980,-749990,1000110,-749988,1000000,-750000,999970,-749940},
        {1999999990,1999999985,2000000020,2000000025,2000000000,2000000000,1999999985,1999999990},
      }};
      std::ostringstream result;
      result << '[' << std::boolalpha;
      for (size_t i=0;i<tests.size();++i) {
        if (i) result << ',';
        auto [x1,y1,x2,y2,left,top,right,bottom]=tests[i];
        const bool visible=clip(&x1,&y1,&x2,&y2,left,top,right,bottom);
        result << '[' << visible << ',' << x1 << ',' << y1 << ',' << x2 << ',' << y2 << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-rectangle-extents ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto get=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int)>(sdkFunction("LICE_ClearRect"));
      auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,float,int)>(sdkFunction("LICE_DrawRect"));
      auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,float,int)>(sdkFunction("LICE_FillRect"));
      auto border=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int,float,int)>(
        sdkFunction("LICE_BorderedRect"));
      if (!create || !destroy || !get || !clear || !draw || !fill || !border) return true;
      std::ostringstream result;
      result << '[';
      for (const int mode : {0,1}) {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(mode,1024,6),destroy);
        if (!bitmap) return true;
        if (mode) result << ',';
        auto bm=bitmap.get();
        clear(bm,0,0,1024,6,0,0xff000000);
        border(bm,-800000,0,800900,5,0xff101010,0xff404040,1,0);
        draw(bm,950,4,-15,-2,0xff808080,1,0);
        draw(bm,1000,1,0,3,0xff606060,1,0);
        border(bm,800,4,8,0,0xff202020,0xff303030,1,0);
        draw(bm,900000,1,90,1,0xffdddddd,1,0);
        fill(bm,-1000000,0,1000100,2,0xff123400,1,0);
        fill(bm,99,1,0,1,0xffffffff,1,0);
        fill(nullptr,0,0,1,1,0xffffffff,1,0);
        result << '[' << get(bm,899,2) << ',' << get(bm,900,2) << ',' << get(bm,901,2) << ','
               << get(bm,942,2) << ',' << get(bm,942,3) << ',' << get(bm,1000,3) << ','
               << get(bm,804,4) << ',' << get(bm,804,3) << ',' << get(bm,99,1) << ',' << get(bm,100,1) << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-audit-lice-raster ",0)==0) {
      char operation[24]{};
      int system=0,scale=0,variant=0,source_scale=-1,geometry=0;
      if (std::sscanf(target.c_str(),"probe-audit-lice-raster %23s %d %d %d %d %d",operation,&system,&scale,&variant,&source_scale,&geometry)<4 ||
          system<0 || system>1 || (scale && (!system || (scale!=384 && scale!=128))) || variant<0 || variant>9) return true;
      if (source_scale<0) source_scale=scale;
      if (source_scale && (!system || (source_scale!=384 && source_scale!=128))) return true;
      const std::string_view op=operation;
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto dispose=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_pixel)>(sdkFunction("LICE_Clear"));
      const auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,LICE_pixel,float,int)>(sdkFunction("LICE_PutPixel"));
      if (!create || !dispose || !clear || !put) return true;
      const std::unique_ptr<LICE_IBitmap,decltype(dispose)> owned(create(system,24,24),dispose), input(create(system,12,12),dispose);
      if (!owned || !input) return true;
      auto* bm=owned.get();
      auto* src=input.get();
      const int extent=scale ? 24*scale/256 : 24;
      if (scale && !bm->Extended(LICE_EXT_SET_SCALING,&scale)) return true;
      if (source_scale && !src->Extended(LICE_EXT_SET_SCALING,&source_scale)) return true;
      constexpr LICE_pixel bg=0xff486078u, color=0x804020f0u;
      constexpr int modes[]{0,1,2,3,4,5,0x100,0x10001,0x20000,0x30100};
      constexpr int channels[]{0xf0,0xf3,0xf8,0xff,0x200f3,0x200ff};
      if (geometry==2 && variant>=std::size(channels)) return true;
      const int mode=geometry==2 ? channels[variant] : modes[variant];
      const float alpha=variant==9 ? 0.0f : variant==8 ? 1.0f : .5f;
      const bool aa=variant%2!=0;
      const int x=variant==1 ? -2 : (variant==8 && scale && op=="PutPixel") ? 30 : 2;
      const int text_y=scale==128 && bm->isFlipped() ? 15 : 3;
      const float curve_y=scale==128 ? (bm->isFlipped() ? 17.f : op=="RoundRect" ? 3.f : 5.f) : 10.f;
      const float radius=variant==3 ? 0.0f : 5.5f;
      const double tol=variant==4 ? 0.1 : variant==5 ? 16.0 : 0.75;
      clear(bm,bg);
      if (op=="Blit" || op=="RotatedBlit") {
        clear(src,color);
        const int src_extent=source_scale ? 12*source_scale/256 : 12;
        for (int y=0;y<src_extent;++y) for (int col=0;col<src_extent;++col)
          put(src,col,y,0x80200000u | (col*10)<<8 | y*10,1.0f,LICE_BLIT_IGNORE_SCALING);
      }
      auto glyph=std::array<LICE_pixel_chan,6>{0,90,255,230,10,128};
      const auto draw=[&](auto... args) {
        const auto name="LICE_"+std::string(op);
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,decltype(args)...)>(sdkFunction(name.c_str()));
        if (fn) fn(bm,args...);
        return fn!=nullptr;
      };
      bool invoked=false;
      if (geometry==3) {
        const float clipped_x=variant==3 ? 36.f : variant==1 ? 10.f : 19.f;
        const int clipped_mode=variant==1 ? LICE_BLIT_IGNORE_SCALING : 0;
        if (op=="Arc") invoked=draw(clipped_x,16.f,6.f,variant==2?-1.f:0.f,variant==2?7.f:3.5f,
          color,1.f,clipped_mode,variant!=0);
        if (op=="RoundRect") invoked=draw(clipped_x,12.f,7.f,12.f,3,color,1.f,clipped_mode,variant!=0);
      } else if (op=="Arc") invoked=draw(float(x+5),curve_y,scale==128 && variant!=3 ? 2.f : radius,
        aa?-1.0f:0.0f,aa?2.5f:6.0f,color,alpha,mode,aa);
      else if (op=="Blit") invoked=scale>0 && scale<256 ? draw(src,x,3,1,2,8,6,alpha,mode)
        : draw(src,x,3,1,scale?1:2,8,scale?5:7,alpha,mode);
      else if (op=="BorderedRect") invoked=draw(x,3,variant==3?1:11,8,color,0xff903010u,alpha,mode);
      else if (op=="Circle" || op=="FillCircle") invoked=draw(float(x+5),10.0f,radius,color,alpha,mode,aa);
      else if (op=="DrawCBezier") invoked=draw(double(x),3.,8.,1.,12.,17.,20.,8.,color,alpha,mode,aa,tol);
      else if (op=="FillCBezier") invoked=draw(double(x),3.,8.,1.,12.,17.,20.,8.,variant==3?3:18,color,alpha,mode,aa,tol);
      else if (op=="DrawChar") invoked=draw(x,text_y,variant==3?' ':'A',color,alpha,mode);
      else if (op=="DrawGlyph") invoked=draw(x,3,color,glyph.data(),3,2,alpha,mode);
      else if (op=="DrawRect" || op=="FillRect") invoked=draw(x,3,variant==3?1:11,8,color,alpha,mode);
      else if (op=="DrawText") invoked=draw(x,text_y,variant==3?"":scale==128?"A":variant==5?"A\tB\nC":"AB",color,alpha,mode);
      else if (op=="FillTrapezoid") invoked=draw(x,11,3,6,18,variant==3?3:14,color,alpha,mode);
      else if (op=="FillTriangle") invoked=draw(x,3,11,4,variant==3?11:17,variant==3?4:12,color,alpha,mode);
      else if (op=="GradRect") invoked=draw(x,text_y,scale==128?6:11,scale==128?6:8,.2f,.4f,.8f,variant==3?0.0f:.3f,
        .0125f,-.025f,0.0f,.025f,-.01f,.02f,.0125f,-.015f,mode);
      else if (op=="Line") invoked=draw(float(x)-.25f,3.5f,variant==3?float(x)-.25f:20.25f,variant==3?3.5f:12.5f,color,alpha,mode,aa);
      else if (op=="LineInt") invoked=draw(x,3,variant==3?x:20,variant==3?3:12,color,alpha,mode,aa);
      else if (op=="PutPixel") invoked=draw(x,3,color,alpha,mode);
      else if (op=="RotatedBlit") invoked=geometry==1
        ? draw(src,12,11,variant%2?-9:9,variant%3?-7:7,variant==4?9.25f:1.25f,variant==6?9.0f:2.0f,
               variant==4?-8.0f:8.0f,variant==6?-7.0f:7.0f,aa?-.4f:.7f,aa,alpha,mode,-.5f,1.0f)
        : draw(src,x,3,11,8,1.25f,2.0f,8.0f,7.0f,aa?-.4f:.7f,aa,alpha,mode,-.5f,1.0f);
      else if (op=="RoundRect") invoked=scale==128
        ? draw(float(x),curve_y,5.f,5.f,variant==3?0:2,color,alpha,mode,aa)
        : draw(float(x),3.5f,11.0f,8.0f,variant==3?0:3,color,alpha,mode,aa);
      if (!invoked || !bm->getBits() || bm->getRowSpan()<extent) return true;
      uint32_t hash=2166136261u;
      int changed=0;
      for (int y=0;y<extent;++y) {
        const auto pixels=bm->getBits()+(bm->isFlipped()?extent-1-y:y)*bm->getRowSpan();
        for (int col=0;col<extent;++col) {
          hash=(hash^pixels[col])*16777619u;
          if (pixels[col]!=bg) ++changed;
        }
      }
      modeProbeResult=std::to_string(hash)+" "+std::to_string(changed);
      return true;
    }

    if (target.rfind("probe-audit-lice-mix ",0)==0) {
      char kind[16]{};
      int system=0;
      if (std::sscanf(target.c_str(),"probe-audit-lice-mix %15s %d",kind,&system)!=2 || system<0 || system>1)
        return true;
      const bool on_bitmap=std::string_view(kind)=="put";
      const auto combine=reinterpret_cast<LICE_pixel(*)(LICE_pixel,LICE_pixel,float,int)>(sdkFunction("LICE_CombinePixels"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto dispose=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_pixel)>(sdkFunction("LICE_Clear"));
      const auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,LICE_pixel,float,int)>(sdkFunction("LICE_PutPixel"));
      const auto get=reinterpret_cast<LICE_pixel(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!combine || !create || !dispose || !clear || !put || !get) return true;
      const std::unique_ptr<LICE_IBitmap,decltype(dispose)> bitmap(on_bitmap ? create(system,4,4) : nullptr,dispose);
      if (on_bitmap && !bitmap) return true;
      constexpr LICE_pixel background=0xff486078u,foreground=0x804020f0u;
      std::ostringstream result;
      const auto append=[&](int mode,float alpha) {
        if (on_bitmap) {
          clear(bitmap.get(),background);
          put(bitmap.get(),1,1,foreground,alpha,mode);
          result << get(bitmap.get(),1,1) << ' ';
        } else result << combine(background,foreground,alpha,mode) << ' ';
      };
      for (const int flags:{0,0x100,0x10000,0x10100,0x20000,0x20100,0x30000,0x30100})
        for (int mode=0;mode<6;++mode) append(mode|flags,.5f);
      for (const float alpha:{0.0f,1.0f})
        for (int mode=0;mode<6;++mode) append(mode,alpha);
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-additive-alpha ",0)==0) {
      auto combine=reinterpret_cast<unsigned int(*)(unsigned int,unsigned int,float,int)>(sdkFunction("LICE_CombinePixels"));
      if (!combine) return true;
      constexpr unsigned int background=0xff486078u;
      std::ostringstream result;
      result << '[' << combine(background,0x80102030,-1.5f,1) << ','
             << combine(background,0x80102030,2.25f,1) << ','
             << combine(background,0x80102030,-1.75f,0x10001) << ','
             << combine(background,0x80102030,2.5f,0x10001) << ','
             << combine(background,0x01000000,50000.0f,0x10001) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-signed-window-rect ",0)==0) {
#ifdef _WIN32
      auto correct=reinterpret_cast<void(*)(RECT*)>(sdkFunction("EnsureNotCompletelyOffscreen"));
      auto viewport=reinterpret_cast<void(*)(RECT*,const RECT*,bool)>(sdkFunction("my_getViewport"));
      if (!correct || !viewport) return true;
      const std::array<RECT,4> inputs{{
        {-240000,-180000,-239800,-179850}, {300000,240000,300200,240150},
        {INT32_MIN+1000,64,INT32_MIN+1200,214}, {64,INT32_MAX-1000,264,INT32_MAX-850}
      }};
      const auto emit=[](std::ostringstream& out,const RECT& r) {
        out << '[' << r.left << ',' << r.top << ',' << r.right << ',' << r.bottom << ']';
      };
      std::ostringstream result;
      result << '[';
      for (size_t i=0;i<inputs.size();++i) {
        if (i) result << ',';
        auto rect=inputs[i];
        correct(&rect);
        RECT work{};
        viewport(&work,&rect,true);
        result << '[';
        emit(result,rect);
        result << ',';
        emit(result,work);
        result << ']';
      }
      result << ']';
      modeProbeResult=result.str();
#endif
      return true;
    }
    if (target.rfind("probe-routing-name-status ",0)==0) {
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto master=reinterpret_cast<MediaTrack*(*)(ReaProject*)>(sdkFunction("GetMasterTrack"));
      auto track_name=reinterpret_cast<bool(*)(MediaTrack*,char*,int)>(sdkFunction("GetTrackName"));
      auto send_name=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int)>(sdkFunction("GetTrackSendName"));
      auto receive_name=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int)>(sdkFunction("GetTrackReceiveName"));
      if (!track_at || !master || !track_name || !send_name || !receive_name) return true;
      auto track=track_at(nullptr,0);
      auto target_track=track_at(nullptr,1);
      auto main_track=master(nullptr);
      if (!track || !target_track || !main_track) return true;
      std::ostringstream result;
      result << std::boolalpha << '[';
      const auto read=[&](auto getter,auto... args) {
        char buffer[256]{};
        const bool full=getter(args...,buffer,sizeof buffer);
        const bool no_buffer=getter(args...,nullptr,0);
        result << '[' << full << ',' << no_buffer << ",\"" << buffer << "\"]";
      };
      read(track_name,track);
      result << ',';
      read(track_name,main_track);
      result << ',';
      read(send_name,track,0);
      result << ',';
      read(send_name,track,0x10000000);
      result << ',';
      read(receive_name,target_track,0);
      result << ',';
      read(send_name,track,30000);
      result << ',';
      read(receive_name,target_track,30000);
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-routing-utf8-truncation ",0)==0) {
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto track_name=reinterpret_cast<bool(*)(MediaTrack*,char*,int)>(sdkFunction("GetTrackName"));
      auto send_name=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int)>(sdkFunction("GetTrackSendName"));
      auto receive_name=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int)>(sdkFunction("GetTrackReceiveName"));
      if (!track_at || !track_name || !send_name || !receive_name) return true;
      auto track=track_at(nullptr,0);
      auto target_track=track_at(nullptr,1);
      if (!track || !target_track) return true;
      std::ostringstream result;
      result << std::boolalpha << '[';
      const auto read=[&](auto getter,int capacity,auto... args) {
        std::vector<char> buffer(capacity);
        const bool status=getter(args...,buffer.data(),capacity);
        result << '[' << status;
        for (int i=0;i<std::min(capacity,16);++i) result << ',' << static_cast<unsigned int>(static_cast<unsigned char>(buffer[i]));
        result << ']';
      };
      const bool wide=target.rfind("probe-routing-utf8-truncation wide ",0)==0;
      const std::vector<int> capacities=wide ? std::vector<int>{300000} : std::vector<int>{2,3,4,5};
      for (const int capacity:capacities) {
        if (capacity!=capacities.front()) result << ',';
        result << '[';
        read(track_name,capacity,track);
        result << ',';
        read(send_name,capacity,track,0);
        result << ',';
        read(receive_name,capacity,target_track,0);
        result << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-transport-sample-rate ",0)==0) {
      auto advance=reinterpret_cast<int(*)(ReaProject*,double,double*,INT64*,double,int*,int*)>(
        sdkFunction("AdvancePlaybackPosition"));
      auto loop_count=reinterpret_cast<INT64(*)(ReaProject*,INT64*)>(sdkFunction("GetPlayLoopCnt"));
      if (!advance || !loop_count) return true;
      const INT64 initial_count=loop_count(nullptr,nullptr);
      std::ostringstream result;
      result.precision(17);
      result << "[\"" << initial_count << "\"";
      const auto sample=[&](double start, double rate, int frames) {
        double next=start+frames/rate;
        int flags=0;
        INT64 loops=initial_count;
        const int status=advance(nullptr,start,&next,&loops,rate,&frames,&flags);
        result << ",[" << status << ',' << next << ",\"" << loops << "\"," << frames << ',' << flags << ']';
      };
      if (target.rfind("probe-transport-sample-rate loop ",0)==0) {
        sample(2.9,1000000.25,200000);
      } else {
        for (const double rate : {1000000.25,.5,2.0e8}) sample(1.0,rate,rate<1 ? 1 : 256);
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-armed-id-only ",0)==0) {
      auto get=reinterpret_cast<int(*)(char*,int)>(sdkFunction("GetArmedCommand"));
      if (!get) return true;
      char section[128]{};
      const int full=get(section,sizeof section);
      const int id=get(nullptr,0);
      std::ostringstream result;
      result << '[' << full << ',' << id << ",\"" << section << "\"]";
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-empty-lice-bitmap ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
      auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      auto get_pixel=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto put_pixel=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,unsigned int,float,int)>(sdkFunction("LICE_PutPixel"));
      if (!create || !destroy || !resize || !width || !height || !get_pixel || !put_pixel) return true;
      std::ostringstream result;
      result << std::boolalpha << '[';
      for (int mode : {0,1}) {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(mode,0,0),destroy);
        if (!bitmap) return true;
        auto bm=bitmap.get();
        if (mode) result << ',';
        result << '[' << width(bm) << ',' << height(bm);
        const auto sample=[&](int w,int h) {
          const bool changed=resize(bm,w,h);
          result << ',' << changed << ',' << width(bm) << ',' << height(bm);
        };
        sample(4,4);
        put_pixel(bm,2,2,0xff304050u,1,0);
        result << ',' << get_pixel(bm,2,2);
        sample(0,4);
        sample(4,0);
        sample(0,0);
        sample(0,0);
        sample(4,4);
        put_pixel(bm,2,2,0xff405060u,1,0);
        result << ',' << get_pixel(bm,2,2) << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-audit-needbig-contract ",0)==0) {
      const auto add=reinterpret_cast<int(*)(char**,int*)>(sdkFunction("realloc_cmd_register_buf"));
      const auto resize=reinterpret_cast<bool(*)(char**,int*,int)>(sdkFunction("realloc_cmd_ptr"));
      const auto clear=reinterpret_cast<void(*)(int)>(sdkFunction("realloc_cmd_clear"));
      if (!add || !resize || !clear) return true;
      char initial[16]{};
      initial[0]=23;
      char* first=initial;
      char* later=nullptr;
      int initial_size=sizeof(initial),later_size=0;
      const int token=add(&first,&initial_size);
      if (token<0) return true;
      const int later_token=add(&later,&later_size);
      const bool grown=resize(&first,&initial_size,64);
      const bool kept_external=grown && first==initial;
      if (grown && first && initial_size>=64) { first[0]=46; first[7]=77; first[63]=109; }
      const int grown_size=initial_size;
      const bool shrink=resize(&first,&initial_size,8);
      const int shrink_size=initial_size;
      const int front=first && initial_size>=8 ? first[0] : -1;
      const int last=first && initial_size>=8 ? first[7] : -1;
      const bool zero=resize(&first,&initial_size,0);
      const int zero_size=initial_size;
      clear(token);
      char* next=nullptr;
      int next_size=0;
      const int next_token=add(&next,&next_size);
      if (next_token>=0) clear(next_token);
      std::ostringstream out;
      out << grown << ' ' << grown_size << ' ' << kept_external << ' ' << shrink << ' ' << shrink_size << ' ' << front << ' ' << last
          << ' ' << zero << ' ' << zero_size << ' ' << (later_token>token && next_token==token);
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-peak-source-copy ",0)==0) {
      using Open=PCM_source*(*)(const char*);
      using Build=REAPER_PeakBuild_Interface*(*)(PCM_source*,const char*,int,int);
      using BuildEx=REAPER_PeakBuild_Interface*(*)(PCM_source*,const char*,int,int,int);
      const auto open=reinterpret_cast<Open>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto create=reinterpret_cast<Build>(sdkFunction("PeakBuild_Create"));
      const auto createEx=reinterpret_cast<BuildEx>(sdkFunction("PeakBuild_CreateEx"));
      if (!open || !create || !createEx) return true;
      const auto base=request.substr(0,request.find_last_of('/'));
      const bool extended=target.find("extended ")!=std::string::npos;
      const auto filename=base+(extended?"/sdk-peak-direct-ex.wav":"/sdk-peak-direct.wav");
      std::unique_ptr<PCM_source> original(open(filename.c_str()));
      if (!original) return true;
      auto copy=original->Duplicate();
      if (!copy || copy==original.get()) return true;
      std::unique_ptr<PCM_source> decoder(copy);
      std::unique_ptr<REAPER_PeakBuild_Interface> builder(extended ? createEx(copy,filename.c_str(),48000,1,1)
        : create(copy,filename.c_str(),48000,1));
      if (!builder) return true;
      decoder.release();
      for (int i=0;i<32 && builder->Run();++i) {}
      double max[4]{},min[4]{};
      PCM_source_peaktransfer_t transfer{};
      transfer.nchpeaks=1;
      transfer.numpeak_points=4;
      transfer.peakrate=10;
      transfer.peaks=max;
      transfer.peaks_minvals=min;
      builder->GetPeakInfo(&transfer);
      std::ostringstream out;
      out.precision(17);
      out << '[' << original->GetLength() << ',' << transfer.peaks_out << ",[";
      for (int i=0;i<transfer.peaks_out && i<4;++i) out << (i?",":"") << max[i];
      out << "]]";
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-midi-lyrics-buffer ",0)==0) {
      auto get_track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto read=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int*)>(sdkFunction("GetTrackMIDILyrics"));
      auto register_buffer=reinterpret_cast<int(*)(char**,int*)>(sdkFunction("realloc_cmd_register_buf"));
      auto clear=reinterpret_cast<void(*)(int)>(sdkFunction("realloc_cmd_clear"));
      if (!get_track || !read || !register_buffer || !clear) return true;
      auto track=get_track(nullptr,0);
      if (!track) return true;
      if (target.rfind("probe-midi-lyrics-buffer seed-wide ",0)==0) {
        const auto write=reinterpret_cast<bool(*)(MediaTrack*,int,const char*)>(sdkFunction("SetTrackMIDILyrics"));
        if (!write) return true;
        std::string lyrics;
        for (int i=0;i<8;++i) {
          lyrics+="1."+std::to_string(i%4+1)+"."+std::to_string(i/4+1)+'\t';
          lyrics.append(34000,static_cast<char>('A'+i));
          lyrics+='\t';
        }
        if (!write(track,2,lyrics.c_str())) return true;
      }
      char fixed[4096]{};
      int fixed_capacity=sizeof fixed;
      const bool fixed_ok=read(track,2,fixed,&fixed_capacity);
      char initial[8]{};
      const bool empty=target.find(" zero ")!=std::string::npos;
      char* growing=empty ? nullptr : initial;
      int capacity=empty ? 0 : sizeof initial;
      const int token=register_buffer(&growing,&capacity);
      if (token<0) return true;
      const bool grown_ok=read(track,2,growing,&capacity);
      const auto length=[](const char* data,int size) {
        return static_cast<int>(std::find(data,data+size,char(0))-data);
      };
      const auto hash=[](const char* data,int size) {
        uint32_t result=2166136261u;
        for (int i=0;i<size;++i) result=(result^static_cast<unsigned char>(data[i]))*16777619u;
        return result;
      };
      const int fixed_length=length(fixed,sizeof fixed);
      const int grown_length=growing ? length(growing,capacity) : 0;
      std::ostringstream result;
      result << std::boolalpha << '[' << fixed_ok << ',' << fixed_length << ',' << hash(fixed,fixed_length)
             << ',' << grown_ok << ',' << grown_length << ',' << hash(growing,grown_length)
             << ',' << (growing!=initial) << ',' << capacity << ']';
      clear(token);
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-item-edit-output ",0)==0) {
      auto read=reinterpret_cast<double(*)(PCM_source**,int*)>(sdkFunction("GetItemEditingTime2"));
      if (!read) return true;
      PCM_source* source=nullptr;
      int flags=0, flags_only=0;
      const double both=read(&source,&flags);
      const double flags_omitted=read(&source,nullptr);
      const double source_omitted=read(nullptr,&flags_only);
      const double all_omitted=read(nullptr,nullptr);
      std::ostringstream result;
      result << std::boolalpha << '[' << both << ',' << flags_omitted << ',' << source_omitted << ','
             << all_omitted << ',' << flags << ',' << flags_only << ',' << (source!=nullptr) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-multiply-coefficients ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto pixel=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int)>(sdkFunction("LICE_ClearRect"));
      auto multiply=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,float,float,float,float,float,float,float,float)>(
        sdkFunction("LICE_MultiplyAddRect"));
      if (!create || !destroy || !pixel || !clear || !multiply) return true;
      const bool system=target.rfind("probe-lice-multiply-coefficients system ",0)==0;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(system ? 1 : 0,3,system ? 2 : 1),destroy);
      if (!bitmap) return true;
      auto bm=bitmap.get();
      clear(bm,0,0,3,1,0,0xffffffffu);
      if (system) {
        clear(bm,0,1,3,1,0,0xffffffffu);
        clear(bm,0,0,1,1,0,0xff027fdcu);
        multiply(bm,-100,0,101,1,65536,1,1,1,0,0,0,0);
        std::ostringstream result;
        result << '[' << pixel(bm,0,0) << ',' << pixel(bm,0,1) << ']';
        modeProbeResult=result.str();
        return true;
      }
      clear(bm,0,0,1,1,0,0xff027fdcu);
      multiply(bm,0,0,1,1,2048,0,-1500,1,-4086,70000,330047,0);
      multiply(bm,1,0,1,1,32768,32768,32768,1,32767,32767,32767,0);
      multiply(bm,2,0,1,1,-32768,-32768,-32768,1,-32768,-32768,-32768,0);
      std::ostringstream result;
      result << '[' << pixel(bm,0,0) << ',' << pixel(bm,1,0) << ',' << pixel(bm,2,0);
      multiply(bm,-100,0,101,1,65536,1,1,1,0,0,0,0);
      result << ',' << pixel(bm,0,0) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-numeric-property-writes ",0)==0) {
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto item_at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto get_take=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto get_item_value=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
      auto set_item_value=reinterpret_cast<bool(*)(MediaItem*,const char*,double)>(sdkFunction("SetMediaItemInfo_Value"));
      auto get_take_value=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
      auto set_take_value=reinterpret_cast<bool(*)(MediaItem_Take*,const char*,double)>(sdkFunction("SetMediaItemTakeInfo_Value"));
      auto get_track_value=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      auto set_track_value=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
      auto get_send_value=reinterpret_cast<double(*)(MediaTrack*,int,int,const char*)>(sdkFunction("GetTrackSendInfo_Value"));
      auto set_send_value=reinterpret_cast<bool(*)(MediaTrack*,int,int,const char*,double)>(sdkFunction("SetTrackSendInfo_Value"));
      if (!track_at || !item_at || !get_take || !get_item_value || !set_item_value || !get_take_value ||
          !set_take_value || !get_track_value || !set_track_value || !get_send_value || !set_send_value) return true;
      auto track=track_at(nullptr,0);
      auto item=track ? item_at(track,0) : nullptr;
      auto take=item ? get_take(item) : nullptr;
      if (!take) return true;
      std::ostringstream result;
      result << std::boolalpha << '[';
      const auto sample=[&](auto get,auto set,const char* key,double value,auto... args) {
        const double original=get(args...,key);
        const bool changed=set(args...,key,value);
        const double readback=get(args...,key);
        const bool restored=set(args...,key,original) && get(args...,key)==original;
        result << '[' << changed << ',' << readback << ',' << restored << ']';
      };
      sample(get_item_value,set_item_value,"D_SNAPOFFSET",.125,item);
      result << ',';
      sample(get_take_value,set_take_value,"F_STRETCHFADESIZE",.015625,take);
      result << ',';
      sample(get_track_value,set_track_value,"I_SPACER",1,track);
      result << ',';
      sample(get_send_value,set_send_value,"I_MIDIFLAGS",36,track,0,0);
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-take-marker-name-omission ",0)==0) {
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto item_at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto read=reinterpret_cast<double(*)(MediaItem_Take*,int,char*,int,int*)>(sdkFunction("GetTakeMarker"));
      if (!track_at || !item_at || !active || !read) return true;
      auto track=track_at(nullptr,0);
      auto item=track ? item_at(track,0) : nullptr;
      auto take=item ? active(item) : nullptr;
      if (!take) return true;
      char name[64]{};
      int full_color=0, omitted_color=0;
      const double full=read(take,0,name,sizeof name,&full_color);
      const double color_only=read(take,0,nullptr,0,&omitted_color);
      const double position_only=read(take,0,nullptr,0,nullptr);
      const double missing=read(take,1000,nullptr,0,nullptr);
      std::ostringstream result;
      result << '[' << full << ',' << color_only << ',' << position_only << ',' << missing << ','
             << full_color << ',' << omitted_color << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-large-lice-fill ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto pixel=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,unsigned int,unsigned int,unsigned int)>(sdkFunction("LICE_SimpleFill"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,unsigned int,unsigned int)>(sdkFunction("LICE_ClearRect"));
      auto multiply=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,float,float,float,float,float,float,float,float)>(
        sdkFunction("LICE_MultiplyAddRect"));
      if (!create || !destroy || !pixel || !fill || !clear || !multiply) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,1024,2),destroy);
      if (!bitmap) return true;
      auto bm=bitmap.get();
      clear(bm,0,0,1024,2,0,0xff121212u);
      fill(bm,768,1,0xff303030u,0xffffffffu,0);
      fill(bm,INT32_MIN,1,0xff000000u,0,0);
      fill(nullptr,0,0,0,0,0);
      const auto filled=pixel(bm,768,1);
      clear(bm,-1000000,0,1000768,2,0,0xff202020u);
      const auto cleared=pixel(bm,767,1);
      const auto boundary=pixel(bm,768,1);
      clear(bm,INT32_MAX,0,1,2,0,0);
      clear(bm,0,0,0,2,0,0);
      clear(nullptr,0,0,1,1,0,0);
      multiply(bm,768,0,INT32_MAX,2,2,2,2,1,0,0,0,0);
      const auto adjusted=pixel(bm,768,1);
      const auto preserved=pixel(bm,767,1);
      multiply(bm,0,0,0,2,0,0,0,0,0,0,0,0);
      multiply(nullptr,0,0,1,1,1,1,1,1,0,0,0,0);
      std::ostringstream result;
      result << '[' << filled << ',' << cleared << ',' << boundary << ',' << adjusted << ',' << preserved
             << ',' << pixel(bm,768,1) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-validate-pointers ",0)==0) {
      auto validate=reinterpret_cast<bool(*)(void*,const char*)>(sdkFunction("ValidatePtr"));
      auto validate_in=reinterpret_cast<bool(*)(ReaProject*,void*,const char*)>(sdkFunction("ValidatePtr2"));
      auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      auto get_track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      if (!validate || !validate_in || !enumerate || !get_track) return true;
      auto current=enumerate(-1,nullptr,0);
      auto other=enumerate(1,nullptr,0);
      if (other==current) other=enumerate(0,nullptr,0);
      if (!current || !other || current==other) return true;
      auto track=get_track(current,0);
      auto other_track=get_track(other,0);
      if (!track || !other_track) return true;
      std::ostringstream result;
      result << std::boolalpha << '[' << validate(track,"MediaTrack*") << ','
             << validate(nullptr,"MediaTrack*") << ',' << validate(track,"MediaItem*") << ','
             << validate_in(current,track,"MediaTrack*") << ',' << validate_in(nullptr,track,"MediaTrack*") << ','
             << validate_in(other,track,"MediaTrack*") << ',' << validate_in(other,other_track,"MediaTrack*") << ','
             << validate_in(current,other,"ReaProject*") << ',' << validate_in(other,nullptr,"MediaTrack*") << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-numeric-pointer-properties ",0)==0) {
      auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      auto get_track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto get_item=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto get_take=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto get_source=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      auto track_value=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      auto item_value=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
      auto take_value=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
      auto send_value=reinterpret_cast<double(*)(MediaTrack*,int,int,const char*)>(sdkFunction("GetTrackSendInfo_Value"));
      auto send_info=reinterpret_cast<void*(*)(MediaTrack*,int,int,const char*,void*)>(sdkFunction("GetSetTrackSendInfo"));
      auto envelope_at=reinterpret_cast<TrackEnvelope*(*)(MediaTrack*,int)>(sdkFunction("GetTrackEnvelope"));
      auto envelope_info=reinterpret_cast<bool(*)(TrackEnvelope*,const char*,char*,bool)>(
        sdkFunction("GetSetEnvelopeInfo_String"));
      if (!enumerate || !get_track || !get_item || !get_take || !get_source ||
          !track_value || !item_value || !take_value || !send_value || !send_info || !envelope_at || !envelope_info) return true;
      auto project=enumerate(-1,nullptr,0);
      auto track=get_track(project,0);
      auto target_track=get_track(project,1);
      auto item=track ? get_item(track,0) : nullptr;
      auto take=item ? get_take(item) : nullptr;
      auto source=take ? get_source(take) : nullptr;
      auto envelope=track ? envelope_at(track,0) : nullptr;
      char envelope_key[80]="P_ENV:";
      if (!project || !track || !target_track || !take || !source || !envelope ||
          !envelope_info(envelope,"GUID",envelope_key+6,false)) return true;
      const char* send_envelope_key="P_ENV:<VOLENV";
      const char* absent_envelope_key="P_ENV:<REAWEB_MISSING_ENV";
      auto send_envelope=send_info(track,0,0,send_envelope_key,nullptr);
      const auto kind=[](double value,const void* address) {
        const auto pointer=reinterpret_cast<uintptr_t>(address);
        uint64_t bits=0;
        std::memcpy(&bits,&value,sizeof value);
        if (value==0.0) return "zero";
        if (value==static_cast<double>(pointer)) return "numeric";
        if (bits==pointer) return "bits";
        return "other";
      };
      std::ostringstream result;
      result << "[\"" << kind(track_value(track,"P_PROJECT"),project) << "\",\""
             << kind(item_value(item,"P_TRACK"),track) << "\",\""
             << kind(take_value(take,"P_TRACK"),track) << "\",\""
             << kind(take_value(take,"P_ITEM"),item) << "\",\""
             << kind(take_value(take,"P_SOURCE"),source) << "\",\""
             << kind(send_value(track,0,0,"P_DESTTRACK"),target_track) << "\",\""
             << kind(send_value(target_track,-1,0,"P_SRCTRACK"),track) << "\",\""
             << kind(track_value(target_track,"P_PARTRACK"),track) << "\",\""
             << kind(track_value(track,envelope_key),envelope) << "\",\""
             << kind(send_value(track,0,0,send_envelope_key),send_envelope) << "\",\""
             << kind(send_value(track,0,0,absent_envelope_key),nullptr) << "\"]";
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-lice-clip-wide ",0)==0) {
      auto clip=reinterpret_cast<bool(*)(int*,int*,int*,int*,int,int,int,int)>(sdkFunction("LICE_ClipLine"));
      if (!clip) return true;
      const auto variant=target[sizeof("probe-lice-clip-wide ")-1];
      const int origin=variant=='n' ? INT32_MIN+1000 : 800000;
      int x1=origin-20, y1=origin+15, x2=origin+110, y2=y1;
      if (variant=='o') { y1=origin-12; y2=y1; }
      const bool visible=clip(&x1,&y1,&x2,&y2,origin,origin,origin+100,origin+60);
      std::ostringstream result;
      result << '[' << visible << ',' << x1 << ',' << y1 << ',' << x2 << ',' << y2 << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-media-section-range ",0)==0) {
      const auto variant=target[sizeof("probe-media-section-range ")-1];
      const std::string directory=request.substr(0,request.find_last_of("/\\"));
      const auto file=directory+"/source.wav";
      const double first=variant=='a' ? -.25 : variant=='c' ? -.5 : .25;
      const double last=variant=='a' ? .25 : variant=='b' ? 1.25 : variant=='d' ? 1.5 : .75;
      const double pitch=variant=='p' ? 7 : 0;
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetSelectedTrack"));
      auto count=reinterpret_cast<int(*)(MediaTrack*)>(sdkFunction("CountTrackMediaItems"));
      auto item_at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto length=reinterpret_cast<double(*)(MediaItem*,const char*)>(sdkFunction("GetMediaItemInfo_Value"));
      auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto take_value=reinterpret_cast<double(*)(MediaItem_Take*,const char*)>(sdkFunction("GetMediaItemTakeInfo_Value"));
      auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
      auto insert=reinterpret_cast<int(*)(const char*,int,double,double,double)>(sdkFunction("InsertMediaSection"));
      if (!track_at || !count || !item_at || !length || !active || !take_value || !remove || !insert) return true;
      auto track=track_at(nullptr,0);
      if (!track || count(track)!=0) return true;
      const int status=insert(file.c_str(),0,first,last,pitch);
      const int inserted=count(track);
      auto item=inserted==1 ? item_at(track,0) : nullptr;
      auto take=item ? active(item) : nullptr;
      std::ostringstream result;
      result << '[' << status << ',' << inserted << ',' << (item ? length(item,"D_LENGTH") : 0.)
             << ',' << (take ? take_value(take,"D_STARTOFFS") : 0.);
      if (variant=='p') result << ',' << (take ? take_value(take,"D_PITCH") : 0.);
      result << ']';
      if (item) remove(track,item);
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-render-section-range ",0)==0) {
      std::istringstream command(target.substr(sizeof("probe-render-section-range ")-1));
      char variant=0;
      unsigned sequence=0;
      if (!(command>>variant>>sequence)) return true;
      const std::string directory=request.substr(0,request.find_last_of("/\\"));
      const auto file=directory+(variant=='i' ? "/sdk-03103-missing.wav" : "/source.wav");
      const auto name=std::string("sdk-284-reference-")+variant+"-"+std::to_string(sequence)+".wav";
      const auto output=directory+(variant=='o' ? "/sdk-03103-missing-dir/" : "/")+name;
      const double first=variant=='a' ? -.25 : variant=='c' ? -.5 : variant=='h' ? 0 : .25;
      const double last=variant=='a' ? .25 : variant=='b' ? 1.25 : variant=='d' ? 1.5 : variant=='h' ? .0008 : .75;
      const double rate=variant=='f' ? 256 : variant=='g' ? 512 : variant=='h' ? .00125 : 1;
      auto render=reinterpret_cast<bool(*)(const char*,const char*,double,double,double)>(sdkFunction("RenderFileSection"));
      auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!render || !open || !destroy) return true;
      const bool status=render(file.c_str(),output.c_str(),first,last,rate);
      std::unique_ptr<PCM_source,decltype(destroy)> source(status ? open(output.c_str()) : nullptr,destroy);
      std::ostringstream result;
      result.precision(17);
      result << '[' << status << ',' << (source ? source->GetLength() : 0.) << ',' << std::quoted(name) << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-disk-write-counts ",0)==0) {
      auto mode_of=reinterpret_cast<void(*)(int*,int*,int*)>(sdkFunction("GetPreferredDiskWriteMode"));
      if (!mode_of) return true;
      int mode=0, size=0;
      int counts[2]{-101,-103};
      mode_of(&mode,counts,&size);
      std::ostringstream result;
      result << '[' << mode << ',' << counts[0] << ',' << counts[1] << ',' << size << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-viewport-optional ",0)==0) {
      auto viewport=reinterpret_cast<void(*)(RECT*,const RECT*,bool)>(sdkFunction("my_getViewport"));
      if (!viewport) return true;
      RECT result{}, reference_rect{750000,-700000,750120,-699900};
      const auto variant=target[sizeof("probe-viewport-optional ")-1];
      viewport(&result,variant=='f' ? &reference_rect : nullptr,variant!='m');
      std::ostringstream json;
      json << '[' << result.left << ',' << result.top << ',' << result.right << ',' << result.bottom << ']';
      modeProbeResult=json.str();
      return true;
    }
    if (target.rfind("probe-docker-reset ",0)==0) {
      auto write=reinterpret_cast<void(*)(const char*,int)>(sdkFunction("Dock_UpdateDockID"));
      auto read=reinterpret_cast<int(*)(const char*)>(sdkFunction("GetConfigWantsDock"));
      if (!write || !read) return true;
      constexpr char key[]="reaweb_sdk_285_direct_dock";
      const int start=read(key);
      write(key,15);
      const int assigned=read(key);
      write(key,-1);
      const int cleared=read(key);
      if (start!=-1) write(key,start);
      modeProbeResult="["+std::to_string(start)+","+std::to_string(assigned)+","+std::to_string(cleared)+"]";
      return true;
    }
    if (target.rfind("probe-lice-put-coordinates ",0)==0) {
      using Pixel=unsigned int;
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto get=reinterpret_cast<Pixel(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,Pixel)>(sdkFunction("LICE_Clear"));
      auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,Pixel,float,int)>(sdkFunction("LICE_PutPixel"));
      if (!create || !destroy || !get || !clear || !put) return true;
      const auto variant=target[sizeof("probe-lice-put-coordinates ")-1];
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(variant=='s' ? 1 : 0,2,2),destroy);
      if (!bitmap) return true;
      clear(bitmap.get(),0);
      put(bitmap.get(),1,0,0xff00ff00u,1,0);
      put(bitmap.get(),INT32_MIN,0,0xff0000ffu,1,0);
      put(bitmap.get(),0,INT32_MAX,0xff0000ffu,1,0);
      put(nullptr,0,0,0xff0000ffu,1,0);
      std::ostringstream result;
      result << '[' << get(bitmap.get(),0,0) << ',' << get(bitmap.get(),1,0) << ','
             << get(bitmap.get(),0,1) << ',' << get(bitmap.get(),1,1) << ']';
      modeProbeResult=result.str();
      return true;
    }
    return false;
  }

  void runModeProbe() {
    modeProbeResult="unavailable";
    if (probeNativeValueAdapters()) return;
    constexpr std::string_view secondaryPrefix="probe-midi-secondary-list ";
    constexpr std::string_view transferPrefix="probe-midi-editor-transfer ";
    constexpr std::string_view fileMidiPrefix="probe-independent-midi-file ";
    if (target.rfind("probe-media-tempo ",0)==0) {
      probeMediaTempo();
    } else if (target.rfind("probe-slice-clock ",0)==0) {
      probeSliceClock();
    } else if (target.rfind("probe-midi-winmm ",0)==0) {
#ifdef _WIN32
      unsigned output=0;
      const auto winmm=GetModuleHandleW(L"winmm.dll");
      const auto caps=winmm ? reinterpret_cast<MMRESULT(WINAPI*)(UINT_PTR,LPMIDIOUTCAPSW,UINT)>(GetProcAddress(winmm,"midiOutGetDevCapsW")) : nullptr;
      MIDIOUTCAPSW found{};
      std::array<char,256> name{};
      if (!caps || std::sscanf(target.c_str(),"probe-midi-winmm %u",&output)!=1 || caps(output,&found,sizeof(found))!=MMSYSERR_NOERROR ||
          !WideCharToMultiByte(CP_UTF8,0,found.szPname,-1,name.data(),static_cast<int>(name.size()),nullptr,nullptr)) return;
      modeProbeResult=name.data();
#endif
    } else if (target.rfind("probe-midi-note-off ",0)==0) {
      const auto send=reinterpret_cast<void(*)(int,const char*,int)>(sdkFunction("SendMIDIMessageToHardware"));
      int output=0,channel=0,pitch=0;
      if (!send || std::sscanf(target.c_str(),"probe-midi-note-off %d %d %d",&output,&channel,&pitch)!=3 ||
          output<0 || output>=32 || channel<1 || channel>16 || pitch<0 || pitch>127) return;
      const char bytes[]{static_cast<char>(0x80|(channel-1)),static_cast<char>(pitch),0};
      send(output,bytes,3);
      modeProbeResult="1";
    } else if (target.rfind("probe-cc-frame-map ",0)==0) {
      const auto toPPQ=reinterpret_cast<double(*)(MediaItem_Take*,double)>(sdkFunction("MIDI_GetPPQPosFromProjTime"));
      const auto fromPPQ=reinterpret_cast<double(*)(MediaItem_Take*,double)>(sdkFunction("MIDI_GetProjTimeFromPPQPos"));
      auto* take=fixtureTake(1);
      double tick=0,start=0;
      int earlier=0,later=0,rate=0;
      if (!toPPQ || !fromPPQ || !take || std::sscanf(target.c_str(),"probe-cc-frame-map %lf %lf %d %d %d",
          &tick,&start,&earlier,&later,&rate)!=5 || rate<1) return;
      std::ostringstream out;
      out.precision(17);
      out<<'['<<fromPPQ(take,tick)<<','<<toPPQ(take,start+static_cast<double>(earlier)/rate)<<','
        <<toPPQ(take,start+static_cast<double>(later)/rate)<<']';
      modeProbeResult=out.str();
    } else if (target.rfind("probe-midi-endpoint-replace ",0)==0 || target.rfind("probe-midi-endpoint-topology ",0)==0 ||
               target.rfind("probe-midi-endpoint-prepare ",0)==0 || target.rfind("probe-midi-endpoint-wrong-name ",0)==0 ||
               target.rfind("probe-midi-endpoint-bound-prepare ",0)==0) {
      const bool wrongName=target.rfind("probe-midi-endpoint-wrong-name ",0)==0;
      const bool bound=target.rfind("probe-midi-endpoint-bound-prepare ",0)==0;
      const bool preflight=bound || wrongName || target.rfind("probe-midi-endpoint-prepare ",0)==0;
      const bool topology=preflight || target.rfind("probe-midi-endpoint-topology ",0)==0;
      const auto replace=reinterpret_cast<ReaWeb_ReplaceManagedMidiEndpointBatchFn>(sdkFunction(
        topology ? "ReaWeb_ApplyManagedMidiEndpointTopology" : "ReaWeb_ReplaceManagedMidiEndpointBatch"));
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      const auto prepare=reinterpret_cast<ReaWeb_PrepareManagedMidiEndpointTopologyFn>(sdkFunction("ReaWeb_PrepareManagedMidiEndpointTopology"));
      const auto prepareBound=reinterpret_cast<ReaWeb_PrepareManagedMidiEndpointTopologyForInstanceFn>(
        sdkFunction("ReaWeb_PrepareManagedMidiEndpointTopologyForInstance"));
      char id[96]{};
      unsigned expected[3]{},generations[3]{};
      int outputs[3]{};
      int timeout=0;
      unsigned long long instance=0;
      const auto fields=target.find(' ');
      if (!replace || !name || std::sscanf(target.c_str()+fields," %95s %u %u %d %u %u %d %u %u %d %d %llu",id,
          &expected[0],&generations[0],&outputs[0],&expected[1],&generations[1],&outputs[1],
          &expected[2],&generations[2],&outputs[2],&timeout,&instance)<(bound ? 12 : preflight ? 11 : 10)) return;
      std::array<ReaWeb_MidiEndpointReplacement,3> changes{};
      std::array<std::array<char,1024>,3> names{};
      for (std::size_t i=0;i<changes.size();++i) {
        auto& label=names[i];
        if ((!topology || outputs[i]>=0) &&
            (outputs[i]<0 || !name(outputs[i],label.data(),static_cast<int>(label.size())) || label.back()!=0)) return;
        if (wrongName && outputs[i]>=0) std::strcpy(label.data(),"ReaWeb SDK Wrong Destination");
        changes[i]={expected[i],{generations[i],outputs[i],static_cast<int>(i+1),outputs[i]<0 ? nullptr : label.data()}};
      }
      if (preflight) {
        std::uint64_t ticket=0;
        if (bound && prepareBound) prepareBound(id,changes.data(),static_cast<int>(changes.size()),instance,timeout,&ticket);
        else if (!bound && prepare) prepare(id,changes.data(),static_cast<int>(changes.size()),timeout,&ticket);
        modeProbeResult=std::to_string(ticket);
      } else modeProbeResult=std::to_string(replace(id,changes.data(),static_cast<int>(changes.size())));
    } else if (target.rfind("probe-midi-endpoint-publish ",0)==0) {
      char operation[12]{}, labelMode[12]{}, id[96]{};
      unsigned generation=0;
      int output=-1;
      if (std::sscanf(target.c_str(),"probe-midi-endpoint-publish %11s %11s %95s %u %d",
          operation,labelMode,id,&generation,&output)!=5) return;
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      char live[1024]{};
      if (!name || !name(output,live,sizeof(live))) live[0]=0;
      const bool correct=!std::strcmp(labelMode,"real");
      const char* declared=correct ? live : !std::strcmp(labelMode,"lost") ?
        "ReaWeb SDK Private Destination" : "ReaWeb SDK Wrong Destination";
      if (!std::strcmp(operation,"single")) {
        const auto set=reinterpret_cast<ReaWeb_SetManagedMidiEndpointFn>(sdkFunction("ReaWeb_SetManagedMidiEndpoint"));
        if (set) modeProbeResult=std::to_string(set(id,generation,output,1,declared));
      } else {
        const auto set=reinterpret_cast<ReaWeb_SetManagedMidiEndpointBatchFn>(sdkFunction("ReaWeb_SetManagedMidiEndpointBatch"));
        const ReaWeb_MidiEndpointChange changes[]={{generation,output,1,*live ? live : declared},{generation,output,2,declared}};
        if (set) modeProbeResult=std::to_string(set(id,changes,2));
      }
    } else if (target.rfind("probe-midi-endpoint-direct ",0)==0) {
      char operation[12]{}, labelMode[12]{}, id[96]{};
      unsigned long long instance=0;
      unsigned expected[3]{}, next[3]{};
      int outputs[3]{};
      if (std::sscanf(target.c_str(),"probe-midi-endpoint-direct %11s %11s %95s %llu %u %u %d %u %u %d %u %u %d",
          operation,labelMode,id,&instance,&expected[0],&next[0],&outputs[0],
          &expected[1],&next[1],&outputs[1],&expected[2],&next[2],&outputs[2])!=13) return;
      const bool topology=!std::strcmp(operation,"apply");
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      if (!name) return;
      std::array<ReaWeb_MidiEndpointReplacement,3> changes{};
      std::array<std::array<char,1024>,3> labels{};
      for (std::size_t i=0;i<changes.size();++i) {
        auto& label=labels[i];
        if (outputs[i]>=0) {
          if (!std::strcmp(labelMode,"wrong")) std::strcpy(label.data(),"ReaWeb SDK Wrong Destination");
          else if (!std::strcmp(labelMode,"lost")) std::strcpy(label.data(),"ReaWeb SDK Private Destination");
          else if (!name(outputs[i],label.data(),static_cast<int>(label.size())) || label.back()!=0) return;
        }
        changes[i]={expected[i],{next[i],outputs[i],static_cast<int>(i+1),outputs[i]<0 ? nullptr : label.data()}};
      }
      if (instance) {
        const auto replace=reinterpret_cast<ReaWeb_ReplaceManagedMidiEndpointBatchForInstanceFn>(sdkFunction(
          topology ? "ReaWeb_ApplyManagedMidiEndpointTopologyForInstance" : "ReaWeb_ReplaceManagedMidiEndpointBatchForInstance"));
        if (replace) modeProbeResult=std::to_string(replace(id,changes.data(),static_cast<int>(changes.size()),instance));
      } else {
        const auto replace=reinterpret_cast<ReaWeb_ReplaceManagedMidiEndpointBatchFn>(sdkFunction(
          topology ? "ReaWeb_ApplyManagedMidiEndpointTopology" : "ReaWeb_ReplaceManagedMidiEndpointBatch"));
        if (replace) modeProbeResult=std::to_string(replace(id,changes.data(),static_cast<int>(changes.size())));
      }
    } else if (target.rfind("probe-midi-endpoint-instance ",0)==0) {
      const auto set=reinterpret_cast<ReaWeb_SetManagedMidiEndpointInstanceFn>(sdkFunction("ReaWeb_SetManagedMidiEndpointInstance"));
      char id[96]{};
      int output=-1;
      unsigned long long expected=0,instance=0;
      if (set && std::sscanf(target.c_str(),"probe-midi-endpoint-instance %95s %d %llu %llu",id,&output,&expected,&instance)==4)
        modeProbeResult=std::to_string(set(id,output,expected,instance));
    } else if (target.rfind("probe-midi-output-catalog ",0)==0) {
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      int index=-1;
      std::array<char,1024> label{};
      if (!name || std::sscanf(target.c_str(),"probe-midi-output-catalog %d",&index)!=1) return;
      const bool available=name(index,label.data(),static_cast<int>(label.size()));
      modeProbeResult=std::string(available ? "1" : "0")+' '+label.data();
    } else if (target.rfind("probe-midi-endpoint-confirm ",0)==0) {
      const auto confirm=reinterpret_cast<ReaWeb_ConfirmManagedMidiEndpointTopologyFn>(sdkFunction("ReaWeb_ConfirmManagedMidiEndpointTopology"));
      unsigned long long ticket=0;
      int channel=0,pitch=0;
      if (!confirm || std::sscanf(target.c_str(),"probe-midi-endpoint-confirm %llu %d %d",&ticket,&channel,&pitch)!=3 ||
          pitch<0 || pitch>127) return;
      const auto note=static_cast<std::uint8_t>(pitch);
      modeProbeResult=std::to_string(confirm(ticket,channel,&note,1));
    } else if (target.rfind("probe-midi-endpoint-finish ",0)==0) {
      const auto finish=reinterpret_cast<ReaWeb_FinishManagedMidiEndpointTopologyFn>(sdkFunction("ReaWeb_FinishManagedMidiEndpointTopology"));
      unsigned long long ticket=0;
      int commit=0;
      if (!finish || std::sscanf(target.c_str(),"probe-midi-endpoint-finish %llu %d",&ticket,&commit)!=2) return;
      ReaWeb_MidiEndpointTopologyResult result{};
      const auto status=finish(ticket,commit,&result);
      std::string confirmed;
      for (int channel=0;channel<16;++channel) for (int note=0;note<128;++note)
        if (result.confirmed[channel][note/32]&(1u<<(note%32))) {
          if (!confirmed.empty()) confirmed+=',';
          confirmed+="["+std::to_string(channel+1)+","+std::to_string(note)+"]";
        }
      modeProbeResult="["+std::to_string(status)+",["+confirmed+"]]";
    } else if (target.rfind("probe-midi-endpoint-batch ",0)==0) {
      const auto publish=reinterpret_cast<ReaWeb_SetManagedMidiEndpointBatchFn>(sdkFunction("ReaWeb_SetManagedMidiEndpointBatch"));
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      char id[96]{};
      unsigned generations[3]{};
      int outputs[3]{};
      if (!publish || !name || std::sscanf(target.c_str(),"probe-midi-endpoint-batch %95s %u %d %u %d %u %d",id,
          &generations[0],&outputs[0],&generations[1],&outputs[1],&generations[2],&outputs[2])!=7) return;
      std::array<ReaWeb_MidiEndpointChange,3> changes{};
      std::array<std::array<char,1024>,3> names{};
      for (std::size_t i=0;i<changes.size();++i) {
        auto& label=names[i];
        if (outputs[i]>=0 && (!name(outputs[i],label.data(),static_cast<int>(label.size())) || label.back()!=0)) return;
        changes[i]={generations[i],outputs[i],static_cast<int>(i+1),outputs[i]<0 ? nullptr : label.data()};
      }
      modeProbeResult=std::to_string(publish(id,changes.data(),static_cast<int>(changes.size())));
    } else if (target.rfind("probe-midi-endpoint ",0)==0 || target.rfind("probe-midi-endpoint-channel ",0)==0) {
      using Publish=int(*)(const char*,std::uint32_t,int,int,const char*);
      const auto publish=reinterpret_cast<Publish>(sdkFunction("ReaWeb_SetManagedMidiEndpoint"));
      const auto name=reinterpret_cast<bool(*)(int,char*,int)>(sdkFunction("GetMIDIOutputNameNoAlias"));
      char id[96]{};
      unsigned generation=0;
      int output=0,channel=1;
      std::array<char,1024> found{};
      const bool explicitChannel=target.rfind("probe-midi-endpoint-channel ",0)==0;
      const int parsed=explicitChannel ? std::sscanf(target.c_str(),"probe-midi-endpoint-channel %95s %u %d %d",id,&generation,&output,&channel) :
        std::sscanf(target.c_str(),"probe-midi-endpoint %95s %u %d",id,&generation,&output);
      if (!publish || !name || parsed!=(explicitChannel ? 4 : 3) ||
          (output>=0 && (!name(output,found.data(),static_cast<int>(found.size())) || found.back()!=0))) return;
      modeProbeResult=std::to_string(publish(id,generation,output,channel,output<0 ? nullptr : found.data()));
    } else if (target.rfind("probe-rex-restart ",0)==0) {
#if defined(_M_X64)
      char operation[16]{};
      unsigned failAt=0;
      if (std::sscanf(target.c_str(),"probe-rex-restart %15s %u",operation,&failAt)<1) return;
      if (!std::strcmp(operation,"arm") || !std::strcmp(operation,"arm-detail")) {
        const auto function=reinterpret_cast<DWORD64>(sdkFunction("PlayTrackPreview2Ex"));
        const auto stopFunction=!std::strcmp(operation,"arm-detail") ? reinterpret_cast<DWORD64>(sdkFunction("StopTrackPreview2")) : 0;
        modeProbeResult=(!std::strcmp(operation,"arm-detail") && !stopFunction) ? "0" :
          stockSelectorTrace.startPreview(function,failAt,stopFunction) ? "1" : "0";
      } else if (!std::strcmp(operation,"stop")) {
        const bool disabled=stockSelectorTrace.stop();
        modeProbeResult=std::to_string(disabled)+" "+stockSelectorTrace.editor.counts()+
          " "+std::to_string(stockSelectorTrace.rejected.load());
      } else if (!std::strcmp(operation,"read-detail") && stockSelectorTrace.stop()) {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        modeProbeResult="[";
        for (std::size_t index=0;index<stockSelectorTrace.previewCallCount;++index) {
          if (index) modeProbeResult+=",";
          const auto& first=stockSelectorTrace.previewCalls[0];
          const auto& row=stockSelectorTrace.previewCalls[index];
          modeProbeResult+="["+std::to_string(row.start)+","+std::to_string(row.position)+","+
            std::to_string((row.clock-first.clock)*1000./frequency.QuadPart)+"]";
        }
        modeProbeResult+="]";
      }
#endif
    } else if (target.rfind("probe-clap-load ",0)==0) {
      const auto add=reinterpret_cast<int(*)(MediaTrack*,const char*,bool,int)>(sdkFunction("TrackFX_AddByName"));
      if (auto* track=fixtureTrack(1); track && add)
        modeProbeResult=std::to_string(add(track,"CLAP: ReaWeb SDK MIDI Chase",false,-1000));
    } else if (target.rfind("probe-clap-delete ",0)==0) {
      const auto remove=reinterpret_cast<bool(*)(MediaTrack*,int)>(sdkFunction("TrackFX_Delete"));
      if (auto* track=fixtureTrack(1); track && remove)
        modeProbeResult=remove(track,0) ? "1" : "0";
    } else if (target.rfind("probe-clap-drain ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto requestDrain=module ? reinterpret_cast<void(*)()>(GetProcAddress(module,"reaweb_sdk_request_chase_drain")) : nullptr;
      if (requestDrain) { requestDrain(); modeProbeResult="1"; }
    } else if (target.rfind("probe-clap-status ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto status=module ? reinterpret_cast<int(*)()>(GetProcAddress(module,"reaweb_sdk_chase_drain_status")) : nullptr;
      if (status) modeProbeResult=std::to_string(status());
    } else if (target.rfind("probe-clap-bound ",0)==0) {
      char op[20]{};
      int tab=0;
      if (std::sscanf(target.c_str(),"probe-clap-bound %19s %d",op,&tab)!=2 || tab<0 || tab>1) return;
      const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto* project=enumerate ? enumerate(tab,nullptr,0) : nullptr;
      auto* track=project && getTrack ? getTrack(project,1) : nullptr;
      if (!track) return;
      if (!std::strcmp(op,"load")) {
        const auto add=reinterpret_cast<int(*)(MediaTrack*,const char*,bool,int)>(sdkFunction("TrackFX_AddByName"));
        const auto guid=reinterpret_cast<GUID*(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetFXGUID"));
        const auto value=reinterpret_cast<bool(*)(MediaTrack*,const char*,double)>(sdkFunction("SetMediaTrackInfo_Value"));
        if (!add || !guid || !value) return;
        value(track,"I_PERFFLAGS",2);
        const int index=add(track,"CLAP: ReaWeb SDK MIDI Chase",false,-1000);
        const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
        const auto id=module ? reinterpret_cast<unsigned(*)()>(GetProcAddress(module,"reaweb_sdk_chase_last_instance")) : nullptr;
        if (index<0 || !id || !guid(track,index)) return;
        modeProbeResult="["+std::to_string(id())+","+std::to_string(guid(track,index)->Data1)+"]";
      } else if (!std::strcmp(op,"start")) {
        const auto add=reinterpret_cast<MediaItem*(*)(MediaTrack*)>(sdkFunction("AddMediaItemToTrack"));
        const auto size=reinterpret_cast<bool(*)(MediaItem*,double,bool)>(sdkFunction("SetMediaItemLength"));
        const auto cursor=reinterpret_cast<void(*)(ReaProject*,double,bool,bool)>(sdkFunction("SetEditCurPos2"));
        const auto play=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnPlayButtonEx"));
        if (!add || !size || !cursor || !play) return;
        auto* item=add(track);
        if (!item || !size(item,18,false)) return;
        cursor(project,tab ? 6 : 1,false,false);
        play(project);
        modeProbeResult="1";
      } else if (!std::strcmp(op,"read")) {
        const auto state=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("GetPlayStateEx"));
        const auto time=reinterpret_cast<double(*)(ReaProject*)>(sdkFunction("GetPlayPosition2Ex"));
        if (state && time) modeProbeResult="["+std::to_string(state(project))+","+std::to_string(time(project))+"]";
      } else if (!std::strcmp(op,"activate")) {
        const auto select=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
        if (!select) return;
        select(project);
        modeProbeResult=enumerate(-1,nullptr,0)==project ? "1" : "0";
      } else if (!std::strcmp(op,"bypass") || !std::strcmp(op,"enable")) {
        const auto enable=reinterpret_cast<void(*)(MediaTrack*,int,bool)>(sdkFunction("TrackFX_SetEnabled"));
        if (enable) {enable(track,0,!std::strcmp(op,"enable"));modeProbeResult="1";}
      } else if (!std::strcmp(op,"delete")) {
        const auto remove=reinterpret_cast<bool(*)(MediaTrack*,int)>(sdkFunction("TrackFX_Delete"));
        if (remove) modeProbeResult=remove(track,0) ? "1" : "0";
      } else if (!std::strcmp(op,"stop")) {
        const auto stop=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("OnStopButtonEx"));
        if (stop) {stop(project);modeProbeResult="1";}
      }
    } else if (target.rfind("probe-clap-voice ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto probe=module ? reinterpret_cast<int(*)(unsigned,unsigned)>(GetProcAddress(module,"reaweb_sdk_voice_probe")) : nullptr;
      unsigned instance=0,stage=0;
      if (probe && std::sscanf(target.c_str(),"probe-clap-voice %u %u",&instance,&stage)==2)
        modeProbeResult=std::to_string(probe(instance,stage));
    } else if (target.rfind("probe-clap-lifecycle ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto counts=module ? reinterpret_cast<int(*)(unsigned,unsigned*)>(GetProcAddress(module,"reaweb_sdk_chase_lifecycle")) : nullptr;
      unsigned instance=0, result[3]{};
      if (counts && std::sscanf(target.c_str(),"probe-clap-lifecycle %u",&instance)==1 && counts(instance,result))
        modeProbeResult="["+std::to_string(result[0])+","+std::to_string(result[1])+","+std::to_string(result[2])+"]";
    } else if (target.rfind("probe-window-project-switch ",0)==0) {
      int index=-1;
      const auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      const auto select=reinterpret_cast<void(*)(ReaProject*)>(sdkFunction("SelectProjectInstance"));
      if (!enumerate || !select || std::sscanf(target.c_str(),"probe-window-project-switch %d",&index)!=1 || index<0) return;
      auto* project=enumerate(index,nullptr,0);
      if (!project) return;
      select(project);
      modeProbeResult=enumerate(-1,nullptr,0)==project ? "1" : "0";
    } else if (target.rfind("probe-pcm-revision ",0)==0) {
      if (target.rfind("probe-pcm-revision bump ",0)==0) ++fixturePcmRevision;
      FixtureRevisionedPcm source;
      uint64_t hash=0;
      ReaSample sample=0;
      PCM_source_transfer_t transfer{};
      transfer.nch=transfer.length=1;transfer.samples=&sample;transfer.samplerate=48000;
      source.GetSamples(&transfer);
      if (source.Extended(PCM_SOURCE_EXT_GETHASH,&hash,nullptr,nullptr)==1 && transfer.samples_out==1)
        modeProbeResult="["+std::to_string(hash)+","+std::to_string(sample)+"]";
    } else if (target.rfind("probe-pcm-aba ",0)==0) {
      if (target.rfind("probe-pcm-aba decoders ",0)==0) {
        modeProbeResult=std::to_string(fixturePcmLiveDecoders.load());
        return;
      }
      FixtureRevisionedPcm source;
      uint64_t rev=0,hash=0;
      std::array<ReaSample,2> samples{};
      PCM_source_transfer_t transfer{};
      transfer.nch=1;transfer.length=2;transfer.samples=samples.data();transfer.samplerate=48000;
      if (target.rfind("probe-pcm-aba direct ",0)==0) fixturePcmAba=true;
      source.GetSamples(&transfer);
      source.Extended(REAWEB_SOURCE_EXT_CONTENT_REVISION,&rev,nullptr,nullptr);
      source.Extended(PCM_SOURCE_EXT_GETHASH,&hash,nullptr,nullptr);
      if (target.rfind("probe-pcm-aba arm ",0)==0) fixturePcmAba=true;
      if (target.rfind("probe-pcm-aba arm-tail ",0)==0) fixturePcmTailAba=true;
      modeProbeResult="["+std::to_string(rev)+","+std::to_string(hash)+","+
        std::to_string(samples[0])+","+std::to_string(samples[1])+"]";
    } else if (target.rfind("probe-prepare-memory ",0)==0) {
#ifdef _WIN32
      if (target.rfind("probe-prepare-memory start ",0)==0) {
        modeProbeResult=fixturePrivateBytes.start() ? "1" : "0";
      } else if (target.rfind("probe-prepare-memory stop ",0)==0 && fixturePrivateBytes.sampler.joinable()) {
        fixturePrivateBytes.finish();
        const auto& bytes=fixturePrivateBytes;
        modeProbeResult="["+std::to_string(bytes.first)+","+std::to_string(bytes.peak)+","+
          std::to_string(bytes.last)+","+std::to_string(bytes.samples)+"]";
      }
#endif
    } else if (target.rfind("probe-owned-show-preview ",0)==0) {
#ifdef _WIN32
      int held_pitch=0;
      if (std::sscanf(target.c_str(),"probe-owned-show-preview hold-pitch %d",&held_pitch)==1 &&
          held_pitch>=-1 && held_pitch<=127) {
        fixtureAuditionHeldPitch.store(held_pitch,std::memory_order_relaxed);
        modeProbeResult="1";
        return;
      }
      if (target.rfind("probe-owned-show-preview hold ",0)==0) {
        fixtureAuditionQueryHeld=true;
        fixtureAuditionFinished=0;
        modeProbeResult="1";
        return;
      }
      if (target.rfind("probe-owned-show-preview confirm ",0)==0) {
        fixtureAuditionQueryHeld=false;
        modeProbeResult="1";
        return;
      }
      if (target.rfind("probe-owned-show-preview finished ",0)==0) {
        modeProbeResult=std::to_string(fixtureAuditionFinished.load(std::memory_order_acquire));
        return;
      }
      if (target.rfind("probe-owned-show-preview counters ",0)==0) {
        modeProbeResult="["+std::to_string(fixtureAuditionQueries)+","+
          std::to_string(fixtureAuditionAcknowledged)+","+std::to_string(fixtureAuditionDestroyed)+"]";
        return;
      }
      const bool complete=target.rfind("probe-owned-show-preview complete ",0)==0;
      const bool retain=complete || target.rfind("probe-owned-show-preview retain ",0)==0;
      if (retain || target.rfind("probe-owned-show-preview start ",0)==0) {
        const auto make=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
        const auto destroy=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
        if (!make || !destroy || directMidiPreview) return;
        std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(make(),destroy);
        if (!events) return;
        MIDI_event_t event{};
        event.size=3;
        event.midi_message[0]=0x90; event.midi_message[1]=69; event.midi_message[2]=96;
        events->AddItem(&event);
        directMidiPreview=std::make_unique<FixtureMidiPreview>(retain,complete);
        uint64_t generation=41;
        modeProbeResult=std::to_string(directMidiPreview->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,events.get(),complete?&generation:nullptr,nullptr));
        if (retain) directRetainedEvents=std::move(events);
      } else if (target.rfind("probe-owned-show-preview query ",0)==0 && directMidiPreview) {
        uint64_t generation=0;
        directMidiPreview->Extended(REAWEB_SOURCE_EXT_AUDITION_COMPLETION,&generation,nullptr,nullptr);
        modeProbeResult=std::to_string(generation);
      } else if (target.rfind("probe-owned-show-preview stop ",0)==0 && directMidiPreview) {
        const auto result=directMidiPreview->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,nullptr,nullptr,nullptr);
        modeProbeResult=std::to_string(result);
        if (result>0) {directMidiPreview.reset();directRetainedEvents.reset();}
      }
#endif
    } else if (target.rfind("probe-clap-fx-cross ",0)==0) {
      const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto move=reinterpret_cast<void(*)(MediaTrack*,int,MediaTrack*,int,bool)>(sdkFunction("TrackFX_CopyToTrack"));
      const auto guid=reinterpret_cast<GUID*(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetFXGUID"));
      const auto count=reinterpret_cast<int(*)(MediaTrack*)>(sdkFunction("TrackFX_GetCount"));
      const auto name=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int)>(sdkFunction("TrackFX_GetFXName"));
      auto* from=getTrack ? getTrack(nullptr,1) : nullptr;
      auto* to=getTrack ? getTrack(nullptr,2) : nullptr;
      const auto* prior=from && guid ? guid(from,0) : nullptr;
      char before[256]{},after[256]{};
      if (!prior || !to || !move || !count || !name || !name(from,0,before,sizeof(before))) return;
      const GUID original=*prior;
      const int fromCount=count(from),toCount=count(to);
      if (target.rfind("probe-clap-fx-cross reject ",0)==0) {
        move(from,fromCount,to,toCount,true);
        modeProbeResult=count(from)==fromCount && count(to)==toCount ? "1" : "0";
        return;
      }
      move(from,0,to,toCount,true);
      const auto* arrived=guid(to,toCount);
      const bool moved=arrived && count(from)==fromCount-1 && count(to)==toCount+1 &&
        name(to,toCount,after,sizeof(after)) && !std::strcmp(before,after);
      const bool sameGuid=arrived && !std::memcmp(&original,arrived,sizeof(original));
      modeProbeResult="["+std::to_string(moved)+","+std::to_string(sameGuid)+","+std::to_string(toCount)+"]";
    } else if (target.rfind("probe-clap-fx-move ",0)==0) {
      const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto move=reinterpret_cast<void(*)(MediaTrack*,int,MediaTrack*,int,bool)>(sdkFunction("TrackFX_CopyToTrack"));
      int from=-1,to=-1;
      auto* track=getTrack ? getTrack(nullptr,1) : nullptr;
      if (!track || !move || std::sscanf(target.c_str(),"probe-clap-fx-move %d %d",&from,&to)!=2 || from<0 || to<0) return;
      move(track,from,track,to,true);
      modeProbeResult="1";
    } else if (target.rfind("probe-clap-fx-node ",0)==0) {
      const auto getTrack=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      const auto config=reinterpret_cast<bool(*)(MediaTrack*,int,const char*,char*,int)>(sdkFunction("TrackFX_GetNamedConfigParm"));
      const auto guid=reinterpret_cast<GUID*(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetFXGUID"));
      const auto enabled=reinterpret_cast<bool(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetEnabled"));
      const auto offline=reinterpret_cast<bool(*)(MediaTrack*,int)>(sdkFunction("TrackFX_GetOffline"));
      int fx=-1;
      auto* track=getTrack ? getTrack(nullptr,1) : nullptr;
      if (!track || !config || !guid || !enabled || !offline ||
          std::sscanf(target.c_str(),"probe-clap-fx-node %d",&fx)!=1 || fx<0) return;
      const auto* id=guid(track,fx);
      if (!id) {modeProbeResult="null";return;}
      int parent=-1;
      char text[24]{};
      if (config(track,fx,"parent_container",text,sizeof(text))) std::sscanf(text,"%d",&parent);
      modeProbeResult="["+std::to_string(parent)+","+std::to_string(enabled(track,fx))+","+
        std::to_string(offline(track,fx))+","+std::to_string(id->Data1)+"]";
    } else if (target.rfind("probe-clap-midi-state ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto capture=module ? reinterpret_cast<int(*)(int,int (*)[8],int)>(GetProcAddress(module,"reaweb_sdk_midi_state")) : nullptr;
      char op[12]{};
      if (!capture || std::sscanf(target.c_str(),"probe-clap-midi-state %11s",op)!=1) return;
      int rows[1024][8]{};
      if (!std::strcmp(op,"arm") || !std::strcmp(op,"arm-bank")) {
        modeProbeResult=std::to_string(capture(!std::strcmp(op,"arm-bank") ? 2 : 1,rows,1024));return;
      }
      const auto count=capture(0,rows,1024);
      if (count<0) {modeProbeResult="busy";return;}
      std::ostringstream data;
      data<<'[';
      for (int i=0;i<count;++i) {
        if (i) data<<',';
        data<<'[';
        for (int j=0;j<8;++j) {if (j) data<<',';data<<rows[i][j];}
        data<<']';
      }
      data<<']';
      modeProbeResult=data.str();
    } else if (target.rfind("probe-clap-clock ",0)==0) {
      const auto module=GetModuleHandleW(L"reaweb_sdk_midi_chase.clap");
      const auto clock=module ? reinterpret_cast<int(*)(int,double (*)[7],int,unsigned)>(GetProcAddress(module,"reaweb_sdk_chase_clock")) : nullptr;
      char op[12]{};
      unsigned instance=0;
      if (!clock || std::sscanf(target.c_str(),"probe-clap-clock %11s %u",op,&instance)<1) return;
      double rows[512][7]{};
      if (!std::strcmp(op,"arm")) {modeProbeResult=std::to_string(clock(1,rows,512,instance));return;}
      const int count=clock(0,rows,512,0);
      if (count<0) {modeProbeResult="busy";return;}
      std::ostringstream data;
      data.precision(13);
      data<<'[';
      for (int i=0;i<count;++i) {
        if (i) data<<',';
        data<<'[';
        for (int j=0;j<7;++j) {if (j) data<<',';data<<rows[i][j];}
        data<<']';
      }
      data<<']';
      modeProbeResult=data.str();
    } else if (target.rfind("probe-web-window ",0)==0) {
      int id=0;
      const auto open=reinterpret_cast<bool(*)(int)>(sdkFunction("ReaWeb_IsOpen"));
      if (open && std::sscanf(target.c_str(),"probe-web-window %d",&id)==1)
        modeProbeResult=open(id) ? "1" : "0";
    } else if (target.rfind(secondaryPrefix,0)==0) {
      probeMidiSecondaryList(std::string_view(target).substr(secondaryPrefix.size(),target.find_last_of(' ')-secondaryPrefix.size()));
    } else if (target.rfind(transferPrefix,0)==0) {
      probeMidiEditorTransfer(std::string_view(target).substr(transferPrefix.size(),target.find_last_of(' ')-transferPrefix.size()));
    } else if (target.rfind(fileMidiPrefix,0)==0) {
      probeIndependentMidiFile(std::string_view(target).substr(fileMidiPrefix.size(),target.find_last_of(' ')-fileMidiPrefix.size()));
    } else if (target.rfind("probe-media-release ",0)==0) {
      constexpr std::string_view prefix="probe-media-release ";
      probeMediaFileRelease(std::string_view(target).substr(prefix.size(),target.find_last_of(' ')-prefix.size()));
    } else if (target.rfind("probe-populated-independent-midi ",0)==0) {
      probePopulatedStandaloneMidi();
    } else if (target.rfind("probe-new-independent-midi ",0)==0) {
      probeNewStandaloneMidi(false);
    } else if (target.rfind("probe-loaded-independent-midi ",0)==0) {
      probeNewStandaloneMidi(true);
    } else if (target.rfind("probe-source-operations ",0)==0) {
      probeSourceOperations();
    } else if (target.rfind("probe-midi-size ",0)==0) {
      probePooledSize();
    } else if (target.rfind("probe-midi-samples ",0)==0 || target.rfind("probe-midi-samples-pressure ",0)==0 ||
               target.rfind("probe-midi-samples-phased ",0)==0 || target.rfind("probe-midi-samples-geometry ",0)==0) {
      probeMidiSamples();
    } else if (target.rfind("probe-midi-quant ",0)==0) {
      probeMidiQuantization();
    } else if (target.rfind("probe-midi-timing ",0)==0) {
      probeMidiWriteTiming();
    } else if (target.rfind("probe-midi-cross ",0)==0) {
      probeMidiCrossBlock();
    } else if (target.rfind("probe-midi-take-time ",0)==0) {
      probeMidiTakeTiming();
    } else if (target.rfind("probe-midi-packed ",0)==0) {
      auto* take=fixtureTake(1);
      const auto set=reinterpret_cast<bool(*)(MediaItem_Take*,const char*,int)>(sdkFunction("MIDI_SetAllEvts"));
      auto action=target.substr(sizeof("probe-midi-packed ")-1);
      action.resize(action.find(' '));
      if (!take || !set) return;
#if defined(_WIN32) && defined(_M_X64)
      if (action=="arm") {
        modeProbeResult=stockSelectorTrace.start(reinterpret_cast<PCM_source*>(take),false,1,
          reinterpret_cast<DWORD64>(set)) ? "1" : "0";
        return;
      }
      if (action=="stop") {
        modeProbeResult=std::to_string(stockSelectorTrace.stop())+" "+std::to_string(stockSelectorTrace.writes.load())+
          " "+std::to_string(stockSelectorTrace.rejected.load());
        return;
      }
#endif
      if (action!="set") return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-packed-midi.txt";
      auto* file=std::fopen(path.c_str(),"r");
      if (!file) return;
      char data[32769]{};
      const auto size=std::fread(data,1,sizeof(data),file);
      std::fclose(file);
      if (size%2!=0 || !size || size>=sizeof(data)) return;
      std::vector<char> bytes;
      for (std::size_t at=0;at<size;at+=2) {
        unsigned byte=0;
        if (std::sscanf(data+at,"%2x",&byte)!=1) return;
        bytes.push_back(static_cast<char>(byte));
      }
      modeProbeResult=set(take,bytes.data(),static_cast<int>(bytes.size())) ? "1" : "0";
    } else if (target.rfind("probe-midi-cycle-events ",0)==0) {
      probeMidiCycleEvents();
    } else if (target.rfind("probe-midi-overlap ",0)==0) {
      probeStagedMidiOverlap();
    } else if (target.rfind("probe-midi-embed ",0)==0) {
      probeMidiEmbed();
    } else if (target.rfind("probe-midi-write-fixture ",0)==0) {
      prepareMidiWriteFixture();
    } else if (target.rfind("probe-midi-write-mode ",0)==0) {
      probeMidiWriteModes();
    } else if (target.rfind("probe-midi-curve-options ",0)==0) {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      const auto toggle=reinterpret_cast<int(*)(int,int)>(sdkFunction("GetToggleCommandStateEx"));
      if (!section || !enumerate || !toggle) return;
      const auto group=section(32060);
      if (!group) return;
      modeProbeResult="options";
      for (int i=0;i<16000;++i) {
        const char* label=nullptr;
        const auto action=enumerate(group,i,&label);
        if (!action || !label) break;
        std::string name=label;
        std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (name.find("cc")!=std::string::npos && (name.find("default")!=std::string::npos || name.find("recorded")!=std::string::npos))
          modeProbeResult+=" | "+std::to_string(action)+" "+std::to_string(toggle(32060,action))+" "+name;
      }
    } else if (target.rfind("probe-midi-pool-refresh ",0)==0) {
      refreshMidiPool();
    } else if (target.rfind("probe-slice-decoders ",0)==0) {
      probeOwnedSlices();
    } else if (target.rfind("probe-slice-counters ",0)==0) {
      modeProbeResult=std::to_string(fixtureParentsDestroyed)+" "+std::to_string(fixtureSlicesCreated)+" "+std::to_string(fixtureSlicesDestroyed);
    } else if (target.rfind("probe-midi-preview ",0)==0) {
      probeMidiPreview();
    } else if (target.rfind("probe-delete-short ",0)==0) {
      int trailing=0;
      if (std::sscanf(target.c_str(),"probe-delete-short %d",&trailing)!=1 || trailing<0 || trailing>1) return;
      const auto take=fixtureTake(1);
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto note=reinterpret_cast<bool(*)(MediaItem_Take*,int,bool*,bool*,double*,double*,int*,int*,int*)>(sdkFunction("MIDI_GetNote"));
      if (!take || !get || !note) return;
      auto* source=get(take);
      if (!source) return;
      double length=.125;
      bool deleted=false;
      const int status=source->Extended(PCM_SOURCE_EXT_DELETEMIDINOTES,&length,reinterpret_cast<void*>(static_cast<intptr_t>(trailing)),&deleted);
      modeProbeResult=std::to_string(status)+" "+std::to_string(deleted);
      for (int i=0;i<32;++i) {
        bool selected=false,muted=false;
        double start=0,end=0;
        int channel=0,pitch=0,velocity=0;
        if (!note(take,i,&selected,&muted,&start,&end,&channel,&pitch,&velocity)) break;
        modeProbeResult+=" "+std::to_string(pitch);
      }
    } else if (target.rfind("probe-midi-sync-context ",0)==0) {
      modeProbeResult=std::to_string(syncContextFactories)+" "+std::to_string(syncContextReads);
    } else if (target.rfind("probe-sdk-save-action ",0)==0) {
      int action=0;
      if (saveTraceRegistered && mainWindow && std::sscanf(target.c_str(),"probe-sdk-save-action %d",&action)==1 &&
          (action==40026 || action==40022)) {
        if (action==40022 && !saveDialogTimer) saveDialogTimer=SetTimer(nullptr,0,100,&fillSaveAs);
        modeProbeResult=std::to_string(PostMessageW(mainWindow(),WM_COMMAND,static_cast<WPARAM>(action),0)!=FALSE);
      }
    } else if (target.rfind("probe-midi-context-fixture ",0)==0) {
      const auto create=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromType"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto takeItem=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
      const auto take=fixtureTake(0);
      if (!create || !destroy || !takeItem || !take) return;
      const auto item=takeItem(take);
      std::unique_ptr<PCM_source,decltype(destroy)> source(create(fixturePeakType),destroy);
      if (!source || !item) return;
      const int set=source->Extended(PCM_SOURCE_EXT_SETITEMCONTEXT,item,take,nullptr);
      const int partial=source->Extended(PCM_SOURCE_EXT_SETITEMCONTEXT,item,nullptr,nullptr);
      MediaItem* observedItem=nullptr;
      MediaItem_Take* observedTake=nullptr;
      const int get=source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&observedItem,&observedTake,nullptr);
      const bool matches=observedItem==item && observedTake==take;
      const int clear=source->Extended(PCM_SOURCE_EXT_SETITEMCONTEXT,nullptr,nullptr,nullptr);
      const int empty=source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&observedItem,&observedTake,nullptr);
      std::array<unsigned char,2> upper{0x5a,0x5a}, lower{0x5a,0x5a};
      const int clefs=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,reinterpret_cast<void*>(2),
        upper.data(),lower.data());
      modeProbeResult=std::to_string(set)+" "+std::to_string(partial)+" "+std::to_string(get)+" "+
        std::to_string(matches)+" "+std::to_string(clear)+" "+std::to_string(empty)+" "+
        std::to_string(!observedItem && !observedTake)+" "+std::to_string(clefs)+" "+
        std::to_string(upper[0])+" "+std::to_string(lower[0])+" "+std::to_string(upper[1]==0x5a && lower[1]==0x5a);
    } else if (target.rfind("probe-midi-bitmap ",0)==0 || target.rfind("probe-midi-bitmap-detached ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto draw=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !draw || !create || !destroy || !clear || !pixel) return;
      constexpr int points=32,height=64;
      constexpr uint32_t background=0xff244668u;
      double highs[points*4]{}, lows[points*4]{};
      PCM_source_peaktransfer_t block{};
      block.peakrate=32;
      block.samplerate=48000;
      block.nchpeaks=1;
      block.numpeak_points=points;
      block.peaks=highs;
      block.peaks_minvals=lows;
      if (target.rfind("probe-midi-bitmap-detached ",0)==0) {
        std::fill(highs+2,highs+7,2.);
        block.output_mode=PCM_source_peaktransfer_t::PEAKTRANSFER_MIDI_NOTE_MODE;
        block.peaks_out=points;
        block.peaks_minvals_used=1;
      } else source->GetPeakInfo(&block);
      modeProbeResult=std::to_string(block.output_mode)+" "+std::to_string(block.peaks_out)+" "+
        std::to_string(block.peaks_minvals_used);
      for (auto* values:{highs,lows}) for (int i=0;i<points;++i) {
        char value[32];
        std::snprintf(value,sizeof(value),"%.17g",values[i]);
        modeProbeResult+=" "+std::string(value);
      }
      if (block.peaks_out!=points) return;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,points,height),destroy);
      if (!bitmap) return;
      double noteHighs[points], noteLows[points];
      std::copy_n(highs,points,noteHighs);
      std::copy_n(lows,points,noteLows);
      for (int mode=2;mode<=4;++mode) for (bool minima:{false,true}) for (int variant=0;variant<3;++variant) {
        auto input=block;
        input.output_mode=mode;
        input.peaks_minvals=minima ? lows : nullptr;
        input.peaks_minvals_used=minima;
        if (variant==2) {
          std::fill_n(highs,points,0.0);
          std::fill_n(lows,points,0.0);
        } else {
          std::copy_n(noteHighs,points,highs);
          std::copy_n(noteLows,points,lows);
        }
        std::fill(highs+points,std::end(highs),variant==1 ? 96. : .0);
        std::fill(lows+points,std::end(lows),variant==1 ? 48. : .0);
        clear(bitmap.get(),background);
        const auto output=draw(&input,1,points,height,bitmap.get());
        uint32_t hash=2166136261u;
        int changed=0;
        for (int y=0;y<height;++y) for (int x=0;x<points;++x) {
          const auto color=pixel(bitmap.get(),x,y);
          hash=(hash^color)*16777619u;
          changed+=color!=background;
        }
        modeProbeResult+=" "+std::to_string(output==bitmap.get())+" "+std::to_string(changed)+" "+std::to_string(hash);
      }
    } else if (target.rfind("probe-source-mutations ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
      REAPER_pcmsrc_igntempo_info settings{1,0,97,5,4},output{};
      const int setTempo=source->Extended(PCM_SOURCE_EXT_SET_IGNTEMPO,&settings,nullptr,nullptr);
      const int readTempo=source->Extended(PCM_SOURCE_EXT_GET_IGNTEMPO,&output,nullptr,nullptr);
      const auto readLyrics=[&](int flag) {
        char lyrics[2048]{};
        int length=sizeof(lyrics);
        const int result=source->Extended(PCM_SOURCE_EXT_GET_LYRICS,lyrics,&length,
          reinterpret_cast<void*>(static_cast<intptr_t>(flag)));
        return std::make_pair(result,std::string(lyrics,std::find(std::begin(lyrics),std::end(lyrics),'\0')));
      };
      const auto before=readLyrics(2);
      std::string encoding;
      int setLyrics=0;
      for (const char* position:{"1.1.2","1.1.20","480","0.25","0.5","0"}) {
        auto lyrics=std::string(position)+"\tSDK native lyric\t";
        setLyrics=source->Extended(PCM_SOURCE_EXT_SET_LYRICS,lyrics.data(),nullptr,nullptr);
        if (readLyrics(0).second.find("SDK native lyric")!=std::string::npos) {
          encoding=position;
          break;
        }
      }
      const auto raw=readLyrics(0), formatted=readLyrics(2);
      modeProbeResult=std::to_string(setTempo)+" "+std::to_string(readTempo)+" "+
        std::to_string(output.enable_override)+" "+std::to_string(output.flags)+" "+std::to_string(output.bpm)+" "+
        std::to_string(output.measure_len)+" "+std::to_string(output.denom)+" "+std::to_string(before.first)+" "+
        std::to_string(setLyrics)+" "+std::to_string(raw.first)+" "+std::to_string(formatted.first)+
        " | "+encoding+" | "+before.second+" | "+raw.second+" | "+formatted.second+" | end";
    } else if (target.rfind("probe-peak-snapshot-file ",0)==0) {
#ifdef _WIN32
      static HANDLE writer=INVALID_HANDLE_VALUE;
      const auto file=std::filesystem::u8path(request).parent_path()/"sdk-peak-snapshot-editable.wav";
      if (target.rfind("probe-peak-snapshot-file active ",0)==0) {
        const auto candidate=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
          nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        const auto lock_error=candidate==INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (candidate!=INVALID_HANDLE_VALUE) CloseHandle(candidate);
        int count=0;
        std::uintmax_t bytes=0;
        std::error_code error;
        for (const auto& entry:std::filesystem::directory_iterator(std::filesystem::temp_directory_path(),error)) {
          if (entry.path().filename().wstring().rfind(L"reaweb-peak-",0)!=0) continue;
          ++count;
          const auto size=std::filesystem::file_size(entry.path()/"source.wav",error);
          if (!error) bytes=std::max(bytes,size);
        }
        modeProbeResult="["+std::to_string(count)+","+std::to_string(bytes)+","+std::to_string(lock_error)+"]";
      } else if (target.rfind("probe-peak-snapshot-file path ",0)==0) {
        fixturePeakSnapshotPath=file.u8string();
        modeProbeResult="1";
      } else if (target.rfind("probe-peak-snapshot-file hold ",0)==0) {
        if (writer!=INVALID_HANDLE_VALUE) return;
        writer=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
          nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        modeProbeResult=writer!=INVALID_HANDLE_VALUE ? "1" : "0";
      } else if (target.rfind("probe-peak-snapshot-file release ",0)==0) {
        if (writer!=INVALID_HANDLE_VALUE) CloseHandle(std::exchange(writer,INVALID_HANDLE_VALUE));
        modeProbeResult="1";
      } else {
        const bool restore=target.rfind("probe-peak-snapshot-file restore ",0)==0;
        std::fstream stream(file,std::ios::in|std::ios::out|std::ios::binary);
        constexpr auto offset=44+(22*48000+17)*8*2;
        stream.seekg(offset);
        std::int16_t before=0;
        stream.read(reinterpret_cast<char*>(&before),sizeof(before));
        if (!stream) return;
        const std::int16_t after=restore ? -4000 : 32700;
        stream.seekp(offset);
        stream.write(reinterpret_cast<const char*>(&after),sizeof(after));
        stream.close();
        if (stream) modeProbeResult="["+std::to_string(before)+","+std::to_string(after)+"]";
      }
#endif
    } else if (target.rfind("probe-peak-lossy ",0)==0) {
      char format[4]{};
      int tail=0;
      if (std::sscanf(target.c_str(),"probe-peak-lossy %3s %d",format,&tail)!=2 ||
          (std::strcmp(format,"mp3") && std::strcmp(format,"ogg") && std::strcmp(format,"wv"))) return;
      const auto open=reinterpret_cast<PCM_source*(*)(const char*,bool)>(sdkFunction("PCM_Source_CreateFromFileEx"));
      const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto render=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      if (!open || !release || !create || !destroy || !clear || !pixel || !render) return;
      const auto file=std::filesystem::u8path(request).parent_path()/(std::string("sdk-peak-lossy.")+format);
      std::unique_ptr<PCM_source,decltype(release)> src(open(file.u8string().c_str(),false),release);
      if (!src || !src->IsAvailable() || src->GetNumChannels()!=2 || src->GetSampleRate()!=48000) return;
      std::unique_ptr<PCM_source,decltype(release)> decoder(src->Duplicate(),release);
      if (!decoder || !decoder->IsAvailable()) return;
      constexpr int points=8,rate=48000,height=64;
      constexpr double peak_rate=4;
      const int width=tail ? 2 : points;
      const double start=tail ? 5.44 : .66;
      const auto duration=src->GetLength();
      const auto limit=static_cast<int>(std::ceil(std::min(2.,duration-start)*rate-1e-8));
      if (limit<1 || limit>rate*2) return;
      ReaSample high[points*2]{},low[points*2]{},samples[2048]{};
      int offset=0,filled=0;
      while (offset<limit) {
        PCM_source_transfer_t block{};
        block.time_s=block.absolute_time_s=start+static_cast<double>(offset)/rate;
        block.length=std::min(1024,limit-offset);
        block.samples=samples;block.samplerate=rate;block.nch=2;
        decoder->GetSamples(&block);
        if (block.samples_out<=0 || block.samples_out>block.length) break;
        for (int frame=0;frame<block.samples_out;++frame) {
          const int bin=(offset+frame)/(rate/4);
          for (int ch=0;ch<2;++ch) {
            const auto sample=samples[frame*2+ch];
            const auto i=bin*2+ch;
            if (bin==filled) high[i]=low[i]=sample;
            else {high[i]=std::max(high[i],sample);low[i]=std::min(low[i],sample);}
          }
          filled=bin+1;
        }
        offset+=block.samples_out;
      }
      if (filled<width) return;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,width,height),destroy);
      if (!bitmap) return;
      clear(bitmap.get(),0x12345678);
      PCM_source_peaktransfer_t peaks{};
      peaks.start_time=start;peaks.peakrate=peak_rate;peaks.samplerate=rate;
      peaks.nchpeaks=2;peaks.numpeak_points=points;peaks.peaks_out=filled;
      peaks.peaks=high;peaks.peaks_minvals=low;peaks.peaks_minvals_used=1;
      if (render(&peaks,1,width,height,bitmap.get())!=bitmap.get()) return;
      std::uint32_t hash=2166136261u;
      unsigned changed=0;
      for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const auto value=pixel(bitmap.get(),x,y);
        hash=(hash^value)*16777619u;
        changed+=value!=0x12345678u;
      }
      modeProbeResult="[\""+std::string(src->GetType())+"\","+std::to_string(offset)+","+std::to_string(filled)+","+
        std::to_string(hash)+","+std::to_string(changed)+"]";
    } else if (target.rfind("probe-peak-segmented ",0)==0) {
      const auto render=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      if (!render || !create || !destroy || !pixel || !clear) return;
      const bool tail=target.rfind("probe-peak-segmented tail ",0)==0;
      const bool triple=target.rfind("probe-peak-segmented three ",0)==0;
      const bool flac=target.rfind("probe-peak-segmented flac ",0)==0;
      const bool snapshot=flac || target.rfind("probe-peak-segmented snapshot ",0)==0;
      constexpr int rate=48000,channels=8,height=96,seam=(8*1024*1024)/channels;
      const int frames=(triple ? 46 : 24)*rate;
      const int points=triple ? 52 : tail ? 33 : 24, used=tail ? FixtureRevisionedPcm::short_frames : frames;
      const double peak_rate=triple ? 1.13 : tail ? 1.37 : 1.;
      FixtureRevisionedPcm source(true,tail,triple);
      std::vector<ReaSample> samples(frames*channels);
      PCM_source_transfer_t pcm{};
      pcm.samples=samples.data();
      pcm.nch=channels;pcm.samplerate=rate;pcm.length=frames;
      const auto state=fixturePcmRevision;
      if (snapshot) {
        const auto open=reinterpret_cast<PCM_source*(*)(const char*,bool)>(sdkFunction("PCM_Source_CreateFromFileEx"));
        const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
        if (!open || !release) return;
        const auto file=std::filesystem::u8path(request).parent_path()/(flac ? "sdk-peak-snapshot-ref.flac" : "sdk-peak-snapshot-ref.wav");
        std::unique_ptr<PCM_source,decltype(release)> native(open(file.u8string().c_str(),false),release);
        if (!native || native->GetNumChannels()!=channels || (flac && std::strcmp(native->GetType(),"FLAC"))) return;
        for (int offset=0;offset<frames;) {
          pcm.time_s=pcm.absolute_time_s=static_cast<double>(offset)/rate;
          pcm.samples=samples.data()+offset*channels;
          pcm.length=std::min(4096,frames-offset);
          pcm.samples_out=0;
          native->GetSamples(&pcm);
          if (pcm.samples_out!=pcm.length) return;
          offset+=pcm.samples_out;
        }
      } else {
        source.GetSamples(&pcm);
        if (pcm.samples_out!=used) return;
      }
      std::vector<ReaSample> high(points*channels),low(points*channels);
      for (int p=0;p<points;++p) for (int ch=0;ch<channels;++ch) {
        const auto index=p*channels+ch;
        const int first=static_cast<int>(std::ceil(p*rate/peak_rate));
        const int end=std::min(used,static_cast<int>(std::ceil((p+1)*rate/peak_rate)));
        if (first>=end) return;
        high[index]=low[index]=samples[first*channels+ch];
        for (int f=first+1;f<end;++f) {
          high[index]=std::max(high[index],samples[f*channels+ch]);
          low[index]=std::min(low[index],samples[f*channels+ch]);
        }
      }
      PCM_source_peaktransfer_t peaks{};
      peaks.nchpeaks=channels;peaks.peakrate=peak_rate;peaks.samplerate=rate;
      peaks.numpeak_points=peaks.peaks_out=points;
      peaks.peaks=high.data();peaks.peaks_minvals=low.data();peaks.peaks_minvals_used=1;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,points,height),destroy);
      if (!bitmap) return;
      clear(bitmap.get(),0x12345678);
      if (render(&peaks,1,points,height,bitmap.get())!=bitmap.get()) return;
      uint32_t hash=2166136261u;
      for (int y=0;y<height;++y) for (int x=0;x<points;++x) hash=(hash^pixel(bitmap.get(),x,y))*16777619u;
      modeProbeResult="["+std::to_string(hash)+","+std::to_string(seam)+","+
        std::to_string(samples[(seam-1)*channels])+","+std::to_string(samples[seam*channels])+","+std::to_string(state)+
        (tail || triple || snapshot ? ","+std::to_string(used) : "")+"]";
    } else if (target.rfind("probe-peak-source-audio ",0)==0 || target.rfind("probe-peak-resample ",0)==0 ||
               target.rfind("probe-peak-mirror ",0)==0 || target.rfind("probe-peak-decoded ",0)==0 ||
               target.rfind("probe-peak-paged ",0)==0) {
      const bool mirror=target.rfind("probe-peak-mirror ",0)==0;
      const bool paged=target.rfind("probe-peak-paged ",0)==0;
      const bool decoded=paged || target.rfind("probe-peak-decoded ",0)==0;
      const bool envelope=mirror || decoded || target.rfind("probe-peak-resample ",0)==0;
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto release=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto render=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      int mode=0, width=0, minimum=0;
      if (!open || !release || !render || !create || !destroy || !pixel || !clear ||
          std::sscanf(target.c_str(),"%*s %d %d %d",&mode,&width,&minimum)!=3 ||
          mode<0 || mode>1 || width<1 || width>(envelope ? 64 : 25)) return;
      const auto file=request.substr(0,request.find_last_of("/\\")+1)+
        (paged ? "sdk-peak-paged.wav" : decoded ? "sdk-peak-decoded.wav" : "sdk-peak-pulses.wav");
      std::unique_ptr<PCM_source,decltype(release)> source(mirror ? new FixturePeakSource(true) : open(file.c_str()),release);
      if (!source || !source->IsAvailable()) return;
      if (!decoded && source->PeaksBuild_Begin()) {
        for (int i=0;i<32 && source->PeaksBuild_Run()>0;++i) {}
        source->PeaksBuild_Finish();
      }
      ReaSample high[64]{},low[64]{};
      PCM_source_peaktransfer_t block{};
      block.peaks=high;
      block.peaks_minvals=low;
      block.peakrate=paged ? 12 : decoded ? 200 : 40;
      block.samplerate=48000;
      block.start_time=decoded ? .001 : .05;
      block.numpeak_points=paged ? 10 : decoded ? 13 : 25;
      const int channels=paged ? 6 : mirror ? 1 : 2;
      block.nchpeaks=channels;
      int negativeMaxima=0;
      if (decoded) {
        const int frames=(paged ? 33007 : 2507)-48, binSize=paged ? 4000 : 240;
        std::vector<ReaSample> samples(frames*channels);
        PCM_source_transfer_t audio{};
        audio.time_s=audio.absolute_time_s=.001;
        audio.samplerate=48000;
        audio.nch=channels;
        audio.length=frames;
        audio.samples=samples.data();
        source->GetSamples(&audio);
        if (audio.samples_out!=frames) return;
        for (int first=0;first<frames;first+=binSize) {
          const int point=block.peaks_out++;
          for (int ch=0;ch<channels;++ch) {
            ReaSample lo=samples[channels*first+ch],hi=lo;
            for (int frame=first+1;frame<std::min(first+binSize,frames);++frame) {
              lo=std::min(lo,samples[channels*frame+ch]);
              hi=std::max(hi,samples[channels*frame+ch]);
            }
            high[channels*point+ch]=hi;
            low[channels*point+ch]=lo;
            negativeMaxima+=hi<0;
          }
        }
        block.peaks_minvals_used=1;
      } else source->GetPeakInfo(&block);
      if (block.peaks_out<0 || block.peaks_out>25 || block.nchpeaks!=channels) return;
      const bool nativeMinimum=block.peaks_minvals_used!=0;
      if (mirror) {
        std::transform(high,high+block.peaks_out,low,[](ReaSample value) {return -value;});
        block.peaks_minvals_used=1;
      }
      const auto source_points=block.peaks_out;
      block.output_mode=mode;
      std::vector<ReaSample> high_resampled(width*channels),low_resampled(width*channels);
      if (envelope && source_points) {
        for (int column=0;column<width;++column) {
          const auto left=static_cast<int>(std::floor(static_cast<double>(column)*source_points/width));
          const auto right=std::max(left+1,static_cast<int>(std::floor(static_cast<double>(column+1)*source_points/width)));
          for (int channel=0;channel<channels;++channel) {
            auto top=high[left*channels+channel],bottom=low[left*channels+channel];
            for (int sample=left+1;sample<right;++sample) {
              top=std::max(top,high[sample*channels+channel]);
              bottom=std::min(bottom,low[sample*channels+channel]);
            }
            high_resampled[column*channels+channel]=top;
            low_resampled[column*channels+channel]=bottom;
          }
        }
        block.peaks=high_resampled.data();
        block.peaks_minvals=low_resampled.data();
        block.peakrate*=static_cast<double>(width)/source_points;
        block.peaks_out=block.numpeak_points=width;
      }
      int filled=0;
      bool drawn=false;
      uint32_t hash=2166136261u;
      if (block.peaks_out>=width) {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,width,64),destroy);
        if (!bitmap) return;
        clear(bitmap.get(),0x12345678u);
        if (!minimum) {block.peaks_minvals=nullptr;block.peaks_minvals_used=0;}
        drawn=render(&block,1,width,64,bitmap.get())==bitmap.get();
        if (drawn) for (int y=0;y<64;++y) for (int x=0;x<width;++x) {
          const auto value=pixel(bitmap.get(),x,y);
          hash=(hash^value)*16777619u;
          filled+=value!=0;
        }
      }
      int negative=0,asymmetric=0;
      for (int i=0;i<source_points;++i) {
        for (int ch=0;ch<channels;++ch) negative+=low[channels*i+ch]<0;
        if (channels==2) asymmetric+=high[2*i]!=high[2*i+1] || low[2*i]!=low[2*i+1];
      }
      modeProbeResult="["+std::to_string(source_points)+","+std::to_string(negative)+","+std::to_string(asymmetric)+","+
        std::to_string(drawn)+","+std::to_string(hash)+","+std::to_string(filled)+","+
        std::to_string(mirror ? nativeMinimum : block.peaks_minvals_used)+
        (decoded ? ","+std::to_string(negativeMaxima) : "")+"]";
    } else if (target.rfind("probe-peak-expanded ",0)==0) {
      const auto render=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!render || !create || !destroy || !pixel) return;
      const double maxima[]={.125,.375,.875,.125,.25,.75,.0625,.25};
      const double minima[]={-.03125,-.25,-.625,-.0625,-.125,-.5,-.0625,-.1875};
      modeProbeResult="[";
      for (int variant=0;variant<3;++variant) {
        const bool mirror=variant!=0;
        const int width=variant==2 ? 4 : 37,height=48;
        ReaSample high[74]{},low[74]{};
        int point=0;
        for (int bin=0;bin<4;++bin) for (;point<((bin+1)*width+3)/4;++point)
          for (int ch=0;ch<2;++ch) {
            const int at=bin*2+ch;
            high[point*2+ch]=maxima[at];
            low[point*2+ch]=mirror ? -maxima[at] : minima[at];
          }
        PCM_source_peaktransfer_t block{};
        block.peaks=high;
        block.peaks_minvals=low;
        block.peaks_minvals_used=1;
        block.peakrate=10*width;
        block.samplerate=48000;
        block.peaks_out=block.numpeak_points=width;
        block.nchpeaks=2;
        block.output_mode=variant==1 ? PCM_source_peaktransfer_t::PEAKTRANSFER_WAVEFORM_MODE : 0;
        auto* bitmap=create(0,width,height);
        if (!bitmap) return;
        const auto output=render(&block,1,width,height,bitmap);
        uint32_t hash=2166136261u;
        int nonzero=0;
        for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
          const auto value=pixel(bitmap,x,y);
          hash=(hash^value)*16777619u;
          nonzero+=value!=0;
        }
        if (variant) modeProbeResult+=',';
        modeProbeResult+="["+std::to_string(output==bitmap)+","+std::to_string(hash)+","+std::to_string(nonzero)+"]";
        destroy(bitmap);
      }
      modeProbeResult+=']';
    } else if (target.rfind("probe-midi-smpte ",0)==0 || target.rfind("probe-midi-smpte-",0)==0) {
      using Create=PCM_sink*(*)(const char*,const char*,int,double,int);
      using CreateEx=PCM_sink*(*)(ReaProject*,const char*,const char*,int,double,int);
      const auto create=reinterpret_cast<Create>(sdkFunction("PCM_Sink_CreateMIDIFile"));
      const auto createEx=reinterpret_cast<CreateEx>(sdkFunction("PCM_Sink_CreateMIDIFileEx"));
      const auto createEvents=reinterpret_cast<MIDI_eventlist*(*)()>(sdkFunction("MIDI_eventlist_Create"));
      const auto destroyEvents=reinterpret_cast<void(*)(MIDI_eventlist*)>(sdkFunction("MIDI_eventlist_Destroy"));
      if (!create || !createEx || !createEvents || !destroyEvents) return;
      std::unique_ptr<MIDI_eventlist,decltype(destroyEvents)> events(createEvents(),destroyEvents);
      if (!events) return;
      int division=0xe728, bpm=120, frames=480;
      if (target.rfind("probe-midi-smpte-",0)==0 &&
          std::sscanf(target.c_str(),"probe-midi-smpte-%d-%d-%d",&division,&bpm,&frames)<2) return;
      if (frames<1 || frames>480000) return;
      MIDI_event_t noteOn{frames,3,{0x90,60,96}}, noteOff{2*frames,3,{0x80,60,0}};
      events->AddItem(&noteOn);
      events->AddItem(&noteOff);
      const auto directory=request.substr(0,request.find_last_of("/\\")+1);
      modeProbeResult.clear();
      for (const bool extended:{false,true}) {
        const auto file=directory+(extended ? "sdk-smpte-ex.mid" : "sdk-smpte.mid");
        std::unique_ptr<PCM_sink> sink(extended ? createEx(nullptr,file.c_str(),nullptr,0,bpm,division) :
                                                create(file.c_str(),nullptr,0,bpm,division));
        if (sink) sink->WriteMIDI(events.get(),3*frames,48000);
        modeProbeResult+=std::to_string(!!sink)+" ";
      }
    } else if (target.rfind("probe-video-decoder-open ",0)==0) {
      const auto prefs=reinterpret_cast<void(*)(int,const char*)>(sdkFunction("ViewPrefs"));
      if (prefs) { prefs(0,"Video/REX/Misc"); modeProbeResult="opened"; }
    } else if (target.rfind("probe-video-decoder-set-",0)==0) {
      const auto decoder=target.rfind("probe-video-decoder-set-ffmpeg ",0)==0 ? "ffmpeg" :
        target.rfind("probe-video-decoder-set-dshow ",0)==0 ? "dshow" : "vlc";
      HWND dialog=nullptr;
      EnumWindows([](HWND window,LPARAM data)->BOOL {
        DWORD pid=0;
        GetWindowThreadProcessId(window,&pid);
        if (pid!=GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
        char title[120]{};
        GetWindowTextA(window,title,sizeof(title));
        if (!std::strstr(title,"Preferences")) return TRUE;
        *reinterpret_cast<HWND*>(data)=window;
        return FALSE;
      },reinterpret_cast<LPARAM>(&dialog));
      if (!dialog) return;
      const auto tree=FindWindowExA(dialog,nullptr,WC_TREEVIEWA,nullptr);
      if (tree) {
        std::vector<HTREEITEM> pending{TreeView_GetRoot(tree)};
        while (!pending.empty()) {
          const auto item=pending.back();
          pending.pop_back();
          if (!item) continue;
          char name[120]{};
          TVITEMA data{};
          data.mask=TVIF_TEXT;
          data.hItem=item;
          data.pszText=name;
          data.cchTextMax=sizeof(name);
          SendMessageA(tree,TVM_GETITEMA,0,reinterpret_cast<LPARAM>(&data));
          std::string label(name);
          std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
          if (label.find("video")!=label.npos && (label=="video" || label.find("rex")!=label.npos)) {
            TreeView_SelectItem(tree,item);
            break;
          }
          pending.push_back(TreeView_GetNextSibling(tree,item));
          pending.push_back(TreeView_GetChild(tree,item));
        }
      }
      struct Edit { HWND priority=nullptr; std::string fields; } result;
      EnumChildWindows(dialog,[](HWND window,LPARAM data)->BOOL {
        if (!IsWindowVisible(window)) return TRUE;
        auto& result=*reinterpret_cast<Edit*>(data);
        char name[64]{}, label[512]{};
        GetClassNameA(window,name,sizeof(name));
        GetWindowTextA(window,label,sizeof(label));
        if (!std::strcmp(name,"Edit") && (std::strstr(label,"ffmpeg") || std::strstr(label,"vlc")))
          result.priority=window;
        if (*label && result.fields.size()<2000) result.fields+=" | "+std::string(label);
        return TRUE;
      },reinterpret_cast<LPARAM>(&result));
      if (!result.priority) { modeProbeResult="missing"+result.fields; return; }
      SetWindowTextA(result.priority,std::strcmp(decoder,"dshow") ? decoder : "dshow:mp4,mov,mkv,avi");
      const auto parent=GetParent(result.priority);
      const auto id=GetDlgCtrlID(result.priority);
      SendMessage(parent,WM_COMMAND,MAKEWPARAM(id,EN_CHANGE),reinterpret_cast<LPARAM>(result.priority));
      PostMessage(dialog,WM_COMMAND,IDOK,0);
      modeProbeResult=std::string("selected ")+decoder;
    } else if (target.rfind("probe-midi-editor-controls ",0)==0) {
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto getGrid=reinterpret_cast<double(*)(MediaItem_Take*,double*,double*)>(sdkFunction("MIDI_GetGrid"));
      const auto take=fixtureTake(1), other=fixtureTake(2);
      const auto source=get && take ? get(take) : nullptr;
      const auto secondary=get && other ? get(other) : nullptr;
      if (!source || !active || !getGrid) return;
      constexpr std::string_view prefix="probe-midi-editor-controls ";
      const auto command=std::string_view(target).substr(prefix.size(),target.find_last_of(' ')-prefix.size());
      int result=0,returnedFlags=0;
      if (command=="takes") {
        const auto enumerate=reinterpret_cast<MediaItem_Take*(*)(HWND,int,bool)>(sdkFunction("MIDIEditor_EnumTakes"));
        const auto valid=reinterpret_cast<bool(*)(ReaProject*,void*,const char*)>(sdkFunction("ValidatePtr2"));
        const auto editor=active();
        int count=0,invalid=0,withPrimary=0,withSecondary=0;
        if (editor && enumerate && valid) {
          for (;count<64;++count) {
            const auto entry=enumerate(editor,count,false);
            if (!entry) break;
            invalid+=!valid(nullptr,entry,"MediaItem_Take*");
            withPrimary+=entry==take;
            withSecondary+=entry==other;
          }
        }
        modeProbeResult=std::to_string(count)+" "+std::to_string(invalid)+" "+
          std::to_string(withPrimary)+" "+std::to_string(withSecondary);
        return;
      } else if (command=="grid") {
        double division=1.0/3.0,swing=0.0;
        int mode=0;
        result=source->Extended(PCM_SOURCE_EXT_SETEDITORGRID,&division,&mode,&swing);
      } else if (command=="close") {
        result=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),&returnedFlags,nullptr);
      } else if (command=="attach" && secondary) {
        result=secondary->Extended(PCM_SOURCE_EXT_SETASSECONDARYSOURCE,source,nullptr,nullptr);
      } else if (command=="list" && secondary) {
        PCM_source* list[]={secondary};
        result=source->Extended(PCM_SOURCE_EXT_SETSECONDARYSOURCELIST,list,reinterpret_cast<void*>(1),
                                reinterpret_cast<void*>(1));
      } else if (command=="clear") {
        PCM_source* list[]={nullptr};
        result=source->Extended(PCM_SOURCE_EXT_SETSECONDARYSOURCELIST,list,nullptr,reinterpret_cast<void*>(1));
      } else if (command=="close-secondary" && secondary) {
        result=secondary->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),&returnedFlags,nullptr);
      } else if (command=="hide") {
        if (const auto editor=active()) ShowWindow(editor,SW_HIDE);
      } else if (command=="restore") {
        EnumWindows([](HWND window,LPARAM) -> BOOL {
          DWORD pid=0;
          GetWindowThreadProcessId(window,&pid);
          char name[48]{};
          if (pid!=GetCurrentProcessId() || !GetClassNameA(window,name,sizeof(name)) ||
              std::strcmp(name,"REAPERmidieditorwnd")) return TRUE;
          ShowWindow(window,SW_SHOW);
          return FALSE;
        },0);
      }
      int flags[2]{};
      const int primary=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,&flags[0],nullptr);
      const int second=secondary ? secondary->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,&flags[1],nullptr) : -1;
      const auto editor=active();
      double swing=0, length=0;
      const double division=getGrid(take,&swing,&length);
      char output[256];
      std::snprintf(output,sizeof(output),"%d %d %d %d %d %d %d %.17g %.17g",
        result,returnedFlags,primary,flags[0],second,flags[1],editor && IsWindowVisible(editor),division,swing);
      modeProbeResult=output;
    } else if (target.rfind("probe-midi-source-state ",0)==0) {
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto active=reinterpret_cast<HWND(*)()>(sdkFunction("MIDIEditor_GetActive"));
      const auto editorTake=reinterpret_cast<MediaItem_Take*(*)(HWND)>(sdkFunction("MIDIEditor_GetTake"));
      const auto take=fixtureTake(1);
      const auto source=get && take ? get(take) : nullptr;
      if (!source || !active || !editorTake) return;
      const auto editor=active();
      int flags=0,mask=INT32_MIN;
      const int status=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,&flags,nullptr);
      const int bare=source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      const int filter=source->Extended(PCM_SOURCE_EXT_GETSETMIDICHANFILTER,&mask,nullptr,nullptr);
      std::array<unsigned char,4096> top,bottom;
      top.fill(0xa5);
      bottom.fill(0xa5);
      const int clefs=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,reinterpret_cast<void*>(2),top.data(),bottom.data());
      const auto written=[](const auto& bytes) {
        return std::find_if(bytes.rbegin(),bytes.rend(),[](auto byte){return byte!=0xa5;}).base()-bytes.begin();
      };
      modeProbeResult=std::to_string(editor && editorTake(editor)==take && IsWindowVisible(editor))+
        " "+std::to_string(status)+" "+std::to_string(flags)+" "+std::to_string(bare)+
        " "+std::to_string(filter)+" "+std::to_string(mask)+" "+std::to_string(clefs)+
        " "+std::to_string(written(top))+" "+std::to_string(top[0])+
        " "+std::to_string(written(bottom))+" "+std::to_string(bottom[0]);
    } else if (target.rfind("probe-video-window-show ",0)==0) {
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      const auto action=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      const auto toggle=reinterpret_cast<int(*)(int,int)>(sdkFunction("GetToggleCommandStateEx"));
      if (!section || !enumerate || !action || !toggle) return;
      for (int i=0;i<20000;++i) {
        const char* name=nullptr;
        const int id=enumerate(section(0),i,&name);
        if (!id || !name) break;
        std::string label(name);
        std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (label!="view: show video window" && label!="view: video window" && label!="video: show/hide video window") continue;
        if (toggle(0,id)!=1) action(id,0);
        modeProbeResult=std::to_string(id);
        break;
      }
    } else if (target.rfind("probe-video-window-pixels ",0)==0) {
      HWND video=nullptr;
      EnumWindows([](HWND window,LPARAM data)->BOOL {
        DWORD pid=0;
        GetWindowThreadProcessId(window,&pid);
        if (pid!=GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
        char title[120]{};
        GetWindowTextA(window,title,sizeof(title));
        if (std::strncmp(title,"Video Window",12) && std::strcmp(title,"Video")) return TRUE;
        *reinterpret_cast<HWND*>(data)=window;
        return FALSE;
      },reinterpret_cast<LPARAM>(&video));
      if (!video) return;
      RECT area{};
      if (!GetClientRect(video,&area) || area.right<32 || area.bottom<32) return;
      const auto dc=GetDC(video);
      if (!dc) return;
      unsigned red=0,green=0,blue=0,colored=0;
      for (int i=1;i<16;++i) for (int j=1;j<10;++j) {
        const auto color=GetPixel(dc,area.right*i/16,area.bottom*j/10);
        if (color==CLR_INVALID) continue;
        const int r=GetRValue(color),g=GetGValue(color),b=GetBValue(color);
        const auto [low,high]=std::minmax({r,g,b});
        if (high-low<30) continue;
        ++colored;
        red+=r==high; green+=g==high; blue+=b==high;
      }
      ReleaseDC(video,dc);
      modeProbeResult=std::to_string(colored)+" "+std::to_string(red)+" "+std::to_string(green)+" "+std::to_string(blue);
    } else if (target.rfind("probe-image-owner-",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!open || !destroy) return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+
        (target.rfind("probe-image-owner-png ",0)==0 ? "sdk-still.png" : "sdk-still.jpg");
      std::unique_ptr<PCM_source,decltype(destroy)> first(open(path.c_str()),destroy),second(open(path.c_str()),destroy);
      if (!first || !second) return;
      LICE_IBitmap *left=nullptr,*right=nullptr;
      if (first->Extended(PCM_SOURCE_EXT_GETIMAGE,&left,nullptr,nullptr)!=1 || !left ||
          second->Extended(PCM_SOURCE_EXT_GETIMAGE,&right,nullptr,nullptr)!=1 || !right) return;
      const bool shared=left==right;
      MEMORY_BASIC_INFORMATION leftMemory{},rightMemory{};
      VirtualQuery(left,&leftMemory,sizeof(leftMemory));
      VirtualQuery(right,&rightMemory,sizeof(rightMemory));
      const bool beforeLeft=allocated_image(left),beforeRight=allocated_image(right);
      first.reset();
      const bool firstLeft=allocated_image(left),firstRight=allocated_image(right);
      LICE_IBitmap* repeat=nullptr;
      const int repeated=second->Extended(PCM_SOURCE_EXT_GETIMAGE,&repeat,nullptr,nullptr);
      const bool secondReadable=repeated==1 && repeat==right;
      second.reset();
      const bool afterLeft=allocated_image(left),afterRight=allocated_image(right);
      modeProbeResult=std::to_string(shared)+" "+std::to_string(beforeLeft)+" "+std::to_string(beforeRight)+" "+
        std::to_string(firstLeft)+" "+std::to_string(firstRight)+" "+std::to_string(afterLeft)+" "+
        std::to_string(afterRight)+" "+std::to_string(secondReadable)+" "+
        std::to_string(leftMemory.Type)+" "+std::to_string(leftMemory.Protect)+" "+
        std::to_string(rightMemory.Type)+" "+std::to_string(rightMemory.Protect);
    } else if (target.rfind("probe-metadata-in-place ",0)==0) {
      char suffix[8]{}, variant[10]{};
      int flags=-1;
      if (std::sscanf(target.c_str(),"probe-metadata-in-place %7s %d %9s",suffix,&flags,variant)<2 || flags<0 || flags>3 ||
          (std::strcmp(suffix,"wav") && std::strcmp(suffix,"flac") && std::strcmp(suffix,"mp3") && std::strcmp(suffix,"ogg") &&
           std::strcmp(suffix,"wv"))) return;
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!open || !destroy) return;
      const auto base=std::filesystem::u8path(request).parent_path();
      const auto input=base/("sdk-in-place-"+std::to_string(flags)+"."+suffix);
      std::error_code error;
      if (!std::filesystem::copy_file(base/(std::string("sdk-tagged.")+suffix),input,error)) return;
      auto path=input.u8string();
      std::unique_ptr<PCM_source,decltype(destroy)> source(open(path.c_str()),destroy);
      if (!source) return;
      const bool whole=target.find(" whole")!=target.npos;
      const auto frames=whole ? static_cast<int>(std::ceil(source->GetLength()*48000)) : 256;
      if (frames<1 || frames>48000*4) return;
      std::vector<ReaSample> before(frames),after(frames);
      PCM_source_transfer_t block{};
      block.samplerate=48000;
      block.nch=1;
      block.length=static_cast<int>(before.size());
      block.samples=before.data();
      source->GetSamples(&block);
      const auto samples=block.samples_out;
      const bool wave=std::strcmp(suffix,"wav")==0;
      const bool wavpack=std::strcmp(suffix,"wv")==0;
      char generic_title[]="TITLE",wave_title[]="INFO:INAM",mp3_title[]="ID3:TIT2",ape_title[]="APE:Title",title[]="Replacement title";
      char* fields[]={wave ? wave_title : suffix[0]=='m' ? mp3_title : wavpack ? ape_title : generic_title,title,nullptr};
      auto alternate=(base/("sdk-in-place-output-"+std::to_string(flags)+"."+suffix)).u8string();
      std::string output=std::strcmp(variant,"empty")==0 ? "" : std::strcmp(variant,"new")==0 ? alternate : path;
      const auto status=source->Extended(PCM_SOURCE_EXT_WRITE_METADATA,output.data(),fields,reinterpret_cast<void*>(static_cast<intptr_t>(flags)));
      source.reset(open(path.c_str()));
      if (!source) return;
      block.samples=after.data();
      block.samples_out=0;
      source->GetSamples(&block);
      char name[256]{},artist[256]{};
      source->Extended(PCM_SOURCE_EXT_GETMETADATA,fields[0],name,reinterpret_cast<void*>(sizeof(name)));
      char generic_artist[]="ARTIST",wave_artist[]="INFO:IART",mp3_artist[]="ID3:TPE1",ape_artist[]="APE:Artist";
      source->Extended(PCM_SOURCE_EXT_GETMETADATA,wave ? wave_artist : suffix[0]=='m' ? mp3_artist : wavpack ? ape_artist : generic_artist,
        artist,reinterpret_cast<void*>(sizeof(artist)));
      modeProbeResult=std::to_string(status)+" "+std::to_string(samples>0 && samples==block.samples_out && before==after)+" "+
        std::to_string(!std::strcmp(name,title))+" "+std::to_string(!std::strcmp(artist,"SDK retained artist"));
      if (whole) modeProbeResult+=" "+std::to_string(samples);
    } else if (target.rfind("probe-metadata-save-",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!open || !destroy) return;
      const auto dir=request.substr(0,request.find_last_of("/\\")+1);
      const auto type=target.rfind("probe-metadata-save-wav-",0)==0 ? "wav" : "flac";
      const auto input=dir+"sdk-tagged."+type;
      std::unique_ptr<PCM_source,decltype(destroy)> source(open(input.c_str()),destroy);
      if (!source) return;
      auto output=dir+target.substr(0,target.find(' '))+"."+type;
      char flacTitle[]="TITLE",waveTitle[]="INFO:INAM",name[]="SDK native new title";
      char* metadata[]={type[0]=='f' ? flacTitle : waveTitle,name,nullptr};
      const intptr_t flags=target.find("-replace-")!=target.npos ? 2 : 3;
      const int result=source->Extended(PCM_SOURCE_EXT_WRITE_METADATA,output.data(),metadata,reinterpret_cast<void*>(flags));
      modeProbeResult=std::to_string(result);
    } else if (target.rfind("probe-notation-layout ",0)==0 || target.rfind("probe-notation-file-",0)==0 ||
        target.rfind("probe-notation-outputs ",0)==0) {
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!get || !open || !destroy) return;
      const bool standalone=target.rfind("probe-notation-file-",0)==0;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+(target.rfind("probe-notation-file-variant ",0)==0 ?
        "sdk-notation-variant.musicxml" : "sdk-notation.musicxml");
      std::unique_ptr<PCM_source,decltype(destroy)> opened(standalone ? open(path.c_str()) : nullptr,destroy);
      const auto take=standalone ? nullptr : fixtureTake(1);
      const auto source=standalone ? opened.get() : take ? get(take) : nullptr;
      if (!source) return;
      if (target.rfind("probe-notation-outputs ",0)==0) {
        const double* data=nullptr;
        int count=0;
        const int status=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,nullptr,&data,&count);
        modeProbeResult=std::to_string(status)+" "+std::to_string(count);
        if (data && count>0 && count<=96) {
          std::vector<double> values(count);
          SIZE_T copied=0;
          if (!ReadProcessMemory(GetCurrentProcess(),data,values.data(),values.size()*sizeof(double),&copied) ||
              copied!=values.size()*sizeof(double)) return;
          for (const auto value:values) {
            char formatted[48];
            std::snprintf(formatted,sizeof(formatted)," %.17g",value);
            modeProbeResult+=formatted;
          }
        }
        unsigned char top=0xa5,bottom=0xa5;
        const int clef=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,reinterpret_cast<void*>(2),&top,&bottom);
        modeProbeResult+=" | "+std::to_string(clef)+" "+std::to_string(top)+" "+std::to_string(bottom);
        return;
      }
      constexpr double marker=-987654321.25;
      std::vector<double> values(65536,marker);
      modeProbeResult.clear();
      for (int requested:{0,1,2,3,4,5,6,7,8,12,16,64}) {
        int count=requested;
        const int status=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,nullptr,values.data(),&count);
        const auto tail=std::find_if(values.rbegin(),values.rend(),[marker](double v){return v!=marker;});
        const auto written=static_cast<int>(tail.base()-values.begin());
        modeProbeResult+=std::to_string(requested)+" "+std::to_string(status)+" "+std::to_string(count)+" "+std::to_string(written);
        for (int i=0;i<std::min(written,96);++i) {
          char formatted[48];
          std::snprintf(formatted,sizeof(formatted)," %.17g",values[i]);
          modeProbeResult+=formatted;
        }
        modeProbeResult+=" | ";
        std::fill(values.begin(),values.end(),marker);
      }
      constexpr char canary=static_cast<char>(0xa5);
      std::vector<char> clefs[2];
      for (auto& clef:clefs) clef.assign(65536,canary);
      const int status=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,reinterpret_cast<void*>(2),clefs[0].data(),clefs[1].data());
      modeProbeResult+=std::to_string(status);
      for (const auto& clef:clefs) {
        const auto last=std::find_if(clef.rbegin(),clef.rend(),[canary](char c){return c!=canary;});
        const auto bytes=static_cast<int>(last.base()-clef.begin());
        modeProbeResult+=" | "+std::to_string(bytes);
        for (int i=0;i<std::min(bytes,96);++i)
          modeProbeResult+=" "+std::to_string(static_cast<unsigned char>(clef[i]));
      }
    } else if (target.rfind("probe-source-label ",0)==0) {
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && get ? get(take) : nullptr;
      if (!source) return;
      char* label=nullptr;
      const int status=source->Extended(PCM_SOURCE_EXT_GETSUGGESTEDTEXT,&label,nullptr,nullptr);
      MEMORY_BASIC_INFORMATION memory{};
      if (label) VirtualQuery(label,&memory,sizeof(memory));
      const bool staticText=memory.State==MEM_COMMIT && memory.Type==MEM_IMAGE &&
        (memory.Protect==PAGE_READONLY || memory.Protect==PAGE_EXECUTE_READ);
      int transpose=INT32_MIN;
      const int note=source->Extended(PCM_SOURCE_EXT_GETNOTATIONSETTINGS,reinterpret_cast<void*>(1),&transpose,nullptr);
      modeProbeResult=std::to_string(status)+" "+std::to_string(label!=nullptr)+" "+std::to_string(staticText)+" "+
        std::to_string(note)+" "+std::to_string(transpose);
    } else if (target.rfind("probe-source-text-",0)==0) {
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!get || !open || !destroy) return;
      const bool midi=target.rfind("probe-source-text-midi ",0)==0;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"source.wav";
      std::unique_ptr<PCM_source,decltype(destroy)> opened(midi ? nullptr : open(path.c_str()),destroy);
      const auto take=midi ? fixtureTake(0) : nullptr;
      const auto source=take ? get(take) : opened.get();
      if (!source) return;
      modeProbeResult.clear();
      for (int index:{0,1}) {
        const char* value=nullptr;
        int hadEditor=0;
        const int status=source->Extended(PCM_SOURCE_EXT_GETEDITORSTRING,
          reinterpret_cast<void*>(static_cast<intptr_t>(index)),&value,&hadEditor);
        MEMORY_BASIC_INFORMATION memory{};
        if (value) VirtualQuery(value,&memory,sizeof(memory));
        const bool staticText=memory.State==MEM_COMMIT && memory.Type==MEM_IMAGE &&
          (memory.Protect==PAGE_READONLY || memory.Protect==PAGE_EXECUTE_READ);
        uint32_t hash=2166136261u;
        int length=0;
        if (staticText) {
          const auto offset=reinterpret_cast<uintptr_t>(value)-reinterpret_cast<uintptr_t>(memory.BaseAddress);
          const auto limit=std::min<size_t>(4096,memory.RegionSize-offset);
          for (;static_cast<size_t>(length)<limit && value[length];++length)
            hash=(hash^static_cast<unsigned char>(value[length]))*16777619u;
        }
        const char* other=nullptr;
        const int noHistory=source->Extended(PCM_SOURCE_EXT_GETEDITORSTRING,
          reinterpret_cast<void*>(static_cast<intptr_t>(index)),&other,nullptr);
        modeProbeResult+=std::to_string(status)+" "+std::to_string(value!=nullptr)+" "+
          std::to_string(hadEditor)+" "+std::to_string(staticText)+" "+std::to_string(length)+" "+
          std::to_string(hash)+" "+std::to_string(noHistory)+" "+std::to_string(other==value)+" ";
      }
      char* label=nullptr;
      const int status=source->Extended(PCM_SOURCE_EXT_GETSUGGESTEDTEXT,&label,nullptr,nullptr);
      modeProbeResult+=std::to_string(status)+" "+std::to_string(label!=nullptr);
    } else if (target.rfind("probe-dshow-graph-",0)==0) {
      const auto suffix=target.rfind("probe-dshow-graph-h264avi ",0)==0 ? "sdk-silent-h264.avi" :
        target.rfind("probe-dshow-graph-avi ",0)==0 ? "sdk-dshow-control.avi" :
        target.rfind("probe-dshow-graph-mov ",0)==0 ? "sdk-silent.mov" :
        target.rfind("probe-dshow-graph-mkv ",0)==0 ? "sdk-silent.mkv" : "sdk-silent.mp4";
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+suffix;
      const int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.c_str(),-1,nullptr,0);
      if (!length) return;
      std::wstring wide(length,L'\0');
      MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path.c_str(),-1,wide.data(),length);
      const auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
      IGraphBuilder* graph=nullptr;
      const auto create=CoCreateInstance(CLSID_FilterGraph,nullptr,CLSCTX_INPROC_SERVER,
        __uuidof(IGraphBuilder),reinterpret_cast<void**>(&graph));
      const HRESULT render=graph ? graph->RenderFile(wide.c_str(),nullptr) : create;
      if (graph) graph->Release();
      if (SUCCEEDED(init)) CoUninitialize();
      modeProbeResult=std::to_string(static_cast<uint32_t>(create))+" "+std::to_string(static_cast<uint32_t>(render));
    } else if (target.rfind("probe-still-aac-",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      if (!open || !destroy || !getSource) return;
      const bool project=target.rfind("probe-still-aac-take ",0)==0;
      const auto filename=target.rfind("probe-still-aac-png ",0)==0 ? "sdk-still.png" :
        target.rfind("probe-still-aac-jpg ",0)==0 ? "sdk-still.jpg" :
        target.rfind("probe-still-aac-h264avi ",0)==0 ? "sdk-silent-h264.avi" :
        target.rfind("probe-still-aac-avi ",0)==0 ? "sdk-dshow-control.avi" :
        target.rfind("probe-still-aac-mp4 ",0)==0 ? "sdk-silent.mp4" :
        target.rfind("probe-still-aac-mov ",0)==0 ? "sdk-silent.mov" :
        target.rfind("probe-still-aac-mkv ",0)==0 ? "sdk-silent.mkv" : "sdk-aac-only.mp4";
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+filename;
      std::unique_ptr<PCM_source,decltype(destroy)> opened(project ? nullptr : open(path.c_str()),destroy);
      const auto take=project ? fixtureTake(1) : nullptr;
      const auto source=project ? (take ? getSource(take) : nullptr) : opened.get();
      if (!source) return;
      int audioOnly=0;
      const int noAudio=source->Extended(PCM_SOURCE_EXT_NOAUDIO,&audioOnly,nullptr,nullptr);
      const int status=source->Extended(PCM_SOURCE_EXT_NOAUDIO,nullptr,nullptr,nullptr);
      modeProbeResult=std::string(source->GetType())+" "+std::to_string(source->GetLength())+" "+
        std::to_string(source->GetNumChannels())+" "+std::to_string(noAudio)+" "+std::to_string(audioOnly)+" "+
        std::to_string(status);
      if (project || !std::strncmp(filename,"sdk-still.",10)) {
        int size=(80<<16)|48;
        for (int* hint:{static_cast<int*>(nullptr),&size}) {
          LICE_IBitmap* image=nullptr;
          const int result=source->Extended(PCM_SOURCE_EXT_GETIMAGE,&image,hint,nullptr);
          modeProbeResult+=" "+std::to_string(result)+" "+std::to_string(image!=nullptr);
        }
      }
      char info[2048]{};
      source->Extended(PCM_SOURCE_EXT_GETINFOSTRING,info,reinterpret_cast<void*>(sizeof(info)),nullptr);
      for (auto& ch:info) if (ch=='\r' || ch=='\n') ch=' ';
      modeProbeResult+=" | "+std::string(info);
    } else if (target.rfind("probe-h264-video-",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!open || !destroy) return;
      const auto filename=target.rfind("probe-h264-video-tone ",0)==0 ? "sdk-video-audio-tone.mp4" :
        target.rfind("probe-h264-video-with ",0)==0 ? "sdk-video-with-audio.mp4" : "sdk-video-no-audio.mp4";
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+filename;
      std::unique_ptr<PCM_source,decltype(destroy)> source(open(path.c_str()),destroy);
      if (!source) return;
      int audioOnly=0;
      const int noAudio=source->Extended(PCM_SOURCE_EXT_NOAUDIO,&audioOnly,nullptr,nullptr);
      char info[2048]{};
      source->Extended(PCM_SOURCE_EXT_GETINFOSTRING,info,reinterpret_cast<void*>(sizeof(info)),nullptr);
      for (auto& character:info) if (character=='\r' || character=='\n') character=' ';
      LICE_IBitmap* bitmap=nullptr;
      int dimensions=(80<<16)|48;
      const int image=source->Extended(PCM_SOURCE_EXT_GETIMAGE,&bitmap,&dimensions,nullptr);
      const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      modeProbeResult=std::string(source->GetType())+" "+std::to_string(source->GetLength())+" "+
        std::to_string(source->GetNumChannels())+" "+std::to_string(noAudio)+" "+std::to_string(audioOnly)+" "+
        std::to_string(image)+" "+std::to_string(bitmap && width ? width(bitmap) : 0)+" "+
        std::to_string(bitmap && height ? height(bitmap) : 0)+" | "+info;
    } else if (target.rfind("probe-source-video-open ",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!open || !destroy) return;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"silent-source.avi";
      std::unique_ptr<PCM_source,decltype(destroy)> source(open(path.c_str()),destroy);
      if (source) modeProbeResult=std::string(source->GetType())+" "+std::to_string(source->GetLength())+" "+
        std::to_string(source->GetNumChannels());
    } else if (target.rfind("probe-pitch-large ",0)==0) {
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      std::unique_ptr<IReaperPitchShift> pitch(create ? create(REAPER_PITCHSHIFT_API_VER) : nullptr);
      if (!pitch) return;
      constexpr int count=70000;
      pitch->set_srate(48000);
      pitch->set_nch(1);
      pitch->set_shift(1);
      pitch->set_tempo(1);
      const auto input=pitch->GetBuffer(count);
      if (!input) return;
      std::fill_n(input,count,.125);
      pitch->BufferDone(count);
      pitch->FlushSamples();
      std::vector<ReaSample> output(count);
      const auto first=pitch->GetSamples(count,output.data());
      const auto next=pitch->GetSamples(count,output.data());
      modeProbeResult=std::to_string(first)+" "+std::to_string(next);
    } else if (target.rfind("probe-section ",0)==0) {
      if (!namedSectionRegistered || !actionSection) return;
      const auto section=actionSection(namedActions.uniqueID);
      if (!section || !section->name || std::strcmp(section->name,namedSection)) return;
      const auto add=reinterpret_cast<bool(*)(const char*,const char*,const char*,bool)>(sdkFunction("AddCustomizableMenu"));
      if (!add) return;
      const bool script=target.rfind("probe-section run ",0)==0;
      static constexpr const char* ids[]={"sdk_fixture_named_direct_call","sdk_fixture_named_direct_run"};
      static constexpr const char* titles[]={"SDK C++ Named call","SDK C++ Named run"};
      if (add(ids[script],titles[script],namedSection,true)) modeProbeResult=namedSection;
    } else if (target.rfind("probe-legacy-fade ",0)==0 || target.rfind("probe-legacy-fade-handle ",0)==0) {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto play=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("PlayTrackPreview"));
      const auto stop=reinterpret_cast<int(*)(preview_register_t*)>(sdkFunction("StopTrackPreview"));
      const auto fade=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,double,int)>(sdkFunction("StartPreviewFade"));
      const auto project=reinterpret_cast<ReaProject*(*)(int,char*,int)>(sdkFunction("EnumProjects"));
      if (!open || !destroy || !play || !stop || !fade || !project) return;
      const bool trackHandle=target.rfind("probe-legacy-fade-handle ",0)==0;
      const auto track=trackHandle ? fixtureTrack(1) : nullptr;
      if (trackHandle && !track) return;
      const auto path=request.substr(0,request.rfind('/'))+"/source.wav";
      auto source=std::unique_ptr<PCM_source,decltype(destroy)>(open(path.c_str()),destroy);
      if (!source) return;
      auto p=std::make_unique<preview_register_t>();
      InitializeCriticalSection(&p->cs);
      p->src=source.get();
      p->m_out_chan=trackHandle ? -1 : 1;
      p->preview_track=track;
      p->loop=true;
      p->volume=.05;
      const int started=play(p.get());
      const int faded=started ? fade(project(-1,nullptr,0),p.get(),.15,2) : 0;
      const bool stopped=!started || stop(p.get());
      if (stopped) DeleteCriticalSection(&p->cs);
      else {
        // Retain the descriptor if the test host refuses to detach it.
        p.release();
        source.release();
      }
      modeProbeResult=std::to_string(started)+" "+std::to_string(faded)+" "+std::to_string(stopped);
    } else if (target.rfind("probe-accessor-hash ",0)==0 || target.rfind("probe-track-hash ",0)==0) {
      const bool trackHash=target.rfind("probe-track-hash ",0)==0;
      const auto destroy=reinterpret_cast<void(*)(AudioAccessor*)>(sdkFunction("DestroyAudioAccessor"));
      const auto samples=reinterpret_cast<int(*)(AudioAccessor*,int,int,double,int,double*)>(sdkFunction("GetAudioAccessorSamples"));
      const auto getHash=reinterpret_cast<void(*)(AudioAccessor*,char*)>(sdkFunction("GetAudioAccessorHash"));
      if (!destroy || !samples || !getHash) return;
      std::unique_ptr<AudioAccessor,decltype(destroy)> accessor(nullptr,destroy);
      if (trackHash) {
        const auto create=reinterpret_cast<AudioAccessor*(*)(MediaTrack*)>(sdkFunction("CreateTrackAudioAccessor"));
        if (auto track=fixtureTrack(1); create && track) accessor.reset(create(track));
      } else {
        const auto create=reinterpret_cast<AudioAccessor*(*)(MediaItem_Take*)>(sdkFunction("CreateTakeAudioAccessor"));
        if (auto take=fixtureTake(1); create && take) accessor.reset(create(take));
      }
      if (!accessor) return;
      double pcm[16]{};
      const auto decoded=samples(accessor.get(),48000,1,trackHash ? 1.125 : .125,16,pcm);
      char hash[128]{};
      getHash(accessor.get(),hash);
      const auto* end=static_cast<const char*>(std::memchr(hash,0,sizeof(hash)));
      modeProbeResult=std::to_string(decoded)+" "+std::to_string(end ? end-hash : sizeof(hash));
    } else if (target.rfind("probe-localized-env ",0)==0) {
      const auto take=fixtureTake(1);
      const auto get=reinterpret_cast<TrackEnvelope*(*)(MediaItem_Take*,int)>(sdkFunction("GetTakeEnvelope"));
      const auto byName=reinterpret_cast<TrackEnvelope*(*)(MediaItem_Take*,const char*)>(sdkFunction("GetTakeEnvelopeByName"));
      const auto name=reinterpret_cast<bool(*)(TrackEnvelope*,char*,int)>(sdkFunction("GetEnvelopeName"));
      if (!take || !get || !byName || !name) return;
      modeProbeResult.clear();
      for (int i=0;i<8;++i) {
        const auto envelope=get(take,i);
        if (!envelope) break;
        char label[256]{};
        if (!name(envelope,label,sizeof(label))) return;
        if (i) modeProbeResult+='\t';
        modeProbeResult+=std::to_string(byName(take,label)==envelope);
        modeProbeResult+=':';
        modeProbeResult+=label;
      }
    } else if (target.rfind("probe-lice-signed-char ",0)==0) {
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto get=reinterpret_cast<unsigned int(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,unsigned int)>(sdkFunction("LICE_Clear"));
      auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,char,unsigned int,float,int)>(sdkFunction("LICE_DrawChar"));
      if (!create || !destroy || !get || !clear || !draw) return;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,8,8),destroy);
      if (!bitmap) return;
      std::ostringstream result;
      result << '[';
      for (const int input:{-128,-1,65}) {
        clear(bitmap.get(),0);
        draw(bitmap.get(),0,0,static_cast<char>(input),0xffffffffu,1,0);
        int painted=0;
        for (int y=0;y<8;++y) for (int x=0;x<8;++x) painted+=get(bitmap.get(),x,y)!=0;
        result << painted << (input==65 ? ']' : ',');
      }
      modeProbeResult=result.str();
    } else if (target.rfind("probe-dirty-empty ",0)==0) {
      auto mark=reinterpret_cast<void(*)(MediaTrack*,MediaItem*)>(sdkFunction("MarkTrackItemsDirty"));
      auto dirty=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("IsProjectDirty"));
      auto revision=reinterpret_cast<int(*)(ReaProject*)>(sdkFunction("GetProjectStateChangeCount"));
      if (!mark || !dirty || !revision) return;
      const int before_dirty=dirty(nullptr), before_revision=revision(nullptr);
      mark(nullptr,nullptr);
      modeProbeResult="["+std::to_string(before_dirty)+","+std::to_string(dirty(nullptr))+","+
        std::to_string(revision(nullptr)-before_revision)+"]";
    } else if (target.rfind("probe-command-output ",0)==0) {
      auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      auto run=reinterpret_cast<bool(*)(KbdSectionInfo*,const int*,const int*,const int*,const int*,HWND)>(
        sdkFunction("kbd_RunCommandThroughHooks"));
      if (!section || !run || fixture_command<=0) return;
      int command=fixture_command;
      const int value=66, hardware=27, relative=2;
      const bool consumed=run(section(0),&command,&value,&hardware,&relative,nullptr);
      modeProbeResult="["+std::to_string(consumed)+","+std::to_string(command)+"]";
    } else if (target.rfind("probe-config-kinds ",0)==0) {
      auto get=reinterpret_cast<bool(*)(const char*,char*,int)>(sdkFunction("get_config_var_string"));
      auto set=reinterpret_cast<int(*)(const char*,const char*,int)>(sdkFunction("set_config_var_string"));
      if (!get || !set) return;
      std::array<std::string,2> keys;
      for (const char* name:{"maxrecent","maxundo","undomask","projmeasoffs","projtimemode","projshowgrid","projgriddiv"}) {
        char value[64]{};
        if (!get(name,value,sizeof(value)) || !*value) continue;
        char* end=nullptr;
        const auto numeric=std::strtod(value,&end);
        if (!std::isfinite(numeric) || end==value || *end) continue;
        const int kind=set(name,value,0);
        if (kind>=1 && kind<=2 && keys[kind-1].empty()) keys[kind-1]=name;
      }
      modeProbeResult=keys[0]+"|"+keys[1];
    } else if (target.rfind("probe-config-disk ",0)==0) {
#ifdef _WIN32
      std::istringstream command(target.substr(sizeof("probe-config-disk ")-1));
      std::string key;
      if (!(command>>key)) return;
      auto ini=reinterpret_cast<const char*(*)()>(sdkFunction("get_ini_file"));
      if (!ini || !ini()) return;
      const auto filename=std::filesystem::u8path(ini());
      const std::wstring wide_key(key.begin(),key.end());
      char result[256]{};
      wchar_t value[128]{};
      GetPrivateProfileStringW(L"reaper",wide_key.c_str(),L"<missing>",value,128,filename.c_str());
      if (!WideCharToMultiByte(CP_UTF8,0,value,-1,result,sizeof(result),nullptr,nullptr)) return;
      modeProbeResult=result;
#endif
    } else if (target.rfind("probe-format-level ",0)==0) {
      auto volume=reinterpret_cast<void(*)(char*,double)>(sdkFunction("mkvolstr"));
      auto pan=reinterpret_cast<void(*)(char*,double)>(sdkFunction("mkpanstr"));
      auto combined=reinterpret_cast<void(*)(char*,double,double)>(sdkFunction("mkvolpanstr"));
      if (!volume || !pan || !combined) return;
      char vol_text[64]{}, pan_text[64]{}, combined_text[64]{};
      const char variant=target[sizeof("probe-format-level ")-1];
      const double level=variant=='a' ? .5 : variant=='b' ? 1. : 0.;
      const double position=variant=='a' ? -.25 : variant=='b' ? .75 : 0.;
      volume(vol_text,level);
      pan(pan_text,position);
      combined(combined_text,level,position);
      std::ostringstream result;
      result << '[' << std::quoted(vol_text) << ',' << std::quoted(pan_text) << ',' << std::quoted(combined_text) << ']';
      modeProbeResult=result.str();
    } else if (target.rfind("probe-directory-reserved ",0)==0) {
      auto create=reinterpret_cast<int(*)(const char*,size_t)>(sdkFunction("RecursiveCreateDirectory"));
      if (!create) return;
      const auto path=request.substr(0,request.find_last_of("/\\"))+"/sdk-295-native/nested";
      modeProbeResult=std::to_string(create(path.c_str(),SIZE_MAX));
    } else if (target.rfind("probe-lice-sdk-pixel ",0)==0 || target.rfind("probe-lice-sdk-flip ",0)==0) {
      using Pixel=unsigned int;
      auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,Pixel,float,int)>(sdkFunction("LICE_PutPixel"));
      auto get=reinterpret_cast<Pixel(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,Pixel)>(sdkFunction("LICE_Clear"));
      auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(
        sdkFunction("LICE_ScaledBlit"));
      if (!create || !destroy || !put || !get || !clear || !blit) return;
      constexpr Pixel colors[]={0xffff0000u,0xff00ff00u,0xff0000ffu,0xffffffffu};
      const bool sample=target.rfind("probe-lice-sdk-pixel ",0)==0;
      const char variant=target[sample ? sizeof("probe-lice-sdk-pixel ")-1 : sizeof("probe-lice-sdk-flip ")-1];
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(create(sample && variant=='s' ? 1 : 0,2,2),destroy);
      if (!source) return;
      for (int i=0;i<4;++i) put(source.get(),i%2,i/2,colors[i],1,0);
      std::ostringstream result;
      if (sample) {
        result << '[' << get(source.get(),1,0) << ',' << get(source.get(),INT32_MIN,0) << ','
               << get(source.get(),0,INT32_MAX) << ',' << get(nullptr,0,0) << ']';
      } else {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> dest(create(0,2,2),destroy);
        if (!dest) return;
        clear(dest.get(),0);
        const bool dx=variant=='x', dy=variant=='y', sx=variant=='h', sy=variant=='v';
        blit(dest.get(),source.get(),dx?2:0,dy?2:0,dx?-2:2,dy?-2:2,
             dx?-.25f:sx?1.75f:.25f,dy?-.25f:sy?1.75f:.25f,sx?-2.f:2.f,sy?-2.f:2.f,1,0);
        result << '[' << get(dest.get(),0,0) << ',' << get(dest.get(),1,0) << ','
               << get(dest.get(),0,1) << ',' << get(dest.get(),1,1) << ']';
      }
      modeProbeResult=result.str();
    } else if (target.rfind("probe-midi-document-buffer ",0)==0) {
      std::istringstream command(target.substr(sizeof("probe-midi-document-buffer ")-1));
      std::string kind;
      int index=0, capacity=0;
      if (!(command>>kind>>index>>capacity) || capacity<1 || capacity>2*1024*1024) return;
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto item_at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      if (!track_at || !item_at || !active) return;
      auto track=track_at(nullptr,0);
      auto item=track ? item_at(track,0) : nullptr;
      auto take=item ? active(item) : nullptr;
      if (!take) return;
      std::vector<char> bytes(capacity);
      int length=capacity, type=0;
      double position=0;
      bool selected=false, muted=false, ok=false;
      if (kind=="stream") {
        auto read=reinterpret_cast<bool(*)(MediaItem_Take*,char*,int*)>(sdkFunction("MIDI_GetAllEvts"));
        if (!read) return;
        ok=read(take,bytes.data(),&length);
      } else if (kind=="event") {
        auto read=reinterpret_cast<bool(*)(MediaItem_Take*,int,bool*,bool*,double*,char*,int*)>(sdkFunction("MIDI_GetEvt"));
        if (!read) return;
        ok=read(take,index,&selected,&muted,&position,bytes.data(),&length);
      } else if (kind=="text") {
        auto read=reinterpret_cast<bool(*)(MediaItem_Take*,int,bool*,bool*,double*,int*,char*,int*)>(sdkFunction("MIDI_GetTextSysexEvt"));
        if (!read) return;
        ok=read(take,index,&selected,&muted,&position,&type,bytes.data(),&length);
      } else if (kind=="recent") {
        auto read=reinterpret_cast<int(*)(int,char*,int*,int*,int*,double*,int*)>(sdkFunction("MIDI_GetRecentInputEvent"));
        if (!read) return;
        int timestamp=0, device=0, loop=0;
        ok=read(index,bytes.data(),&length,&timestamp,&device,&position,&loop)!=0;
      } else return;
      uint32_t hash=2166136261u;
      if (ok && length>=0 && length<=capacity)
        for (int i=0;i<length;++i) hash=(hash^static_cast<unsigned char>(bytes[i]))*16777619u;
      std::ostringstream result;
      result << '[' << ok << ',' << length << ',' << hash << ',' << position << ',' << type << ']';
      modeProbeResult=result.str();
    } else if (target.rfind("probe-midi-text-query ",0)==0) {
      auto track_at=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto item_at=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
      auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto read=reinterpret_cast<bool(*)(MediaItem_Take*,int,bool*,bool*,double*,int*,char*,int*)>(sdkFunction("MIDI_GetTextSysexEvt"));
      if (!track_at || !item_at || !active || !read) return;
      auto track=track_at(nullptr,0);
      auto item=track ? item_at(track,0) : nullptr;
      auto take=item ? active(item) : nullptr;
      if (!take) return;
      const int index=std::atoi(target.c_str()+sizeof("probe-midi-text-query ")-1);
      int type=-999, length=0, unsized_type=-999;
      double position=-1, unsized_position=-1;
      const auto sized=read(take,index,nullptr,nullptr,&position,&type,nullptr,&length);
      const auto unsized=read(take,index,nullptr,nullptr,&unsized_position,&unsized_type,nullptr,nullptr);
      std::ostringstream result;
      result << '[' << sized << ',' << position << ',' << type << ',' << length << ','
             << unsized << ',' << unsized_position << ',' << unsized_type << ']';
      modeProbeResult=result.str();
    } else if (target.rfind("probe-subproject ",0)==0) {
      auto item_at=reinterpret_cast<MediaItem*(*)(ReaProject*,int)>(sdkFunction("GetMediaItem"));
      auto active=reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(sdkFunction("GetActiveTake"));
      auto source=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      auto project=reinterpret_cast<ReaProject*(*)(PCM_source*)>(sdkFunction("GetSubProjectFromSource"));
      auto name=reinterpret_cast<void(*)(ReaProject*,char*,int)>(sdkFunction("GetProjectName"));
      if (!item_at || !active || !source || !project || !name) return;
      const int index=std::atoi(target.c_str()+sizeof("probe-subproject ")-1);
      auto item=item_at(nullptr,index);
      auto take=item ? active(item) : nullptr;
      auto pcm=take ? source(take) : nullptr;
      auto child=pcm ? project(pcm) : nullptr;
      char filename[256]{};
      if (child) name(child,filename,sizeof(filename));
      modeProbeResult=child ? filename : "null";
    } else if (target.rfind("probe-osc-optional ",0)==0) {
      constexpr char address[]="/reaweb-sdk/test-action";
      const float value=1;
      if (target.rfind("probe-osc-optional version1 ",0)==0) {
        const auto send=reinterpret_cast<void(*)(const char*,const float*)>(sdkFunction("CSurf_OnOscControlMessage"));
        if (!send) return;
        send(address,nullptr);
      } else {
        const auto send=reinterpret_cast<void(*)(const char*,const float*,const char*)>(sdkFunction("CSurf_OnOscControlMessage2"));
        if (!send) return;
        const bool string_only=target.rfind("probe-osc-optional string ",0)==0;
        send(address,string_only ? nullptr : &value,string_only ? "1" : nullptr);
      }
      modeProbeResult="called";
    } else if (target.rfind("probe-osc-pattern ",0)==0) {
      constexpr char address[]="/track/1/mute";
      const float value=1;
      if (target.rfind("probe-osc-pattern local",0)==0) {
        const auto send=reinterpret_cast<void(*)(const char*,const double*)>(sdkFunction("OscLocalMessageToHost"));
        if (!send) return;
        const bool toggle=target.rfind("probe-osc-pattern local-toggle ",0)==0;
        const bool unmatched=target.rfind("probe-osc-pattern local-unmatched ",0)==0;
        const double value=target.rfind("probe-osc-pattern local-zero ",0)==0 ? 0.0 : 1.0;
        send(toggle ? "/track/1/mute/toggle" : unmatched ? "/sdk-03103/unmatched" : address,toggle ? nullptr : &value);
      } else if (target.rfind("probe-osc-pattern version2 ",0)==0) {
        const auto send=reinterpret_cast<void(*)(const char*,const float*,const char*)>(sdkFunction("CSurf_OnOscControlMessage2"));
        if (!send) return;
        send(address,&value,"");
      } else {
        const auto send=reinterpret_cast<void(*)(const char*,const float*)>(sdkFunction("CSurf_OnOscControlMessage"));
        if (!send) return;
        send(address,&value);
      }
      modeProbeResult="called";
    } else if (target.rfind("probe-customize-action ",0)==0) {
      modeProbeResult=std::to_string(customizeMenuCommand(mainWindow ? GetMenu(mainWindow()) : nullptr));
    } else if (target.rfind("probe-envelope-actions ",0)==0) {
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      if (!enumerate || !actionSection) return;
      const auto section=actionSection(0);
      if (!section) return;
      int pan=0,pitch=0,mute=0;
      for (int i=0;i<65536;++i) {
        const char* name=nullptr;
        const int cmd=enumerate(section,i,&name);
        if (!cmd) break;
        if (!name || std::strncmp(name,"Take: Toggle take ",18)) continue;
        if (std::strstr(name,"pan envelope")) pan=cmd;
        if (std::strstr(name,"pitch envelope")) pitch=cmd;
        if (std::strstr(name,"mute envelope")) mute=cmd;
      }
      modeProbeResult=std::to_string(pan)+" "+std::to_string(pitch)+" "+std::to_string(mute);
    } else if (target.rfind("probe-pitch-labels ",0)==0) {
      int mode=0;
      if (std::sscanf(target.c_str(),"probe-pitch-labels %d",&mode)!=1) return;
      const auto submode=reinterpret_cast<const char*(*)(int,int)>(sdkFunction("EnumPitchShiftSubModes"));
      if (!submode) return;
      modeProbeResult.clear();
      auto add=[&](int sub) {
        const auto label=submode(mode,sub);
        if (label) modeProbeResult+=std::to_string(sub)+":"+label+"\t";
      };
      for (int sub=0;sub<128;++sub) add(sub);
      for (int bit=128;bit<65536;bit<<=1) {
        add(bit);
        add(bit|16);
      }
    } else if (target.rfind("probe-pitch-audio ",0)==0) {
      int quality=0;
      double bpm=0;
      if (std::sscanf(target.c_str(),"probe-pitch-audio %d %lf",&quality,&bpm)!=2) return;
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      std::unique_ptr<IReaperPitchShift> pitch(create ? create(REAPER_PITCHSHIFT_API_VER) : nullptr);
      if (!pitch) return;
      configurePitch(*pitch,quality);
      if (!pitch->Extended(REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM,&bpm,nullptr,nullptr)) return;
      constexpr int block=4096, blocks=32;
      int samples=0;
      double energy=0, fingerprint=0;
      std::vector<ReaSample> output(block);
      auto drain=[&] {
        for (int read=0;read<64;++read) {
          const auto length=pitch->GetSamples(block,output.data());
          if (length<=0 || length>block) break;
          for (int i=0;i<length;++i,++samples) {
            energy+=output[i]*output[i];
            fingerprint+=output[i]*(1+samples%251);
          }
        }
      };
      for (int start=0;start<block*blocks;start+=block) {
        auto* input=pitch->GetBuffer(block);
        if (!input) return;
        for (int i=0;i<block;++i) {
          const int sample=start+i;
          input[i]=sample%12000<1100 ? (sample%16<8 ? .25 : -.25) : ((sample/6000)%2 ? .0625 : 0);
        }
        pitch->BufferDone(block);
        drain();
      }
      pitch->FlushSamples();
      drain();
      char result[128];
      std::snprintf(result,sizeof(result),"%d %.12g %.12g",samples,energy,fingerprint);
      modeProbeResult=result;
    } else if (target.rfind("probe-pitch-products-storage ",0)==0) {
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      if (!create) return;
      SYSTEM_INFO system{};
      GetSystemInfo(&system);
      const size_t page=system.dwPageSize;
      constexpr size_t capacity=64;
      struct Slots {
        void* allocation;
        ~Slots() { if (allocation) VirtualFree(allocation,0,MEM_RELEASE); }
      } slots{VirtualAlloc(nullptr,9*page,MEM_RESERVE,PAGE_NOACCESS)};
      if (!slots.allocation || page<capacity) return;
      std::array<unsigned char*,3> args{};
      auto* base=static_cast<unsigned char*>(slots.allocation);
      for (size_t i=0;i<args.size();++i) {
        auto* start=base+(3*i+1)*page;
        if (!VirtualAlloc(start,page,MEM_COMMIT,PAGE_READWRITE)) return;
        args[i]=start+page-capacity;
      }
      std::ostringstream data;
      data << '[';
      bool first=true;
      for (const int quality:{-1,0,2<<16,6<<16,13<<16,14<<16}) {
        for (const int mask:{1,2,3,4,7}) {
          std::unique_ptr<IReaperPitchShift> pitch(create(REAPER_PITCHSHIFT_API_VER));
          if (!pitch) return;
          configurePitch(*pitch,quality);
          for (auto* slot:args) std::memset(slot,0,capacity);
          const size_t offset=mask==3 ? capacity-sizeof(double) : 0;
          int result=0;
          const bool valid=probePitchProducts(*pitch,result,mask&1?args[0]+offset:nullptr,
            mask&2?args[1]+offset:nullptr,mask&4?args[2]:nullptr);
          if (!first) data << ',';
          first=false;
          data << '[' << quality << ',' << mask << ',';
          if (valid) data << result;
          else data << "null";
          for (const auto* slot:args) {
            char hex[capacity*2+1]{};
            for (size_t i=0;i<capacity;++i) std::snprintf(hex+i*2,3,"%02x",unsigned(slot[i]));
            data << ",\"" << hex << '"';
          }
          data << ']';
        }
      }
      data << ']';
      modeProbeResult=data.str();
    } else if (target.rfind("probe-pitch-products ",0)==0) {
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      const auto enumerate=reinterpret_cast<bool(*)(int,const char**)>(sdkFunction("EnumPitchShiftModes"));
      const auto submode=reinterpret_cast<const char*(*)(int,int)>(sdkFunction("EnumPitchShiftSubModes"));
      if (!create || !enumerate || !submode) return;
      std::ostringstream data;
      data << '[';
      bool first=true;
      const auto probe=[&](int quality) {
        std::unique_ptr<IReaperPitchShift> pitch(create(REAPER_PITCHSHIFT_API_VER));
        if (!pitch) return;
        configurePitch(*pitch,quality);
        if (!first) data << ',';
        first=false;
        const auto channelLimit=pitch->Extended(REAPER_PITCHSHIFT_EXT_GET_CHAN_LIMIT,nullptr,nullptr,nullptr);
        int initial=0,active=0;
        const bool initialValid=probePitchProducts(*pitch,initial);
        bool activeValid=false;
        if (initialValid) {
          constexpr int frames=2048;
          if (auto* samples=pitch->GetBuffer(frames)) {
            for (int i=0;i<frames;++i) samples[i]=i%32<16 ? .125 : -.125;
            pitch->BufferDone(frames);
            activeValid=probePitchProducts(*pitch,active);
          }
        }
        data << '[' << quality << ',' << channelLimit << ',';
        if (initialValid) data << initial;
        else data << "null";
        data << ',';
        if (activeValid) data << active;
        else data << "null";
        data << ']';
      };
      probe(-1);
      for (int mode=0;mode<64;++mode) {
        const char* label=nullptr;
        if (!enumerate(mode,&label)) break;
        if (!label) continue;
        probe(mode<<16);
        for (int sub=1;sub<128 && submode(mode,sub);++sub) probe((mode<<16)|sub);
      }
      data << ']';
      modeProbeResult=data.str();
    } else if (target.rfind("probe-pitch ",0)==0) {
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      const auto enumerate=reinterpret_cast<bool(*)(int,const char**)>(sdkFunction("EnumPitchShiftModes"));
      const auto submode=reinterpret_cast<const char*(*)(int,int)>(sdkFunction("EnumPitchShiftSubModes"));
      if (!create || !enumerate || !submode) return;
      modeProbeResult.clear();
      auto probe=[&](int quality) {
        std::unique_ptr<IReaperPitchShift> pitch(create(REAPER_PITCHSHIFT_API_VER));
        if (!pitch) return;
        configurePitch(*pitch,quality);
        const int want=pitch->Extended(REAPER_PITCHSHIFT_EXT_WANT_OUTPUT_BPM,nullptr,nullptr,nullptr);
        double first=120,last=91;
        const int setA=pitch->Extended(REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM,&first,nullptr,nullptr);
        const int setB=pitch->Extended(REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM,&last,nullptr,nullptr);
        if (!modeProbeResult.empty()) modeProbeResult+=';';
        modeProbeResult+=std::to_string(quality)+","+std::to_string(want)+","+std::to_string(setA)+","+std::to_string(setB);
      };
      probe(-1);
      for (int mode=0;mode<64;++mode) {
        const char* label=nullptr;
        if (!enumerate(mode,&label)) break;
        if (!label) continue;
        probe(mode<<16);
        for (int sub=1;sub<128 && submode(mode,sub);++sub) probe((mode<<16)|sub);
      }
    }
  }

  static void configurePitch(IReaperPitchShift& pitch,int quality) {
    pitch.SetQualityParameter(quality);
    pitch.set_srate(48000);
    pitch.set_nch(1);
    pitch.set_tempo(0.8);
    pitch.set_shift(1.1);
  }

  static bool probePitchProducts(IReaperPitchShift& pitch,int& result,void* first=nullptr,void* second=nullptr,void* third=nullptr) {
    __try {
      result=pitch.Extended(REAPER_PITCHSHIFT_EXT_GETMINMAXPRODUCTS,first,second,third);
      return true;
    } __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
      return false;
    }
  }
#endif

#ifndef _WIN32
  bool stopPortableAuditPreview() {
    if (!portableAuditPreview) return true;
    const auto stop=reinterpret_cast<int(*)(ReaProject*,preview_register_t*)>(sdkFunction("StopTrackPreview2"));
    if (!stop || !stop(nullptr,portableAuditPreview)) return false;
    delete portableAuditPreview->src;
    pthread_mutex_destroy(&portableAuditPreview->mutex);
    delete std::exchange(portableAuditPreview,nullptr);
    return true;
  }
#endif

  bool probePortableValueAdapters() {
    const auto command=std::string_view(target).substr(0,target.rfind(' '));
#ifndef _WIN32
    if (command=="probe-audit-preview stop") {
      modeProbeResult=stopPortableAuditPreview() ? "1" : "0";
      return true;
    }
    if (command=="probe-audit-preview track-positive" || command=="probe-audit-preview track-negative") {
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto play=reinterpret_cast<int(*)(ReaProject*,preview_register_t*,int,double)>(sdkFunction("PlayTrackPreview2Ex"));
      const auto track=fixtureTrack(1);
      if (portableAuditPreview || !open || !play || !track) return true;
      const auto path=request.substr(0,request.rfind('/'))+"/source.wav";
      std::unique_ptr<PCM_source> source(open(path.c_str()));
      if (!source) return true;
      auto preview=std::make_unique<preview_register_t>();
      if (pthread_mutex_init(&preview->mutex,nullptr)) return true;
      preview->src=source.get();
      preview->preview_track=track;
      preview->m_out_chan=-1;
      preview->curpos=.125;
      preview->loop=true;
      preview->volume=command=="probe-audit-preview track-negative" ? -.125 : .125;
      const int status=play(nullptr,preview.get(),0,-1);
      if (status>0) {
        source.release();
        portableAuditPreview=preview.release();
      } else pthread_mutex_destroy(&preview->mutex);
      modeProbeResult=std::to_string(status);
      return true;
    }
#endif
    if (command=="probe-audit-pitch-products-pair") {
      const auto create=reinterpret_cast<IReaperPitchShift*(*)(int)>(sdkFunction("ReaperGetPitchShiftAPI"));
      const auto enumerate=reinterpret_cast<bool(*)(int,const char**)>(sdkFunction("EnumPitchShiftModes"));
      if (!create || !enumerate) return true;
      std::ostringstream rows;
      rows << '[' << std::setprecision(17);
      bool first=true;
      for (int mode=-1;mode<64;++mode) {
        const char* name=nullptr;
        if (mode>=0 && !enumerate(mode,&name)) break;
        if (mode>=0 && !name) continue;
        const int quality=mode<0 ? -1 : mode<<16;
        std::unique_ptr<IReaperPitchShift> pitch(create(REAPER_PITCHSHIFT_API_VER));
        if (!pitch) continue;
        pitch->SetQualityParameter(quality);
        pitch->set_srate(48000);
        pitch->set_nch(1);
        pitch->set_tempo(.8);
        pitch->set_shift(1.1);
        std::array<double,8> minimum{},maximum{};
        minimum.fill(-1);
        maximum.fill(-1);
        const int result=pitch->Extended(REAPER_PITCHSHIFT_EXT_GETMINMAXPRODUCTS,minimum.data(),maximum.data(),nullptr);
        const auto intact=[](const auto& output) {
          return std::all_of(output.begin()+1,output.end(),[](double value){return value==-1;});
        };
        if (!first) rows << ',';
        first=false;
        rows << '[' << quality << ',' << result << ',' << (intact(minimum) && intact(maximum)) << ',';
        if (result>0 && std::isfinite(minimum[0]) && std::isfinite(maximum[0])) rows << minimum[0] << ',' << maximum[0];
        else rows << "null,null";
        rows << ']';
      }
      rows << ']';
      modeProbeResult=rows.str();
      return true;
    }
    if (target.rfind("probe-audit-drawing-scale ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      if (!make || !destroy || !resize || !clear) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(1,12,8),destroy);
      const bool unscaled=target.find(" resize-unscaled ")!=std::string::npos;
      const bool down=target.find(" line-down ")!=std::string::npos;
      int scale=unscaled ? 256 : down ? 128 : 384;
      if (!bitmap || !bitmap->Extended(LICE_EXT_SET_SCALING,&scale) || !bitmap->getBits()) return true;
      const auto physical_hash=[&] {
        const int height=bitmap->getHeight()*scale/256,width=bitmap->getWidth()*scale/256;
        const int stride=bitmap->getRowSpan();
        uint32_t result=2166136261u;
        for (int row=0;row<height;++row) {
          const auto line=bitmap->getBits()+(bitmap->isFlipped() ? height-1-row : row)*stride;
          for (int x=0;x<width;++x) result=(result^line[x])*16777619u;
        }
        return result;
      };
      clear(bitmap.get(),0xff102030u);
      if (unscaled || target.find(" resize ")!=std::string::npos) {
        const auto initial=bitmap->getBits();
        const bool changed=resize(bitmap.get(),-4,-3);
        const auto w=bitmap->getWidth(),h=bitmap->getHeight(),stride=bitmap->getRowSpan();
        const bool retained=bitmap->getBits()==initial;
        const bool restored=resize(bitmap.get(),12,8);
        std::ostringstream out;
        out << changed << ' ' << w << ' ' << h << ' ' << stride << ' ' << retained << ' ' << restored << ' '
            << physical_hash();
        modeProbeResult=out.str();
        return true;
      }
      if (down || target.find(" line ")!=std::string::npos || target.find(" line-thin ")!=std::string::npos) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if (!line) return true;
        line(bitmap.get(),1,2,9,5,0xffdc9118u,1,0,target.find(" line-thin ")!=std::string::npos ? 1 : 3);
      } else if (target.find(" polygon ")!=std::string::npos || target.find(" polygon-buffer ")!=std::string::npos ||
                 target.find(" polygon-wide-rect ")!=std::string::npos ||
                 target.find(" polygon-wide-slope ")!=std::string::npos ||
                 target.find(" polygon-wide-clipped-edge ")!=std::string::npos ||
                 target.find(" polygon-negative-clipped ")!=std::string::npos ||
                 target.find(" polygon-short ")!=std::string::npos) {
        const auto polygon=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        if (!polygon) return true;
        int x[]={1,9,7,2},y[]={1,2,6,5};
        if (target.find(" polygon-buffer ")!=std::string::npos) {
          x[0]=-7; x[3]=-4;
          y[0]=-3; y[1]=1;
        }
        if (target.find(" polygon-wide-rect ")!=std::string::npos) {
          x[0]=x[3]=-20000000;
          x[1]=x[2]=20000000;
          y[0]=y[1]=2;
          y[2]=y[3]=6;
        }
        if (target.find(" polygon-wide-slope ")!=std::string::npos) {
          int wide_x[]={-20000000,20000000,6};
          int wide_y[]={1,1,6};
          polygon(bitmap.get(),wide_x,wide_y,3,0xffdc9118u,1,0);
        } else if (target.find(" polygon-wide-clipped-edge ")!=std::string::npos) {
          int clipped_x[]={1,12,6000000},clipped_y[]={-2,10,1000000};
          polygon(bitmap.get(),clipped_x,clipped_y,3,0xffdc9118u,1,0);
        } else if (target.find(" polygon-negative-clipped ")!=std::string::npos) {
          int clipped_x[]={-10000,2,8},clipped_y[]={-9000000,4,6};
          polygon(bitmap.get(),clipped_x,clipped_y,3,0xffdc9118u,1,0);
        } else if (target.find(" polygon-short ")!=std::string::npos) {
          for (const int count:{-1,0,1,2}) polygon(bitmap.get(),nullptr,nullptr,count,0xffdc9118u,1,0);
        } else polygon(bitmap.get(),x,y,4,0xffdc9118u,1,0);
      } else {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(make(0,12,8),destroy);
        if (!source || !source->getBits()) return true;
        clear(source.get(),0xff336699u);
        const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
        if (!fill) return true;
        fill(source.get(),4,1,4,6,0xff993366u,1,0);
        if (target.find(" blit ")!=std::string::npos) {
          const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
          if (!blit) return true;
          blit(bitmap.get(),source.get(),1,1,10,6,0,0,12,8,1,0);
        } else {
          const auto bg=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
          if (!bg) return true;
          WDL_VirtualWnd_BGCfg cfg{};
          cfg.bgimage=source.get();
          bg(bitmap.get(),&cfg,1,1,10,6,0,0,12,8,1,0);
        }
      }
      modeProbeResult=std::to_string(physical_hash());
      return true;
    }
    if (target.rfind("probe-audit-wide-diagonal-stroke ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
      if (!make || !destroy || !clear || !line) return true;
      const bool clipLeft=target.find(" clip-left ")!=std::string::npos;
      const bool clipRight=target.find(" clip-right ")!=std::string::npos;
      const bool clipTop=target.find(" clip-top ")!=std::string::npos;
      const bool clipBottom=target.find(" clip-bottom ")!=std::string::npos;
      const bool clipCorner=target.find(" clip-corner ")!=std::string::npos;
      const bool clipBoth=target.find(" clip-two-ends ")!=std::string::npos;
      const bool clipTwoCorners=target.find(" clip-two-corners ")!=std::string::npos;
      const bool axisChange=target.find(" axis-change ")!=std::string::npos;
      const bool axisChangeSteep=target.find(" axis-change-steep ")!=std::string::npos;
      const bool steep=axisChangeSteep || clipBottom || target.find(" steep ")!=std::string::npos;
      const bool add=axisChangeSteep || clipRight || clipBoth || target.find(" reverse-add ")!=std::string::npos;
      constexpr int length=2320,cross=4099,stroke=2*cross+4;
      constexpr uint32_t background=0xff102030u,color=0x80d08040u;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(0,steep?cross:length,steep?length:cross),destroy);
      if (!bitmap || !bitmap->getBits() || bitmap->isFlipped()) return true;
      clear(bitmap.get(),background);
      if (clipLeft) line(bitmap.get(),-10.25,1380.25,2311.5,3011.5,color,1,0,stroke);
      else if (clipRight) line(bitmap.get(),2390.5,3011.5,4.5,1380.25,color,.5,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,stroke);
      else if (clipTop) line(bitmap.get(),4.5,-5.5,2311.5,1200.25,color,1,0,stroke);
      else if (clipBottom) line(bitmap.get(),2011.5,4.5,380.25,2382.5,color,1,0,stroke);
      else if (clipCorner) line(bitmap.get(),-20,-35,2311.5,1100.25,color,1,0,stroke);
      else if (clipBoth) line(bitmap.get(),2430.75,3080.25,-120.5,1020.75,color,.5,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,stroke);
      else if (clipTwoCorners) line(bitmap.get(),-4000,-20,6500,4120,color,1,0,stroke);
      else if (axisChange) line(bitmap.get(),0,.25,2320,2320.24,color,1,0,stroke);
      else if (axisChangeSteep) line(bitmap.get(),2320.24,2320,.25,0,color,.5,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,stroke);
      else if (steep) line(bitmap.get(),2011.5,4.5,380.25,2311.5,color,1,0,stroke);
      else if (add) line(bitmap.get(),2311.5,3011.5,4.5,1380.25,color,.5,LICE_BLIT_MODE_ADD|LICE_BLIT_USE_ALPHA,stroke);
      else line(bitmap.get(),4.5,1380.25,2311.5,3011.5,color,1,0,stroke);
      std::ostringstream out;
      for (const int stripe:{0,1,cross/2,cross-2,cross-1}) {
        uint32_t hash=2166136261u;
        int painted=0;
        for (int i=0;i<length;++i) {
          const int x=steep?stripe:i,y=steep?i:stripe;
          const auto value=bitmap->getBits()[y*bitmap->getRowSpan()+x];
          painted+=value!=background;
          hash=(hash^value)*16777619u;
        }
        out << hash << ' ' << painted << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-wide-sampling ",0)==0 || target.rfind("probe-audit-large-bitmap ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,uint32_t,float,int)>(sdkFunction("LICE_PutPixel"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
      const auto scaled=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      const auto bg=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !get || !put || !fill || !resize || !scaled || !bg) return true;
      if (target.rfind("probe-audit-large-bitmap ",0)==0) {
        const bool growth=target.find("resize")!=std::string::npos;
        const bool system=target.find("system-")!=std::string::npos;
        const int height=system ? 6656 : 2049;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(make(system,growth?8:8192,growth?8:height),destroy);
        if (!bitmap || (growth && !resize(bitmap.get(),8192,height)) || !bitmap->getBits()) return true;
        put(bitmap.get(),8191,height-1,0xff346712u,1,0);
        modeProbeResult=std::to_string(bitmap->getWidth())+" "+std::to_string(bitmap->getHeight())+" "+
          std::to_string(bitmap->getRowSpan())+" "+std::to_string(get(bitmap.get(),8191,height-1));
        return true;
      }
      if (target.find(" margins ")!=std::string::npos) {
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,64,8),destroy),dst(make(0,32,2),destroy);
        if (!src || !dst) return true;
        clear(src.get(),0xff336699u);
        fill(src.get(),61,0,3,8,0xff993366u,1,0);
        clear(dst.get(),0xff001122u);
        WDL_VirtualWnd_BGCfg config{};
        config.bgimage=src.get();
        config.bgimage_lt[0]=config.bgimage_rb[0]=3;
        config.bgimage_lt[1]=config.bgimage_rb[1]=2;
        config.bgimage_lt_out[0]=config.bgimage_lt_out[1]=config.bgimage_rb_out[0]=config.bgimage_rb_out[1]=1;
        bg(dst.get(),&config,-39968,0,40000,2,0,0,32,2,1,0);
        uint32_t digest=2166136261u;
        for (int y=0;y<2;++y) for (int x=0;x<32;++x) digest=(digest^get(dst.get(),x,y))*16777619u;
        modeProbeResult=std::to_string(digest);
        return true;
      }
      if (target.find(" polygon ")!=std::string::npos || target.find(" polygon-suffix ")!=std::string::npos ||
          target.find(" polygon-repeated ")!=std::string::npos || target.find(" polygon-larger ")!=std::string::npos ||
          target.find(" polygon-budget ")!=std::string::npos || target.find(" polygon-dense-rows ")!=std::string::npos ||
          target.find(" polygon-hull-single ")!=std::string::npos || target.find(" polygon-hull-paired ")!=std::string::npos ||
          target.find(" polygon-hull-half ")!=std::string::npos || target.find(" polygon-hull-fractional ")!=std::string::npos ||
          target.find(" polygon-hull-double ")!=std::string::npos) {
        const auto polygon=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        const bool half=target.find(" polygon-hull-half ")!=std::string::npos;
        const bool fractional=target.find(" polygon-hull-fractional ")!=std::string::npos;
        const bool doubled=target.find(" polygon-hull-double ")!=std::string::npos;
        int scale=half?128:fractional?384:doubled?512:0;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(scale!=0,32,16),destroy);
        if (!dst || !polygon || (scale && !dst->Extended(LICE_EXT_SET_SCALING,&scale))) return true;
        const bool suffix=target.find(" polygon-suffix ")!=std::string::npos;
        const bool repeated=target.find(" polygon-repeated ")!=std::string::npos;
        const bool budget=target.find(" polygon-budget ")!=std::string::npos;
        const bool dense=target.find(" polygon-dense-rows ")!=std::string::npos;
        const bool single=half || fractional || target.find(" polygon-hull-single ")!=std::string::npos;
        const bool paired=doubled || target.find(" polygon-hull-paired ")!=std::string::npos;
        const bool larger=budget || target.find(" polygon-larger ")!=std::string::npos;
        const int count=budget ? 532480 : larger ? 270336 : repeated ? 32768 : suffix ? 18000 : 20000;
        std::vector<int> x(count),y(count);
        for (int i=0;i<count;++i) {
          if (dense) {
            y[i]=i/10-8;
            x[i]=4+std::min(i/10,32)/4+(i%10)*2;
          } else if (single || paired) {
            const int row=paired?i/2:i;
            y[i]=row-8;
            x[i]=i%2 ? 27-std::min(row,64)/8 : 2+std::min(row,32)/4;
          } else {
            x[i]=larger || repeated ? 4+(i%2)*18 : suffix ? (i<16600 ? 3+(i%2)*21 : 16) : 2+(i%20);
            y[i]=larger ? std::min(i/128,63) : repeated ? i/16 : suffix ? std::max(0,i-16599) : i<count/2 ? 3 : 13;
          }
        }
        clear(dst.get(),0xff102030u);
        polygon(dst.get(),x.data(),y.data(),count,0xffdc9118u,paired?.5f:1.f,0);
        uint32_t digest=2166136261u;
        const int width=scale ? 32*scale/256 : 32, height=scale ? 16*scale/256 : 16;
        for (int row=0;row<height;++row) for (int col=0;col<width;++col) {
          const auto pixel=scale ? dst->getBits()[(dst->isFlipped()?height-1-row:row)*dst->getRowSpan()+col]
                                 : get(dst.get(),col,row);
          digest=(digest^pixel)*16777619u;
        }
        modeProbeResult=std::to_string(digest);
        return true;
      }
      if (target.find(" margin-outside-wide ")!=std::string::npos || target.find(" margin-advisory ")!=std::string::npos) {
        const bool advisory=target.find(" margin-advisory ")!=std::string::npos;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,40128,8),destroy),dst(make(advisory,32,4),destroy);
        if (!src || !dst) return true;
        int scale=384;
        if (advisory && !dst->Extended(LICE_EXT_SET_ADVISORY_SCALING,&scale)) return true;
        clear(src.get(),0xff336699u);
        fill(src.get(),0,1,40128,1,0xffeeaa11u,1,0);
        fill(src.get(),0,6,40128,1,0xff224466u,1,0);
        clear(dst.get(),0xff001122u);
        WDL_VirtualWnd_BGCfg config{};
        config.bgimage=src.get();
        config.bgimage_lt[0]=config.bgimage_rb[0]=3;
        config.bgimage_lt[1]=config.bgimage_rb[1]=2;
        config.bgimage_lt_out[0]=config.bgimage_lt_out[1]=config.bgimage_rb_out[0]=config.bgimage_rb_out[1]=2;
        const bool result=bg(dst.get(),&config,-20000,1,20064,2,0,1,32,2,1,0);
        uint32_t digest=2166136261u;
        for (int y=0;y<4;++y) for (int x=0;x<32;++x) digest=(digest^get(dst.get(),x,y))*16777619u;
        modeProbeResult=std::to_string(result)+" "+std::to_string(digest);
        return true;
      }
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,40128,2),destroy), dst(make(0,32,2),destroy);
      if (!src || !dst) return true;
      clear(src.get(),0xff102030u);
      fill(src.get(),40000,0,32,2,0xff336699u,1,0);
      fill(src.get(),40032,0,32,2,0xff993366u,1,0);
      const auto hash=[&] {
        uint32_t digest=2166136261u;
        for (int y=0;y<2;++y) for (int x=0;x<32;++x) digest=(digest^get(dst.get(),x,y))*16777619u;
        return digest;
      };
      if (target.find(" reversed ")!=std::string::npos) {
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),0,0,32,2,40064,0,-64,2,1,0);
        const auto source_flip=hash();
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),32,0,-32,2,40000,0,64,2,1,0);
        modeProbeResult=std::to_string(source_flip)+" "+std::to_string(hash());
        return true;
      }
      if (target.find(" clipped ")!=std::string::npos) {
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),-20000,0,20032,2,0,0,40064,2,1,0);
        modeProbeResult=std::to_string(hash());
        return true;
      }
      if (target.find(" clipped-reverse ")!=std::string::npos) {
        fill(src.get(),0,0,32,2,0xff336699u,1,0);
        fill(src.get(),32,0,40,2,0xff993366u,1,0);
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),-20000,0,20032,2,40064,0,-40064,2,1,0);
        modeProbeResult=std::to_string(hash());
        return true;
      }
      if (target.find(" clipped-negative ")!=std::string::npos) {
        fill(src.get(),0,0,32,2,0xff336699u,1,0);
        fill(src.get(),32,0,32,2,0xff993366u,1,0);
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),-20000,0,20032,2,-40000,0,40064,2,1,0);
        modeProbeResult=std::to_string(hash());
        return true;
      }
      if (target.find(" reverse-edge ")!=std::string::npos) {
        fill(src.get(),0,0,24,2,0xff336699u,1,0);
        fill(src.get(),24,0,32,2,0xff993366u,1,0);
        clear(dst.get(),0xff001122u);
        scaled(dst.get(),src.get(),-20000,0,20064,2,40048,0,-40128,2,1,0);
        modeProbeResult=std::to_string(hash());
        return true;
      }
      if (target.find(" margin-wide-source ")!=std::string::npos) {
        src.reset(make(0,40128,8));
        if (!src) return true;
        fill(src.get(),0,0,40128,8,0xff102030u,1,0);
        fill(src.get(),39600,0,432,8,0xff336699u,1,0);
        fill(src.get(),40032,0,96,8,0xff993366u,1,0);
        clear(dst.get(),0xff001122u);
        WDL_VirtualWnd_BGCfg config{};
        config.bgimage=src.get();
        config.bgimage_lt[0]=config.bgimage_rb[0]=3;
        config.bgimage_lt[1]=config.bgimage_rb[1]=1;
        config.bgimage_lt_out[0]=config.bgimage_lt_out[1]=config.bgimage_rb_out[0]=config.bgimage_rb_out[1]=1;
        bg(dst.get(),&config,-20000,0,20064,2,0,0,32,2,1,0);
        modeProbeResult=std::to_string(hash());
        return true;
      }
      clear(dst.get(),0xff001122u);
      scaled(dst.get(),src.get(),0,0,32,2,40000,0,64,2,1,0);
      const auto direct=hash();
      clear(dst.get(),0xff001122u);
      WDL_VirtualWnd_BGCfg config{};
      config.bgimage=src.get();
      bg(dst.get(),&config,-20000,0,20064,2,0,0,32,2,1,0);
      modeProbeResult=std::to_string(direct)+" "+std::to_string(hash());
      return true;
    }
    if (target.rfind("probe-source-typed-optional ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return true;
      int start=0,end=0,length=2048;
      INT64 samples=0;
      char* path=nullptr;
      char scale[256]{}, lyrics[2079]{};
      std::fill(lyrics+2048,lyrics+sizeof(lyrics),'X');
      const int trim=source->Extended(PCM_SOURCE_EXT_WANT_TRIM,&samples,&start,&end);
      const int associated=source->Extended(PCM_SOURCE_EXT_GETASSOCIATED_RPP,&path,nullptr,nullptr);
      const int scaleStatus=source->Extended(PCM_SOURCE_EXT_GETSCALE,reinterpret_cast<void*>(0x10),scale,
        reinterpret_cast<void*>(sizeof(scale)));
      const int lyricStatus=source->Extended(PCM_SOURCE_EXT_GET_LYRICS,lyrics,&length,reinterpret_cast<void*>(2));
      const auto digest=[](const char* text,size_t max) {
        uint32_t hash=2166136261;
        if (text) for (size_t i=0;i<max && text[i];++i) hash=(hash^static_cast<unsigned char>(text[i]))*16777619u;
        return hash;
      };
      char output[250];
      std::snprintf(output,sizeof(output),"%d %lld %d %d %d %u %d %u %d %d %u %d",
        trim,static_cast<long long>(samples),start,end,associated,digest(path,65536),
        scaleStatus,digest(scale,sizeof(scale)),lyricStatus,length,digest(lyrics,2048),
        std::all_of(lyrics+2048,lyrics+sizeof(lyrics),[](char c){return c=='X';}));
      modeProbeResult=output;
      return true;
    }
    if (target.rfind("probe-source-grid-pool ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto getGuid=reinterpret_cast<void(*)(const GUID*,char*)>(sdkFunction("guidToString"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !getGuid) return true;
      double grid=0,swing=0,noteLength=0;
      GUID guid{};
      int users=0,audioOnly=0;
      MediaItem_Take* first=nullptr;
      const int gridStatus=source->Extended(PCM_SOURCE_EXT_GETGRIDINFO,&grid,&swing,&noteLength);
      const int poolStatus=source->Extended(PCM_SOURCE_EXT_GETPOOLEDMIDIID2,&guid,&users,&first);
      const int noAudio=source->Extended(PCM_SOURCE_EXT_NOAUDIO,&audioOnly,nullptr,nullptr);
      const int abnormal=source->Extended(PCM_SOURCE_EXT_ISABNORMALAUDIO,nullptr,nullptr,nullptr);
      char formatted[64]{}, output[240];
      getGuid(&guid,formatted);
      std::snprintf(output,sizeof(output),"%d %.17g %.17g %.17g %d %s %d %d %d %d %d",
        gridStatus,grid,swing,noteLength,poolStatus,formatted,users,first==take,noAudio,audioOnly,abnormal);
      modeProbeResult=output;
      return true;
    }
    if (target.rfind("probe-source-midi-position ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto getGuid=reinterpret_cast<void(*)(const GUID*,char*)>(sdkFunction("guidToString"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !getGuid) return true;
      GUID guid{};
      uint64_t hash=0;
      double offset=0;
      int notes=0,cc=0,text=0;
      const int guidStatus=source->Extended(PCM_SOURCE_EXT_GETGUID,&guid,nullptr,nullptr);
      const int hashStatus=source->Extended(PCM_SOURCE_EXT_GETHASH,&hash,nullptr,nullptr);
      const int hasMidi=source->Extended(PCM_SOURCE_EXT_HASMIDI,&offset,nullptr,nullptr);
      const int counts=source->Extended(PCM_SOURCE_EXT_COUNTMIDIEVTS,&notes,&cc,&text);
      char formatted[64]{}, values[200];
      getGuid(&guid,formatted);
      std::snprintf(values,sizeof(values),"%d %s %d %llu %d %.17g %d %d %d %d",
        guidStatus,formatted,hashStatus,static_cast<unsigned long long>(hash),hasMidi,offset,counts,notes,cc,text);
      modeProbeResult=values;
      for (int mode=0;mode<=4;++mode) {
        double position=mode==0 ? 600. : .375;
        const int status=source->Extended(PCM_SOURCE_EXT_PPQCONVERT,&position,
          reinterpret_cast<void*>(static_cast<intptr_t>(mode)),nullptr);
        std::snprintf(values,sizeof(values)," %d %.17g",status,position);
        modeProbeResult+=values;
      }
      return true;
    }
    if (target.rfind("probe-source-extra-queries ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return true;
      char* title=nullptr;
      double bitrate=0;
      int channelMask=0, low=0, high=0;
      REAPER_tempochg change{};
      const int titled=source->Extended(PCM_SOURCE_EXT_GETTITLE,&title,nullptr,nullptr);
      const int bitrated=source->Extended(PCM_SOURCE_EXT_GETBITRATE,&bitrate,nullptr,nullptr);
      const int tracks=source->Extended(PCM_SOURCE_EXT_GETNTRACKS,&channelMask,nullptr,nullptr);
      const int notes=source->Extended(PCM_SOURCE_EXT_GETNOTERANGE,&low,&high,nullptr);
      const int tempo=source->Extended(PCM_SOURCE_EXT_ENUMTEMPOMAP,nullptr,&change,nullptr);
      uint32_t hash=2166136261u;
      if (titled>0 && title)
        for (const auto* p=title; *p; ++p) hash=(hash^static_cast<unsigned char>(*p))*16777619u;
      char encoded[256];
      std::snprintf(encoded,sizeof(encoded),"%d %u %d %.17g %d %d %d %d %d %d %.17g %.17g %.17g %d %d %d",
        titled,hash,bitrated,bitrate,tracks,channelMask,notes,low,high,tempo,change.timepos,change.qnpos,
        change.bpm,change.tsnum,change.tsdenom,change.flag&1);
      modeProbeResult=encoded;
      return true;
    }
    if (target.rfind("probe-source-tempo-info ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return true;
      double bpm=0, offset=0, reportedBpm=0, preview=0;
      int signature=0;
      char info[2048]{};
      const int infoResult=source->Extended(PCM_SOURCE_EXT_GETINFOSTRING,info,
        reinterpret_cast<void*>(static_cast<intptr_t>(sizeof(info))),nullptr);
      const int result=source->Extended(PCM_SOURCE_EXT_GETBPMANDINFO,&bpm,&offset,nullptr);
      const int reported=source->Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&reportedBpm,&signature,&preview);
      uint32_t infoHash=2166136261u;
      for (const auto* p=info; p<info+sizeof(info) && *p; ++p)
        infoHash=(infoHash^static_cast<unsigned char>(*p))*16777619u;
      modeProbeResult=std::to_string(infoResult)+" "+std::to_string(result)+" "+std::to_string(bpm)+" "+
        std::to_string(offset)+" "+std::to_string(reported)+" "+std::to_string(reportedBpm)+" "+
        std::to_string(signature)+" "+std::to_string(preview)+" "+std::to_string(infoHash);
      return true;
    }
    if (target.rfind("probe-structured-spectral ",0)==0) {
      const auto take=fixtureTake(1);
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return true;
      modeProbeResult.clear();
      for (double position:{.125,1.125}) {
        PCM_source_peaktransfer_t block{};
        ReaSample peaks[16]{};
        uint32_t spectral[16]{};
        block.start_time=position;
        block.peakrate=20;
        block.samplerate=48000;
        block.nchpeaks=1;
        block.numpeak_points=16;
        block.peaks=peaks;
        block.extra_requested_data_type=PEAKINFO_EXTRADATA_SPECTRAL1;
        block.extra_requested_data=spectral;
        source->GetPeakInfo(&block);
        modeProbeResult+=std::to_string(block.extra_requested_data_out)+" ";
        for (auto value:spectral) modeProbeResult+=std::to_string(value&32767)+" ";
      }
      return true;
    }
    if (target.rfind("probe-spectral ",0)==0) {
      const auto take=fixtureTake(1);
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto takePeaks=reinterpret_cast<int(*)(MediaItem_Take*,double,double,int,int,int,double*)>(sdkFunction("GetMediaItemTake_Peaks"));
      const auto sourcePeaks=reinterpret_cast<int(*)(PCM_source*,double,double,int,int,int,double*)>(sdkFunction("PCM_Source_GetPeaks"));
      if (!take || !getSource || !takePeaks || !sourcePeaks) return true;
      const auto source=getSource(take);
      if (!source) return true;
      modeProbeResult.clear();
      for (double start:{.125,1.125}) {
        double fromSource[48]{}, fromTake[48]{};
        const int sourceStatus=sourcePeaks(source,20,start,1,16,115,fromSource);
        const int takeStatus=takePeaks(take,20,start+1,1,16,115,fromTake);
        for (const auto& [status,values]:{std::pair{sourceStatus,fromSource},std::pair{takeStatus,fromTake}}) {
          modeProbeResult+=std::to_string(status)+" ";
          for (int i=0;i<16;++i) modeProbeResult+=std::to_string(static_cast<int>(values[32+i])&32767)+" ";
        }
      }
      return true;
    }
    if (target.rfind("probe-empty-needbig ",0)==0) {
      const auto add=reinterpret_cast<int(*)(char**,int*)>(sdkFunction("realloc_cmd_register_buf"));
      const auto resize=reinterpret_cast<bool(*)(char**,int*,int)>(sdkFunction("realloc_cmd_ptr"));
      const auto clear=reinterpret_cast<void(*)(int)>(sdkFunction("realloc_cmd_clear"));
      if (!add || !resize || !clear) return true;
      char* buffer=nullptr;
      int capacity=0;
      const int token=add(&buffer,&capacity);
      if (token<0) { modeProbeResult="rejected"; return true; }
      const bool grown=resize(&buffer,&capacity,64);
      if (grown && buffer && capacity>=64) buffer[63]=109;
      const int marker=grown && buffer && capacity>=64 ? unsigned(buffer[63]) : -1;
      modeProbeResult=std::to_string(grown)+" "+std::to_string(capacity)+" "+std::to_string(marker);
      clear(token);
      return true;
    }
    if (command=="probe-audit-sink-wide") {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!create) return true;
      constexpr char tag[]={'e','v','a','w'};
      const auto file=request.substr(0,request.rfind('/'))+"/sdk-direct-96.wav";
      std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),96,48000,false));
      if (!sink) return true;
      std::array<std::array<ReaSample,32>,96> samples{};
      std::array<ReaSample*,96> planes{};
      for (size_t i=0;i<planes.size();++i) {
        samples[i].fill((i+1)/256.);
        planes[i]=samples[i].data();
      }
      sink->WriteDoubles(planes.data(),32,96,0,1);
      modeProbeResult=std::to_string(sink->GetNumChannels());
      return true;
    }
    if (command=="probe-audit-wide-sink-peaks" || command.rfind("probe-audit-wide-peaks-size ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      const auto peakName=reinterpret_cast<void(*)(const char*,char*,int,bool)>(sdkFunction("GetPeakFileNameEx"));
      if (!create || !peakName) return true;
      const bool write=command=="probe-audit-wide-sink-peaks";
      const std::string name=write ? "sdk-direct-wide-peaks.wav" : std::string(command.substr(sizeof("probe-audit-wide-peaks-size ")-1));
      if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyz-.")!=name.npos) return true;
      const auto file=request.substr(0,request.rfind('/'))+"/"+name;
      if (write) {
        constexpr int channels=160,block=128;
        constexpr char tag[]={'e','v','a','w'};
        std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),channels,48000,true));
        if (!sink || sink->GetNumChannels()!=channels) return true;
        std::vector<std::array<ReaSample,block>> samples(channels);
        ReaSample* planes[channels]{};
        for (int i=0;i<channels;++i) {
          samples[i].fill(i&1 ? .25 : .125);
          planes[i]=samples[i].data();
        }
        for (int i=0;i<4;++i) sink->WriteDoubles(planes,block,channels,0,1);
      }
      char peak[4096]{};
      peakName(file.c_str(),peak,sizeof(peak),true);
      std::error_code error;
      const auto size=std::filesystem::file_size(std::filesystem::u8path(peak),error);
      modeProbeResult=std::to_string(error ? 0 : size);
      return true;
    }
    if (command=="probe-audit-sink-160" || command=="probe-audit-sink-512") {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!create) return true;
      constexpr char tag[]={'e','v','a','w'};
      const int channels=command.back()=='0' ? 160 : 512;
      constexpr int frames=8;
      const auto file=request.substr(0,request.rfind('/'))+"/sdk-direct-"+std::to_string(channels)+".wav";
      std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),channels,48000,false));
      if (!sink) return true;
      const auto actual=sink->GetNumChannels();
      if (actual==channels) {
        std::vector<std::array<ReaSample,frames>> samples(channels);
        std::vector<ReaSample*> planes(channels);
        for (int i=0;i<channels;++i) {
          planes[i]=samples[i].data();
          samples[i].fill((i+1)/(channels==160 ? 256. : 1024.));
        }
        sink->WriteDoubles(planes.data(),frames,channels,0,1);
      }
      modeProbeResult=std::to_string(actual);
      return true;
    }
    if (command=="probe-audit-sink-high-rate" || command=="probe-audit-sink-low-rate" ||
        command=="probe-audit-sink-ultra-rate") {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!create) return true;
      constexpr char tag[]={'e','v','a','w'};
      const bool low=command=="probe-audit-sink-low-rate";
      const bool ultra=command=="probe-audit-sink-ultra-rate";
      const auto file=request.substr(0,request.rfind('/'))+
        (low ? "/sdk-direct-low-rate.wav" : ultra ? "/sdk-direct-ultra-rate.wav" : "/sdk-direct-high-rate.wav");
      std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),1,low ? 800 : ultra ? 3072000 : 1000000,false));
      if (!sink) return true;
      ReaSample samples[32];
      std::fill_n(samples,32,.125);
      auto plane=samples;
      sink->WriteDoubles(&plane,32,1,0,1);
      modeProbeResult=std::to_string(sink->GetNumChannels());
      return true;
    }
    if (command.rfind("probe-audit-sink-rate-peaks ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!create) return true;
      constexpr char tag[]={'e','v','a','w'};
      const auto example=command.substr(sizeof("probe-audit-sink-rate-peaks ")-1);
      int rate=0,channels=1,frames=16384;
      if (example=="low") rate=800;
      else if (example=="ultra") rate=3072000;
      else if (example=="subkilohertz") rate=600;
      else if (example=="maximum") rate=4000000;
      else if (example=="stereo") { rate=3072000; channels=2; }
      else if (example=="wide") { rate=800; channels=160; frames=64; }
      else if (example=="minwave") { rate=1; frames=512; }
      else if (example=="lowstereo") { rate=599; channels=2; frames=1024; }
      else if (example=="wide-minimum") { rate=1; channels=512; frames=64; }
      else if (example=="wide-high") { rate=2000000; channels=129; frames=64; }
      else if (example=="wide-high-edge") { rate=1536001; channels=174; frames=64; }
      if (!rate) return true;
      const auto file=request.substr(0,request.rfind('/'))+"/sdk-direct-"+std::string(example)+"-peaks.wav";
      std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),channels,rate,true));
      if (!sink) { modeProbeResult="unavailable"; return true; }
      const int block=channels>128 ? 16 : 512;
      std::vector<std::vector<ReaSample>> samples(channels,std::vector<ReaSample>(block));
      std::vector<ReaSample*> planes(channels);
      for (int channel=0;channel<channels;++channel) {
        planes[channel]=samples[channel].data();
        for (int i=0;i<block;++i) samples[channel][i]=(i%2 ? .25 : -.125)/(channel+1);
      }
      for (int position=0;position<frames;position+=block)
        sink->WriteDoubles(planes.data(),block,channels,0,1);
      sink.reset();
      modeProbeResult="written";
      return true;
    }
    if (command.rfind("probe-audit-sink-flac-low-peaks ",0)==0 || command.rfind("probe-audit-sink-codec-edge ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      if (!create || !open) return true;
      const bool extended=command.rfind("probe-audit-sink-codec-edge ",0)==0;
      const auto args=command.substr(extended?sizeof("probe-audit-sink-codec-edge ")-1:sizeof("probe-audit-sink-flac-low-peaks ")-1);
      const auto split=args.find(' ');
      if (split==args.npos) return true;
      const auto variant=args.substr(0,split), input=args.substr(split+1);
      int rate=variant=="low" ? 800 : variant=="floor" ? 600 : variant=="edge" ? 999 :
        variant=="subfloor" ? 599 : variant=="threehundred" ? 300 : variant=="hundred" ? 100 :
        variant=="minflac" ? 1 : 0;
      int channels=variant=="floor" || variant=="threehundred" ? 2 : variant=="edge" ? 8 : 1;
      std::string_view extension="flac";
      char tag[]={'c','a','l','f'};
      if (extended) {
        const auto enumerate=reinterpret_cast<unsigned int(*)(int,const char**)>(sdkFunction("PCM_Sink_Enum"));
        if (!enumerate) return true;
        const auto separator=variant.find('-');
        if (separator==variant.npos) return true;
        extension=variant.substr(0,separator);
        const auto endpoint=variant.substr(separator+1);
        if (extension!="aiff" && extension!="caf" && extension!="wv") return true;
        const auto codec=extension=="wv" ? std::string_view("wavpack") : extension;
        channels=2;
        if (endpoint=="low") rate=1;
        else if (endpoint=="high") rate=4000000;
        else if (endpoint=="wide") {rate=2000000;channels=129;}
        else if (endpoint=="midwide") {rate=48000;channels=256;}
        else if (endpoint=="maxwide") {rate=48000;channels=512;}
        else return true;
        unsigned int type=0;
        for (int i=0;i<128;++i) {
          const char* description=nullptr;
          const auto candidate=enumerate(i,&description);
          if (!candidate) break;
          std::string name=description ? description : "";
          std::transform(name.begin(),name.end(),name.begin(),[](unsigned char ch){return std::tolower(ch);});
          if (name.find(codec)!=name.npos) {type=candidate;break;}
        }
        if (!type) {modeProbeResult="null";return true;}
        std::memcpy(tag,&type,sizeof(tag));
      }
      if (!rate) return true;
      const auto filename=input=="direct" ? "sdk-direct-"+std::string(variant)+"-peaks."+std::string(extension) : std::string(input);
      if (filename.find_first_not_of("abcdefghijklmnopqrstuvwxyz-.")!=filename.npos) return true;
      const auto file=request.substr(0,request.rfind('/'))+"/"+std::string(filename);
      if (input=="direct") {
        std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),tag,sizeof(tag),channels,rate,true));
        if (!sink) { modeProbeResult="null"; return true; }
        if (channels>128 && sink->GetNumChannels()!=channels) {
          modeProbeResult="{\"writerChannels\":"+std::to_string(sink->GetNumChannels())+"}";
          return true;
        }
        const int block=channels>128?16:128;
        std::vector<ReaSample> values(channels*block);
        std::vector<ReaSample*> planes(channels);
        for (int channel=0;channel<channels;++channel) {
          planes[channel]=values.data()+channel*block;
          for (int i=0;i<block;++i) {
            const double value=i%2 ? .25 : -.125;
            planes[channel][i]=channels>128 ? value-channel/4096. : value/(channel+1);
          }
        }
        for (int i=0;i<(channels>128 ? 4 : rate==1 ? 1 : 32);++i) sink->WriteDoubles(planes.data(),block,channels,0,1);
      }
      const auto write_tag=[&](std::ostream& out) {
        out << '[' << int(static_cast<unsigned char>(tag[0])) << ',' << int(static_cast<unsigned char>(tag[1]))
          << ',' << int(static_cast<unsigned char>(tag[2])) << ',' << int(static_cast<unsigned char>(tag[3])) << ']';
      };
      if (extension=="caf" && channels>128) {
        // The caller checks the PCM container directly when the host cannot read wide CAF samples.
        std::ostringstream out;
        write_tag(out);
        modeProbeResult=out.str();
        return true;
      }
      std::unique_ptr<PCM_source> source(open(file.c_str()));
      if (!source || !source->IsAvailable()) { modeProbeResult="null"; return true; }
      PCM_source_transfer_t block{};
      block.samplerate=source->GetSampleRate();
      block.nch=source->GetNumChannels();
      if (block.nch<1 || block.nch>512) { modeProbeResult="null"; return true; }
      block.length=channels>128?2:16;
      std::vector<ReaSample> samples(block.nch*block.length);
      block.samples=samples.data();
      source->GetSamples(&block);
      const auto type=source->GetType();
      std::ostringstream out;
      out << '[' << std::quoted(type ? type : "") << ',' << block.samplerate << ',' << block.nch << ','
          << source->GetLength() << ",[";
      for (int i=0;i<std::clamp(block.samples_out,0,block.length)*block.nch;++i) {
        if (i) out << ',';
        out << std::setprecision(17) << samples[i];
      }
      out << ']';
      if (extended) {out << ',';write_tag(out);}
      out << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (command=="probe-audit-lossy-encoder-limits" || command.rfind("probe-audit-lossy-encoder-readback ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto enumerate=reinterpret_cast<unsigned int(*)(int,const char**)>(sdkFunction("PCM_Sink_Enum"));
      const auto peak_name=reinterpret_cast<void(*)(const char*,char*,int,bool)>(sdkFunction("GetPeakFileNameEx"));
      if (!create || !open || !enumerate || !peak_name) return true;
      unsigned int opus=0;
      for (int i=0;i<128;++i) {
        const char* description=nullptr;
        const auto id=enumerate(i,&description);
        if (!id) break;
        if (description && std::string_view(description).find("Opus")!=std::string_view::npos) { opus=id; break; }
      }
      char opus_tag[4]{};
      std::memcpy(opus_tag,&opus,sizeof(opus_tag));
      const bool suite=command=="probe-audit-lossy-encoder-limits";
      std::string_view selected,filename;
      if (!suite) {
        const auto args=command.substr(sizeof("probe-audit-lossy-encoder-readback ")-1);
        const auto space=args.find(' ');
        if (space==args.npos) return true;
        selected=args.substr(0,space);
        filename=args.substr(space+1);
        if (filename.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.")!=filename.npos) return true;
      }
      struct Format { const char* name; const char* suffix; const char* tag; int rate; int channels; };
      const Format formats[]={{"mp3-low","mp3","l3pm",800,2},{"vorbis-low","ogg","ggov",800,2},
        {"opus-low","opus",opus?opus_tag:nullptr,800,2},{"vorbis-wide","ogg","ggov",48000,129},
        {"mp3-edge","mp3","l3pm",999,1},{"opus-edge","opus",opus?opus_tag:nullptr,999,1}};
      std::ostringstream out;
      out << '[';
      bool first=true;
      for (const auto& format:formats) {
        if (!suite && selected!=format.name) continue;
        if (!first) out << ',';
        first=false;
        const bool write=suite || filename=="direct";
        const auto name=write ? std::string("sdk-lossy-")+format.name+"."+format.suffix : std::string(filename);
        const auto file=request.substr(0,request.rfind('/'))+"/"+name;
        int writer_channels=0;
        if (write && format.tag) {
          std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),format.tag,4,format.channels,format.rate,true));
          if (sink) {
            writer_channels=sink->GetNumChannels();
            if (writer_channels==format.channels) {
              constexpr int frames=256;
              std::array<ReaSample,frames> samples{};
              for (int i=0;i<frames;++i) samples[i]=i%32<16?.25:-.125;
              std::vector<ReaSample*> planes(format.channels,samples.data());
              for (int i=0;i<16;++i) sink->WriteDoubles(planes.data(),frames,format.channels,0,1);
            }
          }
        }
        std::unique_ptr<PCM_source> decoder(!write || writer_channels==format.channels?open(file.c_str()):nullptr);
        char peak[4096]{};
        peak_name(file.c_str(),peak,sizeof(peak),true);
        std::error_code error;
        const auto bytes=std::filesystem::file_size(std::filesystem::u8path(peak),error);
        out << '[' << std::quoted(format.name) << ',' << format.rate << ',' << format.channels << ',' << writer_channels << ',';
        if (decoder && decoder->IsAvailable()) {
          PCM_source_transfer_t block{};
          block.samplerate=decoder->GetSampleRate();
          block.nch=decoder->GetNumChannels();
          block.length=256;
          std::vector<ReaSample> buffer(std::clamp(block.nch,1,512)*block.length);
          block.samples=buffer.data();
          if (block.nch>0 && block.nch<=512) decoder->GetSamples(&block);
          uint32_t digest=2166136261u;
          for (double sample:buffer) {
            if (!std::isfinite(sample)) sample=0;
            digest=(digest^static_cast<uint32_t>(std::lround(std::clamp(sample,-16.,16.)*1000000)))*16777619u;
          }
          out << '[' << std::quoted(decoder->GetType()) << ',' << block.samplerate << ',' << block.nch << ','
              << block.samples_out << ',' << int(std::any_of(buffer.begin(),buffer.end(),[](double sample){return std::abs(sample)>.005;}))
              << ',' << digest << ']';
        } else out << "null";
        out << ',' << (error ? 0 : bytes) << ",[";
        if (format.tag)
          for (int i=0;i<4;++i) out << (i?",":"") << unsigned(static_cast<unsigned char>(format.tag[i]));
        out << "]]";
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-sink-empty-extended ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto extension=reinterpret_cast<const char*(*)(const char*,int)>(sdkFunction("PCM_Sink_GetExtension"));
      if (!create || !open || !extension) return true;
      const auto variant=command.substr(sizeof("probe-audit-sink-empty-extended ")-1);
      if (variant!="low" && variant!="wide" && variant!="flac") return true;
      const int rate=variant=="wide"?48000:800;
      const int channels=variant=="wide"?129:1;
      const std::string file=request.substr(0,request.rfind('/'))+"/sdk-direct-default-"+std::string(variant)+
        (variant=="flac"?".flac":".wav");
      {
        std::unique_ptr<PCM_sink> sink(create(nullptr,file.c_str(),nullptr,0,channels,rate,true));
        if (!sink) { modeProbeResult="null"; return true; }
        if (sink->GetNumChannels()!=channels) { modeProbeResult="null"; return true; }
        const int block=variant=="wide"?16:128;
        std::vector<ReaSample> samples(channels*block);
        std::vector<ReaSample*> planes(channels);
        for (int channel=0;channel<channels;++channel) {
          planes[channel]=samples.data()+channel*block;
          for (int i=0;i<block;++i) planes[channel][i]=(i%2?.25:-.125)/(channel+1);
        }
        for (int i=0;i<(variant=="wide"?4:32);++i) sink->WriteDoubles(planes.data(),block,channels,0,1);
      }
      std::unique_ptr<PCM_source> source(open(file.c_str()));
      if (!source || !source->IsAvailable()) { modeProbeResult="null"; return true; }
      const auto selected=extension(nullptr,0);
      std::ostringstream out;
      out << '[' << std::quoted(source->GetType()) << ',' << source->GetSampleRate() << ',' << source->GetNumChannels()
          << ',' << std::quoted(selected?selected:"") << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (command.rfind("probe-audit-sink-empty ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      if (!create) return true;
      const auto ext=command.substr(sizeof("probe-audit-sink-empty ")-1);
      if (ext!="wav" && ext!="flac") return true;
      const auto path=request.substr(0,request.rfind('/'))+"/sdk-empty-config."+std::string(ext);
      std::unique_ptr<PCM_sink> sink(create(nullptr,path.c_str(),nullptr,0,1,48000,false));
      if (!sink) modeProbeResult="none";
      else {
        char info[128]{};
        sink->GetOutputInfoString(info,sizeof(info));
        modeProbeResult=info;
      }
      return true;
    }
    if (command.rfind("probe-audit-plugin-export ",0)==0) {
      const auto name=std::string(command.substr(sizeof("probe-audit-plugin-export ")-1));
      const auto find=reinterpret_cast<void*(*)(const char*)>(sdkFunction("plugin_getapi"));
      if (find) {
        const auto found=find(name.c_str());
        modeProbeResult=!found ? "0" : found==sdkFunction(name.c_str()) ? "1" : "2";
      }
      return true;
    }
    if (command.rfind("probe-audit-project-config ",0)==0) {
      const auto action=command.substr(sizeof("probe-audit-project-config ")-1);
      const auto reg=reinterpret_cast<int(*)(const char*,void*)>(sdkFunction("plugin_register"));
      const auto publish=reinterpret_cast<ReaWeb_PublishNativeObjectFn>(sdkFunction("ReaWeb_PublishNativeObject"));
      if (!reg || !publish) return true;
      static int saves=0;
      static project_config_extension_t config{
        +[](const char*,ProjectStateContext*,bool,project_config_extension_t*){return false;},
        +[](ProjectStateContext* ctx,bool undo,project_config_extension_t*) {
          if (!undo && ctx) {++saves;ctx->AddLine("REAWEB_AUDIT_PROJECT_CONFIG 731");}
        },nullptr,nullptr};
      if (action=="add" || action=="remove")
        modeProbeResult=std::to_string(reg(action=="add" ? "projectconfig" : "-projectconfig",&config));
      else if (action=="publish" || action=="withdraw")
        modeProbeResult=std::to_string(publish(REAWEB_NATIVE_PROJECT_CONFIG,"sdk-audit-config",&config,action=="publish"));
      else if (action=="saves") modeProbeResult=std::to_string(saves);
      return true;
    }
    if (command=="probe-audit-builtin-export") {
      const auto lookup=reinterpret_cast<void*(*)(const char*)>(sdkFunction("plugin_getapi"));
      if (!lookup) return true;
      const auto count=reinterpret_cast<int(*)(ReaProject*)>(lookup("CountTracks"));
      if (count) modeProbeResult="count="+std::to_string(count(nullptr));
      return true;
    }
    if (target.rfind("probe-physical-pixels ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto release=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto bits=reinterpret_cast<void*(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetBits"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      if (!make || !release || !bits || !clear) return true;
      std::unique_ptr<LICE_IBitmap,decltype(release)> bitmap(make(1,7,3),release);
      if (!bitmap) return true;
      const int stride=bitmap->getRowSpan();
      auto pixels=static_cast<uint32_t*>(bits(bitmap.get()));
      if (!pixels || stride<=7 || stride>64) return true;
      clear(bitmap.get(),0xff102030u);
      std::fill(pixels+7,pixels+stride,0);
      std::ostringstream out;
      out << '[' << stride << ',' << std::boolalpha << bitmap->isFlipped() << ",[";
      for (int i=6;i<=stride;++i) out << (i==6?"":",") << pixels[i];
      out << "],[";
      for (int i=6;i<=stride;++i) pixels[i]=0xff00ff00u+(i-6);
      for (int i=6;i<=stride;++i) out << (i==6?"":",") << pixels[i];
      out << "]]";
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-wide-lice ",0)==0) {
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto release=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto resize=reinterpret_cast<bool(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE__resize"));
      const auto scaled=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      const auto polygon=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
      const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
      const auto bg=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!create || !release || !clear || !get || !resize || !scaled || !polygon || !line || !bg) return true;
      std::unique_ptr<LICE_IBitmap,decltype(release)> dest(create(0,32,16),release), src(create(0,2048,4),release);
      if (!dest || !src) return true;
      const auto hash=[&] {
        unsigned digest=2166136261u;
        for (int y=0;y<16;++y) for (int x=0;x<32;++x) digest=(digest^get(dest.get(),x,y))*16777619u;
        return digest;
      };
      const auto dims=[](LICE_IBitmap* bitmap) {return std::to_string(bitmap->getWidth())+','+std::to_string(bitmap->getHeight());};
      std::ostringstream out;
      out << "[[" << dims(src.get()) << "],[";
      const bool moved=resize(src.get(),4,2048);
      out << int(moved) << ',' << dims(src.get()) << "],";
      resize(src.get(),2048,4);
      clear(src.get(),0xff3050a0u);
      clear(dest.get(),0xff102030u);
      scaled(dest.get(),src.get(),0,0,32,16,384,0,1200,4,1,0);
      out << hash() << ',';
      clear(dest.get(),0xff102030u);
      int x[72]{},y[72]{};
      for (int i=0;i<72;++i) { x[i]=(i%36)*80-1400; y[i]=i<36 ? 3 : 13; }
      polygon(dest.get(),x,y,72,0xffdc9118u,1,0);
      out << hash() << ',';
      clear(dest.get(),0xff102030u);
      line(dest.get(),-1400.25,7.5,1400.75,7.5,0xffdc9118u,1,0,513);
      out << hash() << ',';
      clear(dest.get(),0xff102030u);
      WDL_VirtualWnd_BGCfg cfg{};
      cfg.bgimage=src.get();
      bg(dest.get(),&cfg,-3,0,1600,16,0,0,600,16,1,0);
      out << hash() << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-wide-clip ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto scaled=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      const auto bg=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
      if (!make || !destroy || !clear || !get || !fill || !scaled || !bg || !line) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dest(make(0,32,2),destroy);
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,40128,2),destroy);
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> tile(make(0,16,2),destroy);
      if (!dest || !src || !tile) return true;
      const auto hash=[&] {
        uint32_t digest=2166136261u;
        for (int y=0;y<2;++y) for (int x=0;x<32;++x) digest=(digest^get(dest.get(),x,y))*16777619u;
        return digest;
      };
      clear(dest.get(),0xff102030u);
      clear(src.get(),0xff001122u);
      fill(src.get(),40000,0,32,2,0xff336699u,1,0);
      scaled(dest.get(),src.get(),0,0,32,2,40000,0,32,2,1,0);
      const auto wide=hash();
      clear(dest.get(),0xff102030u);
      clear(tile.get(),0xff885544u);
      WDL_VirtualWnd_BGCfg config{};
      config.bgimage=tile.get();
      bg(dest.get(),&config,-39984,0,40000,2,0,0,16,2,1,0);
      const auto background=hash();
      clear(src.get(),0xff102030u);
      line(src.get(),2,0,10,1,0xff118833u,1,0,1024);
      uint32_t stroke=2166136261u;
      for (int y=0;y<2;++y) for (int x=0;x<32;++x) stroke=(stroke^get(src.get(),x,y))*16777619u;
      modeProbeResult=std::to_string(wide)+" "+std::to_string(background)+" "+std::to_string(stroke);
      return true;
    }
    if (target.rfind("probe-audit-signed-drawing ",0)==0 || target.rfind("probe-audit-extended-gain ",0)==0) {
      const bool extended=target.rfind("probe-audit-extended-gain ",0)==0;
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!make || !destroy || !clear || !pixel) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dest(make(0,12,8),destroy), src(make(0,4,4),destroy);
      if (!dest || !src) return true;
      clear(src.get(),0xff42301cu);
      std::ostringstream out;
      for (const float alpha:extended ? std::array<float,2>{-2.5f,3.25f} : std::array<float,2>{-.5f,1.5f}) {
        clear(dest.get(),0xff705038u);
        if (target.find(" polygon ")!=std::string::npos) {
          const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
          int x[]={1,9,6},y[]={1,1,6};
          if(!fn) return true;
          fn(dest.get(),x,y,3,0xff42301cu,alpha,1);
        } else if (target.find(" line ")!=std::string::npos) {
          const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
          if(!fn) return true;
          fn(dest.get(),2,3,9,3,0xff42301cu,alpha,1,3);
        } else if (target.find(" blit ")!=std::string::npos) {
          const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
          if(!fn) return true;
          fn(dest.get(),src.get(),1,1,10,6,.25f,.25f,3.5f,3.5f,alpha,1);
        } else {
          const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
          if(!fn) return true;
          WDL_VirtualWnd_BGCfg cfg{};
          cfg.bgimage=src.get();
          fn(dest.get(),&cfg,1,1,10,6,0,0,12,8,alpha,1);
        }
        uint32_t hash=2166136261u;
        for (int y=0;y<8;++y) for (int x=0;x<12;++x) hash=(hash^pixel(dest.get(),x,y))*16777619u;
        out << hash << ' ' << pixel(dest.get(),5,3) << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-aligned-drawing ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!make || !destroy || !clear || !pixel) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(0,12,8),destroy), src(make(0,4,4),destroy);
      if (!dst || !src) return true;
      clear(dst.get(),0xff705038u);
      clear(src.get(),0xff42301cu);
      if (target.find(" polygon ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        int x[]={2,10,3},y[]={1,1,7};
        if (!fn) return true;
        fn(dst.get(),x,y,3,0xff42301cu,.001f,1);
      } else if (target.find(" line ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if (!fn) return true;
        fn(dst.get(),2,3,9,3,0xff42301cu,0,1,1);
      } else if (target.find(" blit ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
        if (!fn) return true;
        fn(dst.get(),src.get(),2,1,4,4,0,0,4,4,1,LICE_BLIT_MODE_CHANCOPY|1);
      } else {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
        if (!fn) return true;
        WDL_VirtualWnd_BGCfg bg{};
        bg.bgimage=src.get();
        fn(dst.get(),&bg,-20000000,1,20000004,4,0,1,5,4,1,0);
      }
      uint32_t digest=2166136261u;
      for (int y=0;y<8;++y) for (int x=0;x<12;++x) digest=(digest^pixel(dst.get(),x,y))*16777619u;
      modeProbeResult=std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-distant-drawing ",0)==0 || target.rfind("probe-audit-extended-drawing ",0)==0) {
      const bool extended=target.rfind("probe-audit-extended-drawing ",0)==0;
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!make || !destroy || !clear || !pixel) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(0,12,8),destroy), src(make(0,4,4),destroy);
      if (!dst || !src) return true;
      clear(dst.get(),0xff705038u);
      clear(src.get(),0xff42301cu);
      if (target.find(" polygon ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        int x[]={600000000,600000004,600000008},y[]={1,1,6};
        if(!fn) return true;
        if (extended) {
          int repeated_x[]={-20000000,-20000000,20000000,20000000,-20000000,-20000000,20000000,20000000};
          int repeated_y[]={-20000000,4,-20000000,4,-20000000,4,-20000000,4};
          fn(dst.get(),repeated_x,repeated_y,8,0xff42301cu,1,0);
        } else fn(dst.get(),x,y,3,0xff42301cu,1,0);
      } else if (target.find(" line ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if(!fn) return true;
        if (extended) fn(dst.get(),3,2e19,5,2e19,0xff42301cu,1,0,1);
        else fn(dst.get(),2e19,3,2e19,5,0xff42301cu,1,0,1);
      } else if (target.find(" blit ")!=std::string::npos) {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
        if(!fn) return true;
        if (extended) fn(dst.get(),src.get(),2,1,80000000,4,1,1,1,1,1,0);
        else fn(dst.get(),src.get(),600000000,1,10,6,.25f,.25f,3.5f,3.5f,1,0);
      } else {
        const auto fn=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
        if(!fn) return true;
        WDL_VirtualWnd_BGCfg cfg{};
        cfg.bgimage=extended ? nullptr : src.get();
        cfg.bgimage_lt[0]=2;
        cfg.bgimage_rb[0]=2;
        cfg.bgimage_rb[1]=2;
        fn(dst.get(),&cfg,1,1,10,6,1,1,9,5,1,0);
      }
      uint32_t digest=2166136261u;
      for (int y=0;y<8;++y) for (int x=0;x<12;++x) digest=(digest^pixel(dst.get(),x,y))*16777619u;
      modeProbeResult=std::to_string(digest)+" "+std::to_string(pixel(dst.get(),5,3));
      return true;
    }
    if (target.rfind("probe-audit-null-drawing ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!make || !destroy || !clear || !pixel) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bmp(make(0,8,6),destroy);
      if (!bmp) return true;
      clear(bmp.get(),0xff102030u);
      if (target.find(" polygon ")!=std::string::npos) {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,int*,int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
        int x[]={1,6,4},y[]={0,2,5};
        if (!draw) return true;
        draw(nullptr,x,y,3,0xff440022u,1,0);
      } else if (target.find(" line ")!=std::string::npos) {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if (!draw) return true;
        draw(nullptr,1,1,6,4,0xff440022u,1,0,3);
      } else if (target.find(" blit ")!=std::string::npos) {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
        if (!draw) return true;
        draw(bmp.get(),nullptr,0,0,8,6,0,0,2,2,1,0);
        draw(nullptr,bmp.get(),0,0,8,6,0,0,2,2,1,0);
      } else {
        const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
        if (!draw) return true;
        draw(bmp.get(),nullptr,0,0,8,6,0,0,8,6,1,0);
      }
      uint32_t digest=2166136261u;
      for (int y=0;y<6;++y) for (int x=0;x<8;++x) digest=(digest^pixel(bmp.get(),x,y))*16777619u;
      modeProbeResult=std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-background-redistributed ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !fill || !draw) return true;
      const bool add=target.find(" overlap-columns-add ")!=std::string::npos;
      const bool outside=target.find(" overlap-rows-outside ")!=std::string::npos;
      const bool overlap=add || outside || target.find(" overlap-rows ")!=std::string::npos;
      const bool scaled=add || target.find(" scaled-exterior ")!=std::string::npos;
      const bool columns=scaled || target.find(" columns ")!=std::string::npos;
      const bool half=target.find(" advisory-half ")!=std::string::npos;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,16,16),destroy),dst(make(scaled || half || overlap,32,16),destroy);
      int scale=384,advisory=half?128:384;
      if (!src || !dst || (scaled && !dst->Extended(LICE_EXT_SET_SCALING,&scale)) ||
          ((half || overlap) && !dst->Extended(LICE_EXT_SET_ADVISORY_SCALING,&advisory))) return true;
      clear(src.get(),0xff335577u);
      fill(src.get(),1,0,4,16,0xffda6020u,1,0);
      fill(src.get(),12,0,3,16,0xff5836e0u,1,0);
      fill(src.get(),0,1,16,4,0xff209060u,1,0);
      fill(src.get(),0,12,16,3,0xffcf3050u,1,0);
      clear(dst.get(),0xff102030u);
      WDL_VirtualWnd_BGCfg spec{};
      spec.bgimage=src.get();
      for (int axis=0;axis<2;++axis) {
        const bool squeezed=axis==(columns?0:1);
        spec.bgimage_lt[axis]=squeezed?5:3;
        spec.bgimage_rb[axis]=squeezed?4:3;
        spec.bgimage_lt_out[axis]=spec.bgimage_rb_out[axis]=(scaled && axis==0) || (outside && axis==1) ? 2 : 1;
      }
      const int narrow=overlap?5:half?4:3;
      const int mode=add?LICE_BLIT_MODE_ADD:outside?WDL_VWND_SCALEDBLITBG_IGNORE_INSIDE:0;
      draw(dst.get(),&spec,columns?4:-1000000000,columns?-900000000:4,
        columns?narrow:2000000032,columns?1800000016:narrow,4,columns?3:4,columns?narrow:20,columns?9:narrow,add?0.5f:1,mode);
      const int width=scaled?48:32,height=scaled?24:16;
      uint32_t digest=2166136261u,changed=0;
      for (int row=0;row<height;++row) for (int col=0;col<width;++col) {
        const auto pixel=dst->getBits()[(dst->isFlipped()?height-1-row:row)*dst->getRowSpan()+col];
        digest=(digest^pixel)*16777619u;
        changed+=pixel!=0xff102030u;
      }
      modeProbeResult=std::to_string(digest)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-background-extreme-bands ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !fill || !draw) return true;
      const bool skipSides=target.find(" skip-sides ")!=std::string::npos;
      const bool trailing=skipSides || target.find(" trailing ")!=std::string::npos;
      const bool outsideOnly=target.find(" outside-only ")!=std::string::npos;
      const bool insideOnly=target.find(" inside-only ")!=std::string::npos;
      const int mode=skipSides?WDL_VWND_SCALEDBLITBG_IGNORE_LR:outsideOnly?WDL_VWND_SCALEDBLITBG_IGNORE_INSIDE:
        insideOnly?WDL_VWND_SCALEDBLITBG_IGNORE_OUTSIDE:0;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,16,16),destroy),dst(make(0,32,16),destroy);
      if (!src || !dst || !dst->getBits()) return true;
      clear(src.get(),0xff335577u);
      fill(src.get(),1,0,1,16,0xffda6020u,1,0);
      fill(src.get(),14,0,1,16,0xff5836e0u,1,0);
      fill(src.get(),0,1,16,1,0xff209060u,1,0);
      fill(src.get(),0,14,16,1,0xffcf3050u,1,0);
      clear(dst.get(),0xff102030u);
      WDL_VirtualWnd_BGCfg spec{};
      spec.bgimage=src.get();
      for (int axis=0;axis<2;++axis) {
        spec.bgimage_lt[axis]=spec.bgimage_rb[axis]=3;
        spec.bgimage_lt_out[axis]=spec.bgimage_rb_out[axis]=2;
      }
      draw(dst.get(),&spec,trailing?-2000000000:4,trailing?-1800000000:4,
        trailing?2000000024:2000000032,trailing?1800000012:12,trailing?6:4,trailing?5:4,trailing?18:20,trailing?7:9,1,mode);
      const auto at=[&](int x,int y) {return dst->getBits()[(dst->isFlipped()?15-y:y)*dst->getRowSpan()+x];};
      uint32_t digest=2166136261u,changed=0;
      for (int row=0;row<16;++row) for (int col=0;col<32;++col) {
        const auto pixel=at(col,row);
        digest=(digest^pixel)*16777619u;
        changed+=pixel!=0xff102030u;
      }
      modeProbeResult=std::to_string(digest)+" "+std::to_string(changed)+" "+std::to_string(at(3,7))+" "+
        std::to_string(at(8,3))+" "+std::to_string(at(24,7))+" "+std::to_string(at(8,12))+" "+std::to_string(at(8,7));
      return true;
    }
    if (target.rfind("probe-audit-background-extreme-center ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !fill || !draw) return true;
      const bool vertical=target.find(" vertical ")!=std::string::npos;
      const bool both=target.find(" both ")!=std::string::npos;
      const bool left=target.find(" left-edge ")!=std::string::npos;
      const bool bottom=target.find(" bottom-edge ")!=std::string::npos;
      const bool corner=target.find(" corner ")!=std::string::npos;
      const bool scaledCorner=target.find(" scaled-corner ")!=std::string::npos;
      const bool scaled=scaledCorner || target.find(" scaled ")!=std::string::npos;
      const bool farX=!vertical && !bottom, farY=vertical || both || bottom || corner || scaledCorner;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,16,16),destroy),dst(make(scaled,32,16),destroy);
      int scale=384;
      if (!src || !dst || (scaled && !dst->Extended(LICE_EXT_SET_SCALING,&scale))) return true;
      clear(src.get(),0xff335577u);
      fill(src.get(),4,4,8,8,0xffa14264u,1,0);
      fill(src.get(),7,7,3,3,0xff8080ccu,1,0);
      if (left || bottom || corner || scaledCorner) {
        fill(src.get(),1,0,2,16,0xffda6020u,1,0);
        fill(src.get(),0,bottom?14:13,16,bottom?1:2,0xff209060u,1,0);
        fill(src.get(),0,1,16,2,0xff5836e0u,1,0);
      }
      clear(dst.get(),0xff102030u);
      WDL_VirtualWnd_BGCfg spec{};
      spec.bgimage=src.get();
      for (int axis=0;axis<2;++axis) {
        spec.bgimage_lt[axis]=spec.bgimage_rb[axis]=3;
        spec.bgimage_lt_out[axis]=spec.bgimage_rb_out[axis]=1;
      }
      draw(dst.get(),&spec,farX && !left && !corner && !scaledCorner?-1000000000:0,
        farY && !corner && !scaledCorner?(bottom?-1800000000:-900000000):0,farX?2000000032:32,farY?1800000016:16,
        left || corner || scaledCorner?0:4,bottom?11:corner||scaledCorner?0:3,20,bottom?5:9,1,0);
      const int width=scaled?48:32,height=scaled?24:16;
      uint32_t digest=2166136261u,changed=0;
      for (int row=0;row<height;++row) for (int col=0;col<width;++col) {
        const auto pixel=dst->getBits()[(dst->isFlipped()?height-1-row:row)*dst->getRowSpan()+col];
        digest=(digest^pixel)*16777619u;
        changed+=pixel!=0xff102030u;
      }
      modeProbeResult=std::to_string(digest)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-background-result ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_pixel)>(sdkFunction("LICE_Clear"));
      using Draw=bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int);
      using RawDraw=uint32_t(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int);
      const auto address=sdkFunction("WDL_VirtualWnd_ScaledBlitBG");
      if (!make || !destroy || !clear || !address) return true;
      const auto draw=reinterpret_cast<Draw>(address);
      const auto raw_draw=reinterpret_cast<RawDraw>(address);
      const bool raw=target.rfind("probe-audit-background-result raw ",0)==0;
      const bool sliced=target.rfind("probe-audit-background-result sliced ",0)==0;
      const bool wide=target.rfind("probe-audit-background-result wide ",0)==0;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,sliced?12:6,sliced?10:6),destroy), dst(make(0,12,8),destroy);
      if (!src || !dst) return true;
      clear(src.get(),0xff123456);
      WDL_VirtualWnd_BGCfg cfg{};
      cfg.bgimage=src.get();
      if (sliced) for (int i=0;i<2;++i) {
        cfg.bgimage_lt[i]=cfg.bgimage_rb[i]=3;
        cfg.bgimage_lt_out[i]=cfg.bgimage_rb_out[i]=1;
      }
      std::ostringstream result;
      result << std::boolalpha << '[';
      const bool disjoint=sliced || target.rfind("probe-audit-background-result disjoint ",0)==0;
      const int normal[][5]={{1,1,5,5,1},{13,1,5,5,1},{1,1,0,5,1},{1,1,5,5,0}};
      const int outside[][5]={{13,1,5,5,1},{9,1,4,5,1},{-6,1,6,5,1},
        {1,-6,5,6,1},{1,7,5,2,1},{1,11,5,3,1}};
      const int sliced_outside[][5]={{13,1,5,5,1},{9,1,4,5,1},{-6,1,6,5,1},
        {1,-6,5,6,1},{1,7,5,2,1},{1,11,5,3,1},{2048,1,5,5,1},{1,1,0,5,1}};
      const int wide_outside[][5]={{2048,1,5,5,1},{-2048,1,5,5,1},{1,2048,5,5,1},{1,-2048,5,5,1},{16000,1,5,5,1}};
      const auto* cases=wide ? wide_outside : sliced ? sliced_outside : disjoint ? outside : normal;
      const auto count=wide ? std::size(wide_outside) : sliced ? std::size(sliced_outside) :
        disjoint ? std::size(outside) : std::size(normal);
      for (size_t i=0;i<count;++i) {
        const auto& row=cases[i];
        if (i) result << ',';
        clear(dst.get(),0xff705038);
        result << '[';
        if (raw) result << (raw_draw(dst.get(),&cfg,1,1,8,6,row[0],row[1],row[2],row[3],float(row[4]),0)&0xffu);
        else result << draw(dst.get(),&cfg,1,1,8,6,row[0],row[1],row[2],row[3],float(row[4]),0);
        int changed=0;
        for (int y=0;y<8;++y) for (int x=0;x<12;++x)
          if (dst->getBits()[y*dst->getRowSpan()+x]!=0xff705038u) ++changed;
        result << ',' << changed << ']';
      }
      result << ']';
      modeProbeResult=result.str();
      return true;
    }
    if (target.rfind("probe-audit-background-alpha-precedence",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto draw=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !get || !draw) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,16,10),destroy), dst(make(0,12,8),destroy);
      if (!src || !dst) return true;
      clear(src.get(),0x80112233u);
      WDL_VirtualWnd_BGCfg cfg{};
      cfg.bgimage=src.get();
      for (int i=0;i<2;++i) {
        cfg.bgimage_lt[i]=cfg.bgimage_rb[i]=3;
        cfg.bgimage_lt_out[i]=cfg.bgimage_rb_out[i]=1;
      }
      std::ostringstream out;
      for (int i=0;i<3;++i) {
        clear(dst.get(),0xff102030u);
        cfg.bgimage_noalphaflags=i==2 ? 0x20 : 0x00200020;
        draw(dst.get(),&cfg,0,0,12,8,0,0,12,8,1,i==1 ? 0 : LICE_BLIT_USE_ALPHA);
        uint32_t hash=2166136261u;
        for (int y=0;y<8;++y) for (int x=0;x<12;++x) hash=(hash^get(dst.get(),x,y))*16777619u;
        out << hash << ' ' << get(dst.get(),5,4) << ' ';
      }
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-zero-opacity ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto get=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !get || !line || !blit) return true;
      const bool stroke=target.find(" line ")!=std::string::npos;
      const int width=stroke?4096:32,height=stroke?3072:4;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(0,width,height),destroy);
      if (!dst || !dst->getBits()) return true;
      clear(dst.get(),0xff102030u);
      if (stroke) line(dst.get(),2,height/2,width-3,height/2,0xffdc9118u,.001f,1,100000);
      else blit(dst.get(),dst.get(),0,0,INT32_MAX,4,0,0,31,4,0,0);
      std::ostringstream out;
      for (const int x:{0,width/2,width-1})
        for (const int y:{0,height/2,height-1}) out << get(dst.get(),x,y) << ' ';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-large-triangle",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto polygon=reinterpret_cast<void(*)(LICE_IBitmap*,const int*,const int*,int,uint32_t,float,int)>(sdkFunction("LICE_FillConvexPolygon"));
      if (!make || !destroy || !clear || !pixel || !polygon) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(0,24,8),destroy);
      if (!dst) return true;
      clear(dst.get(),0xff705038u);
      const int x[]={4,-20000000,20000000},y[]={-16,20000000,40000000};
      polygon(dst.get(),x,y,3,0xff123456u,1,0);
      uint32_t hash=2166136261u,changed=0;
      for (int y0=0;y0<8;++y0) for (int x0=0;x0<24;++x0) {
        const auto value=pixel(dst.get(),x0,y0);
        hash=(hash^value)*16777619u;
        changed+=value!=0xff705038u;
      }
      modeProbeResult=std::to_string(hash)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-background-outside-band",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !fill || !pixel || !draw) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,12,12),destroy), dst(make(0,20,15),destroy);
      if (!src || !dst) return true;
      clear(src.get(),0xff123456u);
      fill(src.get(),1,0,3,12,0xffeeaa11u,1,0);
      clear(dst.get(),0xff705038u);
      WDL_VirtualWnd_BGCfg bg{};
      bg.bgimage=src.get();
      bg.bgimage_lt[0]=bg.bgimage_lt[1]=bg.bgimage_rb[0]=bg.bgimage_rb[1]=3;
      bg.bgimage_lt_out[0]=4;
      bg.bgimage_lt_out[1]=bg.bgimage_rb_out[0]=bg.bgimage_rb_out[1]=1;
      draw(dst.get(),&bg,4,3,8,7,4,3,8,7,1,0);
      uint32_t hash=2166136261u;
      for (int y=0;y<15;++y) for (int x=0;x<20;++x) hash=(hash^pixel(dst.get(),x,y))*16777619u;
      modeProbeResult=std::to_string(hash)+" "+std::to_string(pixel(dst.get(),2,5));
      return true;
    }
    if (target.rfind("probe-audit-background-signed-margins",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto draw=reinterpret_cast<void(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
      if (!make || !destroy || !clear || !pixel || !draw) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(0,4,4),destroy), dst(make(0,12,8),destroy);
      if (!src || !dst) return true;
      clear(src.get(),0xff123456u);
      clear(dst.get(),0xff705038u);
      WDL_VirtualWnd_BGCfg bg{};
      bg.bgimage=src.get();
      bg.bgimage_lt[0]=-1;
      bg.bgimage_lt[1]=20;
      bg.bgimage_rb[0]=bg.bgimage_rb[1]=3;
      bg.bgimage_lt_out[0]=-20;
      draw(dst.get(),&bg,1,1,9,6,2,2,5,4,1,0);
      uint32_t hash=2166136261u,changed=0;
      for (int y=0;y<8;++y) for (int x=0;x<12;++x) {
        const auto color=pixel(dst.get(),x,y);
        hash=(hash^color)*16777619u;
        changed+=color!=0xff705038u;
      }
      modeProbeResult=std::to_string(hash)+" "+std::to_string(changed);
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-slow-lossy-write ",0)==0) {
      const auto file=request.substr(0,request.rfind('/'))+"/sdk-slow-lossy.txt";
      std::remove(file.c_str());
      reaweb::Host host;
      host.native_function=[this](const char* name) -> void* {
        if (std::strcmp(name,"PCM_Sink_CreateEx")==0)
          return reinterpret_cast<void*>(+[](ReaProject*,const char* path,const char*,int,int,int,bool)->PCM_sink* {
            return new FixtureSink(path,-1,60);
          });
        return sdkFunction(name);
      };
      reaweb::NativeHandles handles;
      reaweb::NativeTask task{host,handles,nullptr,reaweb::native_host_files|1024|7,[]{return false;}};
      std::string error;
      const auto start=std::chrono::steady_clock::now();
      try {
        const auto config=reaweb::Json::array({83,103,103,79});
        const auto sink=task.call("PCM_Sink_CreateEx",reaweb::Json::array({0,file,config,4,1,800,false}),false);
        const auto data=reaweb::Json::array({reaweb::Json::array({.125,-.25})});
        const auto args=reaweb::Json::array({sink,"WriteDoubles",data,2,1,0,1});
        if (target.find(" run ")!=std::string::npos) reaweb::native_run(task,"return globalThis.method(...input)",args);
        else task.call("method",args,false);
      } catch (const reaweb::Error& e) { error=e.code; }
      std::ifstream output(std::filesystem::u8path(file),std::ios::binary);
      const std::string text{std::istreambuf_iterator<char>(output),std::istreambuf_iterator<char>()};
      const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
      modeProbeResult=reaweb::Json{{"error",error},{"text",text},{"elapsed",elapsed}}.dump();
      return true;
    }
#endif
    if (target.rfind("probe-audit-blit-large-step ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !blit) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(make(0,32772,2),destroy),direct(make(0,4,4),destroy);
      if (!source || !direct || !source->getBits() || !direct->getBits() || source->isFlipped() || direct->isFlipped()) return true;
      for (int y=0;y<2;++y)
        for (int x=0;x<source->getWidth();++x)
          source->getBits()[y*source->getRowSpan()+x]=0xff304500u+static_cast<unsigned>(x%127+y*128);
      struct Case { const char* name; int x,w; float sx,sw; int mode=0; bool sdk_safe=true; float gain=1; };
      const Case cases[]={
        {"forward",1,1,0,32760}, {"reverse",1,1,32761,-32760},
        {"bilinear",1,1,.5f,32760,LICE_BLIT_FILTER_BILINEAR},
        {"bilinear-reverse",1,1,32760.5f,-32760,LICE_BLIT_FILTER_BILINEAR},
        {"destination-clipped",-1,2,-32759,65520},
        {"near-signed-max",1,1,.25f,32767}, {"source-clipped-stride",1,2,-.5f,65520},
        {"overflow-step",1,1,0,32768,0,false},
        {"overflow-cursor",1,1,.75f,32767.5f,0,false},
        {"overflow-two-pixels",1,2,0,65520,0,false},
        {"channel-gain",1,2,0,2,LICE_BLIT_MODE_CHANCOPY|1,true,3}
      };
      constexpr auto background=0xff061234u;
      std::ostringstream results;
      results << '[';
      for (const auto& c:cases) {
        clear(direct.get(),background);
        if (c.sdk_safe) blit(direct.get(),source.get(),c.x,1,c.w,1,c.sx,0,c.sw,1,c.gain,c.mode);
        if (&c!=cases) results << ',';
        results << '[' << std::quoted(c.name) << ',' << c.x << ',' << c.w << ',' << c.sx << ',' << c.sw
                << ',' << c.gain << ',' << c.mode << ",[";
        for (int i=0;i<16;++i) {
          if (i) results << ',';
          results << direct->getBits()[(i/4)*direct->getRowSpan()+i%4];
        }
        results << "]]";
      }
      results << ']';
      modeProbeResult=results.str();
      return true;
    }
#ifdef _WIN32
    if (target.rfind("probe-audit-flipped-scaled-bridge ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !blit) return true;
      struct ScaledBitmap final : LICE_WrapperBitmap {
        ScaledBitmap(LICE_pixel* pixels,int factor) : LICE_WrapperBitmap(pixels,8,12,8*factor/256,true),scale(factor) {}
        INT_PTR Extended(int id,void* data) override {
          return id==LICE_EXT_GET_SCALING ? scale : LICE_WrapperBitmap::Extended(id,data);
        }
        int scale;
      };
      std::array<LICE_pixel,16*24> pixels{};
      for (int y=0;y<24;++y) for (int x=0;x<16;++x)
        pixels[y*16+x]=0xff42001cu | (uint32_t(1+y*9+x)<<8);
      std::array<LICE_pixel,4*6> reduced_pixels{};
      auto source=std::make_shared<ScaledBitmap>(pixels.data(),512);
      auto reduced=std::make_shared<ScaledBitmap>(reduced_pixels.data(),128);
      const bool mixed=target.find(" mixed ")!=std::string::npos;
      const int extent=mixed?15:10;
      auto dst=std::shared_ptr<LICE_IBitmap>(make(mixed,10,10),destroy);
      auto expected=std::shared_ptr<LICE_IBitmap>(make(mixed,10,10),destroy);
      int scale=384;
      if (mixed && (!dst || !expected || !dst->Extended(LICE_EXT_SET_SCALING,&scale) ||
                    !expected->Extended(LICE_EXT_SET_SCALING,&scale))) return true;
      if (!dst || !expected || !dst->getBits() || !expected->getBits() || dst->isFlipped() || expected->isFlipped()) return true;
      reaweb::Host host;
      host.native_function=[this](const char* name){ return sdkFunction(name); };
      reaweb::NativeHandles handles;
      handles.objects["src"]={source.get(),"LICE_IBitmap*","src"};
      handles.objects["small"]={reduced.get(),"LICE_IBitmap*","small"};
      handles.objects["dst"]={dst.get(),"LICE_IBitmap*","dst"};
      handles.resources["src"]=source;
      handles.resources["small"]=reduced;
      handles.resources["dst"]=dst;
      const bool script=target.find(" run ")!=std::string::npos;
      auto results=reaweb::Json::array();
      struct Case { const char* name; int x,y,w,h; float sx,sy,sw,sh; int flags=0; bool reject=false; bool reduced_source=false; };
      const Case destination_clips[]={
        {"full",2,2,6,6,1,1,3,3},{"left",-2,2,6,6,1,1,3,3},{"right",7,2,6,6,1,1,3,3},
        {"top",2,-2,6,6,1,1,3,3},{"bottom",2,7,6,6,1,1,3,3},
        {"bottom-window",2,7,6,6,1,4,3,3},{"physical",2,2,6,6,2,2,6,6,LICE_BLIT_IGNORE_SCALING},
        {"row-underflow",2,2,6,6,1,4,3,3,0,true},{"row-overflow",2,2,2,2,0,0,4,4,0,true,true}
      };
      const Case source_clips[]={
        {"source-left",2,2,6,6,-2,1,3,3},{"source-top",2,2,6,6,1,-2,3,3},
        {"source-right-window",8,2,6,6,7,1,3,3},{"source-bottom-window",2,8,6,18,1,5,3,9},
        {"source-right-overflow",7,2,6,6,7,1,3,3,0,true},{"source-bottom-underflow",2,7,6,18,1,5,3,9,0,true}
      };
      const Case mixed_clips[]={
        {"bilinear-aligned",2,2,4,4,1,1,3,3,LICE_BLIT_FILTER_BILINEAR},
        {"bilinear-near",2,2,4,4,1.01f,1.01f,3,3,LICE_BLIT_FILTER_BILINEAR},
        {"bilinear-near-clipped",-1,7,4,4,1.01f,1.01f,3,3,LICE_BLIT_FILTER_BILINEAR},
        {"bilinear-off-grid",2,2,4,4,1.02f,1.02f,3,3,LICE_BLIT_FILTER_BILINEAR,true}
      };
      const auto tests=mixed?std::vector<Case>(std::begin(mixed_clips),std::end(mixed_clips)):
        target.find(" source ")!=std::string::npos ?
        std::vector<Case>(std::begin(source_clips),std::end(source_clips)) :
        std::vector<Case>(std::begin(destination_clips),std::end(destination_clips));
      for (const Case& c:tests) {
        constexpr uint32_t background=0xff705038u;
        const int mode=LICE_BLIT_MODE_CHANCOPY|1|c.flags;
        clear(dst.get(),background);
        clear(expected.get(),background);
        // A fractional origin outside the bilinear tolerance takes the SDK's non-channel-copy path.
        if (!c.reject || mixed) blit(expected.get(),source.get(),c.x,c.y,c.w,c.h,c.sx,c.sy,c.sw,c.sh,.5f,mode);
        const auto args=reaweb::Json::array({{{"handle","dst"}},{{"handle",c.reduced_source?"small":"src"}},
          c.x,c.y,c.w,c.h,c.sx,c.sy,c.sw,c.sh,.5f,mode});
        reaweb::NativeTask task{host,handles,nullptr,23,[]{return false;}};
        std::string error;
        try {
          if (script) reaweb::native_run(task,"return globalThis.LICE_ScaledBlit(...input)",args);
          else task.call("LICE_ScaledBlit",args,false);
        } catch (const reaweb::Error& e) { error=e.code; }
        bool equal=true;
        unsigned changed=0;
        uint32_t hash=2166136261u;
        for (int y=0;y<extent;++y) for (int x=0;x<extent;++x) {
          const auto pixel=dst->getBits()[y*dst->getRowSpan()+x];
          equal=equal && pixel==expected->getBits()[y*expected->getRowSpan()+x];
          changed+=pixel!=background;
          hash=(hash^pixel)*16777619u;
        }
        results.push_back({{"name",c.name},{"equal",equal},{"changed",changed},{"hash",hash},{"error",error}});
      }
      modeProbeResult=results.dump();
      return true;
    }
#endif
    if (target.rfind("probe-audit-flipped-scaled-channels ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !blit) return true;
      struct FlippedBitmap final : LICE_WrapperBitmap {
        explicit FlippedBitmap(LICE_pixel* pixels) : LICE_WrapperBitmap(pixels,8,12,16,true) {}
        INT_PTR Extended(int id,void* data) override {
          return id==LICE_EXT_GET_SCALING ? 512 : LICE_WrapperBitmap::Extended(id,data);
        }
      };
      std::array<LICE_pixel,16*24> pixels{};
      for (int y=0;y<24;++y) for (int x=0;x<16;++x)
        pixels[y*16+x]=0xff42001cu | (uint32_t(1+y*9+x)<<8);
      FlippedBitmap source(pixels.data());
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(0,10,10),destroy), system(make(1,8,12),destroy);
      if (!dst || !dst->getBits() || !system) return true;
      int scale=512;
      if (!system->Extended(LICE_EXT_SET_SCALING,&scale)) return true;
      std::ostringstream out;
      out << '[' << int(system->isFlipped());
      for (const int y:{2,-2}) {
        clear(dst.get(),0xff705038u);
        blit(dst.get(),&source,2,y,6,6,1,1,3,3,.5f,LICE_BLIT_MODE_CHANCOPY|1);
        const int top=std::max(y,0), bottom=y+6-1;
        const auto values=dst->getBits();
        out << ",[" << (values[top*dst->getRowSpan()+2]&255u) << ','
            << (values[bottom*dst->getRowSpan()+2]&255u) << ']';
      }
      out << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-audit-scaled-source-clip ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !blit) return true;
      const bool enlarged=target.find(" enlarged-left ")!=std::string::npos;
      const bool left=target.find(" reduced-left ")!=std::string::npos;
      const bool right=target.find(" reduced-right ")!=std::string::npos;
      const bool top=target.find(" reduced-top ")!=std::string::npos;
      const bool bottom=target.find(" reduced-bottom ")!=std::string::npos;
      const bool mixed=target.find(" mixed-right ")!=std::string::npos;
      if (!enlarged && !left && !right && !top && !bottom && !mixed) return true;
      int scale=enlarged?384:128, destScale=mixed?384:0;
      const int w=enlarged?6:mixed?2:4, h=enlarged?6:mixed?2:3;
      const float sx=enlarged?-2:left?-4:right||mixed?4:0, sy=top?-3:bottom?4:0;
      const float sw=enlarged?4:mixed?6:8, sh=enlarged?4:6;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(1,12,12),destroy),dst(make(1,16,16),destroy);
      if (!src || !dst || !src->Extended(LICE_EXT_SET_SCALING,&scale) || src->isFlipped() ||
          (destScale && !dst->Extended(LICE_EXT_SET_SCALING,&destScale))) return true;
      const int sourceExtent=12*scale/256, destExtent=destScale?16*destScale/256:16;
      auto* source=src->getBits();
      if (!source || src->getRowSpan()<sourceExtent) return true;
      for (int y=0;y<sourceExtent;++y) for (int x=0;x<sourceExtent;++x)
        source[y*src->getRowSpan()+x]=0xff42001cu|uint32_t(17+(y*sourceExtent+x)%211)*256;
      clear(dst.get(),0xff705038u);
      blit(dst.get(),src.get(),3,5,w,h,sx,sy,sw,sh,.5f,LICE_BLIT_MODE_CHANCOPY|1);
      uint32_t digest=2166136261u,changed=0;
      for (int y=0;y<destExtent;++y) for (int x=0;x<destExtent;++x) {
        const auto value=dst->getBits()[(dst->isFlipped()?destExtent-1-y:y)*dst->getRowSpan()+x];
        digest=(digest^value)*16777619u;
        changed+=value!=0xff705038u;
      }
      modeProbeResult=std::to_string(digest)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-mixed-scale-channels ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !blit) return true;
      const bool half=target.find(" reduced ")!=std::string::npos;
      const bool equal=target.find(" rounded ")!=std::string::npos;
      const bool bilinear=equal || target.find(" bilinear ")!=std::string::npos;
      const bool left=target.find(" clipped-left ")!=std::string::npos;
      const bool right=target.find(" clipped-right ")!=std::string::npos;
      const bool top=target.find(" clipped-top ")!=std::string::npos;
      const bool bottom=target.find(" clipped-bottom ")!=std::string::npos;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(1,12,12),destroy),dst(make(1,16,16),destroy);
      if (!src || !dst) return true;
      int srcScale=bilinear?384:0, dstScale=half?128:equal?384:bilinear?0:512;
      if ((srcScale && !src->Extended(LICE_EXT_SET_SCALING,&srcScale)) ||
          (dstScale && !dst->Extended(LICE_EXT_SET_SCALING,&dstScale))) return true;
      clear(src.get(),0xff42301cu);
      clear(dst.get(),0xff705038u);
      if (left || right || top || bottom) {
        const auto put=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,uint32_t,float,int)>(sdkFunction("LICE_PutPixel"));
        if (!put) return true;
        for (int y=0;y<12;++y) for (int x=0;x<12;++x)
          put(src.get(),x,y,0xff42001cu|uint32_t(17+y*12+x)*256,1,0);
      }
      blit(dst.get(),src.get(),3,5,half?9:equal?4:bilinear?6:4,half?11:equal?4:bilinear?6:3,
        left?-2.f:right?9.f:bilinear?2.01f:1.f,top?-3.f:bottom?9.f:2.f,
        bilinear?4.f:half?4.f:8.f,bilinear?4.f:half?5.f:6.f,
        .5f,LICE_BLIT_MODE_CHANCOPY|1|(bilinear?LICE_BLIT_FILTER_BILINEAR:0));
      uint32_t digest=2166136261u,changed=0;
      const int extent=dstScale?16*dstScale/256:16;
      for (int y=0;y<extent;++y) for (int x=0;x<extent;++x) {
        const auto value=dst->getBits()[(dst->isFlipped()?extent-1-y:y)*dst->getRowSpan()+x];
        digest=(digest^value)*16777619u;
        changed+=value!=0xff705038u;
      }
      modeProbeResult=std::to_string(digest)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-physical-channels",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
      if (!make || !destroy || !clear || !pixel || !blit) return true;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(1,4,4),destroy), dst(make(1,8,8),destroy);
      int scale=384;
      if (!src || !dst || !src->Extended(LICE_EXT_SET_SCALING,&scale) ||
          !dst->Extended(LICE_EXT_SET_SCALING,&scale)) return true;
      clear(src.get(),0xff42301cu);
      clear(dst.get(),0xff705038u);
      const bool logical=target.rfind("probe-audit-physical-channels-logical",0)==0;
      blit(dst.get(),src.get(),logical?2:5,logical?2:5,logical?4:6,logical?4:6,0,0,logical?4:6,logical?4:6,1,
           (logical?0:LICE_BLIT_IGNORE_SCALING)|LICE_BLIT_MODE_CHANCOPY|1);
      uint32_t hash=2166136261u,changed=0;
      for (int y=0;y<12;++y) for (int x=0;x<12;++x) {
        const auto color=dst->getBits()[(dst->isFlipped()?11-y:y)*dst->getRowSpan()+x];
        hash=(hash^color)*16777619u;
        changed+=color!=0xff705038u;
      }
      modeProbeResult=std::to_string(hash)+" "+std::to_string(changed);
      return true;
    }
    if (target.rfind("probe-audit-physical-wide ",0)==0) {
      const auto make=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      if (!make || !destroy || !clear || !fill) return true;
      const bool steep=target.find(" line-steep ")!=std::string::npos;
      const bool physical_line=target.find(" line-physical ")!=std::string::npos;
      const bool offscreen=target.find(" line-offscreen ")!=std::string::npos;
      const bool saturated=target.find(" line-saturated ")!=std::string::npos;
      const bool line_mode=steep || physical_line || offscreen || saturated || target.find(" line ")!=std::string::npos;
      const bool ignore_outside=target.find(" background-inner ")!=std::string::npos;
      const bool scaled_bg=target.find(" background-scaled ")!=std::string::npos;
      const bool half_bg=target.find(" background-half ")!=std::string::npos;
      const bool bg_mode=ignore_outside || scaled_bg || half_bg || target.find(" background ")!=std::string::npos;
      const bool reverse=target.find(" blit-negative ")!=std::string::npos;
      const bool trailing=target.find(" blit-trailing ")!=std::string::npos;
      const bool point=target.find(" blit-point ")!=std::string::npos;
      const bool reverse_right=target.find(" blit-reverse-right ")!=std::string::npos;
      const bool wide_line=line_mode && !physical_line && !offscreen && !saturated;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> dst(make(1,steep?131072:wide_line?2048:32,steep?8:wide_line?2048:4),destroy);
      int scale=384;
      if (!dst || !dst->Extended(LICE_EXT_SET_SCALING,&scale) || !dst->getBits()) return true;
      clear(dst.get(),0xff102030u);
      if (line_mode) {
        const auto line=reinterpret_cast<void(*)(LICE_IBitmap*,double,double,double,double,uint32_t,float,int,int)>(sdkFunction("LICE_ThickFLine"));
        if (!line) return true;
        if (steep) line(dst.get(),10000,2,10001,6,0xffdc9118u,1,0,32768);
        else if (offscreen) line(dst.get(),-200,1,-300,2,0xffdc9118u,1,0,INT32_MAX);
        else if (saturated) line(dst.get(),1,1,30,2,0xffdc9118u,.5,0,500000);
        else if (physical_line) line(dst.get(),-20,0,46,3,0xffdc9118u,1,LICE_BLIT_IGNORE_SCALING,1);
        else line(dst.get(),-10000,10005,10005,-10000,0xffdc9118u,1,0,16384);
      } else if (bg_mode) {
        const auto bg=reinterpret_cast<bool(*)(LICE_IBitmap*,WDL_VirtualWnd_BGCfg*,int,int,int,int,int,int,int,int,float,int)>(sdkFunction("WDL_VirtualWnd_ScaledBlitBG"));
        const int width=scaled_bg ? 26752 : 40128;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(scaled_bg || half_bg, width,8),destroy);
        if (scaled_bg && src && !src->Extended(LICE_EXT_SET_SCALING,&scale)) return true;
        if (!bg || !src || !src->getBits()) return true;
        clear(src.get(),0xff336699u);
        fill(src.get(),0,1,width,1,0xffeeaa11u,1,0);
        fill(src.get(),0,6,width,1,0xff224466u,1,0);
        if (half_bg) {
          int half=128, advisory=1024;
          if (!src->Extended(LICE_EXT_SET_SCALING,&half) ||
              !dst->Extended(LICE_EXT_SET_ADVISORY_SCALING,&advisory)) return true;
          clear(src.get(),0xff336699u);
        }
        WDL_VirtualWnd_BGCfg cfg{};
        cfg.bgimage=src.get();
        cfg.bgimage_lt[0]=cfg.bgimage_rb[0]=3;
        cfg.bgimage_lt[1]=cfg.bgimage_rb[1]=2;
        cfg.bgimage_lt_out[0]=cfg.bgimage_rb_out[0]=cfg.bgimage_lt_out[1]=cfg.bgimage_rb_out[1]=2;
        if (half_bg)
          cfg.bgimage_lt[1]=cfg.bgimage_rb[1]=cfg.bgimage_lt_out[1]=cfg.bgimage_rb_out[1]=1;
        bg(dst.get(),&cfg,half_bg?0:-20000,1,half_bg?32:20064,2,0,1,32,2,1,
           ignore_outside?WDL_VWND_SCALEDBLITBG_IGNORE_OUTSIDE:0);
      } else {
        const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,float,float,float,float,float,int)>(sdkFunction("LICE_ScaledBlit"));
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> src(make(1,27000,4),destroy);
        if (!blit || !src || !src->Extended(LICE_EXT_SET_SCALING,&scale) || !src->getBits()) return true;
        clear(src.get(),0xff336699u);
        for (int row=0;row<6;++row) {
          auto bits=src->getBits()+row*src->getRowSpan();
          std::fill(bits+40450,bits+40500,0xff993366u);
        }
        if (reverse) blit(dst.get(),src.get(),32,0,-15032,4,27000,0,-27001,4,1,0);
        else if (trailing) blit(dst.get(),src.get(),-16000,0,16032,4,10,0,27024,4,1,0);
        else if (point) blit(dst.get(),src.get(),0,0,32,4,26990.5f,0,0,4,1,0);
        else if (reverse_right) blit(dst.get(),src.get(),0,0,32,4,27030,0,-80,4,1,0);
        else blit(dst.get(),src.get(),-15000,0,15032,4,0,0,27000,4,1,0);
      }
      const int physical_height=dst->getHeight()*scale/256;
      uint32_t digest=2166136261u;
      for (int row=0;row<(steep?12:wide_line?16:6);++row) {
        const auto bits=dst->getBits()+(dst->isFlipped()?physical_height-1-row:row)*dst->getRowSpan();
        for (int col=0;col<(wide_line?32:48);++col) digest=(digest^bits[col])*16777619u;
      }
      modeProbeResult=std::to_string(digest);
      return true;
    }
    if (target.rfind("probe-audit-config-untyped",0)==0) {
      const auto read=reinterpret_cast<void*(*)(const char*,int*)>(sdkFunction("get_config_var"));
      if (!read) return true;
      for (const auto* key:{"projshowgrid","maxrecsize","midioctoffs"}) {
        int size=0;
        if (read(key,&size) && size>0) {
          modeProbeResult=std::string(key)+" "+std::to_string(size);
          break;
        }
      }
      return true;
    }
    if (command=="probe-audit-linux-priority") {
      const auto read=reinterpret_cast<void*(*)(const char*,int*)>(sdkFunction("get_config_var"));
      if (!read) return true;
      int size=0;
      const auto pointer=read("__linux_rt_prio",&size);
      modeProbeResult=std::to_string(pointer!=nullptr)+" "+std::to_string(size)+" "+
        (pointer && size==1 ? std::to_string(*static_cast<const uint8_t*>(pointer)) : "none");
      return true;
    }
    if (target.rfind("probe-audit-config-scalar ",0)==0 || target.rfind("probe-audit-midi-config ",0)==0) {
      const bool midi=target.rfind("probe-audit-midi-config ",0)==0;
      char key[64]{};
      if (std::sscanf(target.c_str(),midi ? "probe-audit-midi-config %63s" : "probe-audit-config-scalar %63s",key)!=1)
        return true;
      const auto read=reinterpret_cast<void*(*)(const char*,int*)>(sdkFunction(midi ? "get_midi_config_var" : "get_config_var"));
      if (!read) return true;
      int size=0;
      const auto pointer=read(key,&size);
      int32_t value=0;
      if (pointer && !midi) {
        if ((!std::strcmp(key,"__numcpu") || !std::strcmp(key,"__linux_rt_prio") || !std::strcmp(key,"undomask")) && size==sizeof(value))
          std::memcpy(&value,pointer,sizeof(value));
        else if ((!std::strcmp(key,"__fx_loadstate_ctx") || !std::strcmp(key,"__linux_rt_prio")) && size==1)
          value=*static_cast<const unsigned char*>(pointer);
        else return true;
      }
      modeProbeResult=std::to_string(pointer!=nullptr)+" "+std::to_string(size)+" "+std::to_string(value);
      return true;
    }
    if (target.rfind("probe-audit-build-cached ",0)==0) {
      char mode[12]{};
      if (std::sscanf(target.c_str(),"probe-audit-build-cached %11s",mode)!=1 ||
          (std::strcmp(mode,"call") && std::strcmp(mode,"run"))) return true;
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto build=reinterpret_cast<int(*)(PCM_source*,int)>(sdkFunction("PCM_Source_BuildPeaks"));
      if (!open || !build) return true;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+"sdk-040-cache-"+mode+".wav";
      const auto build_once=[&] {
        const std::unique_ptr<PCM_source> src(open(path.c_str()));
        if (!src || src->GetLength()<=0) return -1;
        const auto begin=build(src.get(),0);
        if (begin) {
          for (int i=0;i<128 && build(src.get(),1);++i) {}
          build(src.get(),2);
        }
        return begin;
      };
      const int fresh=build_once();
      const int cached=build_once();
      modeProbeResult=std::to_string(fresh)+" "+std::to_string(cached);
      return true;
    }

    if (target.rfind("probe-audit-build-borrowed ",0)==0) {
      const auto source=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto build=reinterpret_cast<int(*)(PCM_source*,int)>(sdkFunction("PCM_Source_BuildPeaks"));
      if (target.rfind("probe-audit-build-borrowed discard ",0)==0) {
        const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
        const auto remove=reinterpret_cast<bool(*)(MediaTrack*,MediaItem*)>(sdkFunction("DeleteTrackMediaItem"));
        const auto track=fixtureTrack(1);
        if (getItem && remove && track) {
          const auto item=getItem(track,0);
          modeProbeResult=!item || remove(track,item) ? "1" : "0";
        }
        return true;
      }
      if (target.rfind("probe-audit-build-borrowed prepare ",0)==0) {
        int depth=0;
        if (!source || std::sscanf(target.c_str(),"probe-audit-build-borrowed prepare %d",&depth)!=1 || depth<13 || depth>20)
          return true;
        const auto getItem=reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(sdkFunction("GetTrackMediaItem"));
        const auto getChunk=reinterpret_cast<bool(*)(MediaItem*,char*,int,bool)>(sdkFunction("GetItemStateChunk"));
        const auto setChunk=reinterpret_cast<bool(*)(MediaItem*,const char*,bool)>(sdkFunction("SetItemStateChunk"));
        const auto track=fixtureTrack(1);
        const auto item=getItem && track ? getItem(track,0) : nullptr;
        std::vector<char> text(65536);
        if (!item || !getChunk || !setChunk || !getChunk(item,text.data(),static_cast<int>(text.size()),false)) return true;
        std::string chunk=text.data();
        const auto begin=chunk.find("<SOURCE WAVE\n");
        if (begin==std::string::npos) return true;
        size_t end=begin;
        while ((end=chunk.find('\n',end))!=std::string::npos) {
          const auto line=chunk.find_first_not_of(" \t",++end);
          if (line!=std::string::npos && chunk[line]=='>') { end=line+1; break; }
        }
        if (end==std::string::npos) return true;
        std::string nested=chunk.substr(begin,end-begin);
        const char* overlap=depth>=19 ? "0" : "0.01";
        for (int layer=0;layer<depth;++layer) {
          const char* length=layer==0 ? "0.375" : "0.25";
          const char* offset=layer<2 ? "0.0625" : "0";
          const bool reverse=layer==0 || (layer>=2 && (layer-2)%3==0);
          nested="<SOURCE SECTION\nLENGTH "+std::string(length)+"\nSTARTPOS "+offset+"\nMODE "+
            (reverse?"2":"0")+"\nOVERLAP "+overlap+"\n"+nested+"\n>";
        }
        chunk.replace(begin,end-begin,nested);
        const bool written=setChunk(item,chunk.c_str(),false);
        const auto active=fixtureTake(1);
        auto* layer=active ? source(active) : nullptr;
        int count=0;
        while (layer && count<=depth && layer->GetType() && !std::strcmp(layer->GetType(),"SECTION")) {
          ++count;
          layer=layer->GetSource();
        }
        modeProbeResult=std::to_string(written)+" "+std::to_string(count);
        return true;
      }
      const auto take=fixtureTake(1);
      const auto decoder=source && take ? source(take) : nullptr;
      if (!decoder || !build) return true;
      if (target.rfind("probe-audit-build-borrowed midi ",0)==0) {
        const auto* type=decoder->GetType();
        if (!type || std::strcmp(type,"MIDI")) return true;
        const auto* path=decoder->GetFileName();
        const bool file_backed=path && *path;
        auto* duplicate=decoder->Duplicate();
        if (!duplicate || duplicate==decoder) return true;
        std::unique_ptr<PCM_source> copy(duplicate);
        const auto measure=[](PCM_source* item) {
          double highs[128]{}, lows[128]{};
          PCM_source_peaktransfer_t block{};
          block.peakrate=32;
          block.samplerate=48000;
          block.nchpeaks=1;
          block.numpeak_points=32;
          block.peaks=highs;
          block.peaks_minvals=lows;
          item->GetPeakInfo(&block);
          return std::array<int,3>{block.output_mode,block.peaks_out,
            static_cast<int>(std::count_if(std::begin(highs),std::end(highs),[](double n){return n!=0;}))};
        };
        const auto phase=[&](PCM_source* item) {
          const int begin=build(item,0);
          if (begin) {
            for (int i=0;i<32 && build(item,1);++i) {}
            build(item,2);
          }
          return begin;
        };
        const auto before=measure(decoder);
        const auto original=phase(decoder);
        const auto copied=phase(copy.get());
        const auto copy_peaks=measure(copy.get());
        copy.reset();
        const auto after=measure(decoder);
        std::ostringstream out;
        out << '[' << file_backed << ',' << original << ',' << copied;
        for (const auto values:{before,copy_peaks,after}) out << ",[" << values[0] << ',' << values[1] << ',' << values[2] << ']';
        out << ']';
        modeProbeResult=out.str();
        return true;
      }
      const bool details=target.rfind("probe-audit-build-borrowed details ",0)==0;
      std::unique_ptr<PCM_source> copy;
      std::vector<std::tuple<double,double,bool>> layers;
      double offset=0,length=0;
      bool reversed=false,section=false,independent=false;
      if (details) {
        if (auto* duplicate=decoder->Duplicate(); duplicate && duplicate!=decoder) copy.reset(duplicate);
        const auto getSection=reinterpret_cast<bool(*)(PCM_source*,double*,double*,bool*)>(sdkFunction("PCM_Source_GetSectionInfo"));
        section=getSection && getSection(decoder,&offset,&length,&reversed);
        auto* child=decoder->GetSource();
        auto* duplicateChild=copy ? copy->GetSource() : nullptr;
        if (section) {
          auto* from=decoder;
          auto* to=copy.get();
          independent=true;
          while (from && from->GetSource() && layers.size()<19) {
            double start=0,span=0,copyStart=0,copySpan=0;
            bool reverse=false,copyReverse=false;
            if (!to || from==to || !getSection(from,&start,&span,&reverse) ||
                !getSection(to,&copyStart,&copySpan,&copyReverse) ||
                std::tie(start,span,reverse)!=std::tie(copyStart,copySpan,copyReverse)) {
              independent=false;
              break;
            }
            layers.emplace_back(start,span,reverse);
            from=from->GetSource();
            to=to->GetSource();
          }
          independent=independent && from && to && from!=to && !from->GetSource() && !to->GetSource();
        } else independent=copy && !child && !duplicateChild;
        if (copy && !independent) copy.reset();
      }
      const int begin=build(decoder,0);
      int finish=0;
      if (begin) {
        for (int i=0;i<128 && build(decoder,1);++i) {}
        finish=build(decoder,2);
      }
      ReaSample samples[8]{};
      PCM_source_peaktransfer_t block{};
      block.numpeak_points=8;
      block.nchpeaks=1;
      block.peakrate=40;
      block.peaks=samples;
      ReaSample minima[8]{};
      if (details && !section) block.peaks_minvals=minima;
      decoder->GetPeakInfo(&block);
      if (details) {
        std::ostringstream out;
        const auto format=decoder->GetType();
        out << '[' << begin << ',' << finish << ',' << std::quoted(format ? format : "") << ',' << independent << ','
            << section << ',' << offset << ',' << length << ',' << reversed << ",[";
        for (int i=0;i<std::clamp(block.peaks_out,0,8);++i) {
          if (i) out << ',';
          out << std::setprecision(17) << samples[i];
        }
        out << "],[";
        if (block.peaks_minvals && block.peaks_minvals_used) {
          for (int i=0;i<std::clamp(block.peaks_out,0,8);++i) {
            if (i) out << ',';
            out << std::setprecision(17) << minima[i];
          }
        }
        out << "],[";
        for (size_t i=0;i<layers.size();++i) {
          const auto& [start,span,reverse]=layers[i];
          if (i) out << ',';
          out << '[' << start << ',' << span << ',' << reverse << ']';
        }
        out << "]]";
        modeProbeResult=out.str();
        return true;
      }
      modeProbeResult=std::to_string(begin)+" "+std::to_string(block.peaks_out);
      if (target.rfind("probe-audit-build-borrowed phases ",0)==0) modeProbeResult+=" "+std::to_string(finish);
      return true;
    }

    return false;
  }

  void runPortableModeProbe() {
    if (probePortableValueAdapters()) return;
    if (target.rfind("probe-sink ",0)==0) {
      const auto create=reinterpret_cast<PCM_sink*(*)(ReaProject*,const char*,const char*,int,int,int,bool)>(sdkFunction("PCM_Sink_CreateEx"));
      const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      if (!fixtureEncoderRegistered || !create || !destroy) return;
      char config[sizeof(sinkTag)];
      std::memcpy(config,sinkTag,sizeof(config));
      const auto path=fixtureWave+".rwfixture";
      std::unique_ptr<PCM_sink> sink(create(nullptr,path.c_str(),config,sizeof(config),1,48000,false));
      if (!sink) return;
      PCM_source* source=nullptr;
      const int status=sink->Extended(PCM_SINK_EXT_CREATESOURCE,&source,nullptr,nullptr);
      if (!source) return;
      char result[96];
      std::snprintf(result,sizeof(result),"%d %.9f %d",status,source->GetLength(),source->GetNumChannels());
      modeProbeResult=result;
      destroy(source);
      return;
    }
    if (target.rfind("probe-audit-hires-extra ",0)==0) {
      const auto source=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto hires=reinterpret_cast<void(*)(PCM_source*,PCM_source_peaktransfer_t*)>(sdkFunction("HiresPeaksFromSource"));
      const auto take=fixtureTake(1);
      char type=0;
      int rate=0,slot=0;
      if (!source || !hires || !take || std::sscanf(target.c_str(),"probe-audit-hires-extra %c %d %d",&type,&rate,&slot)!=3 ||
          (type!='s' && type!='g' && type!='G' && type!='r') || rate<1 || rate>48000 || slot<0 || slot>1) return;
      const auto decoder=source(take);
      if (!decoder) return;
      constexpr int count=8;
      const int bytes=PCM_source_peaktransfer_t::extra_blocksize(type);
      ReaSample peaks[count]{},minima[count]{};
      std::vector<uint32_t> storage((count*bytes+3)/4,0xa5a5a5a5u);
      PCM_source_peaktransfer_t transfer{};
      transfer.start_time=.125;
      transfer.peakrate=rate;
      transfer.samplerate=48000;
      transfer.numpeak_points=count;
      transfer.nchpeaks=1;
      transfer.peaks=peaks;
      transfer.peaks_minvals=minima;
      if (slot==0) { transfer.extra_requested_data_type=type; transfer.extra_requested_data=storage.data(); }
      else { transfer.extra_requested_data_type2=type; transfer.extra_requested_data2=storage.data(); }
      hires(decoder,&transfer);
      const int received=slot==0 ? transfer.extra_requested_data_out : transfer.extra_requested_data_out2;
      if (received<0 || received>count || transfer.peaks_out<0 || transfer.peaks_out>count) return;
      const auto* data=reinterpret_cast<const unsigned char*>(storage.data());
      uint32_t digest=2166136261u;
      for (int i=0;i<received*bytes;++i) digest=(digest^data[i])*16777619u;
      std::ostringstream out;
      out.precision(17);
      out << '[' << transfer.peaks_out << ',' << transfer.output_mode << ',' << received << ',' << digest << ",[";
      for (int i=0;i<transfer.peaks_out;++i) { if (i) out << ','; out << peaks[i]; }
      out << "]]";
      modeProbeResult=out.str();
    } else if (target.rfind("probe-audit-audio-no-min ",0)==0 || target.rfind("probe-audit-peak-null-bitmap ",0)==0) {
      const auto draw=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!draw || !create || !destroy || !clear || !pixel) return;
      constexpr int width=16,height=40;
      constexpr uint32_t color=0x32124365;
      ReaSample maxima[width]{},minima[width]{};
      for (int i=0;i<width;++i) { maxima[i]=double(i%7+1)/8; minima[i]=-maxima[i]; }
      if (target.rfind("probe-audit-peak-null-bitmap ",0)==0) {
        PCM_source_peaktransfer_t block{};
        block.peakrate=40;
        block.samplerate=48000;
        block.numpeak_points=block.peaks_out=width;
        block.nchpeaks=1;
        block.peaks=maxima;
        block.peaks_minvals=minima;
        block.peaks_minvals_used=1;
#ifdef _WIN32
        const auto read_table=[](const void* address) {
          void* table=nullptr;
          SIZE_T size=0;
          return address && ReadProcessMemory(GetCurrentProcess(),address,&table,sizeof(table),&size) &&
            size==sizeof(table) ? table : nullptr;
        };
        std::array<void*,2> tables{};
        for (int system:{0,1}) {
          const std::unique_ptr<LICE_IBitmap,decltype(destroy)> control(create(system,width,height),destroy);
          tables[system]=read_table(control.get());
        }
#endif
        const auto result=draw(&block,1,width,height,nullptr);
#ifdef _WIN32
        const auto kind=result ? GetObjectType(static_cast<HGDIOBJ>(result)) : 0;
        const auto table=read_table(result);
        const bool typed=table && (table==tables[0] || table==tables[1]);
#else
        const unsigned kind=0;
        const bool typed=false;
#endif
        auto* bitmap=typed ? static_cast<LICE_IBitmap*>(result) : nullptr;
        const bool actual=bitmap && bitmap->getWidth()==width && bitmap->getHeight()==height;
        uint32_t hash=2166136261u;
        if (actual) for (int y=0;y<height;++y) for (int x=0;x<width;++x)
          hash=(hash^pixel(bitmap,x,y))*16777619u;
        modeProbeResult="["+std::to_string(result!=nullptr)+","+std::to_string(kind)+","+
          std::to_string(actual)+","+std::to_string(hash)+"]";
        return;
      }
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,width,height),destroy);
      if (!bitmap) return;
      std::ostringstream out;
      out << '[';
      bool comma=false;
      for (int mode:{0,1}) for (int sr:{0,48000}) for (bool minimum:{false,true}) {
        clear(bitmap.get(),color);
        PCM_source_peaktransfer_t block{};
        block.peakrate=40;
        block.samplerate=sr;
        block.numpeak_points=block.peaks_out=width;
        block.nchpeaks=1;
        block.output_mode=mode;
        block.peaks=maxima;
        block.peaks_minvals=minimum ? minima : nullptr;
        block.peaks_minvals_used=minimum;
        const auto result=draw(&block,1,width,height,bitmap.get());
        uint32_t hash=2166136261u;
        int changed=0;
        for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
          const auto value=pixel(bitmap.get(),x,y);
          hash=(hash^value)*16777619u;
          changed+=value!=color;
        }
        if (comma) out << ',';
        out << '[' << mode << ',' << sr << ',' << int(minimum) << ',' << (result==bitmap.get()?1:result?2:0)
            << ',' << changed << ',' << hash << ']';
        comma=true;
      }
      out << ']';
      modeProbeResult=out.str();
    } else if (target.rfind("probe-spectral-setup ",0)==0 || target.rfind("probe-spectral-rebuild ",0)==0 ||
        target.rfind("probe-spectrogram-setup ",0)==0) {
      modeProbeResult="unavailable";
      const auto section=reinterpret_cast<KbdSectionInfo*(*)(int)>(sdkFunction("SectionFromUniqueID"));
      const auto enumerate=reinterpret_cast<int(*)(KbdSectionInfo*,int,const char**)>(sdkFunction("kbd_enumerateActions"));
      const auto action=reinterpret_cast<void(*)(int,int)>(sdkFunction("Main_OnCommand"));
      const auto toggle=reinterpret_cast<int(*)(int,int)>(sdkFunction("GetToggleCommandStateEx"));
      if (!section || !enumerate || !action || !toggle) return;
      const bool rebuild=target.rfind("probe-spectral-rebuild ",0)==0;
      const bool spectrogram=target.rfind("probe-spectrogram-setup ",0)==0;
      for (int i=0;i<20000;++i) {
        const char* name=nullptr;
        const int id=enumerate(section(0),i,&name);
        if (!id || !name) break;
        std::string label(name);
        std::transform(label.begin(),label.end(),label.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        const bool matches=rebuild ? label.find("rebuild all peaks")!=label.npos :
          spectrogram ? label.find("show spectrogram")!=label.npos && label.find("show spectrogram and")==label.npos :
          label.find("show spectral peaks")!=label.npos && label.find("spectrogram")==label.npos;
        if (!matches) continue;
        if (rebuild || toggle(0,id)!=1) action(id,0);
        modeProbeResult=std::to_string(id)+" "+std::to_string(toggle(0,id));
        return;
      }
    } else if (target.rfind("probe-hires-draw-",0)==0) {
      modeProbeResult="unavailable";
      using GetSource=PCM_source*(*)(MediaItem_Take*);
      using Hires=void(*)(PCM_source*,PCM_source_peaktransfer_t*);
      using Draw=void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*);
      const auto getSource=reinterpret_cast<GetSource>(sdkFunction("GetMediaItemTake_Source"));
      const auto hires=reinterpret_cast<Hires>(sdkFunction("HiresPeaksFromSource"));
      const auto draw=reinterpret_cast<Draw>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      int rate=0,drawHint=48000,withMin=0,wide=0;
      if (!source || !hires || !draw || !create || !destroy || !pixel || !clear ||
          std::sscanf(target.c_str(),"probe-hires-draw-%d-%d-%d-%d",&rate,&drawHint,&withMin,&wide)<1 ||
          rate<1 || rate>48000 || wide<0 || wide>1) return;
      constexpr int points=16,height=48,wideWidth=32;
      const int channels=source->GetNumChannels();
      if (channels<1 || channels>4) return;
      uint32_t spectra[points*4+8];
      const auto makeBlock=[&](ReaSample* samples) {
        PCM_source_peaktransfer_t block{};
        block.start_time=.125;
        block.peakrate=rate;
        block.samplerate=48000;
        block.nchpeaks=channels;
        block.numpeak_points=points;
        block.peaks=samples;
        block.extra_requested_data_type=PEAKINFO_EXTRADATA_SPECTRAL1;
        block.extra_requested_data=spectra;
        std::fill(std::begin(spectra),std::end(spectra),0xa5a5a5a5u);
        return block;
      };
      ReaSample waveform[wideWidth*4]{}, cached[points*4]{};
      auto high=makeBlock(waveform);
      hires(source,&high);
      const auto spectral_digest=[&](const PCM_source_peaktransfer_t& block) {
        uint32_t hash=2166136261u;
        const int count=std::clamp(block.extra_requested_data_out,0,points)*channels;
        const auto* data=reinterpret_cast<const unsigned char*>(spectra);
        for (int i=0;i<count*4;++i) hash=(hash^data[i])*16777619u;
        const auto changed=std::count_if(std::begin(spectra),std::end(spectra),[](auto word){return word!=0xa5a5a5a5u;});
        return std::to_string(block.peaks_out)+" "+std::to_string(block.output_mode)+" "+
          std::to_string(block.extra_requested_data_out)+" "+std::to_string(hash)+" "+std::to_string(changed);
      };
      modeProbeResult=spectral_digest(high);
      auto cache=makeBlock(cached);
      source->GetPeakInfo(&cache);
      modeProbeResult+=" "+spectral_digest(cache);
      if (high.peaks_out!=points || high.output_mode!=PCM_source_peaktransfer_t::PEAKTRANSFER_WAVEFORM_MODE) return;
      high.extra_requested_data_type=0;
      high.extra_requested_data_out=0;
      high.extra_requested_data=nullptr;
      high.samplerate=drawHint;
      ReaSample minima[wideWidth*4]{};
      if (withMin) {
        std::copy_n(waveform,points*channels,minima);
        high.peaks_minvals=minima;
        high.peaks_minvals_used=1;
      }
      const int width=wide ? wideWidth : points;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,width,height),destroy);
      if (!bitmap) return;
      constexpr uint32_t background=0xff244668u;
      const auto render=[&](ReaSample padding) {
        std::fill(waveform+points*channels,waveform+width*channels,padding);
        if (withMin) std::fill(minima+points*channels,minima+width*channels,padding);
        clear(bitmap.get(),background);
        const auto output=draw(&high,1,width,height,bitmap.get());
        uint32_t bitmapHash=2166136261u;
        int changed=0;
        for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
          const auto color=pixel(bitmap.get(),x,y);
          bitmapHash=(bitmapHash^color)*16777619u;
          changed+=color!=background;
        }
        modeProbeResult+=" "+std::to_string(output==bitmap.get())+" "+std::to_string(changed)+" "+std::to_string(bitmapHash);
      };
      render(0);
      if (wide) { render(.75); render(-.75); }
    } else if (target.rfind("probe-hires-spectral ",0)==0) {
      modeProbeResult="unavailable";
      const auto take=fixtureTake(1);
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto hires=reinterpret_cast<void(*)(PCM_source*,PCM_source_peaktransfer_t*)>(sdkFunction("HiresPeaksFromSource"));
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !hires) return;
      PCM_source_peaktransfer_t block{};
      ReaSample peaks[16]{};
      uint32_t spectral[16]{};
      block.start_time=.125;
      block.peakrate=20;
      block.samplerate=48000;
      block.nchpeaks=1;
      block.numpeak_points=16;
      block.peaks=peaks;
      block.extra_requested_data_type=PEAKINFO_EXTRADATA_SPECTRAL1;
      block.extra_requested_data=spectral;
      hires(source,&block);
      modeProbeResult=std::to_string(block.peaks_out)+" "+std::to_string(block.output_mode)+" "+
        std::to_string(block.extra_requested_data_out)+" ";
      for (const auto value:peaks) {
        char text[32];
        std::snprintf(text,sizeof(text),"%.17g ",value);
        modeProbeResult+=text;
      }
      for (const auto value:spectral) modeProbeResult+=std::to_string(value)+" ";
    } else if (target.rfind("probe-source-image-copy-",0)==0) {
      modeProbeResult="unavailable";
      const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
      const auto destroySource=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      const auto blit=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,int,int,float,int)>(sdkFunction("LICE_Blit"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!open || !destroySource || !create || !destroy || !width || !height || !blit || !pixel) return;
      const auto png=target.rfind("probe-source-image-copy-png ",0)==0;
      const auto path=request.substr(0,request.find_last_of("/\\")+1)+(png ? "sdk-still.png" : "sdk-still.jpg");
      modeProbeResult.clear();
      for (bool useSize:{false,true}) {
        std::unique_ptr<PCM_source,decltype(destroySource)> source(open(path.c_str()),destroySource);
        if (!source) return;
        LICE_IBitmap* image=nullptr;
        int size=(80<<16)|48;
        const int result=source->Extended(PCM_SOURCE_EXT_GETIMAGE,&image,useSize ? &size : nullptr,nullptr);
        if (result!=1 || !image) return;
        const int w=width(image),h=height(image);
        if (w<1 || h<1 || w>1024 || h>1024) return;
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> copy(create(0,w,h),destroy);
        if (!copy) return;
        blit(copy.get(),image,0,0,0,0,w,h,1,0);
        int different=0, colored=0;
        uint32_t hash=2166136261u;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
          const auto value=pixel(image,x,y);
          different+=value!=pixel(copy.get(),x,y);
          colored+=value!=pixel(image,0,0);
          hash=(hash^value)*16777619u;
        }
        LICE_IBitmap* repeat=nullptr;
        const int repeated=source->Extended(PCM_SOURCE_EXT_GETIMAGE,&repeat,useSize ? &size : nullptr,nullptr);
        const bool samePointer=repeat==image;
        source.reset();
        uint32_t after=2166136261u;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) after=(after^pixel(copy.get(),x,y))*16777619u;
        modeProbeResult+=std::to_string(w)+" "+std::to_string(h)+" "+std::to_string(different)+" "+
          std::to_string(colored)+" "+std::to_string(hash)+" "+std::to_string(after)+" "+
          std::to_string(repeated)+" "+std::to_string(samePointer)+" ";
      }
    } else if (target.rfind("probe-osc-size ",0)==0) {
      modeProbeResult="unavailable";
      const auto create=reinterpret_cast<void*(*)(void*,void*)>(sdkFunction("CreateLocalOscHandler"));
      const auto send=reinterpret_cast<void(*)(void*,const char*,int)>(sdkFunction("SendLocalOscMessage"));
      const auto destroy=reinterpret_cast<void(*)(void*)>(sdkFunction("DestroyLocalOscHandler"));
      char shape[12]{};
      int extent=0;
      if (!create || !send || !destroy || std::sscanf(target.c_str(),"probe-osc-size %11s %d",shape,&extent)!=2 ||
          extent<0 || extent>4096) return;
      std::vector<char> packet;
      const auto field=[](auto& dest,std::string_view value) {
        dest.insert(dest.end(),value.begin(),value.end());
        do { dest.push_back(0); } while(dest.size()%4);
      };
      std::vector<char> message;
      field(message,"/track/1/name"); field(message,",s");
      field(message,std::string(extent,'x'));
      if (!std::strcmp(shape,"nested")) {
        if (extent>32) return;
        field(packet,"/track/1/mute");
        field(packet,",f");
        packet.insert(packet.end(),{0x3f,static_cast<char>(0x80),0,0});
        for (int i=0;i<extent;++i) {
          auto element=std::move(packet);
          packet.clear();
          field(packet,"#bundle");
          packet.insert(packet.end(),{0,0,0,0,0,0,0,1,0,0,
            static_cast<char>(element.size()>>8),static_cast<char>(element.size())});
          packet.insert(packet.end(),element.begin(),element.end());
        }
      } else if (!std::strcmp(shape,"bundle") || !std::strcmp(shape,"bundle-pair")) {
        field(packet,"#bundle");
        packet.insert(packet.end(),{0,0,0,0,0,0,0,1});
        const auto append=[&packet](const std::vector<char>& element) {
          packet.insert(packet.end(),{0,0,static_cast<char>(element.size()>>8),static_cast<char>(element.size())});
          packet.insert(packet.end(),element.begin(),element.end());
        };
        std::vector<char> marker;
        field(marker,"/track/1/mute"); field(marker,",f");
        marker.insert(marker.end(),{0x3f,static_cast<char>(0x80),0,0});
        if (!std::strcmp(shape,"bundle-pair")) {
          append(marker);
          std::vector<char> padding;
          field(padding,"/sdk-audit-padding");
          field(padding,",i");
          padding.insert(padding.end(),{0,0,0,0});
          for (int i=0;i<extent;++i) append(padding);
          message.clear();
          field(message,"/track/1/name"); field(message,",s"); field(message,"SDK OSC bundle tail");
        }
        append(message);
        if (!std::strcmp(shape,"bundle")) append(marker);
      } else if (!std::strcmp(shape,"message")) packet=std::move(message);
      else if (!std::strcmp(shape,"multi")) {
        field(packet,"/track/1/mute"); field(packet,",fs");
        packet.insert(packet.end(),{0x3f,static_cast<char>(0x80),0,0});
        field(packet,std::string(extent,'x'));
      }
      else return;
      const auto handler=create(nullptr,reinterpret_cast<void*>(+[](void*,const char*,int){}));
      if (!handler) return;
      send(handler,packet.data(),static_cast<int>(packet.size()));
      modeProbeResult=std::to_string(packet.size());
      destroy(handler);
    } else if (target.rfind("probe-cache-minima ",0)==0) {
      modeProbeResult="unavailable";
      const auto get=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto hires=reinterpret_cast<void(*)(PCM_source*,PCM_source_peaktransfer_t*)>(sdkFunction("HiresPeaksFromSource"));
      const auto draw=reinterpret_cast<void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*)>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto take=fixtureTake(1);
      const auto source=take && get ? get(take) : nullptr;
      if (!source || !hires || !draw || !create || !destroy || !clear || !pixel) return;
      constexpr int points=32,height=64;
      constexpr uint32_t background=0xff244668u;
      ReaSample high[points]{},low[points]{};
      uint32_t spectral[points]{};
      PCM_source_peaktransfer_t block{};
      block.start_time=.125;
      block.peakrate=64;
      block.samplerate=96000;
      block.nchpeaks=1;
      block.numpeak_points=points;
      block.peaks=high;
      block.peaks_minvals=low;
      block.extra_requested_data_type=PEAKINFO_EXTRADATA_SPECTRAL1;
      block.extra_requested_data=spectral;
      auto warm=block;
      hires(source,&warm);
      auto precise=block;
      hires(source,&precise);
      modeProbeResult=std::to_string(precise.peaks_out)+" "+std::to_string(precise.output_mode)+" "+
        std::to_string(precise.extra_requested_data_out);
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(create(0,points,height),destroy);
      if (!bitmap) return;
      for (bool minima:{false,true}) {
        clear(bitmap.get(),background);
        auto cached=block;
        source->GetPeakInfo(&cached);
        modeProbeResult+=" "+std::to_string(cached.peaks_out)+" "+std::to_string(cached.output_mode)+" "+
          std::to_string(cached.extra_requested_data_out)+" "+std::to_string(cached.peaks_minvals_used);
        if (cached.peaks_out!=points) return;
        cached.extra_requested_data=nullptr;
        cached.extra_requested_data_type=cached.extra_requested_data_out=0;
        if (!minima) { cached.peaks_minvals=nullptr; cached.peaks_minvals_used=0; }
        const auto result=draw(&cached,1,points,height,bitmap.get());
        uint32_t hash=2166136261u;
        int changed=0;
        for (int y=0;y<height;++y) for (int x=0;x<points;++x) {
          const auto color=pixel(bitmap.get(),x,y);
          hash=(hash^color)*16777619u;
          changed+=color!=background;
        }
        modeProbeResult+=" "+std::to_string(result==bitmap.get())+" "+std::to_string(changed)+" "+std::to_string(hash);
      }
    } else if (target.rfind("probe-peak-layout-",0)==0) {
      modeProbeResult="unavailable";
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      char type=0;
      int channels=0, slot=0, trackIndex=1;
      double rate=0;
      if (std::sscanf(target.c_str(),"probe-peak-layout-%c-%d-%d-%lf-%d",&type,&channels,&slot,&rate,&trackIndex)<3 ||
          channels<1 || channels>4 || slot<1 || slot>7) return;
      const auto take=fixtureTake(trackIndex);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
      const int blockSize=PCM_source_peaktransfer_t::extra_blocksize(type);
      if (!blockSize) return;
      const int points=type=='m' ? 32 : 16;
      const int capacity=points*channels*blockSize;
      std::vector<uint32_t> zero((capacity+63)/4), sentinel(zero.size(),0xa5a5a5a5u);
      int reported=0, returned=0, outputMode=0;
      for (auto* storage:{&zero,&sentinel}) {
        PCM_source_peaktransfer_t block{};
        std::vector<ReaSample> peaks(points*channels);
        std::vector<uint32_t> other;
        block.start_time=type=='m' ? 0. : .125;
        block.peakrate=rate>0 ? rate : type=='m' ? 32. : 20.;
        block.samplerate=48000;
        block.nchpeaks=channels;
        block.numpeak_points=points;
        block.peaks=peaks.data();
        const bool second=slot==2 || slot>=4;
        if (!second) {
          block.extra_requested_data_type=type;
          block.extra_requested_data=storage->data();
          if (slot==3) {
            const int otherType=PEAKINFO_EXTRADATA_SPECTROGRAM2;
            other.resize(points*channels*PCM_source_peaktransfer_t::extra_blocksize(otherType)/sizeof(uint32_t));
            block.extra_requested_data_type2=otherType;
            block.extra_requested_data2=other.data();
          }
        } else {
          if (slot!=4) {
            const int otherType=slot==5 ? PEAKINFO_EXTRADATA_MIDITEXT :
              slot==6 ? PEAKINFO_EXTRADATA_LOUDNESS_RAW : slot==7 ? PEAKINFO_EXTRADATA_SPECTROGRAM2 :
              PEAKINFO_EXTRADATA_SPECTRAL1;
            const auto size=PCM_source_peaktransfer_t::extra_blocksize(otherType);
            other.resize((points*channels*size+3)/4);
            block.extra_requested_data_type=otherType;
            block.extra_requested_data=other.data();
          }
          block.extra_requested_data_type2=type;
          block.extra_requested_data2=storage->data();
        }
        source->GetPeakInfo(&block);
        reported=second ? block.extra_requested_data_out2 : block.extra_requested_data_out;
        returned=block.peaks_out;
        outputMode=block.output_mode;
      }
      const auto* data=reinterpret_cast<const unsigned char*>(zero.data());
      const auto* marker=reinterpret_cast<const unsigned char*>(sentinel.data());
      int changed=0, end=0;
      for (int i=0;i<static_cast<int>(zero.size()*4);++i) {
        if (data[i]==0 && marker[i]==0xa5) continue;
        ++changed;
        end=i+1;
      }
      uint32_t hash=2166136261u;
      for (int i=0;i<std::min(end,capacity);++i) hash=(hash^data[i])*16777619u;
      modeProbeResult=std::to_string(returned)+" "+std::to_string(outputMode)+" "+std::to_string(reported)+" "+
        std::to_string(changed)+" "+std::to_string(end)+" "+std::to_string(hash);
      if (type=='m') {
        for (int i=0;i<points;++i) modeProbeResult+=" "+std::to_string(data[i]);
      } else {
        for (int offset=0;offset<std::min(end,4*blockSize);offset+=blockSize) {
          int maxBin=0, maxValue=-1;
          for (int j=0;j<blockSize;j+=3) {
            const int first=(data[offset+j]<<4)|(data[offset+j+1]>>4);
            const int second=(data[offset+j+2]<<4)|(data[offset+j+1]&15);
            if (first>maxValue) { maxValue=first; maxBin=j*2/3; }
            if (second>maxValue) { maxValue=second; maxBin=j*2/3+1; }
          }
          modeProbeResult+=" "+std::to_string(maxBin);
        }
      }
    } else if (target.rfind("probe-peak-fractional-ratio ",0)==0 ||
               target.rfind("probe-peak-decimal-rate ",0)==0) {
      modeProbeResult="unavailable";
      using Calculate=int(*)(PCM_source_transfer_t*,PCM_source_peaktransfer_t*);
      const bool decimal=target.rfind("probe-peak-decimal-rate ",0)==0;
      const int frames=decimal ? 11 : 12;
      modeProbeResult.clear();
      for (const bool floats:{false,true}) {
        const auto calculate=reinterpret_cast<Calculate>(sdkFunction(floats ? "CalculatePeaksFloatSrcPtr" : "CalculatePeaks"));
        if (!calculate) return;
        ReaSample samples[32];
        float shortSamples[32];
        for (int i=0;i<32;++i)
          shortSamples[i]=samples[i]=i<frames ? (i%2 ? -1 : 1)*(i+1)/16. : -32.;
        PCM_source_transfer_t audio{};
        audio.samplerate=48000;
        audio.nch=1;
        audio.length=audio.samples_out=frames;
        audio.samples=floats ? reinterpret_cast<ReaSample*>(shortSamples) : samples;
        PCM_source_peaktransfer_t peaks{};
        ReaSample maxima[5]{}, minima[5]{};
        peaks.peakrate=48000.*5/frames;
        peaks.samplerate=48000;
        peaks.nchpeaks=1;
        peaks.numpeak_points=5;
        peaks.peaks=maxima;
        peaks.peaks_minvals=minima;
        const int status=calculate(&audio,&peaks);
        modeProbeResult+=std::to_string(status)+" "+std::to_string(peaks.peaks_out)+" "+std::to_string(peaks.peaks_minvals_used)+" ";
        for (const auto value:maxima) modeProbeResult+=std::to_string(value)+" ";
        for (const auto value:minima) modeProbeResult+=std::to_string(value)+" ";
      }
    } else if (target.rfind("probe-peak-bitmap ",0)==0) {
      modeProbeResult="unavailable";
      using PeaksBitmap=void*(*)(PCM_source_peaktransfer_t*,double,int,int,LICE_IBitmap*);
      const auto render=reinterpret_cast<PeaksBitmap>(sdkFunction("GetPeaksBitmap"));
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!render || !create || !destroy || !pixel) return;
      constexpr int width=1024, height=768;
      ReaSample high[width],low[width];
      std::fill_n(high,width,.5);
      std::fill_n(low,width,-.5);
      modeProbeResult.clear();
      for (const int columns:{1024,512}) for (const double rate:{48000.,0.}) for (const bool minima:{false,true}) {
        PCM_source_peaktransfer_t block{};
        block.peaks=high;
        block.peaks_minvals=minima ? low : nullptr;
        block.peaks_minvals_used=minima;
        block.peakrate=40;
        block.samplerate=rate;
        block.peaks_out=block.numpeak_points=columns;
        block.nchpeaks=1;
        auto* bitmap=create(0,columns,height);
        if (!bitmap) return;
        const auto before=pixel(bitmap,columns-1,height/2);
        const auto output=render(&block,1,columns,height,bitmap);
        const auto after=pixel(bitmap,columns-1,height/2);
        modeProbeResult+=std::to_string(output==bitmap)+" "+std::to_string(before)+" "+std::to_string(after)+" ";
        destroy(bitmap);
      }
    } else if (target.rfind("probe-lice-blur-wide ",0)==0) {
      modeProbeResult="unavailable";
      const auto create=reinterpret_cast<LICE_IBitmap*(*)(int,int,int)>(sdkFunction("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<void(*)(LICE_IBitmap*)>(sdkFunction("LICE__Destroy"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      const auto clear=reinterpret_cast<void(*)(LICE_IBitmap*,uint32_t)>(sdkFunction("LICE_Clear"));
      const auto fill=reinterpret_cast<void(*)(LICE_IBitmap*,int,int,int,int,uint32_t,float,int)>(sdkFunction("LICE_FillRect"));
      const auto blur=reinterpret_cast<void(*)(LICE_IBitmap*,LICE_IBitmap*,int,int,int,int,int,int)>(sdkFunction("LICE_Blur"));
      if (!create || !destroy || !pixel || !clear || !fill || !blur) return;
      std::unique_ptr<LICE_IBitmap,decltype(destroy)> source(create(0,1024,64),destroy), output(create(0,1024,64),destroy);
      if (!source || !output) return;
      clear(source.get(),0);
      clear(output.get(),0);
      fill(source.get(),650,4,24,16,0xffe04030,1,0);
      blur(output.get(),source.get(),606,4,650,4,24,16);
      uint32_t hash=2166136261u;
      int changed=0;
      for (int y=0;y<24;++y) for (int x=600;x<636;++x) {
        const auto color=pixel(output.get(),x,y);
        hash=(hash^color)*16777619u;
        changed+=color!=0;
      }
      modeProbeResult=std::to_string(changed)+" "+std::to_string(hash);
    } else if (target.rfind("probe-large-osc ",0)==0) {
      modeProbeResult="unavailable";
      const auto create=reinterpret_cast<void*(*)(void*,void*)>(sdkFunction("CreateLocalOscHandler"));
      const auto send=reinterpret_cast<void(*)(void*,const char*,int)>(sdkFunction("SendLocalOscMessage"));
      const auto destroy=reinterpret_cast<void(*)(void*)>(sdkFunction("DestroyLocalOscHandler"));
      const auto state=reinterpret_cast<double(*)(MediaTrack*,const char*)>(sdkFunction("GetMediaTrackInfo_Value"));
      const auto track=fixtureTrack(0);
      if (!create || !send || !destroy || !state || !track) return;
      const auto handler=create(nullptr,reinterpret_cast<void*>(+[](void*,const char*,int){}));
      if (!handler) return;
      const bool bundle=target.rfind("probe-large-osc bundle ",0)==0;
      auto field=[](std::vector<char>& dest,std::string_view value) {
        dest.insert(dest.end(),value.begin(),value.end());
        do { dest.push_back(0); } while(dest.size()%4);
      };
      std::vector<char> message, packet;
      field(message,"/track/1/mute");
      field(message,bundle ? ",f" : ",fs");
      message.insert(message.end(),{0x3f,static_cast<char>(0x80),0,0});
      if (bundle) {
        field(packet,"#bundle");
        packet.insert(packet.end(),{0,0,0,0,0,0,0,1});
        for (int i=0;i<56;++i) {
          packet.insert(packet.end(),{0,0,0,static_cast<char>(message.size())});
          packet.insert(packet.end(),message.begin(),message.end());
        }
      } else {
        field(message,std::string(1240,'x'));
        packet=std::move(message);
      }
      send(handler,packet.data(),static_cast<int>(packet.size()));
      modeProbeResult=std::to_string(packet.size())+" "+std::to_string(static_cast<int>(state(track,"B_MUTE")));
      destroy(handler);
    } else if (target.rfind("probe-source-context ",0)==0) {
      modeProbeResult="unavailable";
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto takeItem=reinterpret_cast<MediaItem*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Item"));
      const auto itemTrack=reinterpret_cast<MediaTrack*(*)(MediaItem*)>(sdkFunction("GetMediaItem_Track"));
      const auto expectedTake=fixtureTake(1);
      const auto expectedItem=expectedTake && takeItem ? takeItem(expectedTake) : nullptr;
      const auto source=expectedTake && getSource ? getSource(expectedTake) : nullptr;
      if (!source || !expectedItem || !itemTrack) return;
      MediaItem* item=nullptr;
      MediaItem_Take* take=nullptr;
      MediaTrack* track=nullptr;
      const int context=source->Extended(PCM_SOURCE_EXT_GETITEMCONTEXT,&item,&take,&track);
      REAPER_pcmsrc_igntempo_info setting{1,0,93,3,4}, output{};
      const int set=source->Extended(PCM_SOURCE_EXT_SET_IGNTEMPO,&setting,nullptr,nullptr);
      const int get=source->Extended(PCM_SOURCE_EXT_GET_IGNTEMPO,&output,nullptr,nullptr);
      modeProbeResult=std::to_string(context)+" "+std::to_string(item==expectedItem)+" "+
        std::to_string(take==expectedTake)+" "+std::to_string(track==itemTrack(expectedItem))+" "+
        std::to_string(set)+" "+std::to_string(get)+" "+std::to_string(output.enable_override)+" "+
        std::to_string(output.flags)+" "+std::to_string(output.bpm)+" "+std::to_string(output.measure_len)+" "+
        std::to_string(output.denom);
    } else if (target.rfind("probe-peak-extras-",0)==0) {
      modeProbeResult="unavailable";
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || target.size()<20) return;
      const int first=target[18], second=target[19]==' ' ? 0 : target[19];
      const int firstSize=PCM_source_peaktransfer_t::extra_blocksize(first);
      const int secondSize=PCM_source_peaktransfer_t::extra_blocksize(second);
      if (!firstSize) return;
      constexpr int points=16;
      PCM_source_peaktransfer_t block{};
      ReaSample peaks[points]{};
      std::vector<uint32_t> firstData((points*firstSize+3)/4), secondData((points*secondSize+3)/4);
      block.start_time=.125;
      block.peakrate=20;
      block.samplerate=48000;
      block.nchpeaks=1;
      block.numpeak_points=points;
      block.peaks=peaks;
      block.extra_requested_data_type=first;
      block.extra_requested_data=firstData.data();
      block.extra_requested_data_type2=second;
      block.extra_requested_data2=second ? secondData.data() : nullptr;
      source->GetPeakInfo(&block);
      const auto digest=[](const std::vector<uint32_t>& data,int count,int size) {
        const auto* bytes=reinterpret_cast<const unsigned char*>(data.data());
        uint32_t hash=2166136261u;
        int nonzero=0;
        for (int i=0;i<count*size;++i) {
          hash=(hash^bytes[i])*16777619u;
          nonzero+=bytes[i]!=0;
        }
        return std::to_string(count)+" "+std::to_string(hash)+" "+std::to_string(nonzero);
      };
      if (block.extra_requested_data_out<0 || block.extra_requested_data_out>points ||
          block.extra_requested_data_out2<0 || block.extra_requested_data_out2>points) return;
      modeProbeResult=std::to_string(block.peaks_out)+" "+digest(firstData,block.extra_requested_data_out,firstSize)+" "+
        digest(secondData,block.extra_requested_data_out2,secondSize);
    }
  }

  void snapshotMenu() {
    if (auto file=std::fopen(menuReply.c_str(),"w")) {
      std::fprintf(file,"%s\n",target.c_str());
      for (int role=0;role<4;++role)
        if (auto menu=contextMenu(role)) dumpMenu(file,menu,role,0);
      std::fputs("end\n",file);
      std::fclose(file);
    }
  }

  static bool hasMenuCommand(HMENU menu,int command) {
    MENUITEMINFO item{};
    item.cbSize=sizeof(item);
    item.fMask=MIIM_ID;
    return GetMenuItemInfo(menu,command,FALSE,&item)!=0;
  }

  static bool appendMenuCommand(HMENU menu,int command,const char* label) {
    MENUITEMINFO item{};
    item.cbSize=sizeof(item);
    item.fMask=MIIM_ID | MIIM_TYPE;
    item.wID=command;
    item.fType=MFT_STRING;
    item.dwTypeData=const_cast<char*>(label);
    InsertMenuItem(menu,GetMenuItemCount(menu),TRUE,&item);
    return hasMenuCommand(menu,command);
  }

  static void dumpMenu(FILE* file,HMENU menu,int role,int depth) {
    if (depth>3) return;
    const int count=GetMenuItemCount(menu);
    for (int index=0;index<count && index<250;++index) {
      if (auto child=GetSubMenu(menu,index)) dumpMenu(file,child,role,depth+1);
      char label[512]{};
#ifdef _WIN32
      const UINT id=GetMenuItemID(menu,index);
      if (!id || id==UINT(-1) || !GetMenuStringA(menu,index,label,sizeof(label),MF_BYPOSITION)) continue;
      const UINT state=GetMenuState(menu,index,MF_BYPOSITION);
#else
      MENUITEMINFO item{};
      item.cbSize=sizeof(item);
      item.fMask=MIIM_ID | MIIM_STATE | MIIM_TYPE;
      item.dwTypeData=label;
      item.cch=sizeof(label);
      if (!GetMenuItemInfo(menu,index,TRUE,&item) || !item.wID || !label[0]) continue;
      const UINT id=item.wID, state=item.fState;
#endif
      for (char* c=label;*c;++c) if (*c=='\r' || *c=='\n' || *c=='\t') *c=' ';
      std::fprintf(file,"%d\t%u\t%u\t%s\n",role,id,state,label);
    }
  }

#ifdef _WIN32
  static BOOL CALLBACK collectPngResources(HMODULE,LPCSTR,LPSTR name,LONG_PTR data) {
    auto& names=*reinterpret_cast<std::vector<std::string>*>(data);
    if (IS_INTRESOURCE(name)) names.push_back("#"+std::to_string(reinterpret_cast<uintptr_t>(name)));
    else if (*name && std::strlen(name)<128 && !std::strchr(name,'\t')) names.emplace_back(name);
    return names.size()<64;
  }

  static BOOL CALLBACK countListRows(HWND window,LPARAM context) {
    char name[80]{};
    if (!IsWindowVisible(window) || !GetClassNameA(window,name,sizeof(name)) || std::strcmp(name,WC_LISTVIEWA))
      return TRUE;
    *reinterpret_cast<int*>(context)=ListView_GetItemCount(window);
    return FALSE;
  }

  static LRESULT CALLBACK message(HWND window,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR context) {
    auto& observer=*reinterpret_cast<WindowObserver*>(context);
    if (msg==WM_PAINT) ++observer.paint;
    if (msg==WM_SIZE || msg==WM_WINDOWPOSCHANGED) ++observer.layout;
    return DefSubclassProc(window,msg,w,l);
  }

  static BOOL CALLBACK walk(HWND window,LPARAM context) {
    reinterpret_cast<WindowObserver*>(context)->watch(window);
    return TRUE;
  }

  void watch(HWND window) {
    if (windows.size()<256 && IsWindowVisible(window) &&
        SetWindowSubclass(window,message,1,reinterpret_cast<DWORD_PTR>(this))) windows.push_back(window);
  }
#else
  static LRESULT CALLBACK message(HWND window,UINT msg,WPARAM w,LPARAM l) {
    auto& observer=*attached;
    const auto entry=observer.windows.find(window);
    if (entry==observer.windows.end()) return DefWindowProc(window,msg,w,l);
    const auto previous=entry->second;
    if (msg==WM_PAINT) ++observer.paint;
    if (msg==WM_SIZE || msg==WM_MOVE) ++observer.layout;
    if (msg==WM_DESTROY || msg==WM_NCDESTROY) {
      SetWindowLong(window,GWL_WNDPROC,reinterpret_cast<LONG_PTR>(previous));
      observer.windows.erase(entry);
    }
    return previous(window,msg,w,l);
  }

  static BOOL CALLBACK walk(HWND window,LPARAM context) {
    reinterpret_cast<WindowObserver*>(context)->watch(window);
    return TRUE;
  }

  void watch(HWND window) {
    if (windows.size()>=256 || !IsWindowVisible(window) || windows.count(window)) return;
    const auto previous=reinterpret_cast<WNDPROC>(GetWindowLong(window,GWL_WNDPROC));
    if (!previous) return;
    attached=this;
    windows.emplace(window,previous);
    SetWindowLong(window,GWL_WNDPROC,reinterpret_cast<LONG_PTR>(&message));
    if (GetWindowLong(window,GWL_WNDPROC)!=reinterpret_cast<LONG_PTR>(&message)) windows.erase(window);
  }
#endif

  void unwatch() {
#ifdef _WIN32
    for (auto window:windows) RemoveWindowSubclass(window,message,1);
#else
    for (auto [window,previous]:windows)
      if (GetWindowLong(window,GWL_WNDPROC)==reinterpret_cast<LONG_PTR>(&message))
        SetWindowLong(window,GWL_WNDPROC,reinterpret_cast<LONG_PTR>(previous));
#endif
    windows.clear();
  }

  const std::string request,reply,temporary,menuReply;
  const Window mainWindow,midiWindow;
  const AddDock addDock;
  const GetDock getDock;
  const ContextMenu contextMenu;
  const ActionSection actionSection;
  const ProcessMenu processMenu;
  const GetFunc sdkFunction;
  const std::uintptr_t observedHostBase;
  std::string target;
  bool referenceCalled=false;
  HMENU actionsFixtureMenu=nullptr;
  inline static char focusFxId[]="ReaWebSDKFixtureFx", focusMidiId[]="ReaWebSDKFixtureMidi";
  HWND registeredFx=nullptr, registeredMidi=nullptr;
  bool registeredFocus=false;
  bool renderProjectObserved=false;
  std::shared_ptr<std::atomic<unsigned>> midiRefreshCount;
#if defined(_WIN32) && defined(_M_X64)
  StockMidiSelectorTrace stockSelectorTrace;
#endif
  std::unique_ptr<PCM_source> originalMidiSource;
  PCM_source* observedMidiSource=nullptr;
#ifdef _WIN32
  ExplorerAudio explorerAudio;
  std::array<COLORREF,4000> midiGridColors{};
  HWND itemEditWindow=nullptr;
  HWND publishedDockWindow=nullptr;
  HWND publishedDockAnchor=nullptr;
  HFONT publishedFont=nullptr;
  audio_hook_register_t auditPreviewMeter{};
  bool auditPreviewMeterActive=false;
  std::atomic<unsigned> auditPreviewFrames{};
  std::atomic<double> auditPreviewPeak{};
  HWND itemEditPage=nullptr;
  RECT itemEditPageRect{};
  bool itemEditUsingInput=false;
  POINT itemEditPreviousCursor{},itemEditScreenEnd{};
  POINT itemEditEnd{};
#endif
  std::string modeProbeResult;
  HWND explorerWindow=nullptr;
  int observedMidiTrack=0;
#ifndef _WIN32
  preview_register_t* portableAuditPreview=nullptr;
#endif
#ifdef _WIN32
  std::vector<HWND> windows;
  preview_register_t* auditPreview=nullptr;
  ReaProject* auditPreviewProject=nullptr;
  bool auditPreviewLegacy=false;
  std::array<std::array<PCM_source*,3>,16> secondaryLists{};
  size_t secondaryListsUsed=0;
  std::array<HWND,2> transferEditors{};
  PCM_source* independentMidiSource=nullptr;
  MIDI_eventlist* midiPreviewEvents=nullptr;
  MIDI_eventlist* midiObservedEvents=nullptr;
  std::array<unsigned long,2> midiObservedReads{};
  std::vector<MIDI_eventlist*> midiMatchedEvents;
  std::shared_ptr<MidiPreviewTrace> previewTrace;
  preview_register_t* midiTrackPreview=nullptr;
  bool midiTrackPreviewBorrowed=false;
  ReaProject* midiPreviewProject=nullptr;
  ReaProject* midiPreviewRestoreProject=nullptr;
  bool midiPreviewWithTransport=false;
  preview_register_t* sliceClockPreview=nullptr;
  std::shared_ptr<FixtureVoiceState> fixtureVoice;
  bool sliceClockPaused=false;
  bool sliceClockTransport=false;
  bool sliceClockGlobal=false;
  ReaProject* sliceClockProject=nullptr;
  double sliceClockNotifyPosition=0;
  double sliceHandoffAt=0,sliceHandoffOriginQN=0;
  std::function<void()> pendingSliceReplay;
  std::string sliceReplayResult;
  std::vector<std::array<double,7>> sliceDenseRows;
  std::vector<std::array<double,5>> pairedRexTrace;
  unsigned sliceDenseRemaining{};
  double sliceDenseNext{},sliceDenseInterval{};
  double sliceDenseLoop{},sliceDenseLast{};
  unsigned sliceDenseStall{},sliceDenseWraps{};
  ReaProject* sliceStallProject=nullptr;
  double sliceStallAt{},sliceStallUntil{};
  unsigned sliceStallMilliseconds{};
  std::string sliceStallResult;
  bool sliceHandoffFollowSource=false;
  int sliceRecoveryStage=0;
  std::string sliceRecoveryFirst;
  std::string sliceHandoffResult="pending";
  HANDLE moveFixtureLock=INVALID_HANDLE_VALUE;
  inline static std::atomic<std::uintptr_t> guardedSecondaryList{0};
  inline static std::atomic<unsigned> secondaryListAccesses{0};
  inline static size_t secondaryListPageSize=0;
  void* secondaryListHandler=nullptr;
#else
  inline static WindowObserver* attached=nullptr;
  std::unordered_map<HWND,WNDPROC> windows;
#endif
  unsigned paint=0,layout=0;
};

std::unique_ptr<WindowObserver> window_observer;
std::string midi_fixture_path;
void* (*fixture_config)(const char*,int*) = nullptr;
bool (*fixture_midi_name)(int,char*,int) = nullptr;
int fixture_midi_index=-1;
bool fixture_midi_done=false;

void configure_fixture_midi() {
  if (fixture_midi_done || !fixture_config || !fixture_midi_name || fixture_midi_index<0) return;
  const auto request=midi_fixture_path+"/sdk-midi-config-request.txt";
  auto file=std::fopen(request.c_str(),"r");
  if (!file) return;
  int index=-1;
  std::fscanf(file,"%d",&index);
  std::fclose(file);
  if (index!=fixture_midi_index) return;
  fixture_midi_done=true;
  int bytes=0;
  auto* mask=fixture_config("midiouts",&bytes);
  char name[256]{};
  auto reply=midi_fixture_path+"/sdk-midi-config-result.txt";
  if (auto out=std::fopen((reply+".tmp").c_str(),"w")) {
    std::uint32_t before=0;
    const bool known_size=bytes==4 || bytes==8 || bytes==16;
    bool all_clear=mask && known_size;
    if (all_clear) {
      const auto* raw=static_cast<const unsigned char*>(mask);
      for (int i=0;i<bytes;++i) all_clear=all_clear && raw[i]==0;
      std::memcpy(&before,mask,sizeof(before));
    }
    const bool named=fixture_midi_name(index,name,sizeof(name));
#if defined(__linux__)
    const char* expected="ReaWeb SDK Loopback:fixture_in";
#else
    const char* expected="ReaWeb SDK Loopback";
#endif
    if (all_clear && named && !std::strcmp(name,expected)) {
      const std::uint32_t bit=1u<<index;
      std::memcpy(mask,&bit,sizeof(bit));
      std::fputs("enabled\n",out);
    } else std::fprintf(out,"unavailable %d %u\n",bytes,before);
    std::fclose(out);
#ifdef _WIN32
    MoveFileExA((reply+".tmp").c_str(),reply.c_str(),MOVEFILE_REPLACE_EXISTING);
#else
    std::rename((reply+".tmp").c_str(),reply.c_str());
#endif
  }
}

void observe_windows() {
  if (window_observer) window_observer->tick();
  configure_fixture_midi();
}

bool observe_menu_queries = false;
#ifdef _WIN32
using OscInput = void (*)(const char*,const double*);
OscInput seed_osc = nullptr;
std::string osc_request;
UINT_PTR osc_timer = 0;
bool osc_sent = false;

void CALLBACK learn_osc(HWND,UINT,UINT_PTR,DWORD) {
  if (osc_sent || !seed_osc) return;
  auto file=std::fopen(osc_request.c_str(),"r");
  if (!file) return;
  std::fclose(file);
  HWND dialog=FindWindowW(L"#32770",L"Keyboard/MIDI/OSC Input");
  DWORD process=0;
  if (!dialog || !IsWindowVisible(dialog)) return;
  GetWindowThreadProcessId(dialog,&process);
  if (process!=GetCurrentProcessId()) return;
  osc_sent=true;
  const double value=1.0;
  seed_osc("/reaweb-sdk/test-action",&value);
}
#endif

bool command_hook(KbdSectionInfo*, int command, int value, int hardware, int relative, HWND) {
#ifdef _WIN32
  if (saveTraceRegistered && (command==40026 || command==40022)) traceSave("pre2",command);
#endif
  if (command != fixture_command || !surface) return false;
  fixture_toggle = !fixture_toggle;
  surface->record("command", command);
  surface->record("value", value);
  surface->record("hardware", hardware);
  surface->record("relative", relative);
  return true;
}

int toggle_hook(int command) {
  if (!surface) return -1;
  if (command != fixture_command) {
    if (observe_menu_queries) surface->record("menu-query",command);
    return -1;
  }
  surface->record("togglequery",int(fixture_toggle));
  return int(fixture_toggle);
}
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* info) {
  if (!info) {
#ifndef _WIN32
    stop_sdk_ui_observer();
#endif
    if (registration && surface) {
      if (fixtureEncoderRegistered) registration("-pcmsink",&fixtureEncoder);
#ifdef _WIN32
      if (osc_timer) KillTimer(nullptr,osc_timer);
      if (auditContextTimer) KillTimer(nullptr,auditContextTimer);
      auditContextTimer=0;
      auditContextWork={};
      if (!auditDiagnosticDirectory.empty()) {
        registration("-APIdef_ReaWebSDK_AuditScriptDiagnostic",auditScriptDefinition);
        registration("-APIvararg_ReaWebSDK_AuditScriptDiagnostic",reinterpret_cast<void*>(&auditScriptVararg));
        registration("-API_ReaWebSDK_AuditScriptDiagnostic",reinterpret_cast<void*>(&auditScriptDiagnostic));
      }
      stopEditorMessages();
      if (renderFixtureRegistered) registration("-pcmsink_ext",&renderFixtureEncoder);
      if (fixturePeakRegistered) registration("-pcmsrc",&fixturePeakSource);
      if (saveTraceRegistered) {
        if (saveDialogTimer) KillTimer(nullptr,saveDialogTimer);
        registration("-hookcommand",reinterpret_cast<void*>(&traceSaveAction));
        registration("-hookpostcommand",reinterpret_cast<void*>(&traceSavePostAction));
        registration("-projectconfig",&saveTraceConfig);
        saveTraceRegistered=false;
      }
      if (namedSectionRegistered) {
        registration("-hookcustommenu",reinterpret_cast<void*>(&observeNamedMenu));
        registration("-accel_section",&namedActions);
      }
#endif
      if (window_observer) registration("-timer",reinterpret_cast<void*>(&observe_windows));
      if (updateHookRegistered) registration("-on_update_hooks",reinterpret_cast<void*>(&observeUpdate));
      registration("-toggleaction",reinterpret_cast<void*>(&toggle_hook));
      registration("-hookcommand2",reinterpret_cast<void*>(&command_hook));
      if (fixture_action.accel.cmd) registration("-gaccel",&fixture_action);
      registration("-csurf_inst",surface.get());
    }
    window_observer.reset();
    updateHookRegistered=false;
    updateHookCount=0;
    fixture_midi_done=false;
    fixture_midi_index=-1;
#ifdef _WIN32
    osc_timer=0;
    osc_sent=false;
#endif
    surface.reset();
    return 0;
  }
  auto resource_path=reinterpret_cast<const char*(*)()>(info->GetFunc("GetResourcePath"));
  if (!resource_path) return 0;
  const char* path=resource_path();
  if (!path || !std::strstr(path,"sdk-cases-")) return 0;
  char file[4096];
  const int count=std::snprintf(file,sizeof(file),"%s/App/surface.txt",path);
  if (count<0 || count>=static_cast<int>(sizeof(file))) return 0;
  auto log=std::fopen(file,"w");
  if (!log) return 0;
  registration=info->Register;
#ifdef _WIN32
  if (registration) {
    const auto app=std::string(path)+"/App/";
    if (std::ifstream(app+"sdk-audit-diagnostic.txt")) {
      auditDiagnosticDirectory=app;
      fixtureHostFunction=info->GetFunc;
      registration("API_ReaWebSDK_AuditScriptDiagnostic",reinterpret_cast<void*>(&auditScriptDiagnostic));
      registration("APIvararg_ReaWebSDK_AuditScriptDiagnostic",reinterpret_cast<void*>(&auditScriptVararg));
      registration("APIdef_ReaWebSDK_AuditScriptDiagnostic",auditScriptDefinition);
    }
    if (auto flag=std::fopen((app+"sdk-peak-source.txt").c_str(),"r")) {
      std::fclose(flag);
      fixtureHostFunction=info->GetFunc;
      fixturePeakRegistered=registration("pcmsrc",&fixturePeakSource)!=0;
    }
    if (auto flag=std::fopen((app+"sdk-save-callbacks.txt").c_str(),"r")) {
      std::fclose(flag);
      saveTraceDirectory=app;
      fixtureHostFunction=info->GetFunc;
      saveTraceRegistered=registration("projectconfig",&saveTraceConfig)!=0;
      if (saveTraceRegistered) {
        registration("hookcommand",reinterpret_cast<void*>(&traceSaveAction));
        registration("hookpostcommand",reinterpret_cast<void*>(&traceSavePostAction));
      }
    }
    if (auto flag=std::fopen((app+"sdk-extended-render-sink.txt").c_str(),"r")) {
      std::fclose(flag);
      fixtureGetFunc=info->GetFunc;
      renderFixtureRegistered=registration("pcmsink_ext",&renderFixtureEncoder)!=0;
    }
    if (auto flag=std::fopen((app+"sdk-named-section.txt").c_str(),"r")) {
      std::fclose(flag);
      static char id[]="REAWEBSDKNAMEDACTION";
      namedAction.cmd=registration("command_id",id);
      namedAction.text="SDK fixture named action";
      namedActions.uniqueID=0x17405742;
      namedActions.name=namedSection;
      namedActions.action_list=&namedAction;
      namedActions.action_list_cnt=namedAction.cmd ? 1 : 0;
      namedActions.onAction=[](int,int,int,int,HWND) { return false; };
      namedSectionRegistered=registration("accel_section",&namedActions)!=0;
      if (namedSectionRegistered) registration("hookcustommenu",reinterpret_cast<void*>(&observeNamedMenu));
    }
  }
#endif
  if (registration) {
    const auto app=std::string(path)+"/App/";
    if (auto flag=std::fopen((app+"sdk-derived-sink.txt").c_str(),"r")) {
      std::fclose(flag);
      fixtureWave=app+"source.wav";
      fixtureGetFunc=info->GetFunc;
      openFixtureSource=reinterpret_cast<PCM_source*(*)(const char*)>(info->GetFunc("PCM_Source_CreateFromFile"));
      if (openFixtureSource) fixtureEncoderRegistered=registration("pcmsink",&fixtureEncoder)!=0;
    }
  }
  surface=std::make_unique<Surface>(log,std::string(path)+"/App");
  if (registration && registration("csurf_inst",surface.get())) {
    static char identifier[] = "REAWEBSDKFIXTUREACTION";
    fixture_command = registration("command_id",identifier);
    if (fixture_command > 0) {
      fixture_action.accel.cmd=static_cast<WORD>(fixture_command);
      fixture_action.desc="SDK acceptance action";
      registration("gaccel",&fixture_action);
      registration("hookcommand2",reinterpret_cast<void*>(&command_hook));
      registration("toggleaction",reinterpret_cast<void*>(&toggle_hook));
    }
    std::uintptr_t observedBase=0;
    const std::string cache_flag=std::string(path)+"/App/sdk-cache-state-check.txt";
    if (auto enabled=std::fopen(cache_flag.c_str(),"r")) {
      std::fclose(enabled);
      const auto clear=info->GetFunc("ClearPeakCache");
#ifdef _WIN32
      const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
#else
      Dl_info module{};
      const auto base=clear && dladdr(clear,&module) ? reinterpret_cast<std::uintptr_t>(module.dli_fbase) : 0;
#endif
      if constexpr (hostLayout.clearEntry!=0) {
        if (base && reinterpret_cast<std::uintptr_t>(clear)==base+hostLayout.clearEntry &&
            reinterpret_cast<std::uintptr_t>(info->GetFunc("MarkTrackItemsDirty"))==base+hostLayout.dirtyEntry &&
            (!hostLayout.focusEntry || reinterpret_cast<std::uintptr_t>(info->GetFunc("screenset_updateLastFocus"))==base+hostLayout.focusEntry))
          observedBase=base;
      }
    }
    window_observer=std::make_unique<WindowObserver>(std::string(path)+"/App",
      reinterpret_cast<WindowObserver::Window>(info->GetFunc("GetMainHwnd")),
      reinterpret_cast<WindowObserver::Window>(info->GetFunc("MIDIEditor_GetActive")),
      reinterpret_cast<WindowObserver::AddDock>(info->GetFunc("DockWindowAdd")),
      reinterpret_cast<WindowObserver::GetDock>(info->GetFunc("DockIsChildOfDock")),
      reinterpret_cast<WindowObserver::ContextMenu>(info->GetFunc("GetContextMenu")),
      reinterpret_cast<WindowObserver::ActionSection>(info->GetFunc("SectionFromUniqueID")),
      reinterpret_cast<WindowObserver::ProcessMenu>(info->GetFunc("kbd_ProcessActionsMenu")), info->GetFunc,observedBase);
    registration("timer",reinterpret_cast<void*>(&observe_windows));
    const auto updateFlag=std::string(path)+"/App/sdk-update-hook-check.txt";
    if (auto flag=std::fopen(updateFlag.c_str(),"r")) {
      std::fclose(flag);
      updateHookRegistered=registration("on_update_hooks",reinterpret_cast<void*>(&observeUpdate))!=0;
    }
    midi_fixture_path=std::string(path)+"/App";
    if (auto plan=std::fopen((midi_fixture_path+"/sdk-midi-config-enabled.txt").c_str(),"r")) {
      int index=-1;
      if (std::fscanf(plan,"%d",&index)==1 && index>=0 && index<32) {
        fixture_midi_index=index;
        fixture_config=reinterpret_cast<decltype(fixture_config)>(info->GetFunc("get_config_var"));
        fixture_midi_name=reinterpret_cast<decltype(fixture_midi_name)>(info->GetFunc("GetMIDIOutputName"));
      }
      std::fclose(plan);
    }
#ifndef _WIN32
    const std::string app=std::string(path)+"/App";
    start_sdk_ui_observer(app.c_str(),
      reinterpret_cast<WindowObserver::Window>(info->GetFunc("GetMainHwnd")),
      reinterpret_cast<WindowObserver::Window>(info->GetFunc("MIDIEditor_GetActive")),
      reinterpret_cast<void(*)(const char*,const double*)>(info->GetFunc("OscLocalMessageToHost")));
#endif
    const std::string menu_flag=std::string(path)+"/App/sdk-menu-observer.txt";
    if (auto enabled=std::fopen(menu_flag.c_str(),"r")) {
      std::fclose(enabled);
      observe_menu_queries=true;
    }
#ifdef _WIN32
    const std::string osc_flag=std::string(path)+"/App/sdk-osc-observer.txt";
    if (auto enabled=std::fopen(osc_flag.c_str(),"r")) {
      std::fclose(enabled);
      seed_osc=reinterpret_cast<OscInput>(info->GetFunc("OscLocalMessageToHost"));
      if (seed_osc) {
        osc_request=std::string(path)+"/App/sdk-osc-learn.txt";
        osc_timer=SetTimer(nullptr,0,140,learn_osc);
      }
    }
#endif
    return 1;
  }
  surface.reset();
  return 0;
}
