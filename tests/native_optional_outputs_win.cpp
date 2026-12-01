#include <reaper_plugin.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>

namespace {
reaper_plugin_info_t* host = nullptr;
std::filesystem::path app;
std::string previous;
bool context_registered = false;

project_config_extension_t context_probe{
  [](const char*, ProjectStateContext*, bool, project_config_extension_t*) { return false; },
  [](ProjectStateContext*, bool undo, project_config_extension_t*) {
    if (undo) return;
    const auto current = reinterpret_cast<ReaProject*(*)()>(host->GetFunc("GetCurrentProjectInLoadSave"));
    if (!current) return;
    std::ifstream request(app / "sdk-332-context.txt");
    std::string tag;
    if (!std::getline(request, tag) || tag.empty()) return;
    std::ofstream result(app / "sdk-332-context-observed.txt", std::ios::trunc);
    result << tag << ' ' << (current() != nullptr) << '\n';
  },
  nullptr,
  nullptr
};

void poll() {
  std::ifstream request(app / "sdk-observe-window.txt");
  std::string tag;
  if (!std::getline(request, tag) || tag==previous) return;
  if (tag.rfind("probe-take-fx-envelope ", 0) == 0) {
    auto track = reinterpret_cast<MediaTrack*(*)(ReaProject*,int)>(host->GetFunc("GetTrack"));
    auto item = reinterpret_cast<MediaItem*(*)(MediaTrack*,int)>(host->GetFunc("GetTrackMediaItem"));
    auto take = reinterpret_cast<MediaItem_Take*(*)(MediaItem*)>(host->GetFunc("GetActiveTake"));
    auto envelope = reinterpret_cast<TrackEnvelope*(*)(MediaItem_Take*,int,int,bool)>(host->GetFunc("TakeFX_GetEnvelope"));
    auto name = reinterpret_cast<bool(*)(TrackEnvelope*,char*,int)>(host->GetFunc("GetEnvelopeName"));
    auto by_name = reinterpret_cast<TrackEnvelope*(*)(MediaItem_Take*,const char*)>(host->GetFunc("GetTakeEnvelopeByName"));
    if (!track || !item || !take || !envelope || !name || !by_name) return;
    auto first = track(nullptr,0);
    auto first_item = first ? item(first,0) : nullptr;
    auto first_take = first_item ? take(first_item) : nullptr;
    auto fx = first_take ? envelope(first_take,0,0,false) : nullptr;
    char label[256]{};
    if (!fx || !name(fx,label,sizeof(label))) return;
    auto found = by_name(first_take,label);
    std::ofstream result(app / "sdk-window-events.txt", std::ios::binary | std::ios::trunc);
    if (!result) return;
    previous=tag;
    result << tag << "\n0 0 0\n" << (found ? (found==fx ? 1 : -1) : 0) << '\n';
    return;
  }
  if (tag.rfind("probe-audio-latency ", 0) == 0) {
    auto samples = reinterpret_cast<void(*)(int*,int*)>(host->GetFunc("GetInputOutputLatency"));
    auto seconds = reinterpret_cast<double(*)()>(host->GetFunc("GetOutputLatency"));
    if (!samples || !seconds) return;
    std::ofstream result(app / "sdk-window-events.txt", std::ios::binary | std::ios::trunc);
    if (!result) return;
    previous=tag;
    int input=0,output=0;
    samples(&input,&output);
    result << tag << "\n0 0 0\n" << input << ' ' << output << ' ' << std::setprecision(17) << seconds() << '\n';
    return;
  }
  if (tag.rfind("probe-optional-time-map ", 0) != 0) return;
  auto enumerate=reinterpret_cast<ReaProject*(*)(int,char*,int)>(host->GetFunc("EnumProjects"));
  auto beats=reinterpret_cast<double(*)(ReaProject*,double,int*,int*,double*,int*)>(host->GetFunc("TimeMap2_timeToBeats"));
  auto measures=reinterpret_cast<int(*)(ReaProject*,double,double*,double*)>(host->GetFunc("TimeMap_QNToMeasures"));
  if (!enumerate || !beats || !measures) return;
  auto project=enumerate(-1,nullptr,0);
  if (!project) return;
  std::ofstream result(app / "sdk-window-events.txt", std::ios::binary | std::ios::trunc);
  if (!result) return;
  previous=tag;
  result << tag << "\n0 0 0\n" << std::setprecision(17);
  int measure=0,cml=0,denom=0;
  double full=0,start=0,end=0;
  result << beats(project,.75,&measure,&cml,&full,&denom) << ' '
         << beats(project,.75,nullptr,nullptr,nullptr,nullptr) << ' '
         << beats(project,.75,&measure,nullptr,&full,nullptr) << ' '
         << measures(project,1.25,&start,&end) << ' '
         << measures(project,1.25,nullptr,nullptr) << ' '
         << measures(project,1.25,&start,nullptr) << '\n';
}
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* info) {
  if (!info) {
    if (host) {
      if (context_registered) host->Register("-projectconfig",&context_probe);
      host->Register("-timer",reinterpret_cast<void*>(&poll));
    }
    return 0;
  }
  if (info->caller_version!=REAPER_PLUGIN_VERSION || !info->GetFunc || !info->Register) return 0;
  auto resource=reinterpret_cast<const char*(*)()>(info->GetFunc("GetResourcePath"));
  if (!resource || !resource()) return 0;
  app=std::filesystem::u8path(resource())/"App";
  host=info;
  if (!info->Register("timer",reinterpret_cast<void*>(&poll))) return 0;
  if (std::filesystem::exists(app / "sdk-332-context.txt"))
    context_registered = info->Register("projectconfig",&context_probe)!=0;
  return 1;
}
