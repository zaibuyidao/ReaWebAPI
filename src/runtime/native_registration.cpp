#include "runtime/native_api.hpp"
#include "runtime/external_settings.hpp"
#ifndef _WIN32
#define SWELL_PROVIDED_BY_APP
#endif
#define NOMINMAX
#include <reaper_plugin.h>
#define REAPERAPI_FUNCNAME(x) sdk_##x
#include <reaper_plugin_functions.h>
#include <wingui/virtwnd-skin.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <thread>

namespace reaweb {
namespace {
[[noreturn]] void invalid(const char* message) { throw Error("INVALID_ARGUMENT",message); }
int number(const Json& value,int low,int high) {
  if (!value.is_number_integer() || value.get<double>()<low || value.get<double>()>high) invalid("Integer outside registration range");
  return value.get<int>();
}
std::vector<unsigned char> bytes(const Json& value,size_t limit) {
  if (!value.is_array() || value.size()>limit) invalid("Invalid registration byte buffer");
  std::vector<unsigned char> result;
  for (auto& byte : value) result.push_back(static_cast<unsigned char>(number(byte,0,255)));
  return result;
}
std::string local_name(const Json& value) {
  if (!value.is_string()) invalid("Expected local registration name");
  auto name=value.get<std::string>();
  if (name.empty() || name.size()>96 || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")!=std::string::npos)
    invalid("Invalid local registration name");
  return name;
}
struct AudioSlot {
  audio_hook_register_t hook{};
  bool used=false;
  std::atomic<unsigned> blocks{0}, frames{0}, rate{0};
};
static_assert(std::atomic<unsigned>::is_always_lock_free);
std::array<AudioSlot,32> audio_slots;
void audio_block(bool post,int frames,double rate,audio_hook_register_t* hook) {
  if (!post) return;
  auto slot=static_cast<AudioSlot*>(hook->userdata1);
  slot->frames.store(static_cast<unsigned>(frames),std::memory_order_relaxed);
  slot->rate.store(static_cast<unsigned>(rate),std::memory_order_relaxed);
  slot->blocks.fetch_add(1,std::memory_order_relaxed);
}

class ControlSurfaceStats final : public IReaperControlSurface {
public:
  const char* GetTypeString() override { return "REAWEBNATIVESTATS"; }
  const char* GetDescString() override { return "ReaWebAPI control surface statistics"; }
  const char* GetConfigString() override { return ""; }

  void SetAutoMode(int value) override { record(Automation,value); }
  void SetPlayState(bool play,bool pause,bool rec) override { record(PlayState,int(play)|int(pause)<<1|int(rec)<<2); }
  void SetRepeatState(bool value) override { record(Repeat,value); }
  void SetSurfaceMute(MediaTrack*,bool value) override { record(Mute,value); }
  void SetSurfacePan(MediaTrack*,double value) override { record(Pan,value); }
  void SetSurfaceRecArm(MediaTrack*,bool value) override { record(RecArm,value); }
  void SetSurfaceSelected(MediaTrack*,bool value) override { record(Selected,value); }
  void SetSurfaceSolo(MediaTrack*,bool value) override { record(Solo,value); }
  void SetSurfaceVolume(MediaTrack*,double value) override { record(Volume,value); }

  Json read() const {
    static constexpr const char* names[]={"automation","playstate","repeat","mute","pan","arm","selected","solo","volume"};
    static_assert(std::size(names)==Count);
    Json result=Json::object();
    for (size_t i=0;i<Count;++i) {
      const auto count=stats_[i].count.load(std::memory_order_acquire);
      result[names[i]]={{"count",count},{"value",count ? Json(stats_[i].value.load(std::memory_order_relaxed)) : Json(nullptr)}};
    }
    return result;
  }

private:
  enum Event { Automation, PlayState, Repeat, Mute, Pan, RecArm, Selected, Solo, Volume, Count };
  struct Stat { std::atomic<unsigned> count{0}; std::atomic<double> value{0}; };
  static_assert(std::atomic<double>::is_always_lock_free);
  std::array<Stat,Count> stats_{};

  void record(Event event,double value) noexcept {
    auto& stat=stats_[event];
    stat.value.store(value,std::memory_order_relaxed);
    stat.count.fetch_add(1,std::memory_order_release);
  }
};

struct OscQueue {
  struct Packet { std::array<unsigned char,1024> data; int size; };
  std::mutex mutex;
  std::array<Packet,16> packets{};
  size_t used=0;
  std::atomic<unsigned> dropped{0};
  static void receive(void* context,const char* data,int size) {
    auto& queue=*static_cast<OscQueue*>(context);
    std::unique_lock<std::mutex> lock(queue.mutex,std::try_to_lock);
    if (!lock || size<=0 || size>1024 || !data || queue.used==queue.packets.size()) { ++queue.dropped; return; }
    auto& packet=queue.packets[queue.used++];
    packet.size=size;
    std::memcpy(packet.data.data(),data,static_cast<size_t>(size));
  }
  Json drain() {
    std::lock_guard<std::mutex> lock(mutex);
    Json result=Json::array();
    for (size_t i=0;i<used;++i) {
      const auto& p=packets[i];
      result.push_back(std::vector<unsigned char>(p.data.begin(),p.data.begin()+p.size));
    }
    used=0;
    return Json{{"packets",std::move(result)},{"dropped",dropped.exchange(0)}};
  }
};
bool osc_packet(const unsigned char* data,size_t length,unsigned depth=0) {
  if (length<8 || length%4 || depth>16) return false;
  size_t pos=0;
  auto word=[&]() {
    auto p=data+pos;
    pos+=4;
    return (uint32_t(p[0])<<24) | (uint32_t(p[1])<<16) | (uint32_t(p[2])<<8) | p[3];
  };
  if (!std::memcmp(data,"#bundle",8)) {
    if (length<16) return false;
    pos=16;
    while (pos<length) {
      size_t n=word();
      if (n>length-pos || !osc_packet(data+pos,n,depth+1)) return false;
      pos+=n;
    }
    return true;
  }
  auto field=[&](std::string_view& out) {
    size_t start=pos;
    while (pos<length && data[pos]) ++pos;
    out=std::string_view(reinterpret_cast<const char*>(data+start),pos-start);
    do { if (pos==length || data[pos++]!=0) return false; } while (pos%4);
    return true;
  };
  std::string_view address,types;
  if (!field(address) || address.empty() || address.front()!='/' ||
      !field(types) || types.empty() || types.front()!=',') return false;
  int arrays=0;
  for (char tag:types.substr(1)) {
    if (tag=='[') { ++arrays; continue; }
    if (tag==']') { if (--arrays<0) return false; continue; }
    if (std::strchr("TFNI",tag)) continue;
    if (tag=='s' || tag=='S') { std::string_view value; if (!field(value)) return false; continue; }
    size_t bytes=0;
    if (std::strchr("ifcrmu",tag)) bytes=4;
    else if (std::strchr("htd",tag)) bytes=8;
    else if (tag=='b') {
      if (length-pos<4) return false;
      auto n=word();
      if (n>length-pos) return false;
      bytes=(size_t(n)+3)&~size_t(3);
    } else return false;
    if (bytes>length-pos) return false;
    pos+=bytes;
  }
  return pos==length && arrays==0;
}
struct Screenset {
  std::string id;
  std::vector<unsigned char> state;
  static LRESULT callback(int action,const char*,void* ctx,void* data,int size) {
    auto& bytes=static_cast<Screenset*>(ctx)->state;
    if (action==SCREENSET_ACTION_WANT_STATE_SIZE) return bytes.size();
    if (action==SCREENSET_ACTION_SAVE_STATE && data && size>=0) {
      const auto length=std::min(bytes.size(),static_cast<size_t>(size));
      if (length) std::memcpy(data,bytes.data(),length);
      return length;
    }
    if (action==SCREENSET_ACTION_LOAD_STATE && data && size>=0 && size<=4096) {
      auto b=static_cast<unsigned char*>(data);
      bytes.assign(b,b+size);
    }
    return 0;
  }
};
std::set<std::string> active_screensets;
std::weak_ptr<NativeRegistration> action_prompt;
double finite_range(const Json& v,double low,double high);
double rex_preview_tempo(PCM_source& source) {
  double bpm=0,preview=0;
  int signature=0;
  return source.Extended(PCM_SOURCE_EXT_GETSOURCETEMPO,&bpm,&signature,&preview)>0 &&
    std::isfinite(preview) && preview>0 ? preview : 0;
}

struct Preview {
  using Clock=std::chrono::steady_clock;
  struct TempoPoint {
    double time,bpm;
    bool operator==(const TempoPoint& other) const {return time==other.time && bpm==other.bpm;}
  };
  struct TempoMap { std::vector<TempoPoint> points; double base=0,ramp_error=0; };
  struct ProjectSeek { double origin,target; Clock::time_point requested; bool confirmed=false; };
  enum class LateTempo {cancel,catch_up,coalesce};
  static constexpr double maximum_lag=.1;
  static constexpr double seek_position_slack=.012;
  static constexpr double default_ramp_tolerance_beats=.012;
  static constexpr std::size_t tempo_window_size=64,project_tempo_limit=4096;
  preview_register_t sdk{};
  std::shared_ptr<void> source;
  ReaProject* project=nullptr;
  decltype(sdk_StopPreview) stop=nullptr;
  decltype(sdk_StopTrackPreview2) stop_track=nullptr;
  decltype(sdk_ValidatePtr2) valid=nullptr;
  decltype(sdk_PlayTrackPreview2Ex) resume_track=nullptr;
  decltype(sdk_GetPlayPosition2Ex) project_position=nullptr;
  decltype(sdk_GetPlayPositionEx) audible_position=nullptr;
  decltype(sdk_GetPlayStateEx) project_state=nullptr;
  decltype(sdk_Master_GetPlayRate) project_rate=nullptr;
  decltype(sdk_CountTempoTimeSigMarkers) count_tempo_markers=nullptr;
  decltype(sdk_GetTempoTimeSigMarker) get_tempo_marker=nullptr;
  decltype(sdk_TimeMap_GetTimeSigAtTime) time_signature_at=nullptr;
  decltype(sdk_TimeMap2_timeToQN) project_qn=nullptr;
  decltype(sdk_GetProjectStateChangeCount) project_revision=nullptr;
  decltype(sdk_SetEditCurPos2) set_project_cursor=nullptr;
  decltype(sdk_GetProjectLength) project_length=nullptr;
  double slice_tempo=0;
  double parked_beat=0;
  bool parked=false;
  bool track=false;
  std::vector<TempoPoint> tempo_points;
  std::size_t next_tempo=0;
  std::size_t tempo_window_end=0;
  std::size_t tempo_retired=0;
  std::optional<ProjectSeek> project_seek;
  std::optional<double> deferred_tempo_time,last_tempo_switch;
  std::optional<Clock::time_point> append_deadline;
  int wait_for_append_ms=0;
  bool forward_tempo_seek=false;
  bool rewind_tempo_seek=false;
  double tempo_history_start=0;
  bool project_tempo_map=false;
  bool reschedule_seek=false;
  bool live_tempo_map=false;
  LateTempo late_tempo=LateTempo::cancel;
  std::string explicit_tempo_queue;
  int last_project_revision=0;
  double base_project_tempo=0;
  double ramp_step=0;
  double ramp_tolerance=0;
  double previous_project_position=0;
  Clock::time_point previous_poll;
  Clock::time_point next_tempo_refresh;
  Json tempo_schedule;
  Preview() {
#ifdef _WIN32
    InitializeCriticalSection(&sdk.cs);
#else
    if (pthread_mutex_init(&sdk.mutex,nullptr)) throw Error("NATIVE_RESOURCE","Cannot initialize preview mutex");
#endif
  }
  ~Preview() {
#ifdef _WIN32
    DeleteCriticalSection(&sdk.cs);
#else
    pthread_mutex_destroy(&sdk.mutex);
#endif
  }
  struct Lock {
    preview_register_t& sdk;
    explicit Lock(preview_register_t& state) : sdk(state) {
#ifdef _WIN32
      EnterCriticalSection(&sdk.cs);
#else
      pthread_mutex_lock(&sdk.mutex);
#endif
    }
    ~Lock() {
#ifdef _WIN32
      LeaveCriticalSection(&sdk.cs);
#else
      pthread_mutex_unlock(&sdk.mutex);
#endif
    }
  };
  Json state() {
    double position,left,right,volume;
    int output;
    bool loop;
    {
      Lock lock(sdk);
      position=sdk.curpos; left=sdk.peakvol[0]; right=sdk.peakvol[1];
      volume=sdk.volume; output=sdk.m_out_chan; loop=sdk.loop;
    }
    Json result{{"position",position},{"peak",Json::array({left,right})},{"outputChannel",output},
                {"volume",volume},{"loop",loop}};
    if (!tempo_schedule.is_null()) result["tempoSchedule"]=tempo_schedule;
    return result;
  }
  Json update(const Json& fields) {
    if (!fields.is_object() || fields.empty()) invalid("Expected preview position, volume or loop");
    std::optional<double> position,volume;
    std::optional<bool> loop;
    for (auto it=fields.begin();it!=fields.end();++it) {
      if (it.key()=="position") position=finite_range(*it,0,std::numeric_limits<double>::max());
      else if (it.key()=="volume") volume=finite_range(*it,0,64);
      else if (it.key()=="loop" && it->is_boolean()) loop=it->get<bool>();
      else invalid("Invalid preview update field");
    }
    if (position || loop) stop_schedule("canceled");
    {
      Lock lock(sdk);
      if (parked && position) parked_beat=*position*slice_tempo/60;
      if (position) sdk.curpos=*position;
      if (volume) sdk.volume=*volume;
      if (loop) sdk.loop=*loop;
    }
    return state();
  }
  void park_preview() {
    if (!parked) {
      if (stop_track(project,&sdk)<=0)
        throw Error("RESOURCE_BUSY","REAPER did not stop the REX preview");
      parked=true;
      parked_beat=sdk.curpos*slice_tempo/60;
    }
  }
  Json retime(const Json& requested) {
    const double bpm=finite_range(requested,1,2400);
    if (!valid(nullptr,project,"ReaProject*") || !valid(project,sdk.preview_track,"MediaTrack*"))
      throw Error("INVALID_HANDLE","REX preview destination has closed");
    bool loop;
    {
      Lock lock(sdk);
      loop=sdk.loop;
    }
    park_preview();
    if (loop) {
      const double cycle_beats=sdk.src->GetLength()*slice_tempo/60;
      if (!std::isfinite(parked_beat) || parked_beat<0 || !std::isfinite(cycle_beats) || cycle_beats<=0)
        throw Error("NATIVE_RESULT","The stopped looping REX source did not report a valid beat position");
      parked_beat=std::fmod(parked_beat,cycle_beats);
    }
    double accepted=bpm;
    if (sdk.src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&accepted,nullptr,nullptr)<=0)
      throw Error("NATIVE_UNAVAILABLE","The stopped REX source rejected the requested tempo");
    const auto actual=rex_preview_tempo(*sdk.src);
    if (actual>0) {
      slice_tempo=actual;
      sdk.curpos=parked_beat*60/actual;
    }
    if (std::abs(actual-bpm)>1e-6)
      throw Error("NATIVE_RESULT","The stopped REX source did not confirm the requested tempo");
    const double position=sdk.curpos,extent=sdk.src->GetLength();
    if (!std::isfinite(position) || !std::isfinite(extent) || position<0 || position>=extent)
      throw Error("NATIVE_RESULT","The stopped REX preview position is outside the source");
    if (resume_track(project,&sdk,0,0)<=0)
      throw Error("NATIVE_RESULT","REAPER did not restart the REX preview; the preview remains stopped");
    parked=false;
    return Json{{"bpm",bpm},{"position",position},{"sourceBeat",parked_beat}};
  }
  void stop_schedule(const char* status) {
    if (tempo_active()) {
      tempo_points.clear();
      project_tempo_map=false;
      explicit_tempo_queue.clear();
      append_deadline.reset();
      deferred_tempo_time.reset();
      last_tempo_switch.reset();
      if (project_seek) {
        project_seek.reset();
        tempo_schedule["seekStatus"]="canceled";
      }
      tempo_schedule["status"]=status;
    }
  }
  bool tempo_active() const {return project_tempo_map || !tempo_points.empty();}
  std::size_t tempo_after(double time) const {
    return static_cast<std::size_t>(std::upper_bound(tempo_points.begin(),tempo_points.end(),time,
      [](double at,const TempoPoint& point){return at<point.time;})-tempo_points.begin());
  }
  void load_tempo_window() {
    tempo_window_end=std::min(tempo_points.size(),next_tempo+tempo_window_size);
    if (tempo_retired+tempo_points.size()>tempo_window_size) tempo_schedule["loadedThrough"]=tempo_retired+tempo_window_end;
    else tempo_schedule.erase("loadedThrough");
  }
  void apply_scheduled_tempo(TempoPoint point,double now,const char* cause=nullptr) {
    auto result=retime(point.bpm);
    if (late_tempo==LateTempo::coalesce) last_tempo_switch=now;
    result["requestedTime"]=point.time;
    result["projectTime"]=now;
    if (cause) result["cause"]=cause;
    tempo_schedule["last"]=std::move(result);
    tempo_schedule["applied"]=tempo_schedule["applied"].get<unsigned>()+1;
  }
  void finish_schedule_if_exhausted() {
    if (next_tempo<tempo_points.size()) return;
    if (project_tempo_map && (reschedule_seek || live_tempo_map)) tempo_schedule["status"]="following";
    else if (!explicit_tempo_queue.empty() && wait_for_append_ms) {
      if (!append_deadline) append_deadline=Clock::now()+std::chrono::milliseconds(wait_for_append_ms);
      tempo_schedule["status"]="waiting";
    }
    else stop_schedule("complete");
  }
  LateTempo late_tempo_option(const Json& options) const {
    if (!options.contains("onLate")) return LateTempo::cancel;
    const auto& mode=options.at("onLate");
    if (mode=="cancel") return LateTempo::cancel;
    if (mode=="catchUp") return LateTempo::catch_up;
    if (mode=="coalesce") return LateTempo::coalesce;
    invalid("Expected onLate cancel, catchUp, or coalesce");
  }
  TempoMap read_project_tempo(double now,double step,double tolerance) const {
    if (!count_tempo_markers || !get_tempo_marker || !time_signature_at)
      throw Error("NATIVE_UNAVAILABLE","The host tempo map is unavailable");
    const int count=count_tempo_markers(project);
    if (count<0 || count>1024) invalid("The project tempo map exceeds the marker limit");
    struct Marker { TempoPoint tempo; bool ramp; };
    std::vector<Marker> markers;
    int numerator=0,denominator=0;
    double base=0,last=-std::numeric_limits<double>::infinity();
    if (!count) time_signature_at(project,now,&numerator,&denominator,&base);
    for (int index=0;index<count;++index) {
      double time=0,bpm=0,beat=0;
      int measure=0;
      bool ramp=false;
      if (!get_tempo_marker(project,index,&time,&measure,&beat,&bpm,&numerator,&denominator,&ramp) ||
          !std::isfinite(time) || time<=last || !std::isfinite(bpm) || bpm<1 || bpm>2400)
        throw Error("NATIVE_RESULT","The host tempo map is invalid or unordered");
      if (!index) time_signature_at(project,time-1,&numerator,&denominator,&base);
      last=time;
      markers.push_back({{time,bpm},ramp});
    }
    if (!std::isfinite(base) || base<1 || base>2400) throw Error("NATIVE_RESULT","Invalid initial project tempo");
    std::vector<TempoPoint> points;
    double ramp_error=0;
    const auto append=[&](TempoPoint point) {
      if (std::abs(point.bpm-(points.empty() ? base : points.back().bpm))<=1e-9) return;
      if ((!points.empty() && point.time-points.back().time<maximum_lag-1e-9) || points.size()>=project_tempo_limit)
        invalid("REX project tempo changes must be at least 100 ms apart with at most 4096 changes");
      points.push_back(point);
    };
    for (std::size_t index=0;index<markers.size();++index) {
      const auto& marker=markers[index];
      if (!marker.ramp || index+1==markers.size()) {append(marker.tempo); continue;}
      if (!step) invalid("REX project tempo scheduling requires step changes or an explicit rampStep");
      if (!project_qn) throw Error("NATIVE_UNAVAILABLE","REAPER project beat lookup is unavailable");
      const auto end=markers[index+1].tempo.time;
      const auto duration=end-marker.tempo.time;
      auto sections=std::max(1.0,std::ceil(duration/step-1e-9));
      for (;;) {
        const auto interval=duration/sections;
        if (sections>project_tempo_limit || interval<maximum_lag-1e-9)
          invalid("REX tempo ramp exceeds the supported step spacing or plan length for the requested tolerance");
        std::vector<TempoPoint> candidates;
        double error=0;
        double qn=project_qn(project,marker.tempo.time);
        for (int segment=0;segment<static_cast<int>(sections);++segment) {
          const double begin=marker.tempo.time+segment*interval;
          const double finish=marker.tempo.time+(segment+1)*interval;
          const double next_qn=project_qn(project,finish);
          const auto bpm=(next_qn-qn)*60/(finish-begin);
          if (!std::isfinite(bpm) || bpm<1 || bpm>2400) throw Error("NATIVE_RESULT","Invalid REX ramp project beat interval");
          if (tolerance) for (double fraction:{.25,.5,.75}) {
            const auto ideal=project_qn(project,begin+(finish-begin)*fraction);
            if (!std::isfinite(ideal)) throw Error("NATIVE_RESULT","Invalid REX ramp project beat sample");
            error=std::max(error,std::abs(ideal-(qn+(next_qn-qn)*fraction)));
          }
          candidates.push_back({begin,bpm});
          qn=next_qn;
        }
        if (error<=tolerance+1e-9) {
          ramp_error=std::max(ramp_error,error);
          for (const auto& point:candidates) append(point);
          break;
        }
        sections=std::max(sections+1,std::ceil(sections*std::sqrt(error/tolerance)-1e-9));
      }
    }
    return {std::move(points),base,ramp_error};
  }
  Json follow_project_tempo(const Json& options,double now) {
    if (options.size()!=1+options.contains("onSeek")+options.contains("live")+
        options.contains("rampStep")+options.contains("rampToleranceBeats")+options.contains("onLate") || !options.contains("projectTempo") ||
        options.at("projectTempo")!=true || (options.contains("onSeek") && !options.at("onSeek").is_string()) ||
        (options.contains("live") && !options.at("live").is_boolean()))
      invalid("Expected projectTempo true, optional onSeek and optional live flag");
    const auto on_seek=options.value("onSeek",std::string("cancel"));
    if (on_seek!="cancel" && on_seek!="reschedule") invalid("Expected onSeek cancel or reschedule");
    const bool live=options.value("live",false);
    const auto late=late_tempo_option(options);
    if (live && !project_revision) throw Error("NATIVE_UNAVAILABLE","REAPER project revision lookup is unavailable");
    const auto tolerance=options.contains("rampToleranceBeats") ? finite_range(options.at("rampToleranceBeats"),.0001,.25) : 0;
    const auto step=options.contains("rampStep") ? finite_range(options.at("rampStep"),.1,2) : tolerance ? 2 : 0;
    auto map=read_project_tempo(now,step,tolerance);
    tempo_points=std::move(map.points);
    project_seek.reset();
    explicit_tempo_queue.clear();
    append_deadline.reset();
    wait_for_append_ms=0;
    forward_tempo_seek=false;
    rewind_tempo_seek=false;
    tempo_retired=0;
    deferred_tempo_time.reset();
    last_tempo_switch.reset();
    late_tempo=late;
    project_tempo_map=true;
    reschedule_seek=on_seek=="reschedule";
    live_tempo_map=live;
    ramp_step=step;
    ramp_tolerance=tolerance;
    if (live) {
      last_project_revision=project_revision(project);
      next_tempo_refresh=Clock::now()+std::chrono::milliseconds(100);
    }
    base_project_tempo=map.base;
    next_tempo=tempo_after(now);
    previous_project_position=now;
    previous_poll=Clock::now();
    tempo_schedule={{"status","pending"},{"applied",0},{"total",tempo_points.size()},{"seeks",0}};
    if (late!=LateTempo::cancel) {tempo_schedule["skipped"]=0; tempo_schedule["recoveries"]=0;}
    load_tempo_window();
    if (tolerance) tempo_schedule["rampErrorBeats"]=map.ramp_error;
    if (live) tempo_schedule["updates"]=0;
    try {
      const auto current=next_tempo ? tempo_points[next_tempo-1] : TempoPoint{now,base_project_tempo};
      if (std::abs(current.bpm-slice_tempo)>1e-6) apply_scheduled_tempo(current,now,"initial");
      finish_schedule_if_exhausted();
    } catch (const Error& error) {
      stop_schedule("failed");
      tempo_schedule["error"]=error.code;
      throw;
    }
    return tempo_schedule;
  }
  double schedule_position() const {
    if (!project_position || !project_state || !project_rate)
      throw Error("NATIVE_UNAVAILABLE","The REAPER project playback clock is unavailable");
    if (parked || !valid(nullptr,project,"ReaProject*") || !valid(project,sdk.preview_track,"MediaTrack*"))
      throw Error("INVALID_HANDLE","The REX preview must be playing on a valid track");
    const double rate=project_rate(project);
    if (project_state(project)!=1 || !std::isfinite(rate) || rate<=0)
      invalid("REX tempo scheduling requires active project playback");
    const double now=project_position(project);
    if (!std::isfinite(now)) throw Error("NATIVE_RESULT","The project playback clock is invalid");
    return now;
  }
  std::vector<TempoPoint> parse_tempo_points(const Json& requested,double previous,std::size_t budget) const {
    if (!requested.is_array() || requested.empty() || requested.size()>budget)
      invalid("A REX tempo batch needs an ordered nonempty array within the 4096 point queue limit");
    std::vector<TempoPoint> points;
    points.reserve(requested.size());
    for (const auto& row:requested) {
      if (!row.is_object() || row.size()!=2 || !row.contains("time") || !row.contains("bpm"))
        invalid("Expected REX tempo points with project time and BPM");
      const double time=finite_range(row["time"],0,std::numeric_limits<double>::max());
      if (time-previous<maximum_lag-1e-9) invalid("REX tempo points must be at least 100 ms apart and ahead of playback");
      points.push_back({time,finite_range(row["bpm"],1,2400)});
      previous=time;
    }
    return points;
  }
  Json set_tempo(const Json& requested) {
    if (requested.is_number() && requested==0)
      return follow_project_tempo(Json{{"projectTempo",true},{"live",true},{"onSeek","reschedule"},
        {"onLate","catchUp"},{"rampToleranceBeats",default_ramp_tolerance_beats}},schedule_position());
    if (!requested.is_array() && !requested.is_object()) {
      finite_range(requested,1,2400);
      stop_schedule("canceled");
      return retime(requested);
    }
    if (requested.is_array() && requested.empty()) { stop_schedule("canceled"); return tempo_schedule; }
    const double now=schedule_position();
    const bool explicit_options=requested.is_object() && requested.contains("points");
    if (requested.is_object() && !explicit_options) return follow_project_tempo(requested,now);
    if (explicit_options && requested.size()!=1+requested.contains("onLate")+requested.contains("onSeek")+requested.contains("waitForAppendMs"))
      invalid("Expected explicit REX points and optional late, seek, or append policies");
    const auto on_seek=explicit_options ? requested.value("onSeek",Json("cancel")) : Json("cancel");
    if (on_seek!="cancel" && on_seek!="forward" && on_seek!="reschedule")
      invalid("Expected explicit onSeek cancel, forward, or reschedule");
    const int wait=explicit_options && requested.contains("waitForAppendMs") ? number(requested.at("waitForAppendMs"),100,30000) : 0;
    const auto late=explicit_options ? late_tempo_option(requested) : LateTempo::cancel;
    auto points=parse_tempo_points(explicit_options ? requested.at("points") : requested,now,project_tempo_limit);
    auto queue=explicit_options ? external_token() : std::string{};
    tempo_schedule={{"status","pending"},{"applied",0},{"total",points.size()}};
    if (explicit_options) tempo_schedule["queue"]=queue;
    if (on_seek!="cancel") {tempo_schedule["seeks"]=0; tempo_schedule["seekSkipped"]=0;}
    if (on_seek=="reschedule") tempo_schedule["historyFrom"]=now;
    if (late!=LateTempo::cancel) {tempo_schedule["skipped"]=0; tempo_schedule["recoveries"]=0;}
    explicit_tempo_queue=std::move(queue);
    wait_for_append_ms=wait;
    forward_tempo_seek=on_seek=="forward";
    rewind_tempo_seek=on_seek=="reschedule";
    tempo_history_start=now;
    base_project_tempo=slice_tempo;
    append_deadline.reset();
    late_tempo=late;
    next_tempo=0;
    tempo_retired=0;
    deferred_tempo_time.reset();
    last_tempo_switch.reset();
    previous_project_position=now;
    previous_poll=Clock::now();
    tempo_points=std::move(points);
    project_tempo_map=false;
    project_seek.reset();
    load_tempo_window();
    return tempo_schedule;
  }
  Json append_tempo(const Json& requested) {
    if (!requested.is_object() || requested.size()!=2 || !requested.contains("queue") || !requested.contains("points"))
      invalid("Expected the explicit REX queue token and new tempo points");
    if (explicit_tempo_queue.empty() || requested.at("queue")!=explicit_tempo_queue || !tempo_active() || project_tempo_map)
      throw Error("INVALID_HANDLE","The explicit REX tempo queue is no longer active");
    if (append_deadline && Clock::now()>=*append_deadline) {
      stop_schedule("appendTimeout");
      throw Error("INVALID_HANDLE","The explicit REX tempo queue is no longer active");
    }
    const double now=schedule_position();
    const auto pending=tempo_points.size()-next_tempo;
    auto points=parse_tempo_points(requested.at("points"),std::max(now,tempo_points.back().time),project_tempo_limit-pending);
    const auto combined=tempo_points.size()+points.size();
    const auto retire=rewind_tempo_seek ? combined-std::min(combined,project_tempo_limit) : next_tempo;
    tempo_points.reserve(combined-retire);
    if (rewind_tempo_seek && retire) {
      const auto& last_retired=tempo_points[retire-1];
      tempo_history_start=last_retired.time;
      base_project_tempo=last_retired.bpm;
      tempo_schedule["historyFrom"]=tempo_history_start;
    }
    tempo_points.erase(tempo_points.begin(),tempo_points.begin()+retire);
    tempo_retired+=retire;
    tempo_window_end-=retire;
    next_tempo-=retire;
    tempo_points.insert(tempo_points.end(),points.begin(),points.end());
    append_deadline.reset();
    tempo_schedule["status"]="pending";
    tempo_schedule["total"]=tempo_retired+tempo_points.size();
    if (tempo_retired+tempo_points.size()>tempo_window_size) tempo_schedule["loadedThrough"]=tempo_retired+tempo_window_end;
    return tempo_schedule;
  }
  Json seek_project(const Json& requested) {
    if (!set_project_cursor || !project_length) throw Error("NATIVE_UNAVAILABLE","The REAPER project seek API is unavailable");
    if (!tempo_active() || ((!project_tempo_map || !reschedule_seek) && !forward_tempo_seek && !rewind_tempo_seek))
      invalid("Project seek requires a REX tempo schedule with seek recovery enabled");
    const auto origin=schedule_position();
    if (project_seek) throw Error("RESOURCE_BUSY","A REX project seek is pending");
    const auto length=project_length(project);
    if (!std::isfinite(length) || length<=0)
      throw Error("NATIVE_RESULT","The REAPER project seek range is unavailable");
    const auto target=finite_range(requested,0,length);
    if (target>=length) invalid("REX project seek must target playable project time");
    if (forward_tempo_seek && target<=origin) invalid("An explicit REX tempo queue accepts only a forward project seek");
    if (rewind_tempo_seek && target<tempo_history_start) invalid("Project seek precedes retained REX tempo history");
    constexpr double exact_position=1e-6;
    const bool short_forward=audible_position && target-origin>exact_position && target-origin<=seek_position_slack;
    const double heard=short_forward ? audible_position(project) : 0;
    project_seek=ProjectSeek{origin,target,Clock::now()};
    set_project_cursor(project,target,false,true);
    if (short_forward && std::isfinite(heard)) {
      const double next=project_position(project),after=audible_position(project),rate=project_rate(project);
      const auto elapsed=std::chrono::duration<double>(Clock::now()-project_seek->requested).count();
      // Both clocks must reset to the exact target before ordinary playback could reach it.
      project_seek->confirmed=std::isfinite(rate) && rate>0 && target-heard>elapsed*rate+seek_position_slack &&
        std::abs(next-target)<=exact_position && std::abs(after-target)<=exact_position;
    }
    tempo_schedule["seekStatus"]="pending";
    return tempo_schedule;
  }
  void poll_tempo(void* active) {
    if (!tempo_active()) return;
    if (active!=project || !valid(nullptr,project,"ReaProject*") || !valid(project,sdk.preview_track,"MediaTrack*")) {
      stop_schedule("destinationChanged");
      return;
    }
    if (project_state(project)!=1) { stop_schedule("transportStopped"); return; }
    const auto wall=Clock::now();
    if (append_deadline && wall>=*append_deadline) {stop_schedule("appendTimeout"); return;}
    const double now=project_position(project),rate=project_rate(project);
    const auto elapsed=std::chrono::duration<double>(wall-previous_poll).count();
    const auto advance=now-previous_project_position;
    if (!std::isfinite(now) || !std::isfinite(rate) || rate<=0) {
      stop_schedule("clockUnavailable");
      return;
    }
    previous_poll=wall;
    previous_project_position=now;
    bool explicit_seek=false;
    bool explicit_forward=false;
    if (project_seek) {
      const auto [origin,target,requested,confirmed]=*project_seek;
      const auto since=std::chrono::duration<double>(wall-requested).count();
      const double drift=since*rate;
      if (now>=target-seek_position_slack && now<=target+drift+seek_position_slack &&
          (confirmed || std::abs(now-origin-drift)>seek_position_slack)) {
        explicit_seek=true;
        explicit_forward=target>origin;
        project_seek.reset();
        tempo_schedule["seekStatus"]="observed";
      } else if (since>=.25) {
        project_seek.reset();
        tempo_schedule["seekStatus"]="unobserved";
      }
    }
    const bool jumped=explicit_seek || advance<0 || advance>elapsed*rate+maximum_lag;
    const bool forward=explicit_seek ? explicit_forward : advance>0;
    const bool recover_explicit=rewind_tempo_seek || (forward_tempo_seek && forward);
    if (jumped && !(project_tempo_map && reschedule_seek) && !recover_explicit) {stop_schedule("transportJump"); return;}
    bool refreshing=false;
    try {
      if (jumped && recover_explicit) {
        if (rewind_tempo_seek && now<tempo_history_start) {stop_schedule("seekOutsideHistory"); return;}
        deferred_tempo_time.reset();
        last_tempo_switch.reset();
        tempo_schedule["seeks"]=tempo_schedule["seeks"].get<unsigned>()+1;
        const auto position=tempo_after(now);
        if (rewind_tempo_seek || position>next_tempo) {
          const auto latest=position ? tempo_points[position-1] : TempoPoint{now,base_project_tempo};
          const bool change=std::abs(latest.bpm-slice_tempo)>1e-6;
          if (change) apply_scheduled_tempo(latest,now,forward ? "forwardSeek" : "rewindSeek");
          if (forward && position>next_tempo)
            tempo_schedule["seekSkipped"]=tempo_schedule["seekSkipped"].get<std::size_t>()+position-next_tempo-static_cast<std::size_t>(change);
          next_tempo=position;
          load_tempo_window();
        }
        if (next_tempo<tempo_points.size()) {
          append_deadline.reset();
          tempo_schedule["status"]="pending";
        }
        finish_schedule_if_exhausted();
        return;
      }
      if (append_deadline) return;
      bool changed=false;
      if (project_tempo_map && live_tempo_map) {
        const int revision=project_revision(project);
        if (revision!=last_project_revision || wall>=next_tempo_refresh) {
          refreshing=true;
          auto map=read_project_tempo(now,ramp_step,ramp_tolerance);
          last_project_revision=revision;
          next_tempo_refresh=wall+std::chrono::milliseconds(100);
          changed=map.base!=base_project_tempo || map.points!=tempo_points ||
            (ramp_tolerance && map.ramp_error!=tempo_schedule["rampErrorBeats"].get<double>());
          if (changed) {
            tempo_points=std::move(map.points);
            base_project_tempo=map.base;
            tempo_schedule["total"]=tempo_points.size();
            tempo_schedule["updates"]=tempo_schedule["updates"].get<unsigned>()+1;
            if (ramp_tolerance) tempo_schedule["rampErrorBeats"]=map.ramp_error;
          }
          refreshing=changed;
        }
      }
      if (jumped || changed) {
        deferred_tempo_time.reset();
        last_tempo_switch.reset();
        next_tempo=tempo_after(now);
        load_tempo_window();
        if (jumped) tempo_schedule["seeks"]=tempo_schedule["seeks"].get<unsigned>()+1;
        tempo_schedule["status"]="pending";
        const auto current=next_tempo ? tempo_points[next_tempo-1] : TempoPoint{now,base_project_tempo};
        if (std::abs(current.bpm-slice_tempo)>1e-6)
          apply_scheduled_tempo(current,now,explicit_seek ? "requestedSeek" : jumped ? "seek" : "mapChange");
        finish_schedule_if_exhausted();
        return;
      }
      if (next_tempo==tempo_window_end) load_tempo_window();
      if (next_tempo>=tempo_window_end) return;
      const auto point=tempo_points[next_tempo];
      if (now<point.time) return;
      if (late_tempo==LateTempo::coalesce && last_tempo_switch && now-*last_tempo_switch<maximum_lag) {
        if (!deferred_tempo_time) deferred_tempo_time=*last_tempo_switch+maximum_lag;
      }
      if (deferred_tempo_time && now<*deferred_tempo_time) return;
      if (deferred_tempo_time || now-point.time>=maximum_lag) {
        if (late_tempo==LateTempo::cancel) { stop_schedule("missed"); return; }
        const auto end=tempo_after(now);
        if (late_tempo==LateTempo::coalesce && !deferred_tempo_time && end<tempo_points.size() &&
            tempo_points[end].time-now<maximum_lag) {
          deferred_tempo_time=now+maximum_lag;
          return;
        }
        const auto latest=tempo_points[end-1];
        const bool change=std::abs(latest.bpm-slice_tempo)>1e-6;
        if (change) apply_scheduled_tempo(latest,now,deferred_tempo_time ? "coalesced" : "catchUp");
        deferred_tempo_time.reset();
        tempo_schedule["skipped"]=tempo_schedule["skipped"].get<std::size_t>()+end-next_tempo-static_cast<std::size_t>(change);
        tempo_schedule["recoveries"]=tempo_schedule["recoveries"].get<unsigned>()+1;
        next_tempo=end;
        if (next_tempo>=tempo_window_end) load_tempo_window();
        finish_schedule_if_exhausted();
        return;
      }
      apply_scheduled_tempo(point,now,project_tempo_map ? "marker" : nullptr);
      ++next_tempo;
      finish_schedule_if_exhausted();
    } catch (const Error& error) {
      stop_schedule("failed");
      tempo_schedule["error"]=error.code;
      if (refreshing) {
        try { park_preview(); }
        catch (const Error& stop_error) { tempo_schedule["stopError"]=stop_error.code; }
      }
    }
  }
  int finish() {
    if (parked) return 1;
    if (!track) return stop(&sdk);
    if (!valid(nullptr,project,"ReaProject*")) return 0;
    return stop_track(project,&sdk);
  }
};
// Keep the descriptor and its source alive if a host refuses to detach it.
std::array<std::shared_ptr<Preview>,16> previews;

struct ManagedMidiEndpoint {
  std::string name;
  std::uint32_t generation;
  int output;
};
using ManagedMidiChannels=std::array<std::optional<ManagedMidiEndpoint>,16>;
using ManagedMidiRegistry=std::map<std::string,ManagedMidiChannels,std::less<>>;
ManagedMidiRegistry managed_midi_endpoints;
struct MidiEndpointInstance {
  std::uint64_t active=0,last=0;
  bool operator==(const MidiEndpointInstance& other) const {return active==other.active && last==other.last;}
};
std::map<std::string,std::array<MidiEndpointInstance,32>,std::less<>> managed_midi_instances;
std::thread::id midi_endpoint_main_thread;
decltype(sdk_GetMIDIOutputNameNoAlias) midi_endpoint_output_name=nullptr;

bool matches_midi_output_name(decltype(sdk_GetMIDIOutputNameNoAlias) get_name,int index,std::string_view expected) {
  std::array<char,1024> name{};
  return get_name && get_name(index,name.data(),static_cast<int>(name.size())) && name.back()==0 && expected==name.data();
}

const ManagedMidiEndpoint* managed_midi_channel(std::string_view id,int channel) {
  const auto found=managed_midi_endpoints.find(id);
  if (found==managed_midi_endpoints.end() || !found->second[channel]) return nullptr;
  return &*found->second[channel];
}

MidiEndpointInstance midi_endpoint_instance(std::string_view id,int output) {
  const auto found=managed_midi_instances.find(id);
  return found==managed_midi_instances.end() ? MidiEndpointInstance{} : found->second[output];
}

bool midi_endpoint_id(std::string_view id) {
  return !id.empty() && id.size()<=96 && std::all_of(id.begin(),id.end(),[](unsigned char c){
    return (c>='0' && c<='9') || (c>='A' && c<='Z') || (c>='a' && c<='z') || c=='.' || c=='_' || c=='-';
  });
}

bool apply_endpoint_change(ManagedMidiRegistry& registry,const char* id,const ReaWeb_MidiEndpointChange& change) {
  const auto [generation,output,channel,name]=change;
  if (!generation || channel<1 || channel>16 || output<-1 || output>31) return false;
  const auto found=registry.find(id);
  const auto slot=channel-1;
  const auto* current=found!=registry.end() && found->second[slot] ? &*found->second[slot] : nullptr;
  if (output==-1) {
    if (name || !current || current->generation!=generation) return false;
    found->second[slot]->output=-1;
    return true;
  }
  if (!name || !*name || std::string_view(name).size()>1023 ||
      !matches_midi_output_name(midi_endpoint_output_name,output,name) ||
      (found==registry.end() && registry.size()>=32) ||
      (current && (current->output>=0 || current->generation>=generation))) return false;
  if (found!=registry.end()) for (const auto& entry:found->second)
    if (entry && entry->output>=0 && (entry->output!=output || entry->name!=name)) return false;
  for (const auto& [key,channels]:registry)
    if (channels[slot] && channels[slot]->output==output) return false;
  registry[id][slot]=ManagedMidiEndpoint{name,generation,output};
  return true;
}

struct MidiNoteRelease {
  using Clock=std::chrono::steady_clock;
  ReaProject* project;
  MediaTrack* track;
  GUID track_id,fx_id;
  int output,channel;
  std::array<bool,128> notes{};
  std::string device;
  std::string endpoint_id;
  std::uint32_t endpoint_generation{};
  std::uint64_t endpoint_instance{};
  std::uint64_t topology_ticket{};
  decltype(sdk_ValidatePtr2) valid;
  decltype(sdk_GetTrackGUID) track_guid;
  decltype(sdk_TrackFX_GetCount) fx_count;
  decltype(sdk_TrackFX_GetFXGUID) fx_guid;
  decltype(sdk_TrackFX_GetNamedConfigParm) fx_config;
  decltype(sdk_TrackFX_GetEnabled) enabled;
  decltype(sdk_TrackFX_GetOffline) offline;
  decltype(sdk_GetMediaTrackInfo_Value) track_value;
  decltype(sdk_GetMIDIOutputNameNoAlias) output_name;
  decltype(sdk_SendMIDIMessageToHardware) send;
  const char* state="armed";
  bool armed=true;
  std::string stop_ticket;
  std::array<bool,128> stop_confirmed{};
  Clock::time_point stop_deadline;
  bool stop_timed_out=false;
  mutable int fx_index=-1;

