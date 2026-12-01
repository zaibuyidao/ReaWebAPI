#include <reaper_plugin.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>

namespace {
reaper_plugin_info_t* host = nullptr;
std::filesystem::path app;
std::string previous;

void poll() {
  std::ifstream request(app / "sdk-observe-window.txt");
  std::string tag;
  if (!std::getline(request, tag) || tag.rfind("probe-optional-time-map ", 0) != 0 || tag==previous) return;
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
    if (host) host->Register("-timer",reinterpret_cast<void*>(&poll));
    return 0;
  }
  if (info->caller_version!=REAPER_PLUGIN_VERSION || !info->GetFunc || !info->Register) return 0;
  auto resource=reinterpret_cast<const char*(*)()>(info->GetFunc("GetResourcePath"));
  if (!resource || !resource()) return 0;
  app=std::filesystem::u8path(resource())/"App";
  host=info;
  return info->Register("timer",reinterpret_cast<void*>(&poll))!=0;
}
