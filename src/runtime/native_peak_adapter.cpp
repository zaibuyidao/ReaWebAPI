#include "runtime/native_api.hpp"
#include "runtime/external_settings.hpp"
#ifndef _WIN32
#define SWELL_PROVIDED_BY_APP
#endif
#define NOMINMAX
#include <reaper_plugin.h>
#define REAPERAPI_FUNCNAME(x) sdk_##x
#include <reaper_plugin_functions.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/clonefile.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif
#endif

namespace reaweb {
namespace {
int integer_in(const Json& value, int low, int high) {
  if (!value.is_number_integer() || value.get<double>() < low || value.get<double>() > high)
    throw Error("INVALID_ARGUMENT", "Integer outside the SDK parameter range");
  return value.get<int>();
}

double finite_number(const Json& value) {
  if (!value.is_number() || !std::isfinite(value.get<double>()))
    throw Error("INVALID_ARGUMENT", "Expected a finite number");
  return value.get<double>();
}

constexpr int peak_scan_page_values=32768;
constexpr int peak_scan_total_values=8*1024*1024;

uint64_t peak_source_stamp(NativeTask& task,PCM_source& source,int operation) {
  uint64_t hash=0;
  task.check();
  ++task.calls;
  if (source.Extended(operation,&hash,nullptr,nullptr)<=0)
    throw Error("NATIVE_UNAVAILABLE","The PCM source does not provide the requested data stamp");
  task.check();
  return hash;
}

struct PeakFileSnapshot {
  fs::path directory,file;
  ~PeakFileSnapshot() {
    if (!directory.empty()) {
      std::error_code ignored;
      fs::remove_all(directory,ignored);
    }
  }
};

struct PeakFileRequest {
  fs::path original;
  const char* snapshot_name;
};

PeakFileRequest peak_file_request(NativeTask& task,PCM_source& source) {
  if (!(task.access&native_host_files))
    throw Error("PERMISSION_DENIED","A PCM file snapshot requires host file access");
  const auto* type=source.GetType();
  const auto* filename=source.GetFileName();
  const auto format=std::string_view(type ? type : "");
  const char* snapshot_name=format=="WAVE" ? "source.wav" : format=="AIFF" ? "source.aiff" : nullptr;
#ifdef _WIN32
  if (format=="FLAC") snapshot_name="source.flac";
  if (format=="MP3") snapshot_name="source.mp3";
  if (format=="OGG" || format=="VORBIS") snapshot_name="source.ogg";
  if (format=="WAVPACK" || format=="WV") snapshot_name="source.wv";
#endif
  if (!snapshot_name || !filename || !*filename || source.GetLengthBeats()>=0 || !source.IsAvailable())
    throw Error("NATIVE_UNAVAILABLE","A PCM snapshot requires an available file-backed source in a supported format");
  const auto original=fs::u8path(filename);
  if (!original.is_absolute()) throw Error("NATIVE_UNAVAILABLE","A PCM snapshot requires an absolute file path");
  return {original,snapshot_name};
}

constexpr int peak_file_size_default=256*1024*1024;
constexpr int peak_file_size_max=
#ifdef _WIN32
  1024*1024*1024;
#else
  peak_file_size_default;
#endif
std::unique_ptr<PeakFileSnapshot> new_peak_file(const char* filename) {
  auto snapshot=std::make_unique<PeakFileSnapshot>();
  const auto directory=fs::temp_directory_path()/("reaweb-peak-"+external_token());
#ifdef _WIN32
  if (!fs::create_directory(directory)) throw Error("NATIVE_RESOURCE","Could not allocate a PCM snapshot directory");
#else
  if (::mkdir(directory.c_str(),S_IRWXU)!=0)
    throw Error("NATIVE_RESOURCE","Could not allocate a private PCM snapshot directory");
#endif
  snapshot->directory=directory;
  snapshot->file=directory/filename;
  return snapshot;
}

#ifdef _WIN32
struct PeakFileCopy {
  struct Close {void operator()(void* handle) const {CloseHandle(handle);}};
  std::unique_ptr<void,Close> input;
  const char* snapshot_name=nullptr;
  std::int64_t size=0;
  std::atomic<bool> canceled{false},done{false};
  std::unique_ptr<PeakFileSnapshot> snapshot;
  std::exception_ptr failure;