  static constexpr int container_fx=0x2000000;
  static constexpr int input_fx=0x1000000;
  static constexpr int max_fx_depth=64;
  static constexpr int max_fx_nodes=4096;

  std::optional<int> fx_config_index(int fx,const char* key) const {
    std::array<char,24> value{};
    if (!fx_config(track,fx,key,value.data(),static_cast<int>(value.size())) || value.back()!=0) return {};
    int index=0;
    const auto* end=value.data()+std::strlen(value.data());
    const auto parsed=std::from_chars(value.data(),end,index);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end || index<0) return {};
    return index;
  }
  bool same_fx(int fx) const {
    const auto* id=fx_guid(track,fx);
    return id && std::memcmp(id,&fx_id,sizeof(GUID))==0;
  }
  int child_fx(int fx,int depth,int& budget) const {
    if (budget<=0 || depth>=max_fx_depth) return -1;
    --budget;
    if (same_fx(fx)) return fx;
    const auto count=fx_config_index(fx,"container_count");
    if (!count) return -1;
    for (int i=0;i<*count && budget>0;++i) {
      std::array<char,32> key{};
      std::snprintf(key.data(),key.size(),"container_item.%d",i);
      const auto child=fx_config_index(fx,key.data());
      if (!child || *child<container_fx || *child>=container_fx+input_fx) break;
      if (const int found=child_fx(*child,depth+1,budget); found>=0) return found;
    }
    return -1;
  }
  bool fx_active(int fx,int roots) const {
    for (int depth=0; depth<max_fx_depth; ++depth) {
      if (!enabled(track,fx) || offline(track,fx)) return false;
      if (fx<container_fx) return fx<roots;
      const auto parent=fx_config_index(fx,"parent_container");
      if (!parent || *parent==fx || (*parent&input_fx) || *parent>=container_fx+input_fx) return false;
      fx=*parent;
    }
    return false;
  }

