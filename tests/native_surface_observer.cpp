#include <reaper_plugin.h>
#include <wingui/virtwnd-skin.h>
#include "reaweb_pcm_sink.h"
#include "reaweb_pcm_source.h"
#include "reaweb_midi_endpoint.h"
#ifdef _WIN32
#include <audioclient.h>
#include <commctrl.h>
#include <dshow.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <restartmanager.h>
#include <processsnapshot.h>
#include <psapi.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <thread>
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
#include <cstring>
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
constexpr char sinkTag[]={'f','s','w','r'};
unsigned fixtureSinks=0, fixtureSources=0, destroyedSinks=0;
std::string fixtureWave;
PCM_source* (*openFixtureSource)(const char*)=nullptr;
void* (*fixtureGetFunc)(const char*)=nullptr;

class FixtureSink final : public PCM_sink {
public:
  explicit FixtureSink(const char* path) : path(path ? path : "") { ++fixtureSinks; }
  ~FixtureSink() override {
    if (finished) log_metadata("destroyed");
    ++destroyedSinks;
  }
  void GetOutputInfoString(char* text,int capacity) override {
    if (capacity>0) std::snprintf(text,capacity,"SDK fixture encoder");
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
  void WriteDoubles(ReaSample**,int,int,int,int) override {}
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
  const midi_quantize_mode_t* quant=nullptr;
  char** metadata=nullptr;
  bool finished=false;
};

bool auditRenderDiagnostic(const char* path);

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
  [](const char* path,void* cfg,int size,int,int,bool) -> PCM_sink* {
    if (!cfg || size<4 || std::memcmp(cfg,sinkTag,4)) return nullptr;
    if (auditRenderDiagnostic(path)) return nullptr;
    auto sink=new FixtureSink(path);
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
bool fixtureEncoderRegistered=false, namedSectionRegistered=false, fixturePeakRegistered=false;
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
    if (const auto error=reinterpret_cast<Error>(fixtureGetFunc("SetRenderLastError")))
      error("SDK audit native render diagnostic");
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
project_config_extension_t saveTraceConfig{
  [](const char*,ProjectStateContext*,bool,project_config_extension_t*) { return false; },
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
    releaseAuditItemGesture();
    stopAuditPreview();
    stopAuditPreviewMeter();
    if (auditScreensetInstalled) removeAuditScreenset();
    if (secondaryListHandler) RemoveVectoredExceptionHandler(secondaryListHandler);
    if (moveFixtureLock!=INVALID_HANDLE_VALUE) CloseHandle(moveFixtureLock);
    if (const auto base=guardedSecondaryList.exchange(0))
      VirtualFree(reinterpret_cast<void*>(base),0,MEM_RELEASE);
#endif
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
#ifdef _WIN32
      if (target.rfind("state sink-lifetime ",0)==0)
        std::fprintf(file,"%u %u %u\n",fixtureSinks,fixtureSources,destroyedSinks);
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
    } else if (!std::strcmp(command,"start") || !std::strcmp(command,"follow") || !std::strcmp(command,"trace") ||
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
      p->loop=!std::strcmp(command,"start");
      p->preview_track=fixtureTrack(1);
      const int tempoStatus=decoder->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&tempo,nullptr,nullptr);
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
    const bool stopped=auditPreview->preview_track ? stopTrack && stopTrack(nullptr,auditPreview) :
        stopGlobal && stopGlobal(auditPreview);
    if (!stopped) return false;
    release(auditPreview->src);
    DeleteCriticalSection(&auditPreview->cs);
    delete std::exchange(auditPreview,nullptr);
    return true;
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
        if (!settings || !strings || !fixtureEncoderRegistered) return true;
        if (scheduleAuditContext([pattern,settings,strings,dispatch] {
          for (const auto& pair:std::initializer_list<std::pair<const char*,double>>{
                 {"RENDER_SETTINGS",0},{"RENDER_BOUNDSFLAG",0},{"RENDER_STARTPOS",0},
                 {"RENDER_ENDPOS",.25},{"RENDER_CHANNELS",2},{"RENDER_ADDTOPROJ",0}})
            settings(nullptr,pair.first,pair.second,true);
          auto output=auditDiagnosticDirectory;
          auto name=pattern;
          char format[]="ZnN3cg==";
          strings(nullptr,"RENDER_FILE",output.data(),true);
          strings(nullptr,"RENDER_PATTERN",name.data(),true);
          strings(nullptr,"RENDER_FORMAT",format,true);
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
            if (output) for (int i=0;i<frames;++i) peak=std::max(peak,std::abs(output[i]));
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
      } else if ((action=="output" || action=="track" || action=="track-ex" ||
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
        const auto source=open(path.c_str());
        if (!source) return true;
        auto preview=std::make_unique<preview_register_t>();
        InitializeCriticalSection(&preview->cs);
        preview->src=source;
        preview->m_out_chan=track ? -1 : 0;
        preview->preview_track=track;
        preview->curpos=.125;
        preview->loop=action!="track-ex-nonloop";
        preview->volume=.01;
        const auto status=(action=="track-ex" || action=="track-ex-nonloop") ? playEx(nullptr,preview.get(),1,-1) :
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
    if (command.rfind("probe-audit-plugin-export ",0)==0) {
      const auto name=std::string(command.substr(sizeof("probe-audit-plugin-export ")-1));
      const auto find=reinterpret_cast<void*(*)(const char*)>(sdkFunction("plugin_getapi"));
      if (find) {
        const auto found=find(name.c_str());
        modeProbeResult=!found ? "0" : found==sdkFunction(name.c_str()) ? "1" : "2";
      }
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
      std::vector<std::string> names;
      EnumResourceNamesA(GetModuleHandleA(nullptr),"PNG",collectPngResources,reinterpret_cast<LPARAM>(&names));
      modeProbeResult="none";
      for (const auto& name:names) {
        const auto id=name.front()=='#' ? MAKEINTRESOURCEA(std::atoi(name.c_str()+1)) : name.c_str();
        std::unique_ptr<LICE_IBitmap,decltype(destroy)> bitmap(load(nullptr,id,nullptr),destroy);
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
        std::copy_n(L"Arial",6,spec.lfFaceName);
        const auto native=CreateFontIndirectW(&spec);
        if (!native) return true;
        set(font.get(),native,512|(variant==0 ? 0 : 4));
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
          capacity<1 || capacity>131072 || variant<0 || variant>4) return true;
      const std::string_view type=kind;
      std::vector<char> output(capacity);
      int status=1;
      if (type=="takefx" || type=="trackfx") {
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
        if (!(type=="takefx" ? inspect(fixtureTake(0),"TakeFX_") : inspect(fixtureTrack(1),"TrackFX_"))) return true;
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
        constexpr std::array<int,4> keys{0x20,0x4b,0x70,0x31};
        constexpr std::array<int,4> flags{1,9,17,5};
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
          else status=read(track,"GetSetMediaTrackInfo_String");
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
      } else if (type=="mouse") {
        const auto read=reinterpret_cast<void(*)(const char*,int,char*,int)>(sdkFunction("GetMouseModifier"));
        if (!read) return true;
        read("MM_CTX_ITEM_CLK",index,output.data(),capacity);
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
    if (target.rfind("probe-audit-icon-theme ",0)==0) {
      char kind[16]{}, key[64]{};
      int dpi=0;
      if (std::sscanf(target.c_str(),"probe-audit-icon-theme %15s %63s %d",kind,key,&dpi)!=3 || dpi<0 || dpi>512)
        return true;
      const auto structure=reinterpret_cast<void*(*)(int*)>(sdkFunction("GetIconThemeStruct"));
      const auto named=reinterpret_cast<void*(*)(const char*)>(sdkFunction("GetIconThemePointer"));
      const auto scaled=reinterpret_cast<void*(*)(const char*,int)>(sdkFunction("GetIconThemePointerForDPI"));
      const auto width=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetWidth"));
      const auto height=reinterpret_cast<int(*)(LICE_IBitmap*)>(sdkFunction("LICE__GetHeight"));
      const auto pixel=reinterpret_cast<uint32_t(*)(LICE_IBitmap*,int,int)>(sdkFunction("LICE_GetPixel"));
      if (!structure || !named || !scaled || !width || !height || !pixel) return true;
      const std::string_view type=kind;
      const bool scale=type=="scaled";
      const bool all=type=="structure" || !std::strcmp(key,"all");
      int size=0;
      auto base=static_cast<const unsigned char*>(structure(&size));
      if (scale) base=static_cast<const unsigned char*>(scaled(nullptr,dpi));
      if (!base) { modeProbeResult="absent"; return true; }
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
      for (int i=0;i<7 && (i+1)*sizeof(WDL_VirtualIconButton_SkinConfig)<=static_cast<size_t>(std::max(0,size));++i) {
        WDL_VirtualIconButton_SkinConfig icon{};
        const auto field=base+i*sizeof(icon);
        std::memcpy(&icon,field,sizeof(icon));
        if (!icon.image || (entry!=field && entry!=icon.image)) continue;
        const int w=width(icon.image),h=height(icon.image);
        if (w<1 || h<1 || w>65536 || h>65536) return true;
        const int pw=std::min(32,w),ph=std::min(32,h);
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
      } else if (type=="metadata") {
        const auto open=reinterpret_cast<PCM_source*(*)(const char*)>(sdkFunction("PCM_Source_CreateFromFile"));
        const auto destroy=reinterpret_cast<void(*)(PCM_source*)>(sdkFunction("PCM_Source_Destroy"));
        const auto read=reinterpret_cast<int(*)(PCM_source*,const char*,char*,int)>(sdkFunction("GetMediaFileMetadata"));
        if (!open || !destroy || !read || undo<0 || undo>2) return true;
        const auto path=request.substr(0,request.find_last_of('/'))+"/source.wav";
        std::unique_ptr<PCM_source,decltype(destroy)> source(open(path.c_str()),destroy);
        if (!source) return true;
        static constexpr const char* keys[]={"","INFO:INAM","REAWEB:UNAVAILABLE"};
        status=read(source.get(),keys[undo],output.data(),capacity);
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
        if ((!std::strcmp(key,"__numcpu") || !std::strcmp(key,"__linux_rt_prio")) && size==sizeof(value))
          std::memcpy(&value,pointer,sizeof(value));
        else if (!std::strcmp(key,"__fx_loadstate_ctx") && size==1) value=*static_cast<const unsigned char*>(pointer);
        else return true;
      }
      modeProbeResult=std::to_string(pointer!=nullptr)+" "+std::to_string(size)+" "+std::to_string(value);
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
      double samples[16]{};
      const auto result=read(accessor.get(),48000,2,time,8,samples);
      std::ostringstream out;
      out.precision(17);
      out << result << ' ' << time;
      for (const auto sample:samples) out << ' ' << sample;
      modeProbeResult=out.str();
      return true;
    }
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
#ifdef _WIN32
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
      if (target.rfind("probe-osc-lifetime open ",0)==0 && !handler) {
        feedback=0;
        handler=create(&feedback,reinterpret_cast<void*>(+[](void* data,const char* packet,int size) {
          constexpr char address[]="/track/1/mute";
          if (packet && size>=static_cast<int>(sizeof(address)) && !std::memcmp(packet,address,sizeof(address)))
            ++*static_cast<std::atomic<unsigned>*>(data);
        }));
      } else if (target.rfind("probe-osc-lifetime close ",0)==0 && handler) {
        destroy(handler);
        handler=nullptr;
      } else if (target.rfind("probe-osc-lifetime send ",0)==0 && handler) {
        constexpr unsigned char packet[]={'/','t','r','a','c','k','/','1','/','m','u','t','e',0,0,0,',','f',0,0,0x3f,0x80,0,0};
        send(handler,reinterpret_cast<const char*>(packet),sizeof(packet));
      }
      modeProbeResult=std::to_string(handler!=nullptr)+" "+std::to_string(feedback.load());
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
          << ',' << calculate(source.get(),2,-12,0,0) << ']';
      modeProbeResult=out.str();
      return true;
    }
    if (target.rfind("probe-peaks-managed ",0)==0) {
      using Calculate=int(*)(PCM_source_transfer_t*,PCM_source_peaktransfer_t*);
      const bool floats=target.find(" float ")!=std::string::npos;
      const auto calculate=reinterpret_cast<Calculate>(sdkFunction(floats ? "CalculatePeaksFloatSrcPtr" : "CalculatePeaks"));
      if (!calculate) return true;
      constexpr int frames=16384;
      std::vector<double> samples(frames*2);
      std::vector<float> floatSamples(samples.size());
      for (size_t i=0;i<samples.size();i+=2) {
        const bool negative=i%4==0;
        const bool second=i>=samples.size()/2;
        floatSamples[i]=samples[i]=negative ? -.25 : (second ? .75 : .5);
        floatSamples[i+1]=samples[i+1]=negative ? (second ? -.5 : -.75) : .125;
      }
      PCM_source_transfer_t audio{};
      audio.nch=2;
      audio.samplerate=48000;
      audio.length=audio.samples_out=frames;
      audio.time_s=.75;
      audio.samples=reinterpret_cast<ReaSample*>(floats ? static_cast<void*>(floatSamples.data()) : samples.data());
      PCM_source_peaktransfer_t peaks{};
      ReaSample maxima[4]{},minima[4]{};
      peaks.nchpeaks=2;
      peaks.numpeak_points=2;
      peaks.peakrate=48000.*2/frames;
      peaks.samplerate=48000;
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
      constexpr size_t count=32, width=32768;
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
      const bool edge=target.rfind("probe-item-edit-gesture edge ",0)==0;
      const bool physical=edge || target.rfind("probe-item-edit-gesture real ",0)==0;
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
      for (int y=rect.top;y<rect.bottom;y+=7) {
        for (int x=rect.left;x<rect.right-78;x+=edge ? 2 : 9) {
          const auto found=hit(x,y,true,&take);
          if (found!=item) {
            other+=found!=nullptr;
            continue;
          }
          ++hits;
          if (hit(x,y-10,true,nullptr)!=item) continue;
          if (edge) {
            if (hit(x-12,y,true,nullptr)!=item || hit(x+3,y,true,nullptr)==item) continue;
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
          if (physical) {
            if (GetForegroundWindow()!=main || WindowFromPoint(POINT{x,y})!=receiver ||
                (GetAsyncKeyState(VK_LBUTTON)&0x8000) || !GetCursorPos(&itemEditPreviousCursor)) {
              modeProbeResult="isolated arrange is not the foreground input target";
              return true;
            }
            itemEditScreenEnd={x+78,y};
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
             << (source && validate(nullptr,source,"PCM_source*")) << ',' << (GetCapture()!=nullptr) << ']';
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
        char buffer[16]{};
        const bool status=getter(args...,buffer,capacity);
        result << '[' << status;
        for (int i=0;i<capacity;++i) result << ',' << static_cast<unsigned int>(static_cast<unsigned char>(buffer[i]));
        result << ']';
      };
      for (int capacity : {2,3,4,5}) {
        if (capacity>2) result << ',';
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
    if (target.rfind("probe-midi-lyrics-buffer ",0)==0) {
      auto get_track=reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(sdkFunction("GetTrack"));
      auto read=reinterpret_cast<bool(*)(MediaTrack*,int,char*,int*)>(sdkFunction("GetTrackMIDILyrics"));
      auto register_buffer=reinterpret_cast<int(*)(char**,int*)>(sdkFunction("realloc_cmd_register_buf"));
      auto clear=reinterpret_cast<void(*)(int)>(sdkFunction("realloc_cmd_clear"));
      if (!get_track || !read || !register_buffer || !clear) return true;
      auto track=get_track(nullptr,0);
      if (!track) return true;
      char fixed[4096]{};
      int fixed_capacity=sizeof fixed;
      const bool fixed_ok=read(track,2,fixed,&fixed_capacity);
      char initial[8]{};
      char* growing=initial;
      int capacity=sizeof initial;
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
      const int grown_length=length(growing,capacity);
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
      const auto file=directory+"/source.wav";
      const auto name=std::string("sdk-284-reference-")+variant+"-"+std::to_string(sequence)+".wav";
      const auto output=directory+"/"+name;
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
    } else if (target.rfind("probe-source-typed-optional ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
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
    } else if (target.rfind("probe-source-grid-pool ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto getGuid=reinterpret_cast<void(*)(const GUID*,char*)>(sdkFunction("guidToString"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !getGuid) return;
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
    } else if (target.rfind("probe-source-midi-position ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto getGuid=reinterpret_cast<void(*)(const GUID*,char*)>(sdkFunction("guidToString"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source || !getGuid) return;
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
    } else if (target.rfind("probe-source-extra-queries ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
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
    } else if (target.rfind("probe-source-tempo-info ",0)==0) {
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto take=fixtureTake(1);
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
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
    } else if (target.rfind("probe-structured-spectral ",0)==0) {
      const auto take=fixtureTake(1);
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto source=take && getSource ? getSource(take) : nullptr;
      if (!source) return;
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
    } else if (target.rfind("probe-spectral ",0)==0) {
      const auto take=fixtureTake(1);
      const auto getSource=reinterpret_cast<PCM_source*(*)(MediaItem_Take*)>(sdkFunction("GetMediaItemTake_Source"));
      const auto takePeaks=reinterpret_cast<int(*)(MediaItem_Take*,double,double,int,int,int,double*)>(sdkFunction("GetMediaItemTake_Peaks"));
      const auto sourcePeaks=reinterpret_cast<int(*)(PCM_source*,double,double,int,int,int,double*)>(sdkFunction("PCM_Source_GetPeaks"));
      if (!take || !getSource || !takePeaks || !sourcePeaks) return;
      const auto source=getSource(take);
      if (!source) return;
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
    } else if (target.rfind("probe-sink ",0)==0) {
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
      if (!(command>>kind>>index>>capacity) || capacity<1 || capacity>1024*1024) return;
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
      if (target.rfind("probe-osc-pattern local ",0)==0) {
        const auto send=reinterpret_cast<void(*)(const char*,const double*)>(sdkFunction("OscLocalMessageToHost"));
        if (!send) return;
        const double value=1;
        send(address,&value);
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
#endif

  void runPortableModeProbe() {
    if (target.rfind("probe-spectral-setup ",0)==0 || target.rfind("probe-spectral-rebuild ",0)==0 ||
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
      if (!std::strcmp(shape,"bundle") || !std::strcmp(shape,"bundle-pair")) {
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
#ifdef _WIN32
  std::vector<HWND> windows;
  preview_register_t* auditPreview=nullptr;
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
      if (fixtureEncoderRegistered) registration("-pcmsink",&fixtureEncoder);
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
    if (auto flag=std::fopen((app+"sdk-derived-sink.txt").c_str(),"r")) {
      std::fclose(flag);
      fixtureWave=app+"source.wav";
      fixtureGetFunc=info->GetFunc;
      openFixtureSource=reinterpret_cast<PCM_source*(*)(const char*)>(info->GetFunc("PCM_Source_CreateFromFile"));
      if (openFixtureSource) fixtureEncoderRegistered=registration("pcmsink",&fixtureEncoder)!=0;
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