  void run() noexcept {
    try {
      if (!canceled.load(std::memory_order_relaxed)) {
        auto file=new_peak_file(snapshot_name);
        std::error_code error;
        const auto space=fs::space(file->directory,error);
        if (error || space.available<static_cast<std::uintmax_t>(size))
          throw Error("NATIVE_RESOURCE","Insufficient space for the PCM snapshot");
        std::ofstream output(file->file,std::ios::binary);
        std::vector<char> buffer(128*1024);
        auto remaining=size;
        while (remaining && !canceled.load(std::memory_order_relaxed)) {
          DWORD read=0;
          const auto amount=static_cast<DWORD>(std::min<std::int64_t>(remaining,buffer.size()));
          if (!ReadFile(input.get(),buffer.data(),amount,&read,nullptr) || read!=amount)
            throw Error("NATIVE_RESOURCE","Could not read the locked PCM file");
          if (canceled.load(std::memory_order_relaxed)) break;
          output.write(buffer.data(),read);
          if (!output) throw Error("NATIVE_RESOURCE","Could not write the PCM snapshot");
          remaining-=read;
        }
        output.close();
        if (!output) throw Error("NATIVE_RESOURCE","Could not close the PCM snapshot");
        if (!remaining && !canceled.load(std::memory_order_relaxed)) snapshot=std::move(file);
      }
    } catch (...) {
      failure=std::current_exception();
    }
    input.reset();
    done.store(true,std::memory_order_release);
  }
};

std::shared_ptr<PeakFileCopy> start_peak_file_copy(NativeTask& task,const PeakFileRequest& request,int max_bytes) {
  if (GetDriveTypeW(request.original.root_path().c_str())!=DRIVE_FIXED)
    throw Error("NATIVE_UNAVAILABLE","A PCM snapshot requires a local fixed drive");
  auto copy=std::make_shared<PeakFileCopy>();
  const auto raw=CreateFileW(request.original.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
    FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
  if (raw==INVALID_HANDLE_VALUE)
    throw Error("NATIVE_UNAVAILABLE","Could not lock the PCM file against writes and replacement");
  copy->input.reset(raw);
  LARGE_INTEGER size{};
  if (GetFileType(raw)!=FILE_TYPE_DISK || !GetFileSizeEx(raw,&size) || size.QuadPart<=0 || size.QuadPart>max_bytes)
    throw Error("NATIVE_UNAVAILABLE","A PCM snapshot requires a regular file within the requested byte limit");
  copy->snapshot_name=request.snapshot_name;
  copy->size=size.QuadPart;
  if (!task.submit_file_job || !task.submit_file_job([weak=std::weak_ptr<PeakFileCopy>(copy)] {
    if (auto current=weak.lock()) current->run();
  })) throw Error("RESOURCE_BUSY","PCM snapshot file worker is unavailable");
  return copy;
}
#else
std::unique_ptr<PeakFileSnapshot> capture_peak_file(NativeTask& task,const PeakFileRequest& request,int max_bytes) {
  auto snapshot=new_peak_file(request.snapshot_name);
  task.interact([&] {
    struct Descriptor {int fd; ~Descriptor(){if (fd>=0) ::close(fd);}};
    Descriptor input{::open(request.original.c_str(),O_RDONLY|O_CLOEXEC|O_NONBLOCK)};
    struct stat info{};
    if (input.fd<0 || ::fstat(input.fd,&info)!=0 || !S_ISREG(info.st_mode) || info.st_size<=0 || info.st_size>max_bytes)
      throw Error("NATIVE_UNAVAILABLE","A PCM snapshot requires a regular file within the requested byte limit");
#ifdef __APPLE__
    const bool copied=::fclonefileat(input.fd,AT_FDCWD,snapshot->file.c_str(),0)==0;
#elif defined(__linux__)
    Descriptor output{::open(snapshot->file.c_str(),O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,S_IRUSR|S_IWUSR)};
    const bool copied=output.fd>=0 && ::ioctl(output.fd,FICLONE,input.fd)==0;
#else
    const bool copied=false;
#endif
    if (!copied) throw Error("NATIVE_UNAVAILABLE","The filesystem could not create an atomic PCM file clone");
  });
  task.check();
  return snapshot;
}
#endif

struct DecodedExtrema {
  using Destroy=decltype(sdk_PCM_Source_Destroy);
  std::unique_ptr<PeakFileSnapshot> snapshot;
  std::unique_ptr<PCM_source,Destroy> decoder{nullptr,nullptr};
  std::vector<ReaSample> high,low,samples;
  double rate=0, peak_rate=0, start=0;
  int frames=0, offset=0, filled=0, channels=0, points=0;
  bool ended=false;
  void retire(const std::function<bool(std::function<void()>)>& recycle_file={}) noexcept {
    decoder.reset();
    if (snapshot && recycle_file) try {
      std::shared_ptr<PeakFileSnapshot> file(std::move(snapshot));
      recycle_file([file=std::move(file)]() mutable {file.reset();});
    } catch (...) {}
    snapshot.reset();
  }

  DecodedExtrema(NativeTask& task,PCM_source& source,const PCM_source_peaktransfer_t& peaks,int value_limit)
    : rate(source.GetSampleRate()),peak_rate(peaks.peakrate),start(peaks.start_time),
      channels(peaks.nchpeaks),points(peaks.numpeak_points) {
    const auto duration=source.GetLength();
    if (source.GetNumChannels()!=channels || !std::isfinite(rate) || rate<1 || rate>768000 ||
        !std::isfinite(duration) || duration<0 || start<0 || source.GetLengthBeats()>=0 || peak_rate>rate)
      throw Error("INVALID_ARGUMENT", "Decoded extrema require matching audio channels, a time-based source and a peak rate at or below the source rate");
    if (start>=duration) return;
    const double requested=std::ceil(points*rate/peak_rate-1e-8);
    const double available=std::ceil((duration-start)*rate-1e-8);
    const double count=std::min(requested,available);
    if (count>value_limit/channels) throw Error("INVALID_ARGUMENT", "Decoded peak frame budget exceeded");
    if (count<1) return;
    const auto destroy=reinterpret_cast<Destroy>(task.host.native_function("PCM_Source_Destroy"));
    if (!destroy) throw Error("HOST_UNAVAILABLE", "Host PCM source destruction is unavailable");
    task.check();
    ++task.calls;
    auto* duplicate=source.Duplicate();
    if (!duplicate || duplicate==&source)
      throw Error("NATIVE_UNAVAILABLE", "The audio source cannot provide an independent decoder");
    decoder={duplicate,destroy};
    if (!decoder->IsAvailable()) {decoder.reset();return;}
    frames=static_cast<int>(count);
    high.resize(static_cast<size_t>(points)*channels);
    low.resize(high.size());
    samples.resize(static_cast<size_t>(1024)*channels);
  }

  void advance(NativeTask& task,int value_limit,bool paced_snapshot=false) {
    const auto end=std::min(frames,offset+value_limit/channels);
    const auto initial=offset;
    const auto stop_at=task.deadline;
    while (offset<end && !ended) {
      if (paced_snapshot && offset>initial && std::chrono::steady_clock::now()+std::chrono::milliseconds(2)>=stop_at)
        break;
      PCM_source_transfer_t block{};
      block.time_s=block.absolute_time_s=start+offset/rate;
      block.samplerate=rate;
      block.nch=channels;
      const int length=std::min(1024,end-offset);
      block.length=length;
      block.samples=samples.data();
      task.check();
      ++task.calls;
      if (paced_snapshot) task.interact([&] {decoder->GetSamples(&block);});
      else decoder->GetSamples(&block);
      task.check();
      if (block.samples!=samples.data() || block.nch!=channels || block.length!=length ||
          block.samples_out<0 || block.samples_out>length)
        throw Error("NATIVE_RESULT", "Unexpected decoded PCM layout");
      if (!block.samples_out) {ended=true;break;}
      for (int frame=0;frame<block.samples_out;++frame) {
        const auto bin=static_cast<int>(std::floor((offset+frame)*peak_rate/rate));
        if (bin>=points) break;
        for (int ch=0;ch<channels;++ch) {
          const auto index=static_cast<size_t>(bin)*channels+ch;
          const ReaSample value=samples[frame*channels+ch];
          if (!std::isfinite(value)) throw Error("NATIVE_RESULT", "Audio decoder returned a nonfinite sample");
          if (bin==filled) high[index]=low[index]=value;
          else {
            high[index]=std::max(high[index],value);
            low[index]=std::min(low[index],value);
          }
        }
        filled=bin+1;
      }
      offset+=block.samples_out;
    }
  }

  bool complete() const { return ended || offset==frames; }
};

Json key_name(NativeTask& task, const Json& args, void* address) {
  const auto& key = args[0];
  if (!key.is_object() || !key.contains("fVirt") || !key.contains("key") || !args[1].is_null())
    throw Error("INVALID_ARGUMENT", "Expected an accelerator and a null output placeholder");
  ACCEL accelerator{};
  accelerator.fVirt = static_cast<unsigned char>(integer_in(key["fVirt"], 0, 255));
  accelerator.key = static_cast<unsigned short>(integer_in(key["key"], 0, 65535));
  if (key.contains("cmd")) accelerator.cmd = static_cast<unsigned short>(integer_in(key["cmd"], 0, 65535));
  // REAPER 7.86 supplies a 128-byte capacity to its internal key formatter.
  char output[128]{};
  task.check();
  ++task.calls;
  reinterpret_cast<decltype(sdk_kbd_formatKeyName)>(address)(&accelerator, output);
  task.check();
  return Json{{"returnValue", nullptr}, {"out", {{"s", std::string(output, std::find(output, output + sizeof(output), '\0'))}}}};
}

Json draw_peaks(NativeTask& task,const Json& args,void* address,DecodedExtrema* completed=nullptr) {
  if (task.api == "kbd_formatKeyName") return key_name(task, args, address);
  const auto& data = args[0];
  if (!data.is_object() || !data.contains("channels") || !data.contains("rate") ||
      !data.contains("points") || data.contains("source")==data.contains("max"))
    throw Error("INVALID_ARGUMENT", "Expected peak data with channels, rate, points and either max or source");
  const bool from_source=data.contains("source");
  if ((data.contains("upsample") && !data["upsample"].is_boolean()) ||
      (data.contains("minFromMax") && data["minFromMax"]!="mirror") ||
      (from_source && data.contains("upsample")))
    throw Error("INVALID_ARGUMENT", "Invalid peak upsampling or mirrored minimum option");
  const bool upsample=data.value("upsample",false);
  const bool mirror_min=data.contains("minFromMax");
  const bool decode=data.contains("extrema");
  const bool paged=decode && data["extrema"]=="paged";
  const auto verify=data.value("verifySource",Json(false));
  const bool snapshot=verify=="snapshot";
  if (!snapshot && data.contains("snapshotMaxBytes"))
    throw Error("INVALID_ARGUMENT","The snapshot byte limit requires file snapshot verification");
  const int snapshot_limit=data.contains("snapshotMaxBytes") ? integer_in(data["snapshotMaxBytes"],1,peak_file_size_max) : peak_file_size_default;
  if (data.contains("verifySource") && (!paged || (!verify.is_boolean() && verify!="revision" && !snapshot)))
    throw Error("INVALID_ARGUMENT","Source verification requires a paged scan and a boolean, revision, or snapshot option");
  const bool segmented=data.contains("segments");
  if (segmented && (!paged || (verify!="revision" && !snapshot)))
    throw Error("INVALID_ARGUMENT","Segmented extrema require a paged scan with revision verification or a file snapshot");
  const int segments=segmented ? integer_in(data["segments"],2,16) : 1;
  const bool envelope=data.contains("resample");
  if (envelope && (data["resample"]!="envelope" || upsample))
    throw Error("INVALID_ARGUMENT", "Choose one peak resampling mode");

  PCM_source_peaktransfer_t peaks{};
  peaks.nchpeaks = integer_in(data["channels"], 1, 64);
  peaks.numpeak_points = integer_in(data["points"], 1, 8192 / peaks.nchpeaks);
  const int mode=integer_in(data.value("mode",Json(PCM_source_peaktransfer_t::PEAKTRANSFER_PEAKS_MODE)),
    PCM_source_peaktransfer_t::PEAKTRANSFER_PEAKS_MODE,PCM_source_peaktransfer_t::PEAKTRANSFER_MIDI_DRUM_TRIANGLE_MODE);
  const bool midi=mode>=PCM_source_peaktransfer_t::PEAKTRANSFER_MIDI_NOTE_MODE;
  if (midi && (peaks.nchpeaks!=1 || upsample || mirror_min || envelope))
    throw Error("INVALID_ARGUMENT", "MIDI peak drawing requires a single channel");
  if (from_source && (data.contains("min") || (data.contains("includeMin") && !data["includeMin"].is_boolean())))
    throw Error("INVALID_ARGUMENT", "Source drawing accepts an optional includeMin boolean");
  if (from_source && mirror_min && !data.value("includeMin",true))
    throw Error("INVALID_ARGUMENT", "Mirrored source minima require includeMin");
  if (decode && ((!paged && data["extrema"]!="decoded") || !from_source || midi || mirror_min || !data.value("includeMin",true)))
    throw Error("INVALID_ARGUMENT", "Decoded extrema require an audio source with minima enabled");
  peaks.peakrate = finite_number(data["rate"]);
  peaks.samplerate = finite_number(data.value("sampleRate",Json(0)));
  const double amplitude = finite_number(args[1]);
  if (peaks.peakrate <= 0 || peaks.peakrate > 768000 || peaks.samplerate < 0 ||
      peaks.samplerate > 768000 || amplitude < 1e-9 || amplitude > 1e6)
    throw Error("INVALID_ARGUMENT", "Invalid peak rate, sample-rate hint or display amplitude");
  const int width = integer_in(args[2], 1, std::min(native_bitmap_extent,
    upsample || envelope ? 8192/peaks.nchpeaks : peaks.numpeak_points));
  const int height = integer_in(args[3], 1, native_bitmap_extent);
  const size_t count = static_cast<size_t>(peaks.nchpeaks) * peaks.numpeak_points;
  const auto minima = data.find("min");
  const bool explicit_min=minima!=data.end() && !minima->is_null();
  if (mirror_min && explicit_min)
    throw Error("INVALID_ARGUMENT", "Choose explicit or mirrored minima");
  const bool has_min=from_source ? data.value("includeMin",true) : explicit_min || mirror_min;
  std::vector<ReaSample> high(count), low(from_source || has_min ? count : 0);
  const auto validate_sample=[&](size_t i,bool with_min) {
    if (!std::isfinite(high[i]) || (with_min && !std::isfinite(low[i])))
      throw Error("INVALID_ARGUMENT", "Expected finite peak values");
    if (midi && (high[i]<0 || high[i]>127 || (with_min && (low[i]<0 || low[i]>127))))
      throw Error("INVALID_ARGUMENT", "MIDI peak drawing requires values from 0 to 127");
    if (std::abs(high[i]) > amplitude * 4096 ||
        (with_min && ((!midi && low[i] > high[i]) || std::abs(low[i]) > amplitude * 4096)))
      throw Error("INVALID_ARGUMENT", "Invalid peak extrema or display scale");
  };
  PCM_source* source=nullptr;
  if (from_source) {
    source=static_cast<PCM_source*>(task.resolve(data["source"], "PCM_source*"));
    peaks.start_time=finite_number(data.value("start",Json(0)));
  } else {
    const auto& maxima=data["max"];
    if (!maxima.is_array() || maxima.size()!=count || (explicit_min && (!minima->is_array() || minima->size()!=count)))
      throw Error("INVALID_ARGUMENT", "Peak array lengths must equal channels times points");
    for (size_t i=0;i<count;++i) {
      high[i]=finite_number(maxima[i]);
      if (explicit_min) low[i]=finite_number((*minima)[i]);
      if (mirror_min) low[i]=-high[i];
      validate_sample(i,has_min);
    }
  }
  if (paged && !completed) {
    if (task.handles.registrations.size()>=16)
      throw Error("HANDLE_LIMIT","Document registration limit reached");
    const int operation=verify=="revision" ? REAWEB_SOURCE_EXT_CONTENT_REVISION :
      verify==true ? PCM_SOURCE_EXT_GETHASH : 0;
    const auto stamp=operation ? peak_source_stamp(task,*source,operation) : 0;
    const int segment_frames=peak_scan_total_values/peaks.nchpeaks;
    const int budget=segments*segment_frames*peaks.nchpeaks;
    struct ScanState {
      std::shared_ptr<DecodedExtrema> scan;
#ifdef _WIN32
      std::shared_ptr<PeakFileCopy> copy;
      std::function<bool(std::function<void()>)> recycle_file;
#endif
      bool retired=false;
      ~ScanState() {retire();}
      void retire() {
        retired=true;
#ifdef _WIN32
        if (scan) scan->retire(recycle_file);
        if (copy) {
          copy->canceled.store(true,std::memory_order_relaxed);
          copy.reset();
        }
#else
        if (scan) scan->retire();
#endif
      }
    };
    const auto state=std::make_shared<ScanState>();
    const auto open_snapshot=[peaks,budget](NativeTask& next,std::unique_ptr<PeakFileSnapshot> file) {
      const auto open=reinterpret_cast<decltype(sdk_PCM_Source_CreateFromFileEx)>(next.host.native_function("PCM_Source_CreateFromFileEx"));
      const auto destroy=reinterpret_cast<DecodedExtrema::Destroy>(next.host.native_function("PCM_Source_Destroy"));
      if (!open || !destroy) throw Error("HOST_UNAVAILABLE","Host PCM file decoding is unavailable");
      std::unique_ptr<PCM_source,DecodedExtrema::Destroy> input(open(file->file.u8string().c_str(),false),destroy);
      if (!input || !input->IsAvailable()) throw Error("NATIVE_UNAVAILABLE","Could not open the PCM snapshot");
      auto scan=std::make_shared<DecodedExtrema>(next,*input,peaks,budget);
      scan->snapshot=std::move(file);
      return scan;
    };
    if (snapshot) {
      const auto file=peak_file_request(task,*source);
#ifdef _WIN32
      state->recycle_file=task.submit_file_job;
      state->copy=start_peak_file_copy(task,file,snapshot_limit);
#else
      state->scan=open_snapshot(task,capture_peak_file(task,file,snapshot_limit));
#endif
    } else state->scan=std::make_shared<DecodedExtrema>(task,*source,peaks,budget);
    auto registration=std::make_shared<NativeRegistration>();
    registration->type="decoded peak scan";
    registration->peak_scan_source=data["source"]["handle"].get<std::string>();
    if (!args[4].is_null()) registration->peak_scan_bitmap=args[4]["handle"].get<std::string>();
    registration->close=[state] {state->retire();};
    registration->step_peak_scan=[request=args,state,open_snapshot,project=task.project,address,operation,stamp,segmented,
        segment_frames](NativeTask& next) -> Json {
      if (state->retired) throw Error("INVALID_HANDLE","Decoded peak scan has ended");
      try {
        if (next.project!=project) throw Error("INVALID_HANDLE","Decoded peak scan project changed");
        auto* source=static_cast<PCM_source*>(next.resolve(request[0]["source"],"PCM_source*"));
        const auto check_source=[&] {
          if (operation && peak_source_stamp(next,*source,operation)!=stamp)
            throw Error("INVALID_HANDLE","PCM source data changed during the peak scan");
        };
        check_source();
        if (!request[4].is_null()) next.resolve(request[4],"LICE_IBitmap*");
#ifdef _WIN32
        if (state->copy) {
          if (!state->copy->done.load(std::memory_order_acquire)) {
            Json waiting={{"status","pending"},{"stage","snapshot"},{"frames",0}};
            if (segmented) waiting["completedSegments"]=0;
            return waiting;
          }
          auto copy=std::move(state->copy);
          if (copy->failure) std::rethrow_exception(copy->failure);
          if (!copy->snapshot) throw Error("NATIVE_RESOURCE","PCM snapshot copy was canceled");
          state->scan=next.interact([&] {return open_snapshot(next,std::move(copy->snapshot));});
        }
#endif
        const auto& scan=state->scan;
        const int remaining=segment_frames-scan->offset%segment_frames;
        const int limits=segmented ? std::min(peak_scan_page_values,remaining*scan->channels) : peak_scan_page_values;
#ifdef _WIN32
        scan->advance(next,limits,bool(scan->snapshot));
#else
        scan->advance(next,limits);
#endif
        check_source();
        const bool complete=scan->complete();
        Json result={{"status",complete ? "ready" : "pending"},{"frames",scan->offset}};
        if (segmented) result["completedSegments"]=(scan->offset+(complete ? segment_frames-1 : 0))/segment_frames;
        if (!complete) return result;
#ifdef _WIN32
        if (state->recycle_file) next.interact([&] {state->retire();});
        else state->retire();
#else
        state->retire();
#endif
        result["bitmap"]=draw_peaks(next,request,address,scan.get());
        return result;
      } catch (...) {
        state->retire();
        throw;
      }
    };
    const auto token=external_token();
    task.handles.registrations.emplace(token,std::move(registration));
    return {{"handle",token}};
  }
  peaks.peaks = high.data();
  task.check();
  LICE_IBitmap* bitmap;
  std::shared_ptr<LICE_IBitmap> owner;
  const bool allocate = args[4].is_null();
  if (allocate) {
    if (task.handles.resources.size() >= 16 || task.handles.objects.size() >= 4096)
      throw Error("HANDLE_LIMIT", "Document resource limit reached");
    auto create = reinterpret_cast<decltype(sdk_LICE_CreateBitmap)>(task.host.native_function("LICE_CreateBitmap"));
    auto destroy = reinterpret_cast<decltype(sdk_LICE__Destroy)>(task.host.native_function("LICE__Destroy"));
    if (!create || !destroy) throw Error("HOST_UNAVAILABLE", "Host bitmap allocation is unavailable");
    bitmap = create(0, width, height);
    if (!bitmap) return nullptr;
    owner = std::shared_ptr<LICE_IBitmap>(bitmap, destroy);
  } else {
    bitmap = static_cast<LICE_IBitmap*>(task.resolve(args[4], "LICE_IBitmap*"));
    if (!task.handles.resources.count(args[4].at("handle").get_ref<const std::string&>()))
      throw Error("INVALID_HANDLE", "Peak rendering requires a document-owned bitmap");
    const auto get_width=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
    const auto get_height=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
    if (!get_width || !get_height)
      throw Error("HOST_UNAVAILABLE", "Host bitmap dimensions are unavailable");
    if (get_width(bitmap)<width || get_height(bitmap)<height)
      throw Error("INVALID_ARGUMENT", "Destination bitmap is smaller than the requested drawing extent");
  }
  if (decode) {
    const int sync_limit=native_bulk_buffer_capacity/sizeof(ReaSample);
    std::unique_ptr<DecodedExtrema> synchronous;
    if (!completed) {
      synchronous=std::make_unique<DecodedExtrema>(task,*source,peaks,sync_limit);
      synchronous->advance(task,sync_limit);
      completed=synchronous.get();
    }
    peaks.peaks_out=completed->filled;
    if (!peaks.samplerate) peaks.samplerate=completed->rate;
    peaks.peaks_minvals_used=1;
    high=std::move(completed->high);
    low=std::move(completed->low);
    if (!peaks.peaks_out || (!envelope && peaks.peaks_out<width)) return nullptr;
    for (std::size_t i=0;i<static_cast<std::size_t>(peaks.peaks_out)*peaks.nchpeaks;++i) validate_sample(i,true);
  } else if (source) {
    peaks.peaks_minvals=low.data();
    ++task.calls;
    source->GetPeakInfo(&peaks);
    task.check();
    if (peaks.output_mode<PCM_source_peaktransfer_t::PEAKTRANSFER_PEAKS_MODE ||
        peaks.output_mode>PCM_source_peaktransfer_t::PEAKTRANSFER_MIDI_DRUM_TRIANGLE_MODE ||
        (peaks.output_mode>=PCM_source_peaktransfer_t::PEAKTRANSFER_MIDI_NOTE_MODE)!=midi) return nullptr;
    const int channels=integer_in(data["channels"],1,64);
    const auto points=static_cast<int>(count/channels);
    if (peaks.nchpeaks!=channels || peaks.numpeak_points!=points || peaks.peaks_out<0 || peaks.peaks_out>points ||
        peaks.peaks!=high.data() || peaks.peaks_minvals!=low.data())
      throw Error("NATIVE_RESULT", "Unexpected source peak block layout");
    if (!peaks.peaks_out || (!envelope && peaks.peaks_out<width)) return nullptr;
    if (!midi && has_min && !mirror_min && !peaks.peaks_minvals_used) return nullptr;
    if (mirror_min) peaks.peaks_minvals_used=1;
    for (std::size_t i=0;i<static_cast<std::size_t>(peaks.peaks_out)*channels;++i) {
      if (mirror_min) low[i]=-high[i];
      validate_sample(i,has_min && peaks.peaks_minvals_used);
    }
  } else {
    peaks.peaks_out=peaks.numpeak_points;
    peaks.peaks_minvals_used=has_min;
  }
  if ((envelope && width!=peaks.peaks_out) || (upsample && width>peaks.peaks_out)) {
    const int channels=peaks.nchpeaks, points=peaks.peaks_out;
    const auto resize=[&](std::vector<ReaSample>& samples,bool minimum) {
      std::vector<ReaSample> adjusted(static_cast<std::size_t>(width)*channels);
      for (int x=0;x<width;++x) {
        const int first=x*points/width, last=std::max(first+1,(x+1)*points/width);
        auto out=adjusted.begin()+x*channels;
        std::copy_n(samples.begin()+first*channels,channels,out);
        for (int i=first+1;i<last;++i)
          for (int ch=0;ch<channels;++ch)
            out[ch]=minimum ? std::min(out[ch],samples[i*channels+ch]) : std::max(out[ch],samples[i*channels+ch]);
      }
      samples.swap(adjusted);
    };
    resize(high,false);
    if (has_min) resize(low,true);
    peaks.peakrate*=static_cast<double>(width)/points;
    if (!std::isfinite(peaks.peakrate) || peaks.peakrate<=0 || peaks.peakrate>768000)
      throw Error("INVALID_ARGUMENT", "Resampled peak rate exceeds the SDK range");
    peaks.peaks_out=peaks.numpeak_points=width;
  }
  peaks.output_mode=mode;
  peaks.peaks=high.data();
  peaks.peaks_minvals=has_min ? low.data() : nullptr;
  if (!has_min) peaks.peaks_minvals_used=0;
  ++task.calls;
  void* result = reinterpret_cast<decltype(sdk_GetPeaksBitmap)>(address)(&peaks, amplitude, width, height, bitmap);
  task.check();
  if (!result) return nullptr;
  if (result != bitmap) throw Error("NATIVE_RESULT", "Host returned an unexpected peak bitmap");
  if (!allocate) return args[4];
  const auto token = external_token();
  const Json handle = {{"handle", token}};
  task.handles.objects.emplace(token, NativeHandles::Object{bitmap, "LICE_IBitmap*", token});
  try { task.handles.resources.emplace(token, std::move(owner)); }
  catch (...) { task.handles.objects.erase(token); throw; }
  return handle;
}
}

Json native_peak_adapter(NativeTask& task,const Json& args,const Json&,void* address) {
  return draw_peaks(task,args,address);
}
}