  bool matches_device(int index,std::string_view expected) const {
    return matches_midi_output_name(output_name,index,expected);
  }
  bool same_device() const {
    if (!endpoint_id.empty()) {
      const auto* found=managed_midi_channel(endpoint_id,channel);
      if (!found || found->generation!=endpoint_generation || found->output!=output) return false;
      const auto instance=midi_endpoint_instance(endpoint_id,output);
      if (instance.last && (!instance.active || instance.active!=endpoint_instance)) return false;
    }
    return matches_device(output,device);
  }
  bool awaiting_endpoint() const {
    return !endpoint_id.empty() && std::string_view(state)=="deviceUnavailable";
  }
  void note_off(std::size_t note) const {
    const char off[]{static_cast<char>(0x80|channel),static_cast<char>(note),0};
    send(output,off,sizeof(off));
  }
  unsigned release() {
    if (!armed) return 0;
    armed=false;
    stop_ticket.clear();
    if (!same_device()) { notes.fill(false); state="deviceUnavailable"; return 0; }
    unsigned sent=0;
    for (std::size_t note=0;note<notes.size();++note) if (notes[note]) {note_off(note); ++sent;}
    state="sent";
    return sent;
  }
  void expire_stop() {
    if (armed && !stop_ticket.empty() && Clock::now()>=stop_deadline) {
      stop_timed_out=true;
      release();
    }
  }
  bool attached(void* active,int index) const {
    if (active!=project || !valid(nullptr,project,"ReaProject*") || !valid(project,track,"MediaTrack*")) return false;
    const auto* current=track_guid(track);
    if (!current || std::memcmp(current,&track_id,sizeof(GUID))!=0 || track_value(track,"B_MUTE")!=0 ||
        track_value(track,"I_MIDIHWOUT")!=index*32+channel+1) return false;
    const int roots=fx_count(track);
    if (fx_index>=0 && (fx_index<roots || fx_index>=container_fx) && same_fx(fx_index))
      return fx_active(fx_index,roots);
    int budget=max_fx_nodes;
    for (int fx=0;fx<roots && budget>0;++fx)
      if (const int found=child_fx(fx,0,budget); found>=0) {
        fx_index=found;
        return fx_active(found,roots);
      }
    return false;
  }
};
std::array<std::weak_ptr<MidiNoteRelease>,16> midi_note_releases;

struct MidiTopology {
  using Clock=MidiNoteRelease::Clock;
  struct Channel {
    std::weak_ptr<MidiNoteRelease> route;
    bool captured=false;
  };
  std::uint64_t ticket=0;
  MidiEndpointInstance instance;
  int instance_output=-1;
  int count=0;
  int status=REAWEB_MIDI_TOPOLOGY_PENDING;
  std::string id;
  std::array<ReaWeb_MidiEndpointReplacement,16> changes{};
  std::array<std::string,16> names;
  std::array<Channel,16> channels;
  ReaWeb_MidiEndpointTopologyResult receipt{};
  Clock::time_point deadline;

