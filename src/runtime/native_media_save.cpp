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
#include "runtime/external_settings.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>
#include <set>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace reaweb {
namespace {
constexpr std::size_t source_limit=256;
#ifdef _WIN32
using FileIdentity=FILE_ID_INFO;
#else
using FileIdentity=std::pair<dev_t,ino_t>;
#endif

struct MediaFile {
  fs::path source, copy;
  std::uintmax_t size;
  fs::file_time_type stamp;
  std::optional<FileIdentity> identity;
};

struct Relink {
  MediaItem_Take* take;
  PCM_source* previous;
  std::size_t file;
  PCM_source* current=nullptr;
};

bool plain_file(PCM_source* source) {
  if (!source || source->GetSource()) return false;
  const char* type=source->GetType();
  if (!type) return false;
  const std::string_view format=type;
  return format=="WAVE" || format=="AIFF" || format=="FLAC" || format=="MP3" || format=="OGG" || format=="VORBIS";
}

PCM_source* media_leaf(PCM_source* source) {
  if (plain_file(source)) return source;
  if (!source || !source->GetType() || std::string_view(source->GetType())!="SECTION") return nullptr;
  auto* child=source->GetSource();
  return plain_file(child) ? child : nullptr;
}

#ifdef _WIN32
std::optional<FileIdentity> file_identity(const fs::path& path) {
  const auto handle=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if (handle==INVALID_HANDLE_VALUE) return {};
  FILE_ID_INFO info{};
  const bool valid=GetFileInformationByHandleEx(handle,FileIdInfo,&info,sizeof(info))!=FALSE;
  CloseHandle(handle);
  return valid ? std::optional<FILE_ID_INFO>(info) : std::nullopt;
}

bool same_identity(const FILE_ID_INFO& a,const FILE_ID_INFO& b) {
  return a.VolumeSerialNumber==b.VolumeSerialNumber && !std::memcmp(&a.FileId,&b.FileId,sizeof(a.FileId));
}
#else
std::optional<FileIdentity> file_identity(const fs::path& path) {
  struct stat info{};
  if (::lstat(path.c_str(),&info) || !S_ISREG(info.st_mode)) return {};
  return FileIdentity{info.st_dev,info.st_ino};
}
bool same_identity(const FileIdentity& a,const FileIdentity& b) { return a==b; }
#endif

bool original_unchanged(const MediaFile& file) {
  std::error_code error;
  if (fs::symlink_status(file.source,error).type()!=fs::file_type::regular || error) return false;
  if (file.identity) {
    const auto current=file_identity(file.source);
    if (!current || !same_identity(*current,*file.identity)) return false;
  }
  return fs::file_size(file.source,error)==file.size && !error &&
    fs::last_write_time(file.source,error)==file.stamp && !error;
}

bool same_bytes(const MediaFile& file) {
  std::ifstream source(file.source,std::ios::binary), copy(file.copy,std::ios::binary);
  if (!source || !copy) return false;
  std::array<char,65536> original{}, saved{};
  while (source.read(original.data(),original.size()) || source.gcount()) {
    copy.read(saved.data(),source.gcount());
    if (copy.gcount()!=source.gcount() || std::memcmp(original.data(),saved.data(),source.gcount())) return false;
  }
  return source.eof() && !source.bad() && copy.peek()==std::char_traits<char>::eof() && copy.eof() && !copy.bad();
}

bool remove_original(const MediaFile& file,std::error_code& error) {
#ifdef _WIN32
  error.clear();
  const auto handle=CreateFileW(file.source.c_str(),DELETE|FILE_READ_ATTRIBUTES,
    FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if (handle==INVALID_HANDLE_VALUE) {
    error.assign(static_cast<int>(GetLastError()),std::system_category());
    return false;
  }
  FILE_ID_INFO identity{};
  FILE_STANDARD_INFO status{};
  FILE_DISPOSITION_INFO disposition{TRUE};
  const bool eligible=file.identity && GetFileInformationByHandleEx(handle,FileIdInfo,&identity,sizeof(identity)) &&
    same_identity(*file.identity,identity) && GetFileInformationByHandleEx(handle,FileStandardInfo,&status,sizeof(status)) &&
    !status.Directory && status.NumberOfLinks==1 && static_cast<std::uintmax_t>(status.EndOfFile.QuadPart)==file.size;
  const bool removed=eligible && SetFileInformationByHandle(handle,FileDispositionInfo,&disposition,sizeof(disposition));
  if (eligible && !removed) error.assign(static_cast<int>(GetLastError()),std::system_category());
  CloseHandle(handle);
  return removed;
#else
  return fs::remove(file.source,error) && !error;
#endif
}

bool verified_rpp(const fs::path& path,const std::vector<MediaFile>& files,bool move,bool require_copies=true) {
  std::ifstream stream(path,std::ios::binary);
  std::string line;
  if (!std::getline(stream,line) || line.find("<REAPER_PROJECT")==line.npos) return false;
  std::set<fs::path> pending, originals;
  for (const auto& file:files) {
    if (require_copies) pending.insert(fs::canonical(file.copy));
    if (move) originals.insert(file.source);
  }
  while ((move || !pending.empty()) && std::getline(stream,line)) {
    const auto start=line.find_first_not_of(" \t");
    if (start==line.npos || line.compare(start,5,"FILE ")) continue;
    auto begin=line.find_first_not_of(" \t",start+5);
    if (begin==line.npos) continue;
    const bool quoted=line[begin]=='"' || line[begin]=='\'' || line[begin]=='`';
    const auto end=quoted ? line.find(line[begin],begin+1) : line.find_first_of(" \t\r",begin);
    if (quoted) ++begin;
    if (end==line.npos && quoted) continue;
    auto media=fs::u8path(line.substr(begin,end==line.npos ? end : end-begin));
    if (!media.is_absolute()) media=path.parent_path()/media;
    std::error_code error;
    auto resolved=fs::canonical(media,error);
    if (!error) {
      if (originals.count(resolved)) return false;
      pending.erase(resolved);
    }
  }
  return pending.empty();
}

struct MediaProjectApi {
  decltype(sdk_EnumProjects) enumerate;
  decltype(sdk_CountMediaItems) count_items;
  decltype(sdk_GetMediaItem) get_item;
  decltype(sdk_CountTakes) count_takes;
  decltype(sdk_GetTake) get_take;
  decltype(sdk_GetMediaItemTake_Source) get_source;

  template<class F> bool scan(NativeTask& task,const std::map<fs::path,std::size_t>& index,F&& visit) const {
    for (int tab=0;;++tab) {
      const auto current=enumerate(tab,nullptr,0);
      if (!current) return true;
      for (int i=0,n=count_items(current);i<n;++i) {
        task.check();
        const auto item=get_item(current,i);
        if (!item) continue;
        for (int j=0,m=count_takes(item);j<m;++j) {
          const auto take=get_take(item,j);
          const auto root=take ? get_source(take) : nullptr;
          unsigned depth=0;
          auto visited=index.end();
          for (auto src=root;src;src=src->GetSource()) {
            if (++depth>16) throw Error("NATIVE_UNAVAILABLE","A media source chain cannot be verified");
            const char* name=src->GetFileName();
            if (!name || !*name) continue;
            std::error_code path_error;
            const auto file=task.interact([&] { return fs::canonical(fs::u8path(name),path_error); });
            const auto selected=path_error ? index.end() : index.find(file);
            if (selected!=index.end() && selected!=visited) {
              if (!visit(current,take,root,src,selected->second)) return false;
              visited=selected;
            }
          }
        }
      }
    }
  }
};

bool remove_verified(NativeTask& task,const MediaFile& file,std::error_code& error) {
  error.clear();
  return task.interact([&] {
    std::error_code ec;
    return original_unchanged(file) && fs::hard_link_count(file.source,ec)==1 && !ec &&
      same_bytes(file) && original_unchanged(file) && remove_original(file,error);
  });
}

bool backups_clear(const fs::path& saved,const std::vector<MediaFile>& files) {
  const auto stem=saved.stem().u8string();
  for (const auto& entry:fs::directory_iterator(saved.parent_path())) {
    const auto name=entry.path().filename().u8string();
    if (name==stem+".rpp-undo") return false;
    if (entry.path().extension()==".rpp-bak" &&
        (name==stem+".rpp-bak" || name.rfind(stem+"-",0)==0 || name.rfind(stem+"_",0)==0) &&
        (!entry.is_regular_file() || !verified_rpp(entry.path(),files,true,false))) return false;
  }
  return true;
}
}

Json save_project_media(NativeTask& task,const fs::path& destination,const Json& media,void* save_address) {
  const auto invalid=[](const char* message) { throw Error("INVALID_ARGUMENT",message); };
  if (!(task.access&native_host_files)) throw Error("PERMISSION_DENIED","Relocating media requires host file access");
  if (!media.is_object() || !media.contains("mode") || !media.contains("takes") ||
      (media["mode"]!="copy" && media["mode"]!="move") || !media["takes"].is_array() ||
      media["takes"].empty() || media["takes"].size()>source_limit)
    invalid("Expected copy or move and 1 to 256 file-backed take handles");
  const bool move=media["mode"]=="move";
  const bool has_cache_option=media.contains("releaseCachedFiles");
  if (media.size()!=(move ? (has_cache_option ? 4 : 3) : 2) || (move && media.value("exclusive",Json())!=true))
    invalid("Moving media requires an explicit exclusive ownership declaration");
  if (has_cache_option && (!move || !media.at("releaseCachedFiles").is_boolean()))
    invalid("releaseCachedFiles must be a boolean on a move request");
  const bool release_cached=media.value("releaseCachedFiles",false);
  if (release_cached && !(task.access&512))
    throw Error("PERMISSION_DENIED","Releasing cached files requires shared host configuration access");
  std::error_code error;
  if (fs::symlink_status(destination,error).type()!=fs::file_type::not_found || destination.extension()!=".rpp")
    invalid("Choose a new .rpp file for media relocation");
  const auto load=[&](auto prototype,const char* name) {
    auto fn=reinterpret_cast<decltype(prototype)>(task.host.native_function(name));
    if (!fn) throw Error("NATIVE_UNAVAILABLE",std::string("Required SDK function unavailable: ")+name);
    return fn;
  };
#define MEDIA_SDK(name) load(decltype(sdk_##name){},#name)
  const auto project=static_cast<ReaProject*>(task.project);
  const auto enumerate=MEDIA_SDK(EnumProjects);
  const auto count_items=MEDIA_SDK(CountMediaItems);
  const auto get_item=MEDIA_SDK(GetMediaItem);
  const auto count_takes=MEDIA_SDK(CountTakes);
  const auto get_take=MEDIA_SDK(GetTake);
  const auto get_source=MEDIA_SDK(GetMediaItemTake_Source);
  const auto set_take=MEDIA_SDK(GetSetMediaItemTakeInfo);
  const auto destroy=MEDIA_SDK(PCM_Source_Destroy);
  const auto validate=MEDIA_SDK(ValidatePtr2);
  const auto section=reinterpret_cast<decltype(sdk_PCM_Source_GetSectionInfo)>(task.host.native_function("PCM_Source_GetSectionInfo"));
  const auto undo=move ? MEDIA_SDK(Undo_CanUndo2) : nullptr;
  const auto redo=move ? MEDIA_SDK(Undo_CanRedo2) : nullptr;
#ifdef _WIN32
  const auto reduce=release_cached ? MEDIA_SDK(reduce_open_files) : nullptr;
#endif
#undef MEDIA_SDK
  const auto save=reinterpret_cast<decltype(sdk_Main_SaveProjectEx)>(save_address);
  const MediaProjectApi projects{enumerate,count_items,get_item,count_takes,get_take,get_source};
  const auto history_empty=[project,undo,redo] {
    const auto before=undo(project);
    if (before && *before) return false;
    const auto after=redo(project);
    return !after || !*after;
  };
  if (move) {
    if (std::count_if(task.handles.registrations.begin(),task.handles.registrations.end(),[](const auto& entry) {
          return bool(entry.second->retry_media_move);
        })>=32) throw Error("HANDLE_LIMIT","Release finished media move handles before starting another move");
    std::array<char,32768> current{};
    if (enumerate(-1,current.data(),static_cast<int>(current.size()))!=project || current[0])
      invalid("Moving media requires a project that has not been saved");
    if (!history_empty()) invalid("Moving media requires empty project Undo and Redo history");
  }
  std::vector<MediaFile> files;
  std::map<fs::path,std::size_t> index;
  for (const auto& handle:media.at("takes")) {
    task.check();
    const auto take=static_cast<MediaItem_Take*>(task.resolve(handle,"MediaItem_Take*"));
    const auto source=media_leaf(get_source(take));
    if (!source || !source->GetFileName() || !*source->GetFileName())
      invalid("Expected a supported WAVE, AIFF, FLAC, MP3 or Ogg Vorbis source or a single SECTION wrapper");
    const auto path=fs::u8path(source->GetFileName());
    task.interact([&] {
      if (!path.is_absolute() || fs::symlink_status(path).type()!=fs::file_type::regular)
        invalid("Expected an absolute regular media file");
      const auto file=fs::canonical(path);
      if (index.count(file)) return;
      if (move) {
        const auto relative=file.lexically_relative(fs::canonical(task.handles.app_root));
        if (relative.empty() || relative.is_absolute() || *relative.begin()==".." || fs::hard_link_count(file)!=1)
          invalid("Move sources must be exclusive regular files inside the app directory");
      }
      MediaFile entry{file,{},fs::file_size(file),fs::last_write_time(file)};
      if (move) {
        entry.identity=file_identity(file);
        if (!entry.identity) invalid("The identity of a move source could not be verified");
      }
      index.emplace(file,files.size());
      files.push_back(std::move(entry));
    });
  }

  std::vector<Relink> changes;
  std::set<PCM_source*> selected_sources, foreign_sources;
  const auto scan_originals=[&](auto&& visit) {
    return projects.scan(task,index,visit);
  };
  scan_originals([&](ReaProject* current,MediaItem_Take* take,PCM_source* root,PCM_source* src,std::size_t file) {
    if (current!=project) {
      if (move) throw Error("RESOURCE_BUSY","Another open project references a move source");
      foreign_sources.insert(src);
      foreign_sources.insert(root);
      if (auto* leaf=media_leaf(root)) foreign_sources.insert(leaf);
    } else {
      auto* leaf=media_leaf(root);
      if (!leaf || !leaf->GetFileName() ||
          task.interact([&] { return fs::canonical(fs::u8path(leaf->GetFileName())); })!=files[file].source ||
          !selected_sources.insert(root).second || (root!=leaf && !selected_sources.insert(leaf).second))
        throw Error("RESOURCE_BUSY","A selected file has an unsupported wrapper or shared source objects");
      changes.push_back({take,root,file});
      if (changes.size()>4096) throw Error("HANDLE_LIMIT","Too many media references to relocate");
    }
    return true;
  });
  if (changes.empty()) invalid("No project media matches the selection");
  for (auto src:foreign_sources)
    if (selected_sources.count(src)) throw Error("RESOURCE_BUSY","Another project shares a selected PCM source");

  const auto directory=destination.parent_path()/fs::u8path(destination.stem().u8string()+" Media");
  if (!task.interact([&] { return fs::create_directory(directory,error); }) || error)
    throw Error("FILE_IO","Could not create a new media directory");
  bool saving=false;
  try {
    for (std::size_t i=0;i<files.size();++i) {
      task.check();
      auto& file=files[i];
      file.copy=directory/fs::u8path(std::to_string(i+1)+"-"+file.source.filename().u8string());
      task.interact([&] {
        if (!fs::copy_file(file.source,file.copy,error) || error)
          throw Error("FILE_IO","Could not copy the selected media file");
        if (!original_unchanged(file)) throw Error("FILE_IO","A media file changed while it was being copied");
      });
    }
    if (task.prepare_midi_save) task.prepare_midi_save();
    else task.handles.release_midi_for_save(project);
    for (auto& change:changes) {
      task.check();
      if (!validate(project,change.take,"MediaItem_Take*") || get_source(change.take)!=change.previous)
        throw Error("INVALID_HANDLE","A selected take changed before media relinking");
      // Opening a decoder and verifying its backing file can block on a mounted volume.
      task.interact([&] {
        std::unique_ptr<PCM_source,decltype(destroy)> replacement(change.previous->Duplicate(),destroy);
        if (!replacement || replacement.get()==change.previous) {
          if (replacement.get()==change.previous) replacement.release();
          throw Error("NATIVE_UNAVAILABLE","The media source could not be duplicated");
        }
        const auto& copy=files[change.file].copy;
        const auto original_leaf=media_leaf(change.previous);
        const auto replacement_leaf=media_leaf(replacement.get());
        if (!original_leaf || !replacement_leaf || replacement_leaf==original_leaf)
          throw Error("NATIVE_UNAVAILABLE","The copied source has no independent file decoder");
        if (!replacement_leaf->SetFileName(copy.u8string().c_str()) || !replacement->IsAvailable() ||
            !replacement_leaf->GetFileName() || fs::canonical(fs::u8path(replacement_leaf->GetFileName()))!=fs::canonical(copy) ||
            replacement->GetLength()!=change.previous->GetLength() ||
            replacement->GetNumChannels()!=change.previous->GetNumChannels() ||
            replacement->GetSampleRate()!=change.previous->GetSampleRate())
          throw Error("NATIVE_RESULT","The copied PCM source does not match its original format");
        if (original_leaf!=change.previous) {
          double begin=0,length=0,new_begin=0,new_length=0;
          bool reverse=false,new_reverse=false;
          if (!section || !section(change.previous,&begin,&length,&reverse) ||
              !section(replacement.get(),&new_begin,&new_length,&new_reverse) ||
              begin!=new_begin || length!=new_length || reverse!=new_reverse)
            throw Error("NATIVE_RESULT","The copied SECTION source does not preserve its bounds");
        }
        set_take(change.take,"P_SOURCE",replacement.get());
        if (get_source(change.take)!=replacement.get()) throw Error("NATIVE_RESULT","The host did not relink the media take");
        change.current=replacement.release();
      });
    }
    task.check();
    saving=true;
    const bool verified=task.interact([&] {
      save(project,destination.u8string().c_str(),8);
      for (auto& change:changes) {
        if (move) change.previous->SetAvailable(false);
        destroy(change.previous);
        change.previous=nullptr;
      }
      return verified_rpp(destination,files,move);
    });
    if (!verified) throw Error("NATIVE_RESULT","Could not verify saved media references. Copies and originals were kept");
  } catch (...) {
    if (!saving) {
      bool restored=true;
      for (auto& change:changes) if (change.current) {
        if (validate(project,change.take,"MediaItem_Take*") && get_source(change.take)==change.current) {
          set_take(change.take,"P_SOURCE",change.previous);
          if (get_source(change.take)==change.previous) { destroy(change.current); continue; }
        }
        restored=false;
      }
      if (restored) {
        for (const auto& file:files) if (!file.copy.empty()) fs::remove(file.copy,error);
        fs::remove(directory,error);
      }
    }
    throw;
  }
  Json result{{"files",Json::array()},{"removed",Json::array()},{"retained",Json::array()}};
  std::vector<MediaFile> retained;
  bool can_remove=move && history_empty();
#ifdef _WIN32
  bool released_cache=false;
#endif
  for (const auto& file:files) {
    result["files"].push_back(file.copy.u8string());
    if (move) {
      task.check();
      bool removed=can_remove && remove_verified(task,file,error);
#ifdef _WIN32
      if (!removed && can_remove && reduce && !released_cache && error.value()==ERROR_SHARING_VIOLATION) {
        released_cache=true;
        task.interact([&] { reduce(2); });
        task.check();
        can_remove=enumerate(-1,nullptr,0)==project && history_empty() &&
          std::all_of(changes.begin(),changes.end(),[&](const auto& change) {
            return validate(project,change.take,"MediaItem_Take*") && get_source(change.take)==change.current;
          }) && scan_originals([](auto...) { return false; }) &&
          task.interact([&] { return verified_rpp(destination,files,true); });
        removed=can_remove && remove_verified(task,file,error);
      }
#endif
      result[removed ? "removed" : "retained"].push_back(file.source.u8string());
      if (!removed) retained.push_back(file);
    }
  }
  if (!retained.empty()) {
    const auto token=external_token();
    const auto snapshot=task.interact([&] {
      const auto saved=fs::canonical(destination);
      return MediaFile{saved,{},fs::file_size(saved),fs::last_write_time(saved),file_identity(saved)};
    });
    const auto generation=task.host.project_generation ? task.host.project_generation() : 0;
    if (!snapshot.identity) return result;
    auto registration=std::make_shared<NativeRegistration>();
    registration->type="media move";
    registration->retry_media_move=[project,projects,generation,snapshot,history_empty,files=std::move(retained)](NativeTask& current) mutable {
      constexpr int permissions=native_host_files|1024|16|2;
      if ((current.access&permissions)!=permissions) throw Error("PERMISSION_DENIED","Retrying a move requires project I/O, file, write and host UI access");
      std::array<char,32768> live{};
      if (current.project!=project || (current.host.project_generation && current.host.project_generation()!=generation) ||
          projects.enumerate(-1,live.data(),static_cast<int>(live.size()))!=project)
        throw Error("INVALID_HANDLE","Media move belongs to another project session");
      Json outcome{{"removed",Json::array()},{"retained",Json::array()}};
      if (files.empty()) return outcome;
      std::error_code error;
      std::map<fs::path,std::size_t> originals;
      for (std::size_t i=0;i<files.size();++i) originals.emplace(files[i].source,i);
      const auto active=fs::canonical(fs::u8path(live.data()),error);
      const bool verified=!error && active==snapshot.source && history_empty() && original_unchanged(snapshot) &&
        projects.scan(current,originals,[](auto...) { return false; }) &&
        current.interact([&] { return verified_rpp(snapshot.source,files,true) && backups_clear(snapshot.source,files); });
      auto entry=files.begin();
      while (entry!=files.end()) {
        current.check();
        const bool removed=verified && remove_verified(current,*entry,error);
        outcome[removed ? "removed" : "retained"].push_back(entry->source.u8string());
        if (removed) entry=files.erase(entry); else ++entry;
      }
      return outcome;
    };
    task.handles.registrations.emplace(token,std::move(registration));
    result["retry"]={{"handle",token}};
  }
  return result;
}
}