  void close(int result) {
    status=result;
    for (const auto& slot:channels)
      if (const auto route=slot.route.lock(); route && route->topology_ticket==ticket) route->topology_ticket=0;
  }
};
std::array<MidiTopology,16> midi_topologies;
std::uint64_t next_midi_topology_ticket=0;

void expire_midi_topologies() {
  const auto now=MidiTopology::Clock::now();
  for (auto& txn:midi_topologies) if (txn.ticket && now>=txn.deadline) {
    if (txn.status==REAWEB_MIDI_TOPOLOGY_PENDING) txn.close(REAWEB_MIDI_TOPOLOGY_EXPIRED);
    if (now>=txn.deadline+std::chrono::seconds(10)) txn=MidiTopology{};
  }
}

MidiTopology* find_midi_topology(std::uint64_t ticket) {
  if (!ticket) return nullptr;
  expire_midi_topologies();
  for (auto& txn:midi_topologies) if (txn.ticket==ticket) return &txn;
  return nullptr;
}

std::array<bool,128> owned_midi_notes(const Json& notes) {
  std::array<bool,128> mask{};
  if (!notes.is_array() || notes.size()>mask.size()) invalid("Expected known notes owned by the dedicated route");
  for (const auto& note:notes) {
    const int key=number(note,0,127);
    if (mask[key]) invalid("Managed MIDI notes must be unique");
    mask[key]=true;
  }
  return mask;
}

struct MidiReconnection {
  MidiNoteRelease* route;
  std::string device;
  std::uint32_t generation;
  std::uint64_t instance;
  int output;
  std::array<bool,128> notes;

  void commit() noexcept {
    route->device.swap(device);
    route->endpoint_generation=generation;
    route->endpoint_instance=instance;
    route->output=output;
    route->notes=notes;
    route->stop_ticket.clear();
    route->stop_timed_out=false;
    route->state="armed";
    route->armed=true;
  }
};

bool midi_receiver_pinned(const Json& fields) {
  const bool generation=fields.contains("endpointGeneration"),instance=fields.contains("receiverInstance");
  if (generation!=instance) invalid("Expected both endpointGeneration and receiverInstance");
  return generation;
}

void verify_midi_receiver(const Json& fields,std::uint32_t generation,std::uint64_t receiver) {
  if (!midi_receiver_pinned(fields)) return;
  const auto& value=fields.at("endpointGeneration");
  const auto& identity=fields.at("receiverInstance");
  if (!value.is_number_integer() || value.get<double>()<1 || value.get<double>()>UINT32_MAX || !identity.is_string())
    invalid("Expected an endpoint generation and a decimal receiver instance");
  const auto& digits=identity.get_ref<const std::string&>();
  std::uint64_t expected=0;
  const auto parsed=std::from_chars(digits.data(),digits.data()+digits.size(),expected);
  if (parsed.ec!=std::errc{} || parsed.ptr!=digits.data()+digits.size() || !expected)
    invalid("Invalid decimal MIDI receiver instance");
  if (generation!=value.get<std::uint32_t>() || receiver!=expected)
    throw Error("INVALID_HANDLE","The MIDI handoff target changed before registration");
}

MidiReconnection prepare_midi_reconnection(NativeTask& task,MidiNoteRelease& route,int output,const Json& fields) {
  if (route.topology_ticket) throw Error("RESOURCE_BUSY","A MIDI endpoint handoff is pending");
  if (route.endpoint_id.empty() || !(route.armed ? !route.same_device() : route.awaiting_endpoint()))
    throw Error("INVALID_HANDLE","The managed MIDI route is not awaiting its endpoint");
  const auto notes=owned_midi_notes(fields.at("notes"));
  const auto* endpoint=managed_midi_channel(route.endpoint_id,route.channel);
  if (!endpoint || endpoint->generation<=route.endpoint_generation || endpoint->output!=output ||
      !route.matches_device(output,endpoint->name) || !route.attached(task.project,output))
    throw Error("NATIVE_UNAVAILABLE","The cooperative MIDI endpoint has not confirmed this route");
  const auto instance=midi_endpoint_instance(route.endpoint_id,output);
  if (instance.last && !instance.active)
    throw Error("NATIVE_UNAVAILABLE","The cooperative MIDI receiver instance is inactive");
  verify_midi_receiver(fields,endpoint->generation,instance.active);
  for (const auto& item:midi_note_releases) if (auto live=item.lock(); live && live.get()!=&route && live->armed &&
      live->output==output && live->channel==route.channel) throw Error("RESOURCE_BUSY","The MIDI output channel is already managed");
  return {&route,endpoint->name,endpoint->generation,instance.active,output,notes};
}

double finite_range(const Json& v,double low,double high) {
  if (!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>()<low || v.get<double>()>high) invalid("Preview argument outside range");
  return v.get<double>();
}
}

void init_managed_midi_endpoints(bool (*output_name)(int,char*,int)) {
  midi_endpoint_main_thread=std::this_thread::get_id();
  midi_endpoint_output_name=output_name;
}

int set_managed_midi_endpoint(const char* id,std::uint32_t generation,int output,int channel,const char* name) noexcept {
  try {
    if (std::this_thread::get_id()!=midi_endpoint_main_thread || !id || !midi_endpoint_id(id)) return 0;
    return apply_endpoint_change(managed_midi_endpoints,id,{generation,output,channel,name});
  } catch (...) { return 0; }
}

int set_managed_midi_endpoint_batch(const char* id,const ReaWeb_MidiEndpointChange* changes,int count) noexcept {
  try {
    if (std::this_thread::get_id()!=midi_endpoint_main_thread || !id || !midi_endpoint_id(id) ||
        !changes || count<1 || count>16) return 0;
    std::array<bool,16> seen{};
    for (int i=0;i<count;++i) {
      const auto channel=changes[i].channel;
      if (channel<1 || channel>16 || seen[channel-1]) return 0;
      seen[channel-1]=true;
    }
    auto staged=managed_midi_endpoints;
    for (bool revoke:{true,false}) for (int i=0;i<count;++i)
      if ((changes[i].output==-1)==revoke && !apply_endpoint_change(staged,id,changes[i])) return 0;
    managed_midi_endpoints.swap(staged);
    return 1;
  } catch (...) { return 0; }
}

static bool stage_midi_endpoint_batch(ManagedMidiRegistry& staged,const char* id,
                                     const ReaWeb_MidiEndpointReplacement* replacements,int count,bool topology) {
    if (std::this_thread::get_id()!=midi_endpoint_main_thread || !id || !midi_endpoint_id(id) ||
        !replacements || count<1 || count>16) return 0;
    std::array<bool,16> seen{};
    for (int i=0;i<count;++i) {
      const auto& row=replacements[i];
      const auto channel=row.replacement.channel;
      const bool revoke=row.replacement.output==-1;
      if (channel<1 || channel>16 || seen[channel-1] || row.replacement.output<-1 ||
          (!topology && (!row.expectedGeneration || revoke)) ||
          (revoke ? !row.expectedGeneration || row.replacement.generation!=row.expectedGeneration || row.replacement.name :
                    row.replacement.generation<=row.expectedGeneration)) return 0;
      seen[channel-1]=true;
      const auto* current=managed_midi_channel(id,channel-1);
      const auto active=current && current->output>=0 ? current->generation : 0;
      if (active!=row.expectedGeneration) return 0;
    }
    staged=managed_midi_endpoints;
    for (int i=0;i<count;++i) {
      const auto& row=replacements[i];
      if (row.expectedGeneration &&
          !apply_endpoint_change(staged,id,{row.expectedGeneration,-1,row.replacement.channel,nullptr})) return 0;
    }
    for (int i=0;i<count;++i)
      if (replacements[i].replacement.output>=0 && !apply_endpoint_change(staged,id,replacements[i].replacement)) return 0;
    return true;
}

static int topology_destination_output(const ReaWeb_MidiEndpointReplacement* changes,int count) {
  for (int i=0;i<count;++i) if (changes[i].replacement.output>=0) return changes[i].replacement.output;
  return -1;
}

static int update_managed_midi_endpoint_batch(const char* id,const ReaWeb_MidiEndpointReplacement* replacements,
                                              int count,bool topology,std::uint64_t instance=0) noexcept {
  try {
    ManagedMidiRegistry staged;
    if (!stage_midi_endpoint_batch(staged,id,replacements,count,topology)) return 0;
    const int output=topology_destination_output(replacements,count);
    const auto receiver=output<0 ? MidiEndpointInstance{} : midi_endpoint_instance(id,output);
    if ((receiver.last && !receiver.active) || (receiver.last && !instance) ||
        (instance && receiver.active!=instance)) return 0;
    managed_midi_endpoints.swap(staged);
    return 1;
  } catch (...) { return 0; }
}

int replace_managed_midi_endpoint_batch(const char* id,const ReaWeb_MidiEndpointReplacement* replacements,int count) noexcept {
  return update_managed_midi_endpoint_batch(id,replacements,count,false);
}

int apply_managed_midi_endpoint_topology(const char* id,const ReaWeb_MidiEndpointReplacement* changes,int count) noexcept {
  return update_managed_midi_endpoint_batch(id,changes,count,true);
}

int replace_managed_midi_endpoint_batch_for_instance(const char* id,const ReaWeb_MidiEndpointReplacement* changes,
    int count,std::uint64_t instance) noexcept {
  return instance ? update_managed_midi_endpoint_batch(id,changes,count,false,instance) : 0;
}

int apply_managed_midi_endpoint_topology_for_instance(const char* id,const ReaWeb_MidiEndpointReplacement* changes,
    int count,std::uint64_t instance) noexcept {
  return instance ? update_managed_midi_endpoint_batch(id,changes,count,true,instance) : 0;
}

int set_managed_midi_endpoint_instance(const char* id,int output,std::uint64_t expected,std::uint64_t instance) noexcept {
  try {
    if (std::this_thread::get_id()!=midi_endpoint_main_thread || !id || !midi_endpoint_id(id) ||
        output<0 || output>31 || (!expected && !instance)) return 0;
    const auto current=midi_endpoint_instance(id,output);
    if (current.active!=expected || (instance && instance<=current.last)) return 0;
    if (instance) {
      std::array<char,1024> name{};
      if (!midi_endpoint_output_name || !midi_endpoint_output_name(output,name.data(),static_cast<int>(name.size())) ||
          !name.front() || name.back() || (managed_midi_instances.size()>=32 && !managed_midi_instances.count(id)))
        return 0;
    }
    managed_midi_instances[id][output]={instance,instance ? instance : current.last};
    return 1;
  } catch (...) {return 0;}
}

static int prepare_midi_endpoint_topology(const char* id,const ReaWeb_MidiEndpointReplacement* changes,
    int count,std::uint64_t instance,int timeout,std::uint64_t* ticket) noexcept {
  try {
    if (std::this_thread::get_id()!=midi_endpoint_main_thread || !ticket || timeout<50 || timeout>2000) return 0;
    *ticket=0;
    ManagedMidiRegistry staged;
    if (!stage_midi_endpoint_batch(staged,id,changes,count,true)) return 0;
    const int instance_output=topology_destination_output(changes,count);
    const auto receiver=instance_output<0 ? MidiEndpointInstance{} : midi_endpoint_instance(id,instance_output);
    if ((instance && receiver.active!=instance) || (receiver.last && !receiver.active)) return 0;
    expire_midi_topologies();
    for (const auto& other:midi_topologies)
      if (other.ticket && other.status==REAWEB_MIDI_TOPOLOGY_PENDING && other.id==id) return 0;
    const auto free=std::find_if(midi_topologies.begin(),midi_topologies.end(),[](const auto& txn){return !txn.ticket;});
    if (free==midi_topologies.end()) return 0;
    MidiTopology txn;
    txn.id=id;
    txn.count=count;
    txn.instance=receiver;
    txn.instance_output=instance_output;
    for (int i=0;i<count;++i) {
      txn.changes[i]=changes[i];
      if (const auto name=changes[i].replacement.name) txn.names[i]=name;
      const auto channel=changes[i].replacement.channel-1;
      for (const auto& entry:midi_note_releases) {
        const auto route=entry.lock();
        if (!route || !route->armed || route->channel!=channel || route->endpoint_id!=id) continue;
        if (!route->same_device() || !route->stop_ticket.empty() || route->topology_ticket) return 0;
        txn.channels[channel]={route,true};
      }
    }
    txn.ticket=++next_midi_topology_ticket;
    if (!txn.ticket) txn.ticket=++next_midi_topology_ticket;
    txn.deadline=MidiTopology::Clock::now()+std::chrono::milliseconds(timeout);
    *free=std::move(txn);
    for (int i=0;i<count;++i)
      free->changes[i].replacement.name=free->changes[i].replacement.output>=0 ? free->names[i].c_str() : nullptr;
    for (const auto& channel:free->channels) if (const auto route=channel.route.lock()) route->topology_ticket=free->ticket;
    *ticket=free->ticket;
    return 1;
  } catch (...) {return 0;}
}

int prepare_managed_midi_endpoint_topology(const char* id,const ReaWeb_MidiEndpointReplacement* changes,
    int count,int timeout,std::uint64_t* ticket) noexcept {
  return prepare_midi_endpoint_topology(id,changes,count,0,timeout,ticket);
}

int prepare_managed_midi_endpoint_topology_for_instance(const char* id,const ReaWeb_MidiEndpointReplacement* changes,
    int count,std::uint64_t instance,int timeout,std::uint64_t* ticket) noexcept {
  return instance ? prepare_midi_endpoint_topology(id,changes,count,instance,timeout,ticket) : 0;
}

int confirm_managed_midi_endpoint_topology(std::uint64_t ticket,int channel,const std::uint8_t* pitches,int count) noexcept {
  if (std::this_thread::get_id()!=midi_endpoint_main_thread || channel<1 || channel>16 || !pitches || count<1 || count>128)
    return 0;
  auto* txn=find_midi_topology(ticket);
  if (!txn || txn->status!=REAWEB_MIDI_TOPOLOGY_PENDING) return 0;
  const auto route=txn->channels[channel-1].route.lock();
  if (!route || !route->armed || route->topology_ticket!=ticket || !route->same_device()) return 0;
  auto& confirmed=txn->receipt.confirmed[channel-1];
  for (int i=0;i<count;++i) {
    const auto note=pitches[i];
    if (note>=128 || (!route->notes[note] && !(confirmed[note/32]&(1u<<(note%32))))) return 0;
  }
  for (int i=0;i<count;++i) {
    const auto note=pitches[i];
    route->notes[note]=false;
    confirmed[note/32]|=1u<<(note%32);
  }
  return 1;
}

int finish_managed_midi_endpoint_topology(std::uint64_t ticket,int commit,ReaWeb_MidiEndpointTopologyResult* result) noexcept {
  if (std::this_thread::get_id()!=midi_endpoint_main_thread || !result || (commit!=0 && commit!=1)) return REAWEB_MIDI_TOPOLOGY_UNKNOWN;
  *result={};
  auto* txn=find_midi_topology(ticket);
  if (!txn) return REAWEB_MIDI_TOPOLOGY_UNKNOWN;
  if (txn->status==REAWEB_MIDI_TOPOLOGY_PENDING) {
    if (!commit) txn->close(REAWEB_MIDI_TOPOLOGY_CANCELED);
    else try {
      ManagedMidiRegistry staged;
      bool valid=stage_midi_endpoint_batch(staged,txn->id.c_str(),txn->changes.data(),txn->count,true) &&
                 (txn->instance_output<0 || midi_endpoint_instance(txn->id,txn->instance_output)==txn->instance);
      bool remaining=false;
      for (const auto& channel:txn->channels) if (channel.captured) {
        const auto route=channel.route.lock();
        if (!route || !route->armed || route->topology_ticket!=ticket || !route->same_device()) valid=false;
        else remaining|=std::any_of(route->notes.begin(),route->notes.end(),[](bool note){return note;});
      }
      if (!valid) txn->close(REAWEB_MIDI_TOPOLOGY_INVALIDATED);
      else if (!remaining) {
        managed_midi_endpoints.swap(staged);
        txn->close(REAWEB_MIDI_TOPOLOGY_COMMITTED);
      }
    } catch (...) {txn->close(REAWEB_MIDI_TOPOLOGY_INVALIDATED);}
  }
  const auto status=txn->status;
  *result=txn->receipt;
  if (status!=REAWEB_MIDI_TOPOLOGY_PENDING) *txn=MidiTopology{};
  return status;
}

void tick_native_registrations(Host& host) {
  expire_midi_topologies();
  std::optional<void*> active;
  const auto project=[&] {
    if (!active) active=host.current_project ? host.current_project() : nullptr;
    return *active;
  };
  for (const auto& entry:previews) {
    if (!entry || !entry->tempo_active()) continue;
    auto preview=entry;
    preview->poll_tempo(project());
  }
  for (auto& entry:midi_note_releases) {
    auto release=entry.lock();
    if (!release || !release->armed) continue;
    release->expire_stop();
    if (!release->armed) continue;
    if (!release->same_device() || !release->attached(project(),release->output)) release->release();
  }
}

Json reconnect_midi_group(NativeTask& task,const Json& args) {
  if ((task.access&(2|128))!=(2|128)) throw Error("PERMISSION_DENIED","Managed release requires write and device output access");
  if (args.size()!=3 || !args[2].is_array() || args[2].size()<2 || args[2].size()>16)
    invalid("A managed MIDI group requires two to sixteen routes");
  const auto lookup=[&](const Json& handle)->MidiNoteRelease& {
    if (!handle.is_object() || handle.size()!=1 || !handle.contains("handle") || !handle["handle"].is_string())
      invalid("Expected a managed MIDI release handle");
    const auto found=task.handles.registrations.find(handle["handle"].get<std::string>());
    if (found==task.handles.registrations.end() || !found->second->update_midi_release)
      throw Error("INVALID_HANDLE","Expected a managed MIDI release handle in this document");
    return *static_cast<MidiNoteRelease*>(found->second->address);
  };
  const auto& anchor=lookup(args[0]);
  if (anchor.endpoint_id.empty()) invalid("A managed MIDI group requires a cooperative endpoint");
  std::set<int> channels;
  std::vector<MidiReconnection> staged;
  staged.reserve(args[2].size());
  Json result=Json::array();
  for (const auto& entry:args[2]) {
    if (!entry.is_object() || entry.size()!=(midi_receiver_pinned(entry)?5u:3u) ||
        !entry.contains("route") || !entry.contains("output") || !entry.contains("notes"))
      invalid("Expected route, output and newly owned notes for each MIDI channel");
    auto& route=lookup(entry.at("route"));
    if (route.endpoint_id!=anchor.endpoint_id || !channels.insert(route.channel).second)
      invalid("A managed MIDI group requires distinct channels on the same cooperative endpoint");
    staged.push_back(prepare_midi_reconnection(task,route,number(entry.at("output"),0,31),entry));
    result.push_back({{"channel",route.channel+1},{"generation",staged.back().generation},{"status","armed"}});
  }
  if (std::none_of(staged.begin(),staged.end(),[&](const auto& entry){return entry.route==&anchor;}))
    invalid("The calling MIDI release route must be in the group");
  for (auto& entry:staged) entry.commit();
  return result;
}

Json manage_midi_note_release(NativeTask& task,const Json& args) {
  if ((task.access&(2|128))!=(2|128)) throw Error("PERMISSION_DENIED","Managed release requires write and device output access");
  if (args.size()!=3 || args[0].size()!=1 || !args[2].is_object()) invalid("Expected a track handle and managed MIDI route");
  const auto& options=args[2];
  const bool pinned=midi_receiver_pinned(options);
  if (options.size()!=4+options.contains("endpointId")+2*pinned ||
      (pinned && (!options.contains("endpointId") || !options.contains("endpointGeneration") || !options.contains("receiverInstance"))) ||
      !options.contains("fx") || !options.contains("output") ||
      !options.contains("channel") || !options.contains("notes"))
    invalid("Expected fx, output, channel and notes for a dedicated MIDI route");
  if (task.handles.registrations.size()>=16) throw Error("HANDLE_LIMIT","Document registration limit reached");
  auto slot=std::find_if(midi_note_releases.begin(),midi_note_releases.end(),[](const auto& entry){
    const auto live=entry.lock();
    return !live || (!live->armed && !live->awaiting_endpoint());
  });
  if (slot==midi_note_releases.end()) throw Error("HANDLE_LIMIT","Managed MIDI routes are occupied");
  auto route=std::make_shared<MidiNoteRelease>();
  route->project=static_cast<ReaProject*>(task.project);
  route->track=static_cast<MediaTrack*>(task.resolve(args[0],"MediaTrack*"));
  route->output=number(options.at("output"),0,31);
  route->channel=number(options.at("channel"),1,16)-1;
#define MIDI_RELEASE_SDK(name) reinterpret_cast<decltype(sdk_##name)>(task.host.native_function(#name))
  route->valid=MIDI_RELEASE_SDK(ValidatePtr2);
  route->track_guid=MIDI_RELEASE_SDK(GetTrackGUID);
  route->fx_count=MIDI_RELEASE_SDK(TrackFX_GetCount);
  route->fx_guid=MIDI_RELEASE_SDK(TrackFX_GetFXGUID);
  route->fx_config=MIDI_RELEASE_SDK(TrackFX_GetNamedConfigParm);
  route->enabled=MIDI_RELEASE_SDK(TrackFX_GetEnabled);
  route->offline=MIDI_RELEASE_SDK(TrackFX_GetOffline);
  route->track_value=MIDI_RELEASE_SDK(GetMediaTrackInfo_Value);
  route->output_name=MIDI_RELEASE_SDK(GetMIDIOutputNameNoAlias);
  route->send=MIDI_RELEASE_SDK(SendMIDIMessageToHardware);
#undef MIDI_RELEASE_SDK
  if (!route->valid || !route->track_guid || !route->fx_count || !route->fx_guid || !route->fx_config ||
      !route->enabled || !route->offline || !route->track_value || !route->output_name || !route->send)
    throw Error("NATIVE_UNAVAILABLE","Host managed MIDI output is unavailable");
  const int fx=number(options.at("fx"),0,MidiNoteRelease::container_fx+MidiNoteRelease::input_fx-1);
  if ((fx&MidiNoteRelease::input_fx) || (fx<MidiNoteRelease::container_fx && fx>=route->fx_count(route->track)))
    invalid("Expected a track-chain or container FX index");
  const auto* track_id=route->track_guid(route->track);
  const auto* fx_id=route->fx_guid(route->track,fx);
  std::array<char,16> kind{};
  if (!track_id || !fx_id || !route->fx_config(route->track,fx,"fx_type",kind.data(),static_cast<int>(kind.size())) ||
      kind.back()!=0 || std::string_view(kind.data())!="CLAP") invalid("Expected an enabled CLAP track FX");
  route->track_id=*track_id;
  route->fx_id=*fx_id;
  route->fx_index=fx;
  if (!route->attached(task.project,route->output)) invalid("Expected a dedicated hardware output channel for the enabled CLAP track FX");
  std::array<char,1024> device{};
  if (!route->output_name(route->output,device.data(),static_cast<int>(device.size())) || device.back()!=0 || device[0]==0)
    invalid("The dedicated MIDI output is unavailable");
  route->device=device.data();
  if (options.contains("endpointId")) {
    if (!options.at("endpointId").is_string()) invalid("Expected a native MIDI endpoint ID");
    route->endpoint_id=options.at("endpointId").get<std::string>();
    const auto* endpoint=managed_midi_channel(route->endpoint_id,route->channel);
    if (!midi_endpoint_id(route->endpoint_id) || !endpoint || endpoint->output!=route->output || endpoint->name!=route->device)
      throw Error("NATIVE_UNAVAILABLE","The cooperative MIDI endpoint is unavailable");
    route->endpoint_generation=endpoint->generation;
    const auto instance=midi_endpoint_instance(route->endpoint_id,route->output);
    if (instance.last && !instance.active)
      throw Error("NATIVE_UNAVAILABLE","The cooperative MIDI receiver instance is inactive");
    route->endpoint_instance=instance.active;
    verify_midi_receiver(options,endpoint->generation,instance.active);
    for (const auto& txn:midi_topologies)
      if (txn.ticket && txn.status==REAWEB_MIDI_TOPOLOGY_PENDING && txn.id==route->endpoint_id)
        for (int i=0;i<txn.count;++i) if (txn.changes[i].replacement.channel==route->channel+1)
          throw Error("RESOURCE_BUSY","A MIDI endpoint handoff is pending");
  }
  for (const auto& item:midi_note_releases) if (auto live=item.lock(); live && live->armed &&
      live->output==route->output && live->channel==route->channel) throw Error("RESOURCE_BUSY","The MIDI output channel is already managed");
  if (options.at("notes").empty()) invalid("Expected known notes owned by the dedicated route");
  route->notes=owned_midi_notes(options.at("notes"));
  auto reg=std::make_shared<NativeRegistration>();
  reg->type="MIDI note release";
  reg->address=route.get();
  reg->read=[route]{
    Json result{{"status",route->state}};
    if (route->stop_timed_out) result["stopTimedOut"]=true;
    if (route->endpoint_generation) result["generation"]=route->endpoint_generation;
    return result;
  };
  reg->update_midi_release=[route](NativeTask& owner,const std::string& method,const Json& update) {
    if ((owner.access&(2|128))!=(2|128)) throw Error("PERMISSION_DENIED","Managed release requires write and device output access");
    expire_midi_topologies();
    route->expire_stop();
    if (route->armed && (!route->same_device() || !route->attached(owner.project,route->output))) route->release();
    if (method=="Reconnect") {
      if (!update.is_object() || update.size()!=(midi_receiver_pinned(update)?4u:2u) ||
          !update.contains("output") || !update.contains("notes"))
        invalid("Expected the renewed output and newly owned notes");
      auto reconnect=prepare_midi_reconnection(owner,*route,number(update.at("output"),0,31),update);
      Json result{{"status","armed"},{"generation",reconnect.generation}};
      reconnect.commit();
      return result;
    }
    if (!route->armed) throw Error("INVALID_HANDLE","The managed MIDI route is no longer active");
    if (route->topology_ticket) throw Error("RESOURCE_BUSY","A MIDI endpoint handoff is pending");
    if (method=="PrepareStop") {
      if (!update.is_object() || update.size()!=1 || !update.contains("timeoutMs")) invalid("Expected a confirmation timeout");
      if (!route->stop_ticket.empty()) throw Error("RESOURCE_BUSY","A MIDI stop confirmation is already pending");
      const int timeout=number(update.at("timeoutMs"),50,2000);
      Json pitches=Json::array();
      for (std::size_t note=0;note<route->notes.size();++note) if (route->notes[note]) pitches.push_back(note);
      route->stop_ticket=external_token();
      route->stop_confirmed.fill(false);
      route->stop_deadline=MidiNoteRelease::Clock::now()+std::chrono::milliseconds(timeout);
      return Json{{"ticket",route->stop_ticket},{"notes",std::move(pitches)}};
    }
    if (method=="ConfirmStop" || method=="FinishStop") {
      if (!update.is_object() || update.size()!=2 || !update.contains("ticket") || !update.contains("confirmedOff"))
        invalid("Expected a stop ticket and confirmed Note Off pitches");
      if (route->stop_ticket.empty() || !update.at("ticket").is_string() || update.at("ticket")!=route->stop_ticket)
        throw Error("INVALID_HANDLE","Unknown MIDI stop ticket");
      const auto confirmed=owned_midi_notes(update.at("confirmedOff"));
      for (std::size_t note=0;note<confirmed.size();++note)
        if (confirmed[note] && !route->notes[note] && !route->stop_confirmed[note])
          invalid("A confirmation must refer to a registered pitch");
      unsigned new_confirmations=0;
      for (std::size_t note=0;note<confirmed.size();++note) if (confirmed[note] && route->notes[note]) {
        route->notes[note]=false;
        route->stop_confirmed[note]=true;
        ++new_confirmations;
      }
      if (method=="ConfirmStop")
        return Json{{"confirmed",new_confirmations},{"remaining",std::count(route->notes.begin(),route->notes.end(),true)}};
      const auto released=route->release();
      return Json{{"status",route->state},{"released",released}};
    }
    if (!route->stop_ticket.empty()) throw Error("RESOURCE_BUSY","A MIDI stop confirmation is pending");
    if (!update.is_object() || update.size()!=1+update.contains("confirmedOff") || !update.contains("notes"))
      invalid("Expected the replacement pitches and optional confirmed Note Off pitches");
    const auto next=owned_midi_notes(update.at("notes"));
    const auto confirmed=owned_midi_notes(update.value("confirmedOff",Json::array()));
    for (std::size_t note=0;note<confirmed.size();++note)
      if (confirmed[note] && (!route->notes[note] || next[note])) invalid("A confirmed Note Off must remove an owned pitch");
    unsigned released=0;
    for (std::size_t note=0;note<next.size();++note) if (route->notes[note] && !next[note] && !confirmed[note]) {
      route->note_off(note);
      ++released;
    }
    route->notes=next;
    return Json{{"status",route->state},{"released",released}};
  };
  const auto token=external_token();
  task.handles.registrations.emplace(token,reg);
  reg->close=[route]{route->release();};
  *slot=route;
  return Json{{"handle",token}};
}

Json native_registration(NativeTask& task,const Json& args,const Json& meta,void* address) {
  if (task.api=="GetPeaksBitmap" || task.api=="kbd_formatKeyName") return native_peak_adapter(task,args,meta,address);
  if (task.api=="DuplicateCustomizableMenu" || task.api=="get_midi_config_var") return native_menu_adapter(task,args,meta,address);
  auto& entries=task.handles.registrations;
  auto& api=task.api;
  auto find=[&](const Json& h,const char* type) {
    if (!h.is_object() || h.size()!=1 || !h.contains("handle") || !h.at("handle").is_string()) invalid("Expected an owned registration handle");
    auto it=entries.find(h.at("handle").get<std::string>());
    if (it==entries.end() || it->second->type!=type) throw Error("INVALID_HANDLE","Foreign or stale registration handle");
    return it;
  };
  auto create=[&](const char* type) {
    if (entries.size()>=16) throw Error("HANDLE_LIMIT","Document registration limit reached");
    auto reg=std::make_shared<NativeRegistration>();
    reg->type=type;
    return reg;
  };
  auto publish=[&](std::shared_ptr<NativeRegistration> reg) {
    auto key=external_token();
    entries.emplace(key,std::move(reg));
    return Json{{"handle",key}};
  };
  task.check();
  ++task.calls;
  if (api=="ExecProcess" || api=="AddRemoveReaScript") {
    const bool process=api=="ExecProcess";
    const Json& argument=args[process ? 0 : 2];
    if (!argument.is_string()) invalid("Expected an SDK command line or script filename");
    const auto& text=argument.get_ref<const std::string&>();
    if (text.find(char(0))!=std::string::npos || text.size()>=262144) invalid("Invalid SDK text argument");
    const int timeout=process ? number(args[1],INT32_MIN,INT32_MAX) : 0;
    const int section=process ? 0 : number(args[1],INT32_MIN,INT32_MAX);
    if (!process && (!args[0].is_boolean() || !args[3].is_boolean())) invalid("Expected SDK add and commit flags");
    const char* title=process ? "Run command line" : args[0]==true ? "Add ReaScript" : "Remove ReaScript";
    const auto message=std::string(title)+"?\n\n"+argument.dump(-1,' ',true);
    auto confirm=reinterpret_cast<decltype(sdk_ShowMessageBox)>(task.host.native_function("ShowMessageBox"));
    if (task.interact([&]{return confirm(message.c_str(),"ReaWebAPI",4);})!=6)
      return process ? Json(nullptr) : Json(0);
    task.check();
    if (!process) {
      const auto fn=reinterpret_cast<decltype(sdk_AddRemoveReaScript)>(address);
      return task.interact([&]{return fn(args[0].get<bool>(),section,text.c_str(),args[3].get<bool>());});
    }
    const auto fn=reinterpret_cast<decltype(sdk_ExecProcess)>(address);
    const char* response=task.interact([&]{return fn(text.c_str(),timeout);});
    if (!response) return nullptr;
    size_t length=0;
    while (length<262144 && response[length]) ++length;
    if (length>=262144) throw Error("NATIVE_DATA_LIMIT","Process output exceeds the native result budget");
    return std::string(response,length);
  }
  if (api.compare(0,12,"GetIconTheme")==0) {
    const bool structure=api=="GetIconThemeStruct";
    if (structure && !args[0].is_null()) invalid("Expected null output placeholder");
    const bool dpi_query=api=="GetIconThemePointerForDPI";
    const int dpi=dpi_query ? number(args[1],64,1024) : 256;
    auto get=reinterpret_cast<decltype(sdk_GetIconThemeStruct)>(task.host.native_function("GetIconThemeStruct"));
    int size=0;
    auto base=static_cast<unsigned char*>(get(&size));
    auto by_dpi=dpi_query ? reinterpret_cast<decltype(sdk_GetIconThemePointerForDPI)>(address) : nullptr;
    if (by_dpi) base=static_cast<unsigned char*>(by_dpi(nullptr,dpi));
    void* entry=nullptr;
    std::string name;
    if (!structure && !(dpi_query && args[0].is_null())) {
      name=local_name(args[0]);
      entry=by_dpi ? by_dpi(name.c_str(),dpi) : reinterpret_cast<decltype(sdk_GetIconThemePointer)>(address)(name.c_str());
      if (!entry) return nullptr;
    }
    Json result;
    if (base) {
      // Cockos IconTheme's append-only prefix (reaper-oss/sws, reaper/icontheme.h).
      static const char* fields[]={"toolbar_save","toolbar_open","toolbar_revert","toolbar_new","toolbar_projectsettings","toolbar_undo","toolbar_redo"};
      auto width=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
      auto height=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
      auto pixel=reinterpret_cast<decltype(sdk_LICE_GetPixel)>(task.host.native_function("LICE_GetPixel"));
      result=entry ? Json{{"name",name},{"present",true}} : Json::object();
      for (size_t i=0;i<std::size(fields) && (i+1)*sizeof(WDL_VirtualIconButton_SkinConfig)<=static_cast<size_t>(std::max(0,size));++i) {
        auto field=base+i*sizeof(WDL_VirtualIconButton_SkinConfig);
        WDL_VirtualIconButton_SkinConfig icon{};
        std::memcpy(&icon,field,sizeof(icon));
        if (entry && entry!=field && entry!=icon.image) continue;
        Json data=nullptr;
        if (icon.image) {
          int w=width(icon.image), h=height(icon.image);
          data={{"width",w},{"height",h}};
          if (entry && w>0 && h>0 && w<=65536 && h<=65536) {
            int pw=std::min(32,w),ph=std::min(32,h);
            auto samples=Json::array();
            for (int y=0;y<ph;++y) for(int x=0;x<pw;++x) samples.push_back(pixel(icon.image,x*w/pw,y*h/ph));
            data["preview"]={{"width",pw},{"height",ph},{"pixels",std::move(samples)}};
          }
        }
        if (entry) {result["bitmap"]=std::move(data);break;}
        result[fields[i]]=std::move(data);
      }
    }
    return structure ? Json{{"returnValue",std::move(result)},{"out",{{"szOut",size}}}} : result;
  }
  if (api=="PCM_Sink_ShowConfig") {
    const auto size=number(args[1],4,native_buffer_capacity);
    const auto data=bytes(args[0],size);
    if (data.size()!=static_cast<size_t>(size)) invalid("Encoder configuration length must match cfg_sz");
    auto config=std::make_shared<std::vector<char>>(data.begin(),data.end());
    task.validate_encoder_config(*config);
    if (!task.host.own_encoder_dialog) throw Error("WINDOW_UNAVAILABLE","Host cannot manage an encoder configuration window");
    auto parent=static_cast<HWND>(args[2]=="self" ? (task.own_window ? task.own_window() : nullptr) : task.resolve(args[2],"HWND"));
    if (!parent) throw Error("WINDOW_UNAVAILABLE","No live parent window for encoder configuration");
    auto reg=create("encoder window");
    auto open=reinterpret_cast<decltype(sdk_PCM_Sink_ShowConfig)>(address);
    auto window=task.interact([&]{ return open(config->data(),size,parent); });
    if (!window) return nullptr;
    task.host.own_encoder_dialog(window,reg->read,reg->close);
    reg->close=[close=reg->close,config]{ close(); };
    task.check();
    return publish(reg);
  }
  if (api=="LICE__GetDC") {
    auto bmp=static_cast<LICE_IBitmap*>(task.resolve(args[0],"LICE_IBitmap*"));
    auto found=task.handles.resources.find(args[0]["handle"].get<std::string>());
    if (found==task.handles.resources.end()) invalid("Expected a document-owned bitmap");
    auto get=reinterpret_cast<decltype(sdk_LICE__GetDC)>(address);
    auto dc=get(bmp);
    if (!dc) return nullptr;
    auto reg=create("drawing context");
    std::weak_ptr<void> owner=found->second;
    reg->drawing_surface=[bmp,dc,get,owner]() -> void* {
      if (owner.expired() || get(bmp)!=dc) throw Error("INVALID_HANDLE","Bitmap or drawing context changed");
      return bmp;
    };
    return publish(reg);
  }
  if (api=="GetColorThemeStruct") {
    if (!args[0].is_null()) invalid("Expected null output placeholder");
    int size=0;
    auto theme=reinterpret_cast<decltype(sdk_GetColorThemeStruct)>(address)(&size);
    Json colors;
    if (theme) {
      colors=Json::object();
      auto enumerate=reinterpret_cast<decltype(sdk_EnumThemeColors)>(task.host.native_function("EnumThemeColors"));
      auto color=reinterpret_cast<decltype(sdk_GetThemeColor)>(task.host.native_function("GetThemeColor"));
      for (int i=0;i<4096;++i) {
        int type=-1;
        auto key=enumerate(i,&type,nullptr);
        if (!key) break;
        if (*key && (type&255)==0) colors[key]=color(key,0);
      }
    }
    return Json{{"returnValue",std::move(colors)},{"out",{{"szOut",size}}}};
  }
  if (api.compare(0,11,"realloc_cmd")==0) {
    if (api=="realloc_cmd_clear") { entries.erase(find(args[0],"buffer")); return nullptr; }
    auto add=reinterpret_cast<decltype(sdk_realloc_cmd_register_buf)>(task.host.native_function("realloc_cmd_register_buf"));
    auto clear=reinterpret_cast<decltype(sdk_realloc_cmd_clear)>(task.host.native_function("realloc_cmd_clear"));
    const int capacity=number(args[1],1,native_bulk_buffer_capacity);
    const bool creating=api=="realloc_cmd_register_buf";
    auto reg=creating ? create("buffer") : find(args[0],"buffer")->second;
    if (creating) {
      const auto initial=bytes(args[0],std::min(capacity,native_buffer_capacity));
      reg->buffer=std::make_shared<std::vector<char>>(capacity,0);
      std::copy(initial.begin(),initial.end(),reg->buffer->begin());
      reg->read=[buffer=reg->buffer]{
        if (buffer->size()>native_buffer_capacity) throw Error("NATIVE_BUFFER_SIZE","Read large document buffers by range");
        return Json(std::vector<unsigned char>(buffer->begin(),buffer->end()));
      };
    }
    auto& saved=*reg->buffer;
    if (static_cast<int>(saved.size())!=capacity) invalid("Buffer capacity has changed");
    int requested=creating ? capacity : number(args[2],1,native_bulk_buffer_capacity);
    std::vector<char> copy(requested,0);
    char* ptr=saved.data();
    int allocated=capacity;
    const int token=add(&ptr,&allocated);
    if (token<0) throw Error("REGISTRATION_FAILED","Host refused buffer registration");
    struct Scope { decltype(clear) release; int token; ~Scope(){ release(token); } };
    {
      Scope scope{clear,token};
      if (!creating && requested>capacity) {
        auto resize=reinterpret_cast<decltype(sdk_realloc_cmd_ptr)>(address);
        if (!resize(&ptr,&allocated,requested) || !ptr || allocated<requested) return false;
      }
      std::copy_n(saved.begin(),std::min(capacity,requested),copy.begin());
    }
    saved.swap(copy);
    return creating ? publish(reg) : Json(true);
  }
  if (api=="AddCustomizableMenu") {
    // REAPER keeps these string pointers and has no menu removal function.
    struct Menu { std::string title, section; };
    using MenuStrings = std::map<std::string,Menu>;
    static auto menus = new MenuStrings;
    auto id=task.handles.state_namespace+"_"+local_name(args[0]);
    if ((!args[1].is_null() && !args[1].is_string()) || (!args[2].is_null() && !args[2].is_string()) || !args[3].is_boolean())
      invalid("Expected an optional menu title and action section name, and a boolean");
    auto title=args[1].is_null() ? std::string{} : args[1].get<std::string>();
    auto section=args[2].is_null() ? std::string{} : args[2].get<std::string>();
    if (title.size()>256 || title.find(char(0))!=title.npos) invalid("Invalid menu title");
    if ((!args[2].is_null() && section.empty()) || section.size()>256 || section.find(char(0))!=section.npos)
      invalid("Invalid action section name");
    if (menus->count(id)) return false;
    if (menus->size()>=64) throw Error("HANDLE_LIMIT","Host menu limit reached");
    auto entry=menus->emplace(id,Menu{std::move(title),std::move(section)}).first;
    auto add=reinterpret_cast<decltype(sdk_AddCustomizableMenu)>(address);
    const bool ok=add(entry->first.c_str(),args[1].is_null()?nullptr:entry->second.title.c_str(),
                      args[2].is_null()?nullptr:entry->second.section.c_str(),args[3].get<bool>());
    if (!ok) menus->erase(entry);
    return ok;
  }
  if (api=="kbd_getCommandName") {
    const int command=number(args[0],0,0x7fffffff);
    if (!args[1].is_null()) invalid("Expected null output placeholder");
    auto section=static_cast<KbdSectionInfo*>(task.resolve(args[2],"KbdSectionInfo*"));
    auto describe=reinterpret_cast<decltype(sdk_GetActionShortcutDesc)>(task.host.native_function("GetActionShortcutDesc"));
    char output[4096]{};
    if (!describe(section,command,0,output,sizeof(output))) output[0]=0;
    output[sizeof(output)-1]=0;
    return Json{{"returnValue",nullptr},{"out",{{"s",std::string(output)}}}};
  }
  if (api=="LICE__SetFromHFont") {
    auto font=static_cast<LICE_IFont*>(task.resolve(args[0],"LICE_IFont*"));
    const auto& spec=args[1];
    if (!spec.is_object() || !spec.contains("family") || !spec["family"].is_string() || !spec.contains("height")) invalid("Expected font family and height");
    const auto family=spec["family"].get<std::string>();
    if (family.empty() || family.size()>31 || family.find(char(0))!=family.npos || (spec.contains("italic") && !spec["italic"].is_boolean())) invalid("Invalid font family or style");
    const auto flags=number(args[2],0,2047);
    if ((flags & 8) || !task.host.native_font) invalid("Unsupported font options");
    auto platform=task.host.native_font(family,number(spec["height"],1,128),number(spec.value("weight",Json(400)),100,900),spec.value("italic",false));
    if (!platform) throw Error("FONT_UNAVAILABLE","Host could not create the requested font");
    reinterpret_cast<decltype(sdk_LICE__SetFromHFont)>(address)(font,static_cast<HFONT>(platform),flags | 512);
    return nullptr;
  }
  if (api=="DockWindowAdd" || api=="DockWindowAddEx" || api=="DockWindowRemove") {
    if (!task.dock_window || args[0]!="self") invalid("Expected the document's standalone window ('self')");
    if (api=="DockWindowRemove") {
      task.interact([&]{ task.dock_window(false,{},false); });
      return nullptr;
    }
    if (!args[1].is_string() || !args[3].is_boolean()) invalid("Expected Docker title and visibility");
    const auto title=args[1].get<std::string>();
    if (title.size()>256 || title.find(char(0))!=title.npos) invalid("Invalid Docker title");
    const bool show=args[3].get<bool>();
    if (api=="DockWindowAddEx") {
      const auto ident=task.handles.state_namespace+"_"+local_name(args[2]);
      auto dock=reinterpret_cast<decltype(sdk_DockWindowAddEx)>(address);
      task.interact([&]{
        task.dock_window(true,[&](void* w){ dock(static_cast<HWND>(w),title.c_str(),ident.c_str(),show); },show);
      });
    } else {
      const auto pos=number(args[2],-1,15);
      auto dock=reinterpret_cast<decltype(sdk_DockWindowAdd)>(address);
      task.interact([&]{
        task.dock_window(true,[&](void* w){ dock(static_cast<HWND>(w),title.c_str(),pos,show); },show);
      });
    }
    return nullptr;
  }
  if (api.find("Preview")!=std::string::npos) {
    bool project_arg=api=="StartPreviewFade" || api.find("TrackPreview2")!=std::string::npos;
    auto project=static_cast<ReaProject*>(task.project);
    if (project_arg && args[0]!=0 && task.resolve(args[0],"ReaProject*")!=project) invalid("Expected current project");
    const auto& descriptor=args[project_arg?1:0];
    if (api.compare(0,4,"Play")==0) {
      auto reg=create("preview");
      if (!descriptor.is_object() || !descriptor.contains("source")) invalid("Expected a preview source");
      auto p=std::make_shared<Preview>();
      auto src=static_cast<PCM_source*>(task.resolve(descriptor["source"],"PCM_source*"));
      const auto key=descriptor["source"].at("handle").get<std::string>();
      auto it=task.handles.resources.find(key);
      const bool midi_tempo=descriptor.contains("midiTempo"),slice_tempo=descriptor.contains("sliceTempo");
      const int track_flags=api=="PlayTrackPreview2Ex" ? number(args[2],0,3) : 0;
      const double track_sync=api=="PlayTrackPreview2Ex" ? finite_range(args[3],-1,64) : 0;
      if (midi_tempo || slice_tempo) {
        const char* type=src->GetType();
        if ((midi_tempo && slice_tempo) || api!="PlayTrackPreview2Ex" || !type || !descriptor.contains("track") ||
            descriptor.value("outputChannel",Json(-1))!=-1)
          invalid("Choose one fixed preview tempo and supply a track handle to PlayTrackPreview2Ex");
        if (midi_tempo) {
          const auto entry=task.handles.objects.find(key);
          const auto parent=entry==task.handles.objects.end() ? task.handles.objects.end() : task.handles.objects.find(entry->second.parent);
          if (std::strcmp(type,"MIDI") || parent==task.handles.objects.end() || parent->second.type!="MediaItem_Take*")
            invalid("A fixed MIDI preview tempo requires a project MIDI take source");
          task.resolve(Json{{"handle",parent->first}},"MediaItem_Take*");
        } else {
          const auto* path=src->GetFileName();
          if (std::strcmp(type,"REX") || it==task.handles.resources.end() || !path || !*path)
            invalid("A fixed slice preview tempo requires an owned file-backed REX source");
        }
        double bpm=finite_range(descriptor.at(midi_tempo ? "midiTempo" : "sliceTempo"),1,2400);
        const auto destroy=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
        if (!destroy) throw Error("NATIVE_UNAVAILABLE","Host PCM source destruction is unavailable");
        auto* duplicate=src->Duplicate();
        if (!duplicate || duplicate==src) throw Error("NATIVE_RESOURCE","Host did not create an independent preview source");
        p->source=std::shared_ptr<PCM_source>(duplicate,destroy);
        src=duplicate;
        if (src->Extended(PCM_SOURCE_EXT_SETPREVIEWTEMPO,&bpm,nullptr,nullptr)<=0)
          throw Error("NATIVE_UNAVAILABLE","The preview source did not accept a fixed tempo");
        if (slice_tempo && !track_flags && track_sync==0) {
          p->slice_tempo=rex_preview_tempo(*src);
          if (std::abs(p->slice_tempo-bpm)<=1e-6)
            p->resume_track=reinterpret_cast<decltype(sdk_PlayTrackPreview2Ex)>(address);
        }
      } else if (it!=task.handles.resources.end()) p->source=it->second;
      else {
        const char* type=src->GetType();
        const char* file=src->GetFileName();
        const std::string_view format=type ? type : "";
        if (!(task.access&native_host_files) || !file || !*file ||
            (format!="WAVE" && format!="AIFF" && format!="FLAC" && format!="MP3" && format!="OGG" && format!="VORBIS"))
          invalid("Preview requires an owned source or an authorized file-backed audio source with a supported decoder");
        const auto destroy=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
        if (!destroy) throw Error("NATIVE_UNAVAILABLE","Host PCM source destruction is unavailable");
        auto* duplicate=src->Duplicate();
        if (!duplicate || duplicate==src) throw Error("NATIVE_RESOURCE","Host did not create an independent preview source");
        p->source=std::shared_ptr<PCM_source>(duplicate,destroy);
        src=duplicate;
      }
      p->project=project;
      p->track=api.find("Track")!=std::string::npos;
      p->sdk.src=src;
      p->sdk.volume=finite_range(descriptor.value("volume",Json(1)),0,64);
      p->sdk.curpos=finite_range(descriptor.value("position",Json(0)),0,std::numeric_limits<double>::max());
      p->sdk.loop=descriptor.value("loop",false);
      p->sdk.m_out_chan=p->track?-1:0;
      if (p->track) {
        const int index=number(descriptor.value("outputChannel",Json(-1)),-1,INT32_MAX);
        if (index<0) p->sdk.preview_track=task.resolve(descriptor.at("track"),"MediaTrack*");
        else {
          const auto get=reinterpret_cast<decltype(sdk_GetTrack)>(task.host.native_function("GetTrack"));
          if (descriptor.contains("track") || !get || !get(project,index)) invalid("Expected an open project track index");
          p->sdk.m_out_chan=index;
        }
      } else if (descriptor.contains("outputChannel")) {
        const int output=number(descriptor["outputChannel"],0,2047);
        const auto count=reinterpret_cast<decltype(sdk_GetNumAudioOutputs)>(task.host.native_function("GetNumAudioOutputs"));
        if (!count || (output & 1023)>=count()) invalid("Unknown preview output channel");
        p->sdk.m_out_chan=output;
      }
      p->stop=reinterpret_cast<decltype(sdk_StopPreview)>(task.host.native_function("StopPreview"));
      p->stop_track=reinterpret_cast<decltype(sdk_StopTrackPreview2)>(task.host.native_function("StopTrackPreview2"));
      p->valid=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
      auto slot=std::find(previews.begin(),previews.end(),nullptr);
      if (slot==previews.end()) throw Error("HANDLE_LIMIT","Host preview slots are occupied");
      reg->address=p.get();
      reg->read=[p]{return p->state();};
      reg->update_preview=[p](const Json& fields){return p->update(fields);};
      if (p->resume_track && p->stop_track && p->valid) {
        p->project_position=reinterpret_cast<decltype(sdk_GetPlayPosition2Ex)>(task.host.native_function("GetPlayPosition2Ex"));
        p->audible_position=reinterpret_cast<decltype(sdk_GetPlayPositionEx)>(task.host.native_function("GetPlayPositionEx"));
        p->project_state=reinterpret_cast<decltype(sdk_GetPlayStateEx)>(task.host.native_function("GetPlayStateEx"));
        p->project_rate=reinterpret_cast<decltype(sdk_Master_GetPlayRate)>(task.host.native_function("Master_GetPlayRate"));
        p->count_tempo_markers=reinterpret_cast<decltype(sdk_CountTempoTimeSigMarkers)>(task.host.native_function("CountTempoTimeSigMarkers"));
        p->get_tempo_marker=reinterpret_cast<decltype(sdk_GetTempoTimeSigMarker)>(task.host.native_function("GetTempoTimeSigMarker"));
        p->time_signature_at=reinterpret_cast<decltype(sdk_TimeMap_GetTimeSigAtTime)>(task.host.native_function("TimeMap_GetTimeSigAtTime"));
        p->project_qn=reinterpret_cast<decltype(sdk_TimeMap2_timeToQN)>(task.host.native_function("TimeMap2_timeToQN"));
        p->project_revision=reinterpret_cast<decltype(sdk_GetProjectStateChangeCount)>(task.host.native_function("GetProjectStateChangeCount"));
        p->set_project_cursor=reinterpret_cast<decltype(sdk_SetEditCurPos2)>(task.host.native_function("SetEditCurPos2"));
        p->project_length=reinterpret_cast<decltype(sdk_GetProjectLength)>(task.host.native_function("GetProjectLength"));
        reg->retime_preview=[p](const Json& tempo){return p->set_tempo(tempo);};
        reg->append_preview_tempo=[p](const Json& batch){return p->append_tempo(batch);};
        reg->seek_preview_project=[p](const Json& time){return p->seek_project(time);};
      }
      reg->close=[slot,p]{p->project_tempo_map=false; p->tempo_points.clear(); if (*slot==p && p->finish()) slot->reset();};
      int status;
      if (api=="PlayPreview") status=reinterpret_cast<decltype(sdk_PlayPreview)>(address)(&p->sdk);
      else if (api=="PlayTrackPreview") status=reinterpret_cast<decltype(sdk_PlayTrackPreview)>(address)(&p->sdk);
      else if (api=="PlayTrackPreview2") status=reinterpret_cast<decltype(sdk_PlayTrackPreview2)>(address)(project,&p->sdk);
      else if (api=="PlayPreviewEx") status=reinterpret_cast<decltype(sdk_PlayPreviewEx)>(address)(&p->sdk,number(args[1],0,3),finite_range(args[2],-1,64));
      else status=reinterpret_cast<decltype(sdk_PlayTrackPreview2Ex)>(address)(project,&p->sdk,track_flags,track_sync);
      if (status) *slot=p;
      return Json{{"returnValue",status},{"out",{{"preview",status ? publish(reg) : Json(nullptr)}}}};
    }
    auto it=find(descriptor,"preview");
    auto p=static_cast<Preview*>(it->second->address);
    if (api=="StartPreviewFade" && p->parked) return 0;
    if (api=="StartPreviewFade")
      return reinterpret_cast<decltype(sdk_StartPreviewFade)>(address)(project,&p->sdk,finite_range(args[2],0,60),number(args[3],1,2));
    if (p->track!=(api!="StopPreview")) invalid("Wrong preview stop API");
    int result=api=="StopTrackPreview" && !p->parked ? reinterpret_cast<decltype(sdk_StopTrackPreview)>(address)(&p->sdk) : p->finish();
    if (result) {
      it->second->close={};
      for (auto& slot:previews) if (slot.get()==p) {slot.reset();break;}
      entries.erase(it);
    }
    return result;
  }
  if (api=="plugin_register") {
    const auto registration=reinterpret_cast<decltype(sdk_plugin_register)>(address);
    if (args[0]=="csurf_inst") {
      if (args[1]!="stats") invalid("Expected the native control-surface statistics mode");
      auto reg=create("control-surface");
      auto surface=std::make_shared<ControlSurfaceStats>();
      auto* instance=static_cast<IReaperControlSurface*>(surface.get());
      reg->read=[surface]{return surface->read();};
      reg->close=[surface,instance,registration,reg_ptr=reg.get()] {
        if (reg_ptr->address) registration("-csurf_inst",instance);
      };
      auto token=publish(reg);
      if (registration("csurf_inst",instance)) {
        reg->address=instance;
        return token;
      }
      entries.erase(token.at("handle").get_ref<const std::string&>());
      return nullptr;
    }
    if (args[0]=="-csurf_inst") {
      const auto entry=find(args[1],"control-surface");
      const auto result=registration("-csurf_inst",entry->second->address);
      entry->second->address=nullptr;
      entries.erase(entry);
      return result;
    }
    const bool create_id=args[0]=="command_id";
    if (!create_id && args[0]!="command_id_lookup") invalid("Unsupported native registration type");
    auto name=local_name(args[1]);
    if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")!=name.npos) invalid("Expected an alphanumeric action name");
    if (create_id) {
      static std::set<std::string> reserved;
      name=task.handles.state_namespace+name;
      name.erase(std::remove(name.begin(),name.end(),'_'),name.end());
      if (!reserved.count(name) && reserved.size()>=256) throw Error("HANDLE_LIMIT","Host action ID limit reached");
      reserved.insert(name);
    }
    return registration(create_id?"command_id":"command_id_lookup",name.data());
  }
  if (api=="Audio_RegHardwareHook") {
    auto fn=reinterpret_cast<decltype(sdk_Audio_RegHardwareHook)>(address);
    if (!args[0].is_boolean()) invalid("Expected add flag");
    if (args[0]==false) {
      auto it=find(args[1],"audio");
      auto slot=static_cast<AudioSlot*>(it->second->address);
      const int result=fn(false,&slot->hook);
      if (result>0) { slot->used=false; it->second->close={}; entries.erase(it); }
      return Json{{"returnValue",result},{"out",{{"reg",nullptr}}}};
    }
    if (args[1]!="stats") invalid("Expected the native stats callback");
    auto reg=create("audio");
    auto slot=std::find_if(audio_slots.begin(),audio_slots.end(),[](const auto& s){return !s.used;});
    if (slot==audio_slots.end()) throw Error("HANDLE_LIMIT","No free audio hook slots");
    slot->hook={audio_block,&*slot,nullptr,0,0,nullptr};
    slot->blocks=0; slot->frames=0; slot->rate=0;
    reg->address=&*slot;
    reg->read=[slot]{ return Json{{"blocks",slot->blocks.load()},{"frames",slot->frames.load()},{"sampleRate",slot->rate.load()}}; };
    reg->close=[slot,fn]{ if (slot->used && fn(false,&slot->hook)>0) slot->used=false; };
    const int result=fn(true,&slot->hook);
    slot->used=result>0;
    return Json{{"returnValue",result},{"out",{{"reg",slot->used ? publish(reg) : Json(nullptr)}}}};
  }
  if (api=="CreateLocalOscHandler") {
    if (!args[0].is_null() || args[1]!="queue") invalid("Expected null and the native queue callback");
    auto reg=create("osc");
    auto queue=std::make_shared<OscQueue>();
    reg->read=[queue]{return queue->drain();};
    auto destroy=reinterpret_cast<decltype(sdk_DestroyLocalOscHandler)>(task.host.native_function("DestroyLocalOscHandler"));
    auto raw=reg.get();
    reg->close=[raw,queue,destroy]{if (raw->address) destroy(raw->address);};
    auto fn=reinterpret_cast<decltype(sdk_CreateLocalOscHandler)>(address);
    reg->address=fn(queue.get(),reinterpret_cast<void*>(&OscQueue::receive));
    return reg->address ? publish(reg) : Json(nullptr);
  }
  if (api=="DestroyLocalOscHandler") { entries.erase(find(args[0],"osc")); return nullptr; }
  if (api=="SendLocalOscMessage") {
    auto it=find(args[0],"osc");
    auto packet=bytes(args[1],1024);
    if (number(args[2],0,1024)!=static_cast<int>(packet.size()) || !osc_packet(packet.data(),packet.size())) invalid("Invalid OSC packet");
    reinterpret_cast<decltype(sdk_SendLocalOscMessage)>(address)(it->second->address,reinterpret_cast<const char*>(packet.data()),static_cast<int>(packet.size()));
    return nullptr;
  }
  if (api=="screenset_registerNew" || api=="screenset_register") {
    auto reg=create("screenset");
    auto state=std::make_shared<Screenset>();
    reg->name=local_name(args[0]);
    state->id=task.handles.state_namespace+"_"+reg->name;
    if (active_screensets.count(state->id)) throw Error("REGISTRATION_BUSY","Screenset name already in use");
    if (args[1]!="state") invalid("Expected the native state callback");
    state->state=bytes(args[2],4096);
    state->state.reserve(4096);
    reg->read=[state]{return Json(state->state);};
    auto remove=reinterpret_cast<decltype(sdk_screenset_unregisterByParam)>(task.host.native_function("screenset_unregisterByParam"));
    reg->close=[state,remove]{ if (active_screensets.erase(state->id)) remove(state.get()); };
    reg->address=state.get();
    active_screensets.insert(state->id);
    auto install=api=="screenset_registerNew" ? address : task.host.native_function("screenset_registerNew");
    reinterpret_cast<decltype(sdk_screenset_registerNew)>(install)(state->id.data(),Screenset::callback,state.get());
    return Json{{"returnValue",nullptr},{"out",{{"param",publish(reg)}}}};
  }
  if (api=="screenset_unregisterByParam") { entries.erase(find(args[0],"screenset")); return nullptr; }
  if (api=="screenset_unregister") {
    const auto name=local_name(args[0]);
    auto it=std::find_if(entries.begin(),entries.end(),[&](const auto& item){return item.second->type=="screenset" && item.second->name==name;});
    if (it==entries.end()) throw Error("INVALID_HANDLE","No owned screenset with this name");
    auto state=static_cast<Screenset*>(it->second->address);
    reinterpret_cast<decltype(sdk_screenset_unregister)>(address)(state->id.data());
    active_screensets.erase(state->id);
    it->second->close={}; entries.erase(it);
    return nullptr;
  }
  if (api=="PromptForAction") {
    const int mode=number(args[0],-1,1), cmd=number(args[1],0,INT32_MAX), section=number(args[2],0,INT32_MAX);
    const auto key="action-prompt";
    auto fn=reinterpret_cast<decltype(sdk_PromptForAction)>(address);
    if (mode==1) {
      if (!action_prompt.expired()) throw Error("REGISTRATION_BUSY","Action prompt already in use");
      auto reg=create("action prompt");
      reg->close=[fn,section]{fn(-1,0,section);};
      entries.emplace(key,reg); action_prompt=reg;
    } else if (!entries.count(key)) throw Error("INVALID_HANDLE","No owned action prompt");
    const int result=task.interact([&]{return fn(mode,cmd,section);});
    if (mode==-1) {entries.at(key)->close={}; entries.erase(key);}
    return result;
  }
  throw Error("UNKNOWN_API","Unknown native registration");
}
}
